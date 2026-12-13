// :sort, the order it puts rows in (ex_cmds.c: ex_sort, sort_compare. charset.c: vim_str2nr, skiptodigit,
// skiptohex, skiptobin): by their text, or after (or, with r, on) what a pattern matches, or by the first number
// there, i ignoring case, u dropping a row the same as the one kept before it, ! the other way round. rows that
// compare the same keep their order. left out: f (by a number with a point, read the way the C library reads one)
#include "vi.h"
#include <string.h>

static bool digit(int c) { return c >= '0' && c <= '9'; }
static bool odigit(int c) { return c >= '0' && c <= '7'; }
static bool bdigit(int c) { return c == '0' || c == '1'; }
static bool xdigit(int c) { return digit(c) || ((c | 32) >= 'a' && (c | 32) <= 'f'); }
static int low(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

typedef struct { int16_t s, e; bool is; int64_t n; } Key; // the text from s to e, or the number n (is: there was one)
typedef struct { const Buf *b; int r1; bool ic, nr; Key k[BUF_ROWS]; } Sort;

static int ch(const Line *l, int c) { return (unsigned char)l->c[c].ch; }

// strcmp, or vim's stricmp under i: on the cells from s to e of two rows
static int text_cmp(const Line *a, int as, int ae, const Line *z, int zs, int ze, bool ic) {
  for (;; as++, zs++) {
    int x = as < ae ? ch(a, as) : 0, y = zs < ze ? ch(z, zs) : 0;
    if (ic) x = low(x), y = low(y);
    if (x != y || !x) return x - y;
  }
}

static int cmp(const Sort *s, int i, int j) {
  const Key *a = &s->k[i], *z = &s->k[j];
  int got;
  if (s->nr) got = a->is != z->is ? (a->is ? 1 : -1) : a->n == z->n ? 0 : a->n > z->n ? 1 : -1; // no number comes first
  else got = text_cmp(&s->b->row[s->r1 + i], a->s, a->e, &s->b->row[s->r1 + j], z->s, z->e, s->ic);
  return got ? got : i - j; // the same: as they stood
}

// the first number from s up to e, in base 10, 16, 8 or 2: a - just before it counts, as does a 0x 0o 0b
// in front, and a number too big for 64 bits is the biggest there is
static Key number(const Line *l, int s, int e, int base) {
  bool (*is)(int) = base == 16 ? xdigit : base == 2 ? bdigit : digit;
  int at = s;
  while (at < e && !is(ch(l, at))) at++;
  bool neg = at > s && ch(l, at - 1) == '-';
  if (at == e && !neg) return (Key){0}; // none. a - at the end is one all the same: vim backs onto it, and reads 0
  int pre = base == 16 ? 'x' : base == 8 ? 'o' : base == 2 ? 'b' : 0;
  if (base == 8) is = odigit;
  if (pre && at + 2 < e && ch(l, at) == '0' && low(ch(l, at + 1)) == pre && is(ch(l, at + 2))) at += 2;
  uint64_t un = 0;
  for (; at < e && is(ch(l, at)); at++) {
    uint64_t d = (uint64_t)(digit(ch(l, at)) ? ch(l, at) - '0' : low(ch(l, at)) - 'a' + 10), b = (uint64_t)base;
    un = un < UINT64_MAX / b || (un == UINT64_MAX / b && (base != 10 || d <= UINT64_MAX % 10)) ? b * un + d : UINT64_MAX;
  }
  int64_t n = neg ? (un > INT64_MAX ? INT64_MIN : -(int64_t)un) : un > INT64_MAX ? INT64_MAX : (int64_t)un;
  return (Key){.is = true, .n = n};
}

int sort_order(const Vi *v, int r1, int r2, bool rev, char *arg, char **next, uint8_t *to) {
  static Sort s;
  const Buf *b = &v->buf;
  char pat[PAT_MAX + 1];
  const char *rx = NULL;
  bool on = false, uniq = false, flt = false, lc = false;
  int base = 0, formats = 0;
  s = (Sort){.b = b, .r1 = r1};
  for (char *p = arg; *p; p++) {
    if (*p == ' ' || *p == '\t') continue;
    else if (*p == 'l') lc = true; // by the locale's order, which here is the C one, and case counts again
    else if (*p == 'i') s.ic = true;
    else if (*p == 'r') on = true;
    else if (*p == 'u') uniq = true;
    else if (*p == 'n' || *p == 'x' || *p == 'o' || *p == 'b') base = *p == 'n' ? 10 : *p == 'x' ? 16 : *p == 'o' ? 8 : 2, formats++;
    else if (*p == 'f') flt = true, formats++;
    else if (*p == '"') break;
    else if (*p == '|') {
      *next = p + 1;
      break;
    } else if (!((*p | 32) >= 'a' && (*p | 32) <= 'z') && !rx) { // a pattern, between any two of a sign
      int k = find_scan(p + 1, *p, pat);
      if (k < 0) return SORT_GAP;
      if (p[1 + k] != *p) return -EXE_NODELIM;
      rx = pat[0] ? pat : find_used(v); // none: the last one used
      if (!rx[0]) return -EXE_NOPAT;
      if (!find_read(rx)) return SORT_GAP;
      p += 1 + k;
    } else {
      return -EXE_BADARG;
    }
  }
  if (formats > 1) return -EXE_INVARG;
  if (flt) return SORT_GAP;
  s.nr = base != 0;
  s.ic &= !lc;
  int n = r2 - r1 + 1, idx[BUF_ROWS];
  for (int i = 0; i < n; i++) {
    const Line *l = &b->row[r1 + i];
    int from = 0, end = l->len;
    if (rx) {
      Groups g;
      int got = find_next(rx, false, l, 0, &g);
      if (got < 0) return SORT_GAP;
      if (!got) end = 0;
      else if (on) from = g.m[0], end = g.e[0];
      else from = g.e[0];
    }
    s.k[i] = base ? number(l, from, end, base) : (Key){.s = (int16_t)from, .e = (int16_t)end};
    int j = i; // in among those before it, one at a time: few rows, and the order is fixed anyway
    while (j > 0 && cmp(&s, idx[j - 1], i) > 0) idx[j] = idx[j - 1], j--;
    idx[j] = i;
  }
  int kept = 0;
  for (int i = 0; i < n; i++) {
    int at = idx[rev ? n - 1 - i : i];
    const Line *l = &b->row[r1 + at], *was = kept ? &b->row[r1 + to[kept - 1]] : NULL;
    if (!uniq || !was || text_cmp(l, 0, l->len, was, 0, was->len, s.ic)) to[kept++] = (uint8_t)at; // u: the whole row, i or not
  }
  return kept;
}
