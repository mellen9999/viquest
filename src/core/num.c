// ^A ^X: the number at or after the cursor counted up or down, and over a selection the first number on each
// row, g^A g^X by more on each row than on the one before. vim's own algorithm (ops.c: op_addsub, do_addsub.
// charset.c: vim_str2nr), with 'nrformats' as nvim and vim's defaults.vim leave it: bin,hex. a 0 in front
// makes no octal, and letters are no numbers.
#include "vi.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static bool digit(int c) { return c >= '0' && c <= '9'; }
static bool bdigit(int c) { return c == '0' || c == '1'; }
static bool xdigit(int c) { return digit(c) || ((c | 32) >= 'a' && (c | 32) <= 'f'); }
static bool alpha(int c) { return (c | 32) >= 'a' && (c | 32) <= 'z'; }

// vim_str2nr: the number that s begins with, reading at most max characters when max > 0. *pre: 0 decimal,
// x X hex, b B bin. *len: characters read, a - before it included. *over: too big for 64 bits
static uint64_t str2nr(const char *s, int max, int *pre, int *len, bool *over) {
  const char *p = s;
#define ENDED(q) (max != 0 && (int)((q) - s) >= max)
  uint64_t n = 0;
  int base = 10;
  *pre = 0;
  if (*p == '-') p++;
  if (!ENDED(p + 1) && p[0] == '0' && p[1] != '8' && p[1] != '9') {
    int c = p[1];
    if (!ENDED(p + 2) && (c == 'x' || c == 'X') && xdigit(p[2])) *pre = c, base = 16, p += 2;
    else if (!ENDED(p + 2) && (c == 'b' || c == 'B') && bdigit(p[2])) *pre = c, base = 2, p += 2;
  }
  for (; !ENDED(p); p++) {
    int c = *p;
    if (base == 2 ? !bdigit(c) : base == 16 ? !xdigit(c) : !digit(c)) break;
    uint64_t d = (uint64_t)(digit(c) ? c - '0' : (c | 32) - 'a' + 10);
    if (n < UINT64_MAX / (uint64_t)base || (n == UINT64_MAX / (uint64_t)base && (base != 10 || d <= UINT64_MAX % 10))) n = (uint64_t)base * n + d;
    else n = UINT64_MAX, *over = true;
  }
#undef ENDED
  *len = (int)(p - s);
  return n;
}

// do_addsub on row r from column col: in a selection only the length cells from there are looked at, and
// max says whether the selection ran to the rows' ends. true: a number changed. *at and *end: where it now is
static bool addsub(Vi *v, int r, int col, int length, bool vis, bool line, bool to_end, bool sub, uint64_t amount, Pos *at, Pos *end, int *ev) {
  Line *l = &v->buf.row[r];
  char ptr[BUF_COLS + 1];
  int linelen = l->len, pre, at_col = col;
  for (int i = 0; i < linelen; i++) ptr[i] = l->c[i].ch;
  ptr[linelen] = 0;
  bool negative = false, was_positive = true, over = false;
  if (col >= linelen) return false;
  if (!vis) { // a hex or binary number the cursor is inside, else the first digit at or after it
    while (col > 0 && bdigit(ptr[col])) col--;
    while (col > 0 && xdigit(ptr[col])) col--;
    if (!(col > 0 && (ptr[col] == 'X' || ptr[col] == 'x') && ptr[col - 1] == '0' && xdigit(ptr[col + 1]))) {
      col = at_col; // what looked like hex was not: binary is looked for again, over digits only
      while (col > 0 && digit(ptr[col])) col--;
    }
    if ((col > 0 && (ptr[col] == 'X' || ptr[col] == 'x') && ptr[col - 1] == '0' && xdigit(ptr[col + 1])) ||
        (col > 0 && (ptr[col] == 'B' || ptr[col] == 'b') && ptr[col - 1] == '0' && bdigit(ptr[col + 1]))) {
      col--;
    } else {
      col = at_col;
      while (ptr[col] && !digit(ptr[col])) col++;
      while (col > 0 && digit(ptr[col - 1])) col--;
    }
  } else {
    while (ptr[col] && length > 0 && !digit(ptr[col])) col++, length--;
    if (length == 0) return false;
    if (col > at_col && ptr[col - 1] == '-') negative = true, was_positive = false;
  }
  int first = ptr[col];
  if (!digit(first)) {
    *ev |= EV_BELL;
    return false;
  }
  if (col > 0 && ptr[col - 1] == '-' && !vis) col--, negative = true;
  int max = vis && !line ? (to_end ? linelen - col : length) : 0;
  uint64_t n = str2nr(ptr + col, max, &pre, &length, &over);
  if (pre && negative) col++, length--, negative = false; // a - before hex or binary is no sign
  bool subtract = sub != negative;
  uint64_t old = n;
  if (!over) n = subtract ? n - amount : n + amount;
  if (!pre) { // a decimal number runs on through zero to the other side
    if (subtract ? n > old : n < old) n = subtract ? 1 + ~n : ~n, negative = !negative;
    if (n == 0) negative = false;
  }
  if (vis && !was_positive && !negative && col > 0) col--, length++; // the - goes
  // the old number goes. hex letters are written in the case of the last letter of a number cut here, in any row
  int todel = length;
  if (ptr[col] == '-') length--;
  for (int i = col; i < col + todel; i++)
    if (alpha(ptr[i])) v->hexup = ptr[i] >= 'A' && ptr[i] <= 'Z';
  char out[BUF_COLS + 72];
  int o = 0;
  if (negative && (!vis || was_positive)) out[o++] = '-';
  if (pre) out[o++] = '0', length--;
  if (pre == 'b' || pre == 'B' || pre == 'x' || pre == 'X') out[o++] = (char)pre, length--;
  char num[72];
  int k = 0;
  if (pre == 'b' || pre == 'B') {
    int bits = 64;
    while (bits > 0 && !(n >> (bits - 1) & 1)) bits--;
    while (bits > 0) num[k++] = (char)('0' + (n >> --bits & 1));
    num[k] = 0;
  } else {
    k = snprintf(num, sizeof num, !pre ? "%" PRIu64 : v->hexup ? "%" PRIX64 : "%" PRIx64, n);
  }
  length -= k;
  if (first == '0') // zeros in front keep the number as wide as it was
    while (length-- > 0 && o < BUF_COLS) out[o++] = '0';
  memcpy(out + o, num, (size_t)k);
  o += k;
  if (linelen - todel + o > BUF_COLS) {
    v->full = FULL_ROW;
    *ev |= EV_BELL;
    return false;
  }
  buf_del(&v->buf, r, col, todel);
  for (int i = 0; i < o; i++) buf_ins(&v->buf, r, col + i, (Cell){out[i], 0, 0});
  *at = (Pos){r, col};
  *end = (Pos){r, col + o};
  return true;
}

int num_add(Vi *v, bool sub, int n) {
  Pos at, end, from = v->cur;
  int ev = 0;
  v->uforce = true;
  undo_keep(v, v->cur.r, v->cur); // u_save_cursor, before it looks for a number
  undo_save(v, v->cur.r, 1, 1);
  if (!addsub(v, v->cur.r, v->cur.c, 0, false, false, false, sub, (uint64_t)n, &at, &end, &ev)) return ev;
  mark_span(v, at, (Pos){end.r, end.c > 0 ? end.c - 1 : 0});
  v->cur = (Pos){end.r, end.c > 0 ? end.c - 1 : 0};
  v->want = v->cur.c;
  return EV_CHANGED | (from.r != v->cur.r || from.c != v->cur.c ? EV_MOVED : 0);
}

int num_over(Vi *v, bool sub, bool more, int n, Range g, const Blk *k) {
  Pos first = {-1, 0}, at, end = {0, 0};
  int ev = 0, changed = 0;
  uint64_t amount = (uint64_t)n;
  v->uforce = true;
  if (g.a.r == g.z.r) undo_keep(v, g.a.r, v->cur);
  undo_save(v, g.a.r, g.z.r - g.a.r + 1, g.z.r - g.a.r + 1);
  if (!g.line && !k && !g.incl) g.z = mark_dec(&v->buf, g.z); // the row's end it stopped on is not looked at
  for (int r = g.a.r; r <= g.z.r; r++) {
    const Line *l = &v->buf.row[r];
    int col = 0, length = l->len;
    if (k) {
      col = k->sc;
      length = l->len - col < k->ec - k->sc + 1 ? l->len - col : k->ec - k->sc + 1;
      if (k->max) length = l->len - col;
      if (length < 0) length = 0;
    } else if (!g.line) {
      if (r == g.a.r) col = g.a.c, length -= g.a.c;
      if (r == g.z.r) {
        int zc = g.z.c < l->len - 1 ? g.z.c : l->len - 1;
        g.z.c = zc;
        length = zc - col + 1;
      }
    }
    if (!addsub(v, r, col, length, true, g.line, v->was_want == WANT_END, sub, amount, &at, &end, &ev)) continue;
    if (!changed++) first = at;
    if (more) amount += (uint64_t)n;
  }
  if (changed) mark_span(v, first, (Pos){end.r, end.c > 0 ? end.c - 1 : 0});
  return (changed ? EV_CHANGED : 0) | (ev & EV_BELL);
}
