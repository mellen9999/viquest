// marks: named places that move with the text. the rules are vim's (mark.c: setmark, getmark,
// mark_adjust, mark_col_adjust, setpcmark, checkpcmark). a-z are cut with their row. A-Z, which vim keeps
// across files, stay on the row that takes its place. kept here: a-z, A-Z, and the place the last jump
// began (' or `). the two ends of the last selection move as A-Z do, for gv, though no ' leads to them.
// not kept: [ ] < > . ^ " 0-9 ( ) { }
#include "vi.h"

int mark_index(int k) { return k >= 'a' && k <= 'z' ? k - 'a' : k >= 'A' && k <= 'Z' ? MARK_LOW + k - 'A' : -1; }

void mark_reset(Vi *v) {
  for (int i = 0; i < MARK_N; i++) v->mark[i].r = -1;
  v->was[0].r = v->was[1].r = -1;
  v->pc = (Spot){(int16_t)v->cur.r, (int16_t)v->cur.c};
  v->pc_was.r = -1;
}

void mark_jump(Vi *v) {
  v->pc_was = v->pc;
  v->pc = (Spot){(int16_t)v->cur.r, (int16_t)v->cur.c};
}

void mark_check(Vi *v) {
  if (v->pc_was.r >= 0 && (v->pc.r < 0 || (v->pc.r == v->cur.r && v->pc.c == v->cur.c))) v->pc = v->pc_was;
  v->pc_was.r = -1;
}

bool mark_get(const Vi *v, int k, Spot *at) {
  int i = mark_index(k);
  if (i < 0 && k != '\'' && k != '`') return at->r = MISS_MARK_ODD, false;
  Spot s = i < 0 ? v->pc : v->mark[i];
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
  for (int i = 0; i < 2; i++) rows(&v->was[i], r1, r2, by, after, true);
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
  for (int i = 0; i < 2; i++) cols(&v->was[i], r, by, along, gone);
}
