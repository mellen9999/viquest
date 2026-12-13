// text objects: iw aw, the bracket pairs, the quotes, ip ap. vim's own algorithms
// (textobject.c: current_word, current_block, current_quote, current_par), kept step for step.
// each has two lives: after an operator it names a range, and with a selection open it stretches that
// selection, or lays a new one when the selection is still the one cell it began as.
#include "vi.h"
#include <string.h>

static int len_of(const Buf *b, int r) { return b->row[r].len; }
static bool blank(int c) { return c == ' ' || c == '\t'; }
static bool before(Pos a, Pos b) { return a.r < b.r || (a.r == b.r && a.c < b.c); }
static bool same(Pos a, Pos b) { return a.r == b.r && a.c == b.c; }

// vim cls(), as in motion.c
static int cls(const Buf *b, Pos p, bool big) {
  int c = buf_ch(b, p);
  if (c == ' ' || c == '\t' || c == 0) return 0;
  if (big) return 1;
  bool word = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
  return word ? 2 : 1;
}

// vim incl() and decl(): step, and step once more off a row's end
static int incl(const Buf *b, Pos *p) {
  int r = mot_inc(b, p);
  if (r >= 1 && p->c) r = mot_inc(b, p);
  return r;
}

static int decl(const Buf *b, Pos *p) {
  int r = mot_dec(b, p);
  if (r == 1 && p->c) r = mot_dec(b, p);
  return r;
}

// back to where this run of one class begins, within the row
static void back_in_line(const Buf *b, Pos *p, bool big) {
  int k = cls(b, *p, big);
  while (p->c > 0) {
    p->c--;
    if (cls(b, *p, big) != k) {
      p->c++;
      break;
    }
  }
}

// vim bck_word(1, big, true) and bckend_word(1, big, true): back to where a word begins, and back to where
// the one before ends. false: the text's first cell was in the way
static bool back_word(const Buf *b, Pos *p, bool big) {
  int start = cls(b, *p, big);
  if (mot_dec(b, p) == -1) return false;
  if (start == cls(b, *p, big) || start == 0) {
    while (cls(b, *p, big) == 0) {
      if (p->c == 0 && len_of(b, p->r) == 0) return true;
      if (mot_dec(b, p) == -1) return true;
    }
    for (int k = cls(b, *p, big); cls(b, *p, big) == k;)
      if (mot_dec(b, p) == -1) return true;
  }
  mot_inc(b, p); // overshot by one
  return true;
}

static bool back_end(const Buf *b, Pos *p, bool big) {
  int start = cls(b, *p, big), i = mot_dec(b, p);
  if (i == -1) return false;
  if (i == 1) return true;
  if (start != 0)
    while (cls(b, *p, big) == start)
      if ((i = mot_dec(b, p)) == -1 || i == 1) return true;
  while (cls(b, *p, big) == 0) {
    if (p->c == 0 && len_of(b, p->r) == 0) break;
    if ((i = mot_dec(b, p)) == -1 || i == 1) return true;
  }
  return true;
}

// on failure *z is where vim leaves the cursor: as far as the search got
static bool word(const Buf *b, Pos cur, bool around, bool big, int n, Pos *a, Pos *z, bool *incl_out, Sel *s) {
  Pos p = cur, start = cur;
  bool inclusive = true, white = false;
  *a = cur;
  // no selection, or one of a single cell: the word, or the blanks, under the cursor
  if (!s || same(cur, s->at)) {
    back_in_line(b, &p, big);
    start = p;
    if ((cls(b, p, big) == 0) == around) {
      if (!mot_end(b, &p, 1, big, true, true)) return *z = p, false;
    } else {
      mot_word(b, &p, 1, big, true);
      if (p.c == 0) decl(b, &p);
      else p.c--;
      if (around) white = true;
    }
    if (s) s->at = start;
    *a = start;
    n--;
  }
  // more of them: a run of blanks counts as one, so does a word
  for (; n > 0; n--) {
    inclusive = true;
    *z = p;
    if (s && before(p, s->at)) { // the cursor is the selection's front end: it grows backward
      if (decl(b, &p) == -1) return *z = p, false;
      if (around != (cls(b, p, big) != 0)) {
        if (!back_word(b, &p, big)) return *z = p, false;
      } else {
        if (!back_end(b, &p, big)) return *z = p, false;
        incl(b, &p);
      }
    } else {
      if (incl(b, &p) == -1) return *z = p, false;
      if (around != (cls(b, p, big) == 0)) {
        if (!mot_word(b, &p, 1, big, true) && n > 1) return *z = p, false;
        if (p.c == 0) inclusive = false; // just past a row end: leave the row end out
        else p.c--;
      } else if (!mot_end(b, &p, 1, big, true, true)) {
        return *z = p, false;
      }
    }
  }
  *z = p;
  // no blanks after it: take the blanks before it instead, but never a row's indent
  if (white && (cls(b, p, big) != 0 || (p.c == 0 && !inclusive))) {
    Pos q = start;
    if (q.c > 0) {
      q.c--;
      back_in_line(b, &q, big);
      if (cls(b, q, big) == 0 && q.c > 0) {
        *a = q;
        if (s) s->at = q;
      }
    }
  }
  if (s && s->mode == 'V') s->mode = 'v'; // a block stays a block
  *incl_out = inclusive;
  return true;
}

// vim inindent(1): the cursor is on a blank of the row's indent
static bool in_indent(const Buf *b, Pos p) {
  int c = 0;
  while (c < len_of(b, p.r) && blank(b->row[p.r].c[c].ch)) c++;
  return c >= p.c + 1;
}

static bool block(const Buf *b, Pos cur, bool around, int open, int shut, int n, Pos *a, Pos *z, bool *incl_out, Sel *s) {
  Pos p = cur, start = cur, old_start = cur, old_end = cur, end, probe;
  if (!s || same(s->at, cur)) {
    if (open == '{')
      while (in_indent(b, p))
        if (mot_inc(b, &p) != 0) break;
    if (buf_ch(b, p) == open) p.c++;
  } else if (before(s->at, cur)) { // a selection: the search begins at its front end
    old_start = p = s->at;
  } else {
    old_end = s->at;
  }
  // the opening bracket is found counting every bracket, quoted or not. its partner is found the way % does it
  probe = p;
  bool fwd = !mot_pair(b, &probe, shut, open, true, false, false); // not inside one: take the next one ahead
  for (; n > 0; n--) {
    if (!mot_pair(b, &p, shut, open, !fwd, false, false)) return false;
    start = p;
  }
  if (!mot_pair(b, &p, open, shut, false, true, false)) return false;
  end = p;
  bool sol = false;
  while (!around) {
    incl(b, &start);
    sol = p.c == 0;
    decl(b, &p);
    while (in_indent(b, p)) {
      sol = true;
      if (decl(b, &p) != 0) break;
    }
    if (!s) break;
    if (same(start, end)) return false; // a selection, and nothing is between the brackets
    // no bigger than what was lit already: the block around this one instead, and its inside again
    if (before(start, old_start) || before(old_end, p) || same(start, p)) break;
    p = old_start;
    decl(b, &p);
    if (!mot_pair(b, &p, shut, open, true, true, false)) return false; // this time the way % looks
    start = p;
    if (!mot_pair(b, &p, open, shut, false, true, false)) return false;
    end = p;
  }
  if (s) {
    if (sol && buf_ch(b, p) != 0) mot_inc(b, &p); // the row's end goes in too
    s->at = start;
    s->mode = 'v';
  } else {
    *incl_out = false;
    if (sol) incl(b, &p);
    else if (!before(p, start)) *incl_out = true;
    else p = start; // nothing between the brackets
  }
  *a = start;
  *z = p;
  return true;
}

static int next_quote(const Line *l, int c, int q, bool esc) {
  for (;; c++) {
    if (c < 0 || c >= l->len) return -1;
    if (esc && l->c[c].ch == '\\') {
      if (++c >= l->len) return -1;
    } else if (l->c[c].ch == q) {
      return c;
    }
  }
}

static int prev_quote(const Line *l, int c, int q, bool esc) {
  while (c > 0) {
    c--;
    int n = 0;
    while (esc && c - n > 0 && c - n - 1 < l->len && l->c[c - n - 1].ch == '\\') n++;
    if (n & 1) c -= n;
    else if (c < l->len && l->c[c].ch == q) break;
  }
  return c;
}

static bool quote(const Buf *b, Pos cur, bool around, int q, int n, Pos *a, Pos *z, bool *incl_out, Sel *s) {
  const Line *l = &b->row[cur.r];
#define AT(i) ((i) >= 0 && (i) < l->len ? l->c[i].ch : 0)
  int cs = cur.c, ce, at = s ? s->at.c : 0;
  // empty: no selection, or one of a single cell. ahead: the cursor is its far end.
  // inside: it holds just what stands between two quotes. has: a quote is in it
  bool empty = true, ahead = false, inside = false, has = false;
  if (s) {
    if (s->at.r != cur.r) return false; // within one row only
    ahead = before(s->at, cur);
    empty = same(s->at, cur);
  }
  if (!empty) {
    int lo = ahead ? at : cur.c, hi = ahead ? cur.c : at;
    inside = lo > 0 && AT(lo - 1) == q && AT(hi) != 0 && AT(hi + 1) == q;
    for (int i = lo; i <= hi && AT(i) != 0; i++)
      if (AT(i) == q) {
        has = true;
        break;
      }
  }
  if (!empty && AT(cs) == q) { // a selection, and the cursor on a quote: the next string along
    if (ahead) {
      cs = next_quote(l, cs + 1, q, false);
      if (cs < 0) return false;
      ce = next_quote(l, cs + 1, q, true);
      if (ce < 0) ce = cs, cs = cur.c; // it was an opening quote after all
    } else {
      ce = prev_quote(l, cs, q, false);
      if (AT(ce) != q) return false;
      cs = prev_quote(l, ce, q, true);
      if (AT(cs) != q) cs = ce, ce = cur.c;
    }
  } else if (AT(cs) == q || !empty) { // on a quote: is it an opening one? count from the row's start
    int first = cs;
    if (!empty) first = ahead ? next_quote(l, cs, q, false) : prev_quote(l, cs, q, false);
    for (cs = 0;;) {
      cs = next_quote(l, cs, q, false);
      if (cs < 0 || cs > first) return false;
      ce = next_quote(l, cs + 1, q, true);
      if (ce < 0) return false;
      if (cs <= first && first <= ce) break;
      cs = ce + 1;
    }
  } else {
    cs = prev_quote(l, cs, q, true);
    if (AT(cs) != q) {
      cs = next_quote(l, cs, q, false);
      if (cs < 0) return false;
    }
    ce = next_quote(l, cs + 1, q, true);
    if (ce < 0) return false;
  }
  if (around) { // the blanks after it, or else the blanks before it
    if (blank(AT(ce + 1)))
      while (blank(AT(ce + 1))) ce++;
    else
      while (cs > 0 && blank(AT(cs - 1))) cs--;
  }
  // after vi" another i" takes the quotes too
  if (!around && n < 2 && (empty || !inside)) cs++;
  *a = (Pos){cur.r, cs};
  if (s && (empty || (ahead && !has && (inside || (AT(at) != q && (at == 0 || AT(at - 1) != q)))))) s->at = *a;
  *z = (Pos){cur.r, ce};
  *incl_out = false;
  if (around || n > 1 || (!empty && inside)) {
    z->c++;
    if (z->c >= l->len) *incl_out = true;
  }
  if (s) {
    if (empty || ahead) {
      z->c--;
    } else { // the cursor is the front end: it goes to where the string begins
      if (inside || (!has && AT(at) != q && (AT(at) == 0 || AT(at + 1) != q))) s->at = (Pos){cur.r, z->c - 1};
      z->c = cs;
    }
    if (s->mode == 'V') s->mode = 'v'; // a block stays a block
  }
#undef AT
  return true;
}

static bool white(const Buf *b, int r) {
  for (int c = 0; c < len_of(b, r); c++)
    if (!blank(b->row[r].c[c].ch)) return false;
  return true;
}

// a selection over more than one row grows by paragraphs, toward the end the cursor is on
static bool para_more(const Buf *b, int row, int dir, bool around, int n, Pos *z) {
  int edge = dir < 0 ? 0 : b->n - 1;
  bool ok = true;
  while (n-- > 0) {
    if (row == edge) {
      ok = false;
      break;
    }
    int prev = -1;
    for (int t = 0; t < 2; t++) {
      row += dir;
      int w = white(b, row);
      if (prev == w) {
        row -= dir;
        break;
      }
      while (row != edge && w == white(b, row + dir)) row += dir;
      if (!around || row == edge) break;
      prev = w;
    }
  }
  *z = (Pos){row, 0};
  return ok;
}

static bool para(const Buf *b, Pos cur, bool around, int n, Pos *a, Pos *z, Sel *s) {
  int start = cur.r, last = b->n - 1;
  if (s && start != s->at.r) return para_more(b, start, start < s->at.r ? -1 : 1, around, n, z);
  bool front = white(b, start), do_white = false;
  while (start > 0 && white(b, start - 1) == front) start--;
  int end = start;
  while (end <= last && white(b, end)) end++;
  end--;
  int i = n;
  if (!around && front) i--;
  while (i--) {
    if (end == last) return false;
    if (!around) do_white = white(b, end + 1);
    if (around || !do_white) {
      end++;
      while (end < last && !white(b, end + 1)) end++;
    }
    if (i == 0 && front && around) break;
    if (around || do_white)
      while (end < last && white(b, end + 1)) end++;
  }
  // no blank rows after it: take the ones before it instead
  if (!front && !white(b, end) && around)
    while (start > 0 && white(b, start - 1)) start--;
  if (s) {
    // vim's own trap: Vip on a paragraph of one row would stay put for ever, so it grows instead
    if (s->mode == 'V' && start == cur.r) return para_more(b, start, 1, around, n, z);
    if (s->at.r != start) s->at = (Pos){start, 0};
    s->mode = 'V';
  }
  *a = (Pos){start, 0};
  *z = (Pos){end, 0};
  return true;
}

bool obj_find(const Buf *b, Pos cur, int which, int kind, int n, Pos *a, Pos *z, bool *incl_out, bool *line, Sel *s) {
  bool around = which == 'a';
  *line = false;
  *z = cur;
  switch (kind) {
  case 'w': return word(b, cur, around, false, n, a, z, incl_out, s);
  case 'W': return word(b, cur, around, true, n, a, z, incl_out, s);
  case '(': case ')': case 'b': return block(b, cur, around, '(', ')', n, a, z, incl_out, s);
  case '[': case ']': return block(b, cur, around, '[', ']', n, a, z, incl_out, s);
  case '{': case '}': case 'B': return block(b, cur, around, '{', '}', n, a, z, incl_out, s);
  case '<': case '>': return block(b, cur, around, '<', '>', n, a, z, incl_out, s);
  case '"': case '\'': case '`': return quote(b, cur, around, kind, n, a, z, incl_out, s);
  case 'p':
    *line = true;
    *incl_out = false;
    return para(b, cur, around, n, a, z, s);
  }
  return false;
}
