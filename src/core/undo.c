// undo: each change is kept as the rows it replaced. undoing swaps them back in and keeps
// what it took out, so the same record serves redo. where the cursor lands is vim's rule (undo.c: u_undoredo).
#include "vi.h"
#include <string.h>

static bool same(const Line *a, const Line *b) { return a->len == b->len && !memcmp(a->c, b->c, (size_t)a->len * sizeof(Cell)); }

static int pack_rows(const Buf *b, int r, int n, uint8_t *out) {
  int o = 0;
  for (int i = 0; i < n; i++) o += pack_cells(b->row[r + i].c, b->row[r + i].len, out + o);
  return o;
}

static void forget_oldest(Vi *v) {
  int len = v->un[0].len;
  pool_put(v->upool, UNDO_POOL, &v->uused, 0, len, NULL, 0);
  memmove(&v->un[0], &v->un[1], (size_t)(v->un_n - 1) * sizeof(Undo));
  v->un_n--;
  v->un_at--;
  for (int i = 0; i < v->un_n; i++) v->un[i].off = (uint16_t)(v->un[i].off - len);
}

void undo_open(Vi *v) {
  if (v->uopen) return;
  v->ubase = v->buf;
  v->ucur = v->cur;
  v->uopen = true;
  v->uforce = false;
}

void undo_close(Vi *v) {
  if (!v->uopen) return;
  v->uopen = false;
  const Buf *o = &v->ubase, *n = &v->buf;
  int top = 0, eo = o->n, en = n->n;
  // rows that read the same above the change are skipped, but never past where the command began:
  // among equal rows that is what says which of them changed
  while (top < eo && top < en && top <= v->ucur.r && same(&o->row[top], &n->row[top])) top++;
  while (eo > top && en > top && same(&o->row[eo - 1], &n->row[en - 1])) eo--, en--;
  if (top == eo && top == en) { // the text is as it was
    if (!v->uforce) return;
    top = v->ucur.r < o->n ? v->ucur.r : o->n - 1;
    eo = en = top + 1;
  }
  uint8_t old[PACK_MAX];
  int len = pack_rows(o, top, eo - top, old);
  // what was undone can no longer be redone
  v->un_n = v->un_at;
  v->uused = v->un_n ? v->un[v->un_n - 1].off + v->un[v->un_n - 1].len : 0;
  while (v->un_n && (v->un_n == UNDO_N || v->uused + len > UNDO_POOL)) forget_oldest(v);
  if (v->uused + len > UNDO_POOL) return; // too big to keep: this change cannot be undone
  memcpy(v->upool + v->uused, old, (size_t)len);
  v->un[v->un_n++] = (Undo){(uint16_t)v->uused, (uint16_t)len, (uint8_t)top, (uint8_t)(eo - top), (uint8_t)(en - top), o->bare, n->bare, v->ucur};
  v->uused += len;
  v->un_at = v->un_n;
  v->ufresh = true;
}

// u and ^R swap whole rows by number, so the record must know every row that came or went. a room that
// reshapes the text after a command (an arena mends its walls) calls this, and the command's record is
// taken again from the same beginning to the text as it now stands
void undo_amend(Vi *v) {
  if (!v->ufresh || v->uopen || !v->un_n) return;
  v->un_n--;
  v->un_at = v->un_n;
  v->uused = v->un[v->un_n].off;
  v->uopen = true;
  undo_close(v);
}

bool undo_step(Vi *v, bool redo) {
  if (redo ? v->un_at >= v->un_n : v->un_at <= 0) return false;
  int at = redo ? v->un_at : v->un_at - 1;
  Undo *e = &v->un[at];
  Buf *b = &v->buf;
  uint8_t now[PACK_MAX];
  int len = pack_rows(b, e->top, e->nnew, now);

  // the kept rows go back in where the present ones stand
  memmove(&b->row[e->top + e->nold], &b->row[e->top + e->nnew], (size_t)(b->n - e->top - e->nnew) * sizeof(Line));
  b->n += e->nold - e->nnew;
  const uint8_t *s = v->upool + e->off;
  for (int i = 0; i < e->nold; i++) {
    Line *l = &b->row[e->top + i];
    l->len = *s++;
    memcpy(l->c, s, (size_t)l->len * sizeof(Cell));
    s += (size_t)l->len * sizeof(Cell);
  }
  int back = e->nold; // rows put back
  v->rewound = true;
  v->back_top = e->top;
  v->back_rows = back;
  b->bare = e->bare_old;

  // and the record keeps what was taken out
  int delta = len - e->len;
  if (pool_put(v->upool, UNDO_POOL, &v->uused, e->off, e->len, now, len)) {
    for (int i = at + 1; i < v->un_n; i++) v->un[i].off = (uint16_t)(v->un[i].off + delta);
    e->len = (uint16_t)len;
    uint8_t t = e->nold;
    e->nold = e->nnew;
    e->nnew = t;
    bool bare = e->bare_old;
    e->bare_old = e->bare_new;
    e->bare_new = bare;
    v->un_at += redo ? 1 : -1;
  } else {
    v->un_n = v->un_at = v->uused = 0; // no room to remember the other side: history ends here
  }

  // the cursor returns to where the change began, if that is at the rows just swapped. else to the first of them
  Pos was = e->cur;
  int row = e->top;
  bool there = was.r >= row - 1 && was.r <= row + back;
  if (there) row = was.r;
  if (row >= b->n) { // the rows it stood on are gone
    row = b->n - 1;
    there = false;
  }
  v->cur.r = row;
  v->cur.c = there ? was.c : mot_first(b, row);
  int last = b->row[v->cur.r].len - 1;
  if (v->cur.c > last) v->cur.c = last < 0 ? 0 : last;
  v->want = v->cur.c;
  return true;
}
