// text objects: iw aw, the bracket pairs, the quotes, ip ap. vim's own algorithms
// (textobject.c: current_word, current_block, current_quote, current_par), kept step for step.
#include "vi.h"
#include <string.h>

static int len_of(const Buf *b, int r) { return b->row[r].len; }
static bool blank(int c) { return c == ' ' || c == '\t'; }
static bool before(Pos a, Pos b) { return a.r < b.r || (a.r == b.r && a.c < b.c); }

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

// on failure *z is where vim leaves the cursor: as far as the search got
static bool word(const Buf *b, Pos cur, bool around, bool big, int n, Pos *a, Pos *z, bool *incl_out) {
  Pos p = cur, start;
  bool inclusive = true, white = false, ok = true;
  back_in_line(b, &p, big);
  start = p;
  if ((cls(b, p, big) == 0) == around) {
    ok = mot_end(b, &p, 1, big, true, true);
  } else {
    mot_word(b, &p, 1, big, true);
    if (p.c == 0) decl(b, &p);
    else p.c--;
    if (around) white = true;
  }
  // more of them: a run of blanks counts as one, so does a word
  for (n--; ok && n > 0; n--) {
    inclusive = true;
    if (incl(b, &p) == -1) {
      ok = false;
    } else if (around != (cls(b, p, big) == 0)) {
      if (!mot_word(b, &p, 1, big, true) && n > 1) ok = false;
      else if (p.c == 0) inclusive = false; // just past a row end: leave the row end out
      else p.c--;
    } else {
      ok = mot_end(b, &p, 1, big, true, true);
    }
  }
  *z = p;
  if (!ok) return false;
  // no blanks after it: take the blanks before it instead, but never a row's indent
  if (white && (cls(b, p, big) != 0 || (p.c == 0 && !inclusive))) {
    Pos q = start;
    if (q.c > 0) {
      q.c--;
      back_in_line(b, &q, big);
      if (cls(b, q, big) == 0 && q.c > 0) start = q;
    }
  }
  *a = start;
  *incl_out = inclusive;
  return true;
}

// vim inindent(1): the cursor is on a blank of the row's indent
static bool in_indent(const Buf *b, Pos p) {
  int c = 0;
  while (c < len_of(b, p.r) && blank(b->row[p.r].c[c].ch)) c++;
  return c >= p.c + 1;
}

static bool block(const Buf *b, Pos cur, bool around, int open, int shut, int n, Pos *a, Pos *z, bool *incl_out) {
  Pos p = cur, start = cur, probe;
  if (open == '{')
    while (in_indent(b, p))
      if (mot_inc(b, &p) != 0) break;
  if (buf_ch(b, p) == open) p.c++;
  // the opening bracket is found counting every bracket, quoted or not. its partner is found the way % does it
  probe = p;
  bool fwd = !mot_pair(b, &probe, shut, open, true, false, false); // not inside one: take the next one ahead
  for (; n > 0; n--) {
    if (!mot_pair(b, &p, shut, open, !fwd, false, false)) return false;
    start = p;
  }
  if (!mot_pair(b, &p, open, shut, false, true, false)) return false;
  bool sol = false;
  if (!around) {
    incl(b, &start);
    sol = p.c == 0;
    decl(b, &p);
    while (in_indent(b, p)) {
      sol = true;
      if (decl(b, &p) != 0) break;
    }
  }
  *incl_out = false;
  if (sol) incl(b, &p);
  else if (!before(p, start)) *incl_out = true;
  else p = start; // nothing between the brackets
  *a = start;
  *z = p;
  return true;
}

static int next_quote(const Line *l, int c, int q, bool esc) {
  for (;; c++) {
    if (c >= l->len) return -1;
    if (esc && l->c[c].ch == '\\') {
      if (++c >= l->len) return -1;
    } else if (l->c[c].ch == q) {
      return c;
    }
  }
}

static int prev_quote(const Line *l, int c, int q) {
  while (c > 0) {
    c--;
    int n = 0;
    while (c - n > 0 && l->c[c - n - 1].ch == '\\') n++;
    if (n & 1) c -= n;
    else if (l->c[c].ch == q) break;
  }
  return c;
}

static bool quote(const Buf *b, Pos cur, bool around, int q, int n, Pos *a, Pos *z, bool *incl_out) {
  const Line *l = &b->row[cur.r];
  int s = cur.c, e;
  if (s < l->len && l->c[s].ch == q) { // on a quote: is it an opening one? count from the row's start
    int first = s;
    for (s = 0;;) {
      s = next_quote(l, s, q, false);
      if (s < 0 || s > first) return false;
      e = next_quote(l, s + 1, q, true);
      if (e < 0) return false;
      if (s <= first && first <= e) break;
      s = e + 1;
    }
  } else {
    s = prev_quote(l, s, q);
    if (s >= l->len || l->c[s].ch != q) {
      s = next_quote(l, s, q, false);
      if (s < 0) return false;
    }
    e = next_quote(l, s + 1, q, true);
    if (e < 0) return false;
  }
  if (around) { // the blanks after it, or else the blanks before it
    if (e + 1 < l->len && blank(l->c[e + 1].ch))
      while (e + 1 < l->len && blank(l->c[e + 1].ch)) e++;
    else
      while (s > 0 && blank(l->c[s - 1].ch)) s--;
  }
  if (!around && n < 2) s++;
  *a = (Pos){cur.r, s};
  *z = (Pos){cur.r, e};
  *incl_out = false;
  if (around || n > 1) {
    z->c++;
    if (z->c >= l->len) *incl_out = true;
  }
  return true;
}

static bool white(const Buf *b, int r) {
  for (int c = 0; c < len_of(b, r); c++)
    if (!blank(b->row[r].c[c].ch)) return false;
  return true;
}

static bool para(const Buf *b, Pos cur, bool around, int n, Pos *a, Pos *z) {
  int start = cur.r, last = b->n - 1;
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
  *a = (Pos){start, 0};
  *z = (Pos){end, 0};
  return true;
}

bool obj_find(const Buf *b, Pos cur, int which, int kind, int n, Pos *a, Pos *z, bool *incl_out, bool *line) {
  bool around = which == 'a';
  *line = false;
  *z = cur;
  switch (kind) {
  case 'w': return word(b, cur, around, false, n, a, z, incl_out);
  case 'W': return word(b, cur, around, true, n, a, z, incl_out);
  case '(': case ')': case 'b': return block(b, cur, around, '(', ')', n, a, z, incl_out);
  case '[': case ']': return block(b, cur, around, '[', ']', n, a, z, incl_out);
  case '{': case '}': case 'B': return block(b, cur, around, '{', '}', n, a, z, incl_out);
  case '<': case '>': return block(b, cur, around, '<', '>', n, a, z, incl_out);
  case '"': case '\'': case '`': return quote(b, cur, around, kind, n, a, z, incl_out);
  case 'p':
    *line = true;
    *incl_out = false;
    return para(b, cur, around, n, a, z);
  }
  return false;
}
