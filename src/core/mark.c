// marks: named places that move with the text. the rules are vim's (mark.c: setmark, getmark,
// mark_adjust, mark_col_adjust, setpcmark, checkpcmark, cleanup_jumplist, get_jumplist). a-z are cut with their row. A-Z, which vim keeps
// across files, stay on the row that takes its place. kept here: a-z, A-Z, the place the last jump
// began (' or `), the two ends of the last selection (< >, which move as A-Z do), the last change or copy
// ([ ], which never move: the next command sets them again), where writing last stopped (^, as a-z) and the
// jump list (^O ^I, as A-Z).
// not kept: . (vim's answer hangs on how fast the keys came: typed in one go, a run of letters is one change),
// " 0-9 (they belong to files) and ( ) { }
#include "vi.h"
#include <string.h>

static Spot spot(Pos p) { return (Spot){(int16_t)p.r, (int16_t)p.c}; }

// a jump began here: it goes on the end of the list, the oldest falling off a full one (setpcmark)
static void jl_push(Vi *v, Spot s) {
  if (v->jl_n == JL_N) memmove(v->jl, v->jl + 1, (JL_N - 1) * sizeof *v->jl), v->jl_n--;
  v->jl[v->jl_n++] = s;
  v->jl_at = v->jl_n;
}

int mark_index(int k) { return k >= 'a' && k <= 'z' ? k - 'a' : k >= 'A' && k <= 'Z' ? MARK_LOW + k - 'A' : -1; }

void mark_reset(Vi *v) {
  for (int i = 0; i < MARK_N; i++) v->mark[i].r = -1;
  v->was[0].r = v->was[1].r = -1;
  v->pc = (Spot){(int16_t)v->cur.r, (int16_t)v->cur.c};
  v->pc_was.r = -1;
  v->span[0].r = v->span[1].r = v->stop.r = -1;
  v->jl_n = 0, v->jl_lost = false;
  jl_push(v, v->pc); // the list begins where the hero stands, as after m'
}

void mark_span(Vi *v, Pos a, Pos z) {
  v->span[0] = (Spot){(int16_t)a.r, (int16_t)a.c};
  v->span[1] = (Spot){(int16_t)z.r, (int16_t)(z.c > MARK_EOL ? MARK_EOL : z.c)};
}

Pos mark_dec(const Buf *b, Pos p) {
  if (p.c > 0) return (Pos){p.r, p.c - 1};
  if (p.r > 0) return (Pos){p.r - 1, b->row[p.r - 1].len};
  return p;
}

Pos mark_decl(const Buf *b, Pos p) {
  Pos q = mark_dec(b, p);
  if (q.r < p.r && q.c > 0) q.c--;
  return q;
}

static bool earlier(Spot a, Spot b) { return a.r < b.r || (a.r == b.r && a.c < b.c); }

void mark_jump(Vi *v) {
  if (v->gbusy) return; // :g made the one jump, before it began (global_exe)
  v->pc_was = v->pc;
  v->pc = spot(v->cur);
  jl_push(v, v->pc);
}

// the jumps an object made, one by one
void mark_jumps(Vi *v, const Jumps *j) {
  if (!j->n || v->gbusy) return;
  if (j->n > JUMPS_KEEP) v->jl_lost = true;
  for (int i = 0; i < j->n && i < JUMPS_KEEP; i++) {
    v->pc_was = v->pc;
    v->pc = spot(j->at[i]);
    jl_push(v, v->pc);
  }
}

// the list loses each entry a later one shares a row with, and the newest if the cursor is on its row and ^O ^I
// stand past the end (cleanup_jumplist)
static void jl_clean(Vi *v) {
  int to = 0, n = v->jl_n;
  for (int from = 0; from < n; from++) {
    if (v->jl_at == from) v->jl_at = to;
    int i = from + 1;
    while (i < n && v->jl[i].r != v->jl[from].r) i++;
    if (i == n) v->jl[to++] = v->jl[from];
  }
  if (v->jl_at == n) v->jl_at = to;
  v->jl_n = to;
  if (to && v->jl_at == to && v->jl[to - 1].r == v->cur.r) v->jl_n--, v->jl_at--;
}

bool mark_jumplist(Vi *v, int n, Spot *to) {
  jl_clean(v);
  if (!v->jl_n || v->jl_at + n < 0 || v->jl_at + n >= v->jl_n) return false;
  if (v->jl_at == v->jl_n) { // the first ^O after a jump: where the hero stands goes on the list first
    mark_jump(v);
    if (--v->jl_at + n < 0) return false;
  }
  v->jl_at += n;
  *to = v->jl[v->jl_at];
  return true;
}

void mark_check(Vi *v) {
  if (v->pc_was.r >= 0 && (v->pc.r < 0 || (v->pc.r == v->cur.r && v->pc.c == v->cur.c))) v->pc = v->pc_was;
  v->pc_was.r = -1;
}

bool mark_get(const Vi *v, int k, Spot *at) {
  int i = mark_index(k);
  Spot s = i >= 0 ? v->mark[i] : v->pc;
  if (k == '[' || k == ']') s = v->span[k == ']'];
  else if (k == '^') s = v->stop;
  else if (k == '<' || k == '>') { // whichever end comes first, or last. of rows: the first column, or the row's end
    const Spot *a = &v->was[0], *z = &v->was[1];
    s = ((k == '<') == earlier(*a, *z) || z->r < 0) && a->r >= 0 ? *a : *z;
    if (v->was_mode == 'V') s.c = k == '<' ? 0 : MARK_EOL;
  } else if (i < 0 && k != '\'' && k != '`') {
    return at->r = MISS_MARK_ODD, false;
  }
  if (s.r < 0 || s.r >= v->buf.n) return at->r = MISS_MARK, false;
  *at = s;
  return true;
}

static void rows(Spot *s, int r1, int r2, int by, int after, bool stay) {
  if (s->r < 0) return;
  if (s->r >= r1 && s->r <= r2) s->r = (int16_t)(by != MARK_GONE ? s->r + by : stay ? r1 : -1);
  else if (s->r > r2) s->r = (int16_t)(s->r + after);
}

void mark_rows(Vi *v, int r1, int r2, int by, int after) {
  for (int i = 0; i < MARK_N; i++) rows(&v->mark[i], r1, r2, by, after, i >= MARK_LOW);
  rows(&v->pc, r1, r2, by, after, false);
  rows(&v->pc_was, r1, r2, by, after, false);
  rows(&v->stop, r1, r2, by, after, false);
  for (int i = 0; i < 2; i++) rows(&v->was[i], r1, r2, by, after, true);
  for (int i = 0; i < v->jl_n; i++) rows(&v->jl[i], r1, r2, by, after, true);
}

static void cols(Spot *s, int r, int by, int along, int gone) {
  if (s->r != r) return;
  s->r = (int16_t)(s->r + by);
  int c = along < 0 && s->c <= -along ? 0 : s->c < gone ? along + gone : s->c + along;
  s->c = (int16_t)(c > 30000 ? 30000 : c);
}

void mark_cols(Vi *v, int r, int by, int along, int gone) {
  for (int i = 0; i < MARK_N; i++) cols(&v->mark[i], r, by, along, gone);
  cols(&v->pc, r, by, along, gone);
  cols(&v->pc_was, r, by, along, gone);
  cols(&v->stop, r, by, along, gone);
  for (int i = 0; i < 2; i++) cols(&v->was[i], r, by, along, gone);
  for (int i = 0; i < v->jl_n; i++) cols(&v->jl[i], r, by, along, gone);
}
