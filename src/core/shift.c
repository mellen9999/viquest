// > and <: rows pushed right or pulled left, SHIFT_W blanks a time, as vim does it with 'expandtab' set and a
// 'shiftwidth' of SHIFT_W (ops.c: op_shift, shift_line, shift_block. indent.c: set_indent). an empty row stays as it
// is, and a row of blanks is all indent. over a block the blanks go in, or come out, at its left edge.
// left out, refused out loud (vi.gap): a row with a tab in it (vim measures a tab to the next tabstop, and writes spaces)
#include "vi.h"

// what a row loses and gains: `out` cells go from column `at`, then `in` blanks go in there
typedef struct { int at, out, in; } Cut;

static int lead(const Line *l, int c) {
  while (c < l->len && l->c[c].ch == ' ') c++;
  return c;
}

static Cut plan(const Line *l, bool left, int total, const Blk *k) {
  Cut x = {0, 0, 0};
  if (!l->len) return x;
  if (!k) { // the indent becomes so many blanks. as many as it had: nothing is done (set_indent)
    int ind = lead(l, 0);
    x.out = ind;
    x.in = left ? (ind > total ? ind - total : 0) : ind + total;
    return x;
  }
  if (l->len < k->sc) return x; // the row ends before the block. one that ends at its edge gets blanks after its end
  if (!left) return x.at = k->sc, x.in = total, x;
  int c = lead(l, k->sc); // only the blanks between the edge and the text past it can go
  x.out = c - k->sc < total ? c - k->sc : total;
  x.at = c - x.out;
  return x;
}

int op_shift(Vi *v, bool left, int amount, int r1, int r2, Pos from, const Blk *k, bool top) {
  Buf *b = &v->buf;
  int total = amount > BUF_COLS / SHIFT_W ? BUF_COLS + 1 : amount * SHIFT_W; // more than any row has room for
  Cut cut[BUF_ROWS];
  for (int r = r1; r <= r2; r++) {
    const Line *l = &b->row[r];
    for (int c = 0; c < l->len; c++)
      if (l->c[c].ch == '\t') return v->gap = true, EV_BELL;
    cut[r] = plan(l, left, total, k);
    if (l->len - cut[r].out + cut[r].in > BUF_COLS) return v->full = FULL_ROW, EV_BELL;
  }
  v->ucur = v->cur;
  v->uforce = true; // a change to vim even where every row stayed as it was
  undo_save(v, r1, r2 - r1 + 1, -1);
  int col = v->cur.c; // vim's cursor: each row whose indent changes leaves it past its new indent, an empty one at 0
  for (int r = r1; r <= r2; r++) {
    Cut x = cut[r];
    if (!b->row[r].len) col = 0;
    if (x.out == x.in) continue;
    buf_del(b, r, x.at, x.out);
    for (int i = 0; i < x.in; i++) buf_ins(b, r, x.at, (Cell){' ', 0, 0});
    if (!k) col = x.in;
  }
  if (top && !k) v->cur = (Pos){r1, mot_first(b, r1)}; // >>: on the first row's first thing
  else if (!k) v->cur = (Pos){r2, col};               // :>: on the last row, where the last shift left it
  int last = b->row[v->cur.r].len - 1;               // a block: where its corner put the cursor
  if (v->cur.c > last) v->cur.c = last < 0 ? 0 : last;
  v->want = v->cur.c;
  mark_span(v, from, (Pos){r2, b->row[r2].len ? b->row[r2].len - 1 : 0});
  return EV_CHANGED;
}
