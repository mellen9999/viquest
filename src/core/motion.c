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
bool mot_end(const Buf *b, Pos *p, int n, bool big, bool stop) {
  while (--n >= 0) {
    int start = cls(b, *p, big);
    if (inc(b, p) == -1) return false;
    if (cls(b, *p, big) == start && start != 0) {
      if (skip(b, p, start, big, true)) return false;
    } else if (!stop || start == 0) {
      while (cls(b, *p, big) == 0)
        if (inc(b, p) == -1) return false;
      if (skip(b, p, cls(b, *p, big), big, true)) return false;
    }
    dec(b, p); // overshot by one
    stop = false;
  }
  return true;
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

// { and } (vim findpar). a paragraph ends at an empty row. incl: the move takes the last character too
bool mot_para(const Buf *b, Pos *p, int n, bool fwd, bool *incl) {
  int cur = p->r, dir = fwd ? 1 : -1;
  while (n-- > 0) {
    bool text = false;
    for (bool first = true;; first = false) {
      if (len_of(b, cur) != 0) text = true;
      if (!first && text && len_of(b, cur) == 0) break;
      if (cur + dir < 0 || cur + dir >= b->n) {
        if (n) return false;
        break;
      }
      cur += dir;
    }
  }
  p->r = cur;
  p->c = 0;
  if (cur == b->n - 1 && fwd && len_of(b, cur) != 0) { // the last row: go to its end
    p->c = len_of(b, cur) - 1;
    *incl = true;
  }
  return true;
}

// % with no count: from the first bracket at or after the cursor to its partner, minding nesting
bool mot_match(const Buf *b, Pos *p) {
  static const char pairs[] = "()[]{}";
  Pos at = *p;
  int open = 0, shut = 0, dir = 0;
  for (; at.c < len_of(b, at.r); at.c++) {
    const char *f = buf_ch(b, at) ? strchr(pairs, buf_ch(b, at)) : NULL;
    if (!f) continue;
    int i = (int)(f - pairs);
    dir = i % 2 ? -1 : 1;
    open = pairs[i];
    shut = pairs[i + dir];
    break;
  }
  if (!dir) return false;
  for (int depth = 0;;) {
    if ((dir > 0 ? inc(b, &at) : dec(b, &at)) == -1) return false;
    int c = buf_ch(b, at);
    if (c == open) depth++;
    else if (c == shut && depth-- == 0) break;
  }
  *p = at;
  return true;
}
