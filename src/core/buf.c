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
  b->bare = false;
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
    b->bare = true;
  }
}

bool buf_ins(Buf *b, int r, int c, Cell x) {
  if (r < 0 || r >= b->n) return false;
  Line *l = &b->row[r];
  if (c < 0 || c > l->len || l->len >= BUF_COLS) return false;
  memmove(&l->c[c + 1], &l->c[c], (size_t)(l->len - c) * sizeof(Cell));
  l->c[c] = x;
  l->len++;
  b->bare = false;
  return true;
}

bool buf_ins_rows(Buf *b, int r, int n) {
  if (r < 0 || r > b->n || n < 0 || b->n + n > BUF_ROWS) return false;
  memmove(&b->row[r + n], &b->row[r], (size_t)(b->n - r) * sizeof(Line));
  for (int i = 0; i < n; i++) b->row[r + i].len = 0, b->row[r + i].hit = false, b->row[r + i].back = BACK_NONE;
  b->n += n;
  if (n) b->bare = false;
  return true;
}

bool buf_split(Buf *b, int r, int c) {
  if (r < 0 || r >= b->n || c < 0 || c > b->row[r].len || !buf_ins_rows(b, r + 1, 1)) return false;
  Line *l = &b->row[r], *m = &b->row[r + 1];
  m->len = l->len - c;
  memcpy(m->c, &l->c[c], (size_t)m->len * sizeof(Cell));
  l->len = c;
  return true;
}

bool buf_join(Buf *b, int r) {
  if (r < 0 || r + 1 >= b->n) return false;
  Line *l = &b->row[r], *m = &b->row[r + 1];
  if (l->len + m->len > BUF_COLS) return false;
  memcpy(&l->c[l->len], m->c, (size_t)m->len * sizeof(Cell));
  l->len += m->len;
  buf_del_rows(b, r + 1, 1);
  return true;
}
