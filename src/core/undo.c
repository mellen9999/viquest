// undo: each change is kept as the rows it replaced. undoing swaps them back in and keeps
// what it took out, so the same record serves redo. beside that the record keeps what vim itself would
// have saved, block by block (u_save): not to put the text back, but because where the cursor lands and
// where the marks go is read off those blocks (undo.c: u_undoredo).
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
  if (v->uopen && !(v->uhold && !v->usaved_n && !v->uforce)) return; // a register's commands share one, from the first that changes
  v->ubase = v->buf;
  v->ucur = v->cur;
  v->uopen = true;
  v->uforce = false;
  v->usaved_n = 0;
  v->upend = -1;
  memcpy(v->umark, v->mark, sizeof v->umark);
  memcpy(v->uwas, v->was, sizeof v->uwas);
  v->uwas_mode = v->was_mode;
  v->uwas_want = v->was_want;
}

// the save still open learns how many rows it became (u_getbot)
static void settle(Vi *v) {
  if (v->upend < 0) return;
  Saved *e = &v->usaved[v->upend];
  int n = e->nold + v->buf.n - v->ulines;
  e->nnew = (uint8_t)(n < 0 ? 0 : n);
  v->upend = -1;
}

// U keeps a row saved alone by u_save as it stands, and the column vim's cursor stood at in it, unless it keeps that
// very row already (u_saveline). by its number: rows that come or go above it do not move it
void undo_keep(Vi *v, int r, Pos at) {
  if (r == v->uline_r || r < 0 || r >= v->buf.n) return;
  v->uline_r = r;
  v->uline_col = at.r == r ? at.c : 0;
  memcpy(v->uline.c, v->buf.row[r].c, (size_t)v->buf.row[r].len * sizeof(Cell));
  v->uline.len = v->buf.row[r].len;
}

void undo_forget_line(Vi *v) { v->uline_r = -1; }

int undo_line(Vi *v) {
  int r = v->uline_r;
  if (r < 0 || r >= v->buf.n) return EV_BELL;
  undo_save(v, r, 1, -1); // for u (u_savecommon)
  Line *l = &v->buf.row[r];
  Line was = *l;
  memcpy(l->c, v->uline.c, (size_t)v->uline.len * sizeof(Cell));
  l->len = v->uline.len;
  v->buf.bare = false; // a row written back, even an empty one over an emptied text: it is a real row now (ml_replace)
  memcpy(v->uline.c, was.c, (size_t)was.len * sizeof(Cell));
  v->uline.len = was.len;
  int c = v->uline_col;
  if (v->cur.r == r) v->uline_col = v->cur.c; // the column it stood at goes back with it, the next time
  v->cur = (Pos){r, c < l->len ? c : l->len ? l->len - 1 : 0};
  v->uforce = true;
  return EV_CHANGED | EV_MOVED;
}

// u_savecommon, and u_save: n == 1 and after unknown is a row saved alone, which U keeps. a single row saved a
// moment ago is not saved twice: its save is taken up again
void undo_save(Vi *v, int top, int n, int after) {
  if (n == 1 && after < 0) undo_keep(v, top, v->cur);
  if (!v->uopen) return;
  int lines = v->buf.n, at = -1;
  for (int i = v->usaved_n - 1; n == 1 && i >= 0 && i >= v->usaved_n - 10; i--) {
    const Saved *e = &v->usaved[i];
    bool stale = i == v->upend ? v->ulines != lines : e->nnew == SAVED_END ? e->top + e->nold != lines : e->nold != e->nnew;
    if (stale || (e->nold > 1 && top >= e->top && top < e->top + e->nold)) break;
    if (e->nold == 1 && e->top == top) {
      at = i;
      break;
    }
  }
  if (at >= 0 && at < v->usaved_n - 1) { // it becomes the newest again
    settle(v);
    Saved e = v->usaved[at];
    memmove(&v->usaved[at], &v->usaved[at + 1], (size_t)(v->usaved_n - 1 - at) * sizeof e);
    v->usaved[at = v->usaved_n - 1] = e;
  } else if (at < 0) {
    settle(v);
    if (v->usaved_n == SAVED_N) return;
    at = v->usaved_n++;
    v->usaved[at] = (Saved){(uint8_t)top, (uint8_t)n, 0};
  }
  if (after >= 0) v->usaved[at].nnew = (uint8_t)after;
  else if (top + n >= lines) v->usaved[at].nnew = SAVED_END;
  else v->upend = at, v->ulines = lines;
  if (after >= 0 && v->upend == at) v->upend = -1;
}

void undo_close(Vi *v) {
  if (!v->uopen) return;
  v->uopen = false;
  const Buf *o = &v->ubase, *n = &v->buf;
  int top = 0, eo = o->n, en = n->n;
  // rows that read the same above the change are skipped, but never past where the command began, nor past the
  // first row vim saved: among equal rows those are what say which of them changed
  int first = BUF_ROWS;
  for (int i = 0; i < v->usaved_n; i++)
    if (v->usaved[i].top < first) first = v->usaved[i].top;
  while (top < eo && top < en && top <= v->ucur.r && top < first && same(&o->row[top], &n->row[top])) top++;
  while (eo > top && en > top && same(&o->row[eo - 1], &n->row[en - 1])) eo--, en--;
  if (top == eo && top == en) { // the text is as it was
    if (!v->uforce) return;
    top = v->ucur.r < o->n ? v->ucur.r : o->n - 1;
    eo = en = top + 1;
  }
  settle(v);
  for (int i = v->usaved_n - 1, lines = n->n; i >= 0; i--) { // as u will meet them: newest first
    Saved *e = &v->usaved[i];
    if (e->nnew == SAVED_END) e->nnew = (uint8_t)(lines > e->top ? lines - e->top : 0);
    lines += e->nold - e->nnew;
  }
  uint8_t old[PACK_MAX];
  int len = pack_rows(o, top, eo - top, old);
  // what was undone can no longer be redone
  v->un_n = v->un_at;
  v->uused = v->un_n ? v->un[v->un_n - 1].off + v->un[v->un_n - 1].len : 0;
  while (v->un_n && (v->un_n == UNDO_N || v->uused + len > UNDO_POOL)) forget_oldest(v);
  if (v->uused + len > UNDO_POOL) return; // too big to keep: this change cannot be undone
  memcpy(v->upool + v->uused, old, (size_t)len);
  Undo *e = &v->un[v->un_n++];
  *e = (Undo){.off = (uint16_t)v->uused, .len = (uint16_t)len, .top = (uint8_t)top, .nold = (uint8_t)(eo - top), .nnew = (uint8_t)(en - top), .bare_old = o->bare, .bare_new = n->bare, .cur = v->ucur};
  e->nsaved = (uint8_t)v->usaved_n;
  memcpy(e->saved, v->usaved, sizeof e->saved);
  memcpy(e->mark, v->umark, sizeof e->mark);
  memcpy(e->was, v->uwas, sizeof e->was);
  e->was_mode = (uint8_t)v->uwas_mode;
  e->was_want = v->uwas_want;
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
  const Buf before = *b;
  int here0 = e->nnew; // rows that stand now and are about to go
  uint8_t now[PACK_MAX];
  int len = pack_rows(b, e->top, e->nnew, now);

  // the kept rows go back in where the present ones stand
  memmove(&b->row[e->top + e->nold], &b->row[e->top + e->nnew], (size_t)(b->n - e->top - e->nnew) * sizeof(Line));
  b->n += e->nold - e->nnew;
  const uint8_t *s = v->upool + e->off;
  for (int i = 0; i < e->nold; i++) {
    Line *l = &b->row[e->top + i];
    l->hit = false;
    l->len = *s++;
    memcpy(l->c, s, (size_t)l->len * sizeof(Cell));
    s += (size_t)l->len * sizeof(Cell);
  }
  // a row put back is a new row, and a :g that had marked it will not run on it: but vim puts back only the rows
  // it saved, piece by piece (u_undoredo), and every other row keeps its mark. the rows swapped here are told
  // apart by walking vim's own saves, as the marks are below: among rows that read the same, which went matters
  bool hit[BUF_ROWS];
  int rows = before.n;
  for (int i = 0; i < rows; i++) hit[i] = before.row[i].hit;
  for (int k = 0; k < e->nsaved; k++) {
    const Saved *sv = &e->saved[redo ? k : e->nsaved - 1 - k];
    int here = redo ? sv->nold : sv->nnew, then = redo ? sv->nnew : sv->nold, top = sv->top;
    if (top + here > rows || rows + then - here > BUF_ROWS) { // not a save this text can be walked by
      rows = -1;
      break;
    }
    memmove(&hit[top + then], &hit[top + here], (size_t)(rows - top - here) * sizeof *hit);
    for (int i = 0; i < then; i++) hit[top + i] = false;
    rows += then - here;
  }
  for (int i = 0; e->nsaved && rows == b->n && i < rows; i++) b->row[i].hit = hit[i];
  // u and ^R are jumps: '' leads back to where the cursor stood. then the marks move as vim's own saves
  // say (u_undoredo), and a-z go back to where they stood before the change, those that stood anywhere.
  // the record keeps where they stand now, for the way back
  mark_jump(v);
  Spot stood[MARK_LOW];
  memcpy(stood, v->mark, sizeof stood);
  Spot lit[2] = {v->was[0], v->was[1]};
  // '[ and '] span the rows put back, counted from 1 as vim counts them, col 0
  int lo = before.n, hi = 0;
  for (int k = 0; k < e->nsaved; k++) {
    const Saved *sv = &e->saved[redo ? k : e->nsaved - 1 - k];
    int here = redo ? sv->nold : sv->nnew, then = redo ? sv->nnew : sv->nold, top = sv->top;
    if (here != then) {
      mark_rows(v, top, top + here - 1, MARK_GONE, then - here);
      if (lo > top + here) lo += then - here;
      if (hi > top + here) hi += then - here;
    }
    if (top + 1 < lo) lo = top + 1;
    if (!then && top + 1 > hi) hi = top + 1;
    else if (top + then > hi) hi = top + then;
  }
  if (lo > b->n) lo = b->n;
  if (hi > b->n) hi = b->n;
  v->span[0] = (Spot){(int16_t)(lo - 1), 0};
  v->span[1] = (Spot){(int16_t)(hi - 1), 0};
  for (int i = 0; i < MARK_LOW; i++) {
    if (e->mark[i].r >= 0) v->mark[i] = e->mark[i];
    e->mark[i] = stood[i];
  }
  if (e->was[0].r >= 0) { // and the last selection changes places with the one the record kept
    int mode = v->was_mode, want = v->was_want;
    memcpy(v->was, e->was, sizeof v->was);
    v->was_mode = e->was_mode;
    v->was_want = e->was_want;
    memcpy(e->was, lit, sizeof e->was);
    e->was_mode = (uint8_t)mode;
    e->was_want = want;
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

  // the cursor goes back to where the change began, if that is at or beside a block that was put back.
  // else to the first row of a block that reads differently now
  Pos was = e->cur;
  int row = v->cur.r, above = INT16_MAX, blocks = e->nsaved ? e->nsaved : 1;
  for (int k = 0; k < blocks; k++) {
    int top = e->top, here = here0, then = back; // a change the engine did not make itself has no saves: it is one block
    if (e->nsaved) {
      const Saved *sv = &e->saved[redo ? k : blocks - 1 - k];
      top = sv->top;
      here = redo ? sv->nold : sv->nnew;
      then = redo ? sv->nnew : sv->nold;
    }
    if (was.r >= top - 1 && was.r <= top + then) { // and no block after this one has a say
      row = was.r;
      above = -1;
    }
    if (top >= above) continue;
    int i = 0;
    while (i < then && i < here && top + i < b->n && top + i < before.n && same(&b->row[top + i], &before.row[top + i])) i++;
    if (i == then && above == INT16_MAX && k == blocks - 1) row = above = top;
    else if (i < then) row = above = top + i;
  }
  if (row >= b->n) row = b->n - 1;        // below the text: onto its last row
  if (was.r + 1 == row && row > 0) row--; // one row off: it was an o
  v->cur.r = row;
  v->cur.c = was.r == row ? was.c : mot_first(b, row);
  int last = b->row[v->cur.r].len - 1;
  if (v->cur.c > last) v->cur.c = last < 0 ? 0 : last;
  if (was.r != row) v->want = v->cur.c; // beginline lets go of the column held for j and k. back where it began keeps it
  return true;
}
