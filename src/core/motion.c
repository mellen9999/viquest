// motions. the word motions are vim's own algorithms (search.c: fwd_word, bck_word,
// end_word), kept step for step so edge cases land where vim lands them.
// a position may rest on the end of a row (col == len), vim's NUL; callers pull it back.
#include "vi.h"
#include <string.h>

static int len_of(const Buf *b, int r) { return b->row[r].len; }

// vim inc(): 0 moved, 2 moved onto the end of the row, 1 moved to the next row, -1 end of buffer
static int inc(const Buf *b, Pos *p) {
  if (p->c < len_of(b, p->r)) {
    p->c++;
    return p->c < len_of(b, p->r) ? 0 : 2;
  }
  if (p->r != b->n - 1) {
    p->r++;
    p->c = 0;
    return 1;
  }
  return -1;
}

// vim dec(): 0 moved, 1 moved to the end of the row above, -1 start of buffer
static int dec(const Buf *b, Pos *p) {
  if (p->c > 0) {
    p->c--;
    return 0;
  }
  if (p->r > 0) {
    p->r--;
    p->c = len_of(b, p->r);
    return 1;
  }
  return -1;
}

// vim cls(): 0 blank or end of row, 1 punctuation, 2 word character
static int cls(const Buf *b, Pos p, bool big) {
  int c = buf_ch(b, p);
  if (c == ' ' || c == '\t' || c == 0) return 0;
  if (big) return 1;
  bool word = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
  return word ? 2 : 1;
}

static bool empty_row(const Buf *b, Pos p) { return p.c == 0 && len_of(b, p.r) == 0; }

// true when the walk ran off the buffer
static bool skip(const Buf *b, Pos *p, int klass, bool big, bool fwd) {
  while (cls(b, *p, big) == klass)
    if ((fwd ? inc(b, p) : dec(b, p)) == -1) return true;
  return false;
}

bool mot_left(const Buf *b, Pos *p, int n) {
  (void)b;
  if (p->c == 0) return false;
  p->c = p->c > n ? p->c - n : 0;
  return true;
}

bool mot_right(const Buf *b, Pos *p, int n) {
  int last = len_of(b, p->r) - 1;
  if (p->c >= last) return false;
  p->c = p->c + n < last ? p->c + n : last;
  return true;
}

bool mot_down(const Buf *b, Pos *p, int n) {
  if (p->r >= b->n - 1) return false;
  p->r = p->r + n < b->n - 1 ? p->r + n : b->n - 1;
  return true;
}

bool mot_up(const Buf *b, Pos *p, int n) {
  (void)b;
  if (p->r == 0) return false;
  p->r = p->r > n ? p->r - n : 0;
  return true;
}

// w and W. eol: the last word stops at the end of its row (operators want that)
bool mot_word(const Buf *b, Pos *p, int n, bool big, bool eol) {
  while (--n >= 0) {
    int start = cls(b, *p, big);
    bool last_row = p->r == b->n - 1;
    int i = inc(b, p);
    if (i == -1 || (i >= 1 && last_row)) return false; // began on the last character there is
    if (i >= 1 && eol && n == 0) return true;
    if (start != 0)
      while (cls(b, *p, big) == start) {
        i = inc(b, p);
        if (i == -1 || (i >= 1 && eol && n == 0)) return true;
      }
    while (cls(b, *p, big) == 0) {
      if (empty_row(b, *p)) break; // an empty row is a word
      i = inc(b, p);
      if (i == -1 || (i >= 1 && (last_row || (eol && n == 0)))) return true; // an operator's last word never leaves its row
    }
  }
  return true;
}

// b and B
bool mot_back(const Buf *b, Pos *p, int n, bool big) {
  while (--n >= 0) {
    if (dec(b, p) == -1) return false;
    bool landed = false;
    while (cls(b, *p, big) == 0) {
      if (empty_row(b, *p)) {
        landed = true;
        break;
      }
      if (dec(b, p) == -1) return true;
    }
    if (landed) continue;
    if (skip(b, p, cls(b, *p, big), big, false)) return true;
    inc(b, p); // overshot by one
  }
  return true;
}

// e and E. stop: stay put when already on the last character of a word (cw wants that)
// empty: an empty row counts as a word to stop on (text objects want that)
bool mot_end(const Buf *b, Pos *p, int n, bool big, bool stop, bool empty) {
  while (--n >= 0) {
    int start = cls(b, *p, big);
    bool landed = false;
    if (inc(b, p) == -1) return false;
    if (cls(b, *p, big) == start && start != 0) {
      if (skip(b, p, start, big, true)) return false;
    } else if (!stop || start == 0) {
      while (cls(b, *p, big) == 0) {
        if (empty && empty_row(b, *p)) {
          landed = true;
          break;
        }
        if (inc(b, p) == -1) return false;
      }
      if (!landed && skip(b, p, cls(b, *p, big), big, true)) return false;
    }
    if (!landed) dec(b, p); // overshot by one
    stop = false;
  }
  return true;
}

// ge and gE: back to the last character of the word before (bckend_word). an empty row is one
bool mot_bend(const Buf *b, Pos *p, int n, bool big) {
  while (--n >= 0) {
    int start = cls(b, *p, big);
    if (dec(b, p) == -1) return false;
    if (start != 0 && skip(b, p, start, big, false)) return true;
    while (cls(b, *p, big) == 0 && !empty_row(b, *p))
      if (dec(b, p) == -1) return true;
  }
  return true;
}

int mot_inc(const Buf *b, Pos *p) { return inc(b, p); }
int mot_dec(const Buf *b, Pos *p) { return dec(b, p); }

// vim incl() and decl(): a step, and one more off a row's end
int mot_incl(const Buf *b, Pos *p) {
  int r = inc(b, p);
  if (r >= 1 && p->c) r = inc(b, p);
  return r;
}

int mot_decl(const Buf *b, Pos *p) {
  int r = dec(b, p);
  if (r == 1 && p->c) r = dec(b, p);
  return r;
}

static bool blank(int c) { return c == ' ' || c == '\t'; }

// ^ and the column a row-wise jump lands on. a row of nothing but blanks gives its last cell
int mot_first(const Buf *b, int r) {
  const Line *l = &b->row[r];
  int c = 0;
  while (c < l->len - 1 && blank(l->c[c].ch)) c++;
  return c;
}

// f t F T (vim searchc). again: a repeat by ; or , where a lone t first steps off a match it sits beside
bool mot_find(const Buf *b, Pos *p, int n, int ch, bool fwd, bool till, bool again) {
  const Line *l = &b->row[p->r];
  int col = p->c, dir = fwd ? 1 : -1;
  bool stop = !(again && till && n == 1);
  while (n-- > 0)
    for (;;) {
      col += dir;
      if (col < 0 || col >= l->len) return false;
      if (l->c[col].ch == ch && stop) break;
      stop = true;
    }
  p->c = till ? col - dir : col;
  return true;
}

// do the two letters after a row's . name one of these nroff macros (inmacro)? a blank in one stands for a blank or the row's end
static bool macro(const char *set, const char *s) {
  for (; set[0] && set[1]; set += 2)
    if (set[0] == s[0] && (set[1] == s[1] || (set[1] == ' ' && (!s[1] || s[1] == ' ')))) return true;
  return false;
}

// a row that begins a section (vim startPS): one that opens with `what` or a form feed, or with } too when both,
// or an nroff macro such as .SH from 'sections' as vim ships it. what 0 asks for a paragraph: an empty row,
// or a macro such as .PP from 'paragraphs' too
static bool startps(const Buf *b, int r, int what, bool both) {
  const Line *l = &b->row[r];
  int first = l->len ? l->c[0].ch : 0;
  if (first == what || first == '\f' || (both && first == '}')) return true;
  if (first != '.') return false;
  char s[2] = {(char)(l->len > 1 ? l->c[1].ch : 0), (char)(l->len > 2 ? l->c[2].ch : 0)};
  return macro("SHNHH HUnhsh", s) || (!what && macro("IPLPPPQPP TPHPLIPpLpItpplpipbp", s));
}

bool mot_parabreak(const Buf *b, int r) { return startps(b, r, 0, false); }

// { } with what 0, and [[ ]] [] ][ with what { or } (vim findpar): a paragraph or section ends where another
// begins. both: ]] after an operator stops at a } row too, and takes it. incl: the move takes the last character too.
// 0: there are not that many. -1: it began on the last row, which opens with the } it took, and vim's answer is
// no rule anyone could keep to (its cursor runs off the end, and it cuts by chance or fails inside): this takes
// the rest of the row
int mot_para(const Buf *b, Pos *p, int n, bool fwd, int what, bool both, bool *incl) {
  int cur = p->r, start = p->r, dir = fwd ? 1 : -1;
  while (n-- > 0) {
    bool text = false;
    for (bool first = true;; first = false) {
      if (len_of(b, cur) != 0) text = true;
      if (!first && text && startps(b, cur, what, both)) break;
      if (cur + dir < 0 || cur + dir >= b->n) {
        if (n) return 0;
        break;
      }
      cur += dir;
    }
  }
  int got = 1;
  if (both && len_of(b, cur) && b->row[cur].c[0].ch == '}' && ++cur == b->n) { // the } was the last row
    *p = (Pos){--cur, 0}; // vim's cursor runs off the end, and comes back to the last row's start
    if (start < cur) return 1;
    got = -1;
  }
  p->r = cur;
  p->c = 0;
  if (cur == b->n - 1 && fwd && what != '}' && len_of(b, cur) != 0) { // the last row: go to its end
    p->c = len_of(b, cur) - 1;
    *incl = true;
  }
  return got;
}

static int ch_at(const Line *l, int c) { return c >= 0 && c < l->len ? l->c[c].ch : 0; }

static int slashes_before(const Line *l, int c) {
  int n = 0;
  while (c - n > 0 && l->c[c - n - 1].ch == '\\') n++;
  return n;
}

// vim findmatchlimit(), for brackets: walk from *p to the `find` that pairs up, counting `init` as one level deeper.
// smart (what % does): brackets inside "..." are passed over on a row with an even number of quotes,
// 'x' is skipped, and a bracket after an odd number of backslashes only pairs with one like it (esc).
bool mot_pair(const Buf *b, Pos *p, int init, int find, bool back, bool smart, bool esc) {
  Pos pos = *p;
  int depth = 0, do_quotes = -1, in_start = -1, at_start = -1; // -1: not known yet
  bool inquote = false;
  for (;;) {
    const Line *l = &b->row[pos.r];
    if (back) {
      if (pos.c == 0) {
        if (pos.r == 0) return false;
        l = &b->row[--pos.r];
        pos.c = l->len;
        do_quotes = -1;
      } else {
        pos.c--;
      }
    } else if (pos.c >= l->len) {
      if (pos.r == b->n - 1) return false;
      l = &b->row[++pos.r];
      pos.c = 0;
      do_quotes = -1;
    } else {
      pos.c++;
    }
    if (!smart) {
      do_quotes = 0;
    } else if (do_quotes == -1) { // a new row: count its quotes, passing over \" and '"'
      at_start = do_quotes;
      for (int c = 0; c < l->len; c++) {
        if (c == pos.c + back) at_start = do_quotes & 1;
        if (l->c[c].ch == '"' && (c == 0 || l->c[c - 1].ch != '\'' || ch_at(l, c + 1) != '\'')) do_quotes++;
        if (l->c[c].ch == '\\' && c + 1 < l->len) c++;
      }
      do_quotes &= 1; // 1 when the count is even
      if (!do_quotes) { // uneven: quotes count only if this row or the one above ends in a backslash
        inquote = false;
        if (ch_at(l, l->len - 1) == '\\') {
          do_quotes = 1;
          if (in_start == -1) inquote = true, in_start = 1;
          else if (back) inquote = true;
        }
        if (pos.r > 0) {
          const Line *up = &b->row[pos.r - 1];
          if (ch_at(up, up->len - 1) == '\\') {
            do_quotes = 1;
            if (in_start == -1) {
              inquote = at_start != 0;
              if (inquote) in_start = 1;
            } else if (!back) {
              inquote = true;
            }
          }
        }
      }
    }
    if (in_start == -1) in_start = 0;

    int c = ch_at(l, pos.c);
    if (c == 0) { // a row end with no backslash before it closes any quote
      if (pos.c == 0 || ch_at(l, pos.c - 1) != '\\') inquote = false, in_start = 0;
      continue;
    }
    if (c == '"') {
      if (do_quotes && !(slashes_before(l, pos.c) & 1)) inquote = !inquote, in_start = 0;
      continue;
    }
    if (c == '\'' && smart && init != '\'' && find != '\'') { // skip 'x' and '\x'
      if (back) {
        if (pos.c > 1 && ch_at(l, pos.c - 2) == '\'') {
          pos.c -= 2;
          continue;
        }
        if (pos.c > 2 && ch_at(l, pos.c - 2) == '\\' && ch_at(l, pos.c - 3) == '\'') {
          pos.c -= 3;
          continue;
        }
      } else if (ch_at(l, pos.c + 1)) {
        if (ch_at(l, pos.c + 1) == '\\' && ch_at(l, pos.c + 2) && ch_at(l, pos.c + 3) == '\'') {
          pos.c += 3;
          continue;
        }
        if (ch_at(l, pos.c + 2) == '\'') {
          pos.c += 2;
          continue;
        }
      }
    }
    if ((inquote && in_start != 1) || (c != init && c != find)) continue;
    if ((slashes_before(l, pos.c) & 1) != esc) continue;
    if (c == init) depth++;
    else if (depth-- == 0) break;
  }
  *p = pos;
  return true;
}

// % with no count: from the first bracket at or after the cursor to its partner
bool mot_match(const Buf *b, Pos *p) {
  static const char pairs[] = "()[]{}";
  const Line *l = &b->row[p->r];
  Pos at = *p;
  if (at.c >= l->len && at.c) at.c--;
  const char *f = NULL;
  for (; at.c < l->len; at.c++)
    if ((f = strchr(pairs, l->c[at.c].ch))) break;
  if (!f) return false;
  int i = (int)(f - pairs);
  bool back = i % 2;
  if (!mot_pair(b, &at, pairs[i], pairs[back ? i - 1 : i + 1], back, true, slashes_before(l, at.c) & 1)) return false;
  *p = at;
  return true;
}
