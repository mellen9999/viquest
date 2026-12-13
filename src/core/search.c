// search: / ? n N * #. where a match may land is vim's (search.c: searchit, do_search. normal.c: nv_ident),
// and so is how a pattern reads (regexp.c: peekchr, regatom, skip_anyof. search.c: skip_regexp), for the part
// of it this engine knows: plain text, \ before a sign, . * \+ \= \?, ^ first and $ last, \< \>,
// [abc] [a-z] [^x], \s \d \w \a \l \u and their capitals. the rest (groups, \| \{ \c \v, offsets after a
// closing / and so on) is refused out loud as MISS_ODD, never misread.
// one row at a time: no match runs over a row's end. the search wraps, and case counts.
#include "vi.h"
#include <string.h>

enum { AT_SET, AT_BOL, AT_EOL, AT_BOW, AT_EOW }; // a character out of a set, or a place between characters
enum { ONE, STAR, PLUS, OPT };
enum { ODD = -2 };
typedef struct { uint8_t set[16], kind, many; } Atom;
typedef struct { Atom a[PAT_MAX]; int n; } Prog;
typedef struct { const Prog *g; const Line *l; uint8_t dead[PAT_MAX][BUF_COLS / 8 + 1]; } Try; // dead: bit c of atom i, no match from there

static bool blank(int c) { return c == ' ' || c == '\t'; }
static bool digit(int c) { return c >= '0' && c <= '9'; }
static bool lower(int c) { return c >= 'a' && c <= 'z'; }
static bool upper(int c) { return c >= 'A' && c <= 'Z'; }
static bool kw(int c) { return digit(c) || lower(c) || upper(c) || c == '_'; } // 'iskeyword' as vim ships it

static void add(Atom *a, int c) {
  if (c > 0 && c < 128) a->set[c >> 3] |= (uint8_t)(1 << (c & 7));
}
static bool has(const Atom *a, int c) { return c > 0 && c < 128 && (a->set[c >> 3] >> (c & 7) & 1); }

// \s \d \w \a \l \u, and in capitals all but those. false: c names no class
static bool class(Atom *a, int c) {
  int low = c | 32;
  if (!(lower(c) || upper(c)) || !strchr("sdwalu", low)) return false;
  for (int x = 1; x < 128; x++) {
    bool in = low == 's' ? blank(x) : low == 'd' ? digit(x) : low == 'w' ? kw(x) : low == 'l' ? lower(x) : low == 'u' ? upper(x) : lower(x) || upper(x);
    if (in == (c == low)) add(a, x);
  }
  return true;
}

// from just past a [ to its ], or to the end of the pattern when nothing closes it (vim: skip_anyof)
static int set_end(const char *p, int i) {
  if (p[i] == '^') i++;
  if (p[i] == ']' || p[i] == '-') i++;
  while (p[i] && p[i] != ']') {
    if (p[i] == '-') {
      if (p[++i] && p[i] != ']') i++;
    } else if (p[i] == '\\' && p[i + 1] && strchr("]^-\\nrtebdoxuU", p[i + 1])) {
      i += 2;
    } else {
      if (p[i] == '[' && p[i + 1] && strchr(":=.", p[i + 1])) return ODD; // [:alpha:] and its kin
      i++;
    }
  }
  return i;
}

// read the set that begins just past a [ (vim: regatom). returns where its ] is, ODD when it holds something not read here
static int set_read(const char *p, int i, Atom *a) {
  bool not = p[i] == '^';
  int start = -1; // the last single character, for a range to begin at
  if (not) i++;
  if (p[i] == ']' || p[i] == '-') add(a, start = p[i++]);
  while (p[i] && p[i] != ']') {
    if (p[i] == '-') {
      i++;
      if (p[i] == ']' || !p[i] || start < 0) { // no range to make: a plain -
        add(a, start = '-');
        continue;
      }
      int end = p[i++];
      if (end == '\\' || end == '[' || end < start) return ODD;
      while (start < end) add(a, ++start);
      start = -1;
    } else if (p[i] == '\\' && p[i + 1] && strchr("]^-\\", p[i + 1])) {
      add(a, start = p[i + 1]);
      i += 2;
    } else if ((p[i] == '\\' && p[i + 1] && strchr("nrtebdoxuU", p[i + 1])) || (p[i] == '[' && p[i + 1] && strchr(":=.", p[i + 1]))) {
      return ODD;
    } else {
      add(a, start = p[i++]);
    }
  }
  if (not)
    for (int k = 0; k < 16; k++) a->set[k] ^= 0xff;
  return i;
}

// read a pattern into atoms. false: it holds something this engine does not read, or vim would call it an error
static bool compile(const char *p, Prog *g) {
  static const char unread[] = "%&()123456789@CFHIKMNOPVXZ_cfhikmnopvxz{|rtebn"; // after a \ these are magic to vim
  memset(g, 0, sizeof *g);
  int i = 0;
  if (p[0] == '^') g->a[g->n++].kind = AT_BOL, i = 1;
  int head = g->n; // a * that leads the pattern, or follows its ^, is a plain star
  while (p[i] && g->n < PAT_MAX) {
    Atom *a = &g->a[g->n];
    int c = p[i++], many = ONE;
    if (c == '$' && !p[i]) {
      a->kind = AT_EOL;
    } else if (c == '\\' && p[i]) {
      c = p[i++];
      if (c == '<' || c == '>') a->kind = c == '<' ? AT_BOW : AT_EOW;
      else if (c == '+') many = PLUS;
      else if (c == '=' || c == '?') many = OPT;
      else if (strchr(unread, c)) return false;
      else if (!class(a, c)) add(a, c);
    } else if (c == '*' && g->n > head) {
      many = STAR;
    } else if (c == '.') {
      memset(a->set, 0xff, sizeof a->set);
    } else if (c == '[') {
      int e = set_end(p, i);
      if (e == ODD) return false;
      if (!p[e]) {
        add(a, c); // nothing closes it: a plain [
      } else {
        if (set_read(p, i, a) != e) return false;
        i = e + 1;
      }
    } else if (c == '~') {
      return false;
    } else {
      add(a, c);
    }
    if (many == ONE) {
      g->n++;
    } else { // it counts the atom before it, which must be a character not counted yet
      if (!g->n || a[-1].kind != AT_SET || a[-1].many != ONE) return false;
      a[-1].many = (uint8_t)many;
    }
  }
  return !p[i];
}

static bool holds(int kind, const Line *l, int c) {
  int here = c < l->len ? l->c[c].ch : 0, behind = c > 0 ? l->c[c - 1].ch : 0;
  switch (kind) {
  case AT_BOL: return c == 0;
  case AT_EOL: return c >= l->len;
  case AT_BOW: return kw(here) && !kw(behind);
  default: return kw(behind) && !kw(here);
  }
}

// where the match that begins at column c with atom i ends, the way a backtracking matcher finds it:
// each count takes all it can, then gives back. -1: no match. a place that failed once has failed for
// good, so no pattern can make this slow
static int match_here(Try *t, int i, int c) {
  const Line *l = t->l;
  if (i == t->g->n) return c;
  if (t->dead[i][c >> 3] >> (c & 7) & 1) return -1;
  const Atom *a = &t->g->a[i];
  int end = -1;
  if (a->kind != AT_SET) {
    if (holds(a->kind, l, c)) end = match_here(t, i + 1, c);
  } else {
    int least = a->many == ONE || a->many == PLUS, most = a->many == ONE || a->many == OPT ? 1 : l->len, k = 0;
    while (k < most && c + k < l->len && has(a, l->c[c + k].ch)) k++;
    for (; end < 0 && k >= least; k--) end = match_here(t, i + 1, c + k);
  }
  if (end < 0) t->dead[i][c >> 3] |= (uint8_t)(1 << (c & 7));
  return end;
}

// the first column from `from` on where a match begins, -1 when none does. a match may be empty,
// and may sit on the row's end
static int first(const Hits *h, int r, int from, int len) {
  for (int c = from; c <= len; c++)
    if (h->end[r][c]) return c;
  return -1;
}

// the match after one the search may not take. the looking goes on where that match ended, one further
// when it was empty ('cpoptions' c, as vim ships), so a match that begins inside another is never seen
static int after(const Hits *h, int r, int m, int len) {
  int c = h->end[r][m] - 1;
  if (c == m && m < len) c++;
  return c < len ? first(h, r, c, len) : -1;
}

// one search from *p, as vim's searchit walks it: on the row it starts from a match must begin past the
// cursor (before it, going back). then row by row, round the end of the buffer, and the second time
// round anything on the starting row will do
static bool seek(const Buf *b, const Hits *h, Pos *p, bool back) {
  Pos from = *p;
  int r = from.r;
  bool home = true;
  if (back && from.c == 0) r--, home = false;
  for (int lap = 0; lap < 2; lap++) {
    for (; r >= 0 && r < b->n; r += back ? -1 : 1, home = false) {
      int len = b->row[r].len, m = h->any[r] ? first(h, r, 0, len) : -1, at = -1;
      if (!back) { // a match on the row's end counts as one column less, so /$ does not stick there
        while (home && m >= 0 && m - (m >= len) < from.c + 1) m = after(h, r, m, len);
        at = m;
      } else { // the last one on the row, or the last before the cursor
        for (; m >= 0 && (lap || r < from.r || m < from.c); m = after(h, r, m, len)) at = m;
      }
      if (at >= 0) {
        *p = (Pos){r, at};
        return true;
      }
      if (lap && r == from.r) break;
    }
    r = back ? b->n - 1 : 0;
    home = false;
  }
  return false;
}

const char *find_pat(const Vi *v) { return (v->plast || !v->pat[0]) && v->spat[0] ? v->spat : v->pat; }

void find_last(Vi *v) {
  const char *p = find_pat(v);
  if (p != v->pat) memcpy(v->pat, p, strlen(p) + 1);
  v->plast = false;
}

bool find_read(const char *pat) {
  Prog g;
  return compile(pat, &g);
}

bool find_row(const char *pat, const Line *l, uint8_t end[BUF_COLS + 1]) {
  Prog g;
  bool any = false;
  if (!compile(pat, &g)) return false;
  Try t = {&g, l, {{0}}};
  for (int c = 0; c <= l->len; c++) any |= (end[c] = (uint8_t)(match_here(&t, 0, c) + 1)) != 0;
  return any;
}

bool find_map(const Vi *v, Hits *h) {
  const Buf *b = &v->buf;
  const char *pat = find_pat(v);
  Prog g;
  if (!pat[0] || !compile(pat, &g)) return false;
  for (int r = 0; r < b->n; r++) {
    Try t = {&g, &b->row[r], {{0}}};
    h->any[r] = false;
    for (int c = 0; c <= b->row[r].len; c++) h->any[r] |= (h->end[r][c] = (uint8_t)(match_here(&t, 0, c) + 1)) != 0;
  }
  return true;
}

bool find_step(const Buf *b, const Hits *h, Pos *p, int n, bool back, bool past) {
  Pos to = *p;
  while (n-- > 0)
    if (!seek(b, h, &to, back)) return false;
  int last = b->row[to.r].len - 1; // a match on a row's end: normal mode rests on the last character
  if (!past && to.c > last) to.c = last < 0 ? 0 : last;
  *p = to;
  return true;
}

bool find_go(const Vi *v, Pos *p, int n, bool rev) {
  Hits h;
  return find_map(v, &h) && find_step(&v->buf, &h, p, n, (v->pat_dir == '?') != rev, v->vis);
}

int find_scan(const char *s, int dir, char *out) {
  int i = 0, o = 0;
  while (s[i] && s[i] != dir) {
    int from = i;
    if (s[i] == '[') {
      int e = set_end(s, i + 1);
      if (e == ODD) return -1; // a set this engine does not read: where it ends is not known
      i = s[e] ? e + 1 : e;
    } else if (s[i] == '\\' && s[i + 1]) {
      if (dir == '?' && s[i + 1] == '?') from++; // \? is a plain ? after ?
      i += 2;
    } else {
      i++;
    }
    if (o + i - from > PAT_MAX) return -1;
    if (out) memcpy(out + o, s + from, (size_t)(i - from));
    o += i - from;
  }
  if (out) out[o] = 0;
  return i;
}

bool find_set(Vi *v, int dir, const char *typed) {
  char pat[PAT_MAX + 1];
  int i = find_scan(typed, dir, pat);
  if (i < 0) return v->miss = MISS_ODD, false;
  if (typed[i] && typed[i + 1]) return v->miss = MISS_ODD, false; // more after the closing sign: an offset
  v->pat_dir = dir;
  if (pat[0]) memcpy(v->pat, pat, strlen(pat) + 1), v->plast = false;
  else if (!find_pat(v)[0]) return v->miss = MISS_OLD, false; // nothing typed, nothing remembered
  else {
    if (typed[i] && !v->pat[0]) v->wart = true; // vim's slip, see wart
    find_last(v);
  }
  Prog g;
  if (!compile(v->pat, &g)) return v->miss = MISS_ODD, false;
  return true;
}

bool find_ident(const Buf *b, Pos p, int *at, int *n) {
  const Line *l = &b->row[p.r];
  for (int pass = 0; pass < 2; pass++) { // a keyword first. then any run of signs
    int c = p.c, e;
    while (c < l->len && (pass ? blank(l->c[c].ch) : !kw(l->c[c].ch))) c++;
    if (c >= l->len) continue;
    while (c > 0 && !blank(l->c[c - 1].ch) && kw(l->c[c - 1].ch) == !pass) c--;
    for (e = c; e < l->len && (pass ? !blank(l->c[e].ch) : kw(l->c[e].ch));) e++;
    *at = c;
    *n = e - c;
    return true;
  }
  return false;
}

bool find_star(Vi *v, int cmd) {
  char pat[PAT_MAX + 1];
  int at, n, o = 0;
  if (!find_ident(&v->buf, v->cur, &at, &n)) return v->miss = MISS_WORD, false;
  if (n * 2 + 4 > PAT_MAX) return v->miss = MISS_ODD, false;
  const Cell *w = &v->buf.row[v->cur.r].c[at];
  if (kw(w[0].ch)) pat[o++] = '\\', pat[o++] = '<';
  for (int i = 0; i < n; i++) {
    if (strchr(cmd == '#' ? "/?.*~[^$\\" : "/.*~[^$\\", w[i].ch)) pat[o++] = '\\';
    pat[o++] = w[i].ch;
  }
  if (kw(w[n - 1].ch)) pat[o++] = '\\', pat[o++] = '>';
  pat[o] = 0;
  return find_set(v, cmd == '*' ? '/' : '?', pat);
}
