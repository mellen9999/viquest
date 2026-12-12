#include "buf.h"
#include <string.h>

void buf_clear(Buf *b) {
  memset(b, 0, sizeof *b);
  b->n = 1;
}

const Cell *buf_at(const Buf *b, Pos p) {
  if (p.r < 0 || p.r >= b->n || p.c < 0 || p.c >= b->row[p.r].len) return NULL;
  return &b->row[p.r].c[p.c];
}

int buf_ch(const Buf *b, Pos p) {
  const Cell *x = buf_at(b, p);
  return x ? x->ch : 0;
}

bool buf_push(Buf *b, int r, Cell x) {
  if (r < 0 || r >= BUF_ROWS) return false;
  if (r >= b->n) b->n = r + 1;
  Line *l = &b->row[r];
  if (l->len >= BUF_COLS) return false;
  l->c[l->len++] = x;
  return true;
}

void buf_del(Buf *b, int r, int c, int n) {
  if (r < 0 || r >= b->n) return;
  Line *l = &b->row[r];
  if (c < 0 || c >= l->len || n <= 0) return;
  if (n > l->len - c) n = l->len - c;
  memmove(&l->c[c], &l->c[c + n], (size_t)(l->len - c - n) * sizeof(Cell));
  l->len -= n;
}

void buf_del_rows(Buf *b, int r, int n) {
  if (r < 0 || r >= b->n || n <= 0) return;
  if (n > b->n - r) n = b->n - r;
  memmove(&b->row[r], &b->row[r + n], (size_t)(b->n - r - n) * sizeof(Line));
  b->n -= n;
  if (b->n == 0) {
    b->n = 1;
    b->row[0].len = 0;
  }
}
