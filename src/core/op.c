// operators: what happens to the text between where the cursor was and where a move ended.
// the range rules are vim's (ops.c: do_pending_operator, op_delete).
#include "vi.h"
#include <string.h>

static bool before(Pos a, Pos b) { return a.r < b.r || (a.r == b.r && a.c < b.c); }
static bool blank(int c) { return c == ' ' || c == '\t'; }

// vim inindent(): nothing but blanks stands before p
static bool in_indent(const Buf *b, Pos p) {
  const Line *l = &b->row[p.r];
  int c = 0;
  while (c < l->len && blank(l->c[c].ch)) c++;
  return c >= p.c;
}

int op_delete(Vi *v, Pos a, Pos z, bool incl, bool line) {
  Buf *b = &v->buf;
  Pos from = v->cur;
  if (before(z, a)) {
    Pos t = a;
    a = z;
    z = t;
  }
  int rows = z.r - a.r + 1;

  // a move that stops in the first column of a later row does not take that row:
  // it ends on the row before, and takes whole rows if it began in the indent
  if (!line && !incl && z.c == 0 && rows > 1) {
    rows--;
    z.r--;
    if (in_indent(b, a)) {
      line = true;
    } else {
      z.c = b->row[z.r].len;
      if (z.c) {
        z.c--;
        incl = true;
      }
    }
  }
  // vi's old habit: a cut over several rows that would leave only blanks takes the rows whole
  if (!line && rows > 1) {
    const Line *l = &b->row[z.r];
    int c = z.c;
    if (c < l->len) c += incl;
    while (c < l->len && blank(l->c[c].ch)) c++;
    if (c >= l->len && in_indent(b, a)) line = true;
  }

  bool changed = false;
  if (line) {
    buf_del_rows(b, a.r, rows);
    changed = true;
    v->cur.r = a.r < b->n ? a.r : b->n - 1;
    v->cur.c = mot_first(b, v->cur.r);
  } else {
    Line *la = &b->row[a.r], *lz = &b->row[z.r];
    int end = z.c + incl; // the first cell of the last row that stays
    if (end > lz->len) end = lz->len;
    if (rows == 1) {
      if (end > a.c) {
        buf_del(b, a.r, a.c, end - a.c);
        changed = true;
      }
    } else {
      int tail = lz->len - end;
      if (a.c + tail > BUF_COLS) return EV_BELL; // the joined row would not fit: refuse, change nothing
      memmove(&la->c[a.c], &lz->c[end], (size_t)tail * sizeof(Cell));
      la->len = a.c + tail;
      buf_del_rows(b, a.r + 1, rows - 1);
      changed = true;
    }
    v->cur = a;
    int last = b->row[a.r].len - 1;
    if (v->cur.c > last) v->cur.c = last < 0 ? 0 : last;
  }
  v->want = v->cur.c;
  return (changed ? EV_CHANGED : 0) | (from.r != v->cur.r || from.c != v->cur.c ? EV_MOVED : 0);
}
