// insert mode: typed text goes into the buffer until <Esc>. what the keys do is vim's
// (edit.c: edit, ins_bs, ins_eol, ins_esc), with 'backspace' set to cross everything.
#include "vi.h"
#include "cell.h"

static int type(Vi *v, int k) {
  Buf *b = &v->buf;
  Pos *p = &v->cur;
  if (k >= 32 && k <= 126) {
    if (!buf_ins(b, p->r, p->c, (Cell){(char)k, 0, 0})) return v->full = true, EV_BELL;
    p->c++;
  } else if (k == K_ENTER) {
    if (!buf_split(b, p->r, p->c)) return v->full = true, EV_BELL;
    *p = (Pos){p->r + 1, 0};
  } else if (k == K_BS) {
    if (p->c > 0) {
      buf_del(b, p->r, --p->c, 1);
    } else {
      if (p->r == 0) return EV_BELL;
      int len = b->row[p->r - 1].len;
      if (!buf_join(b, p->r - 1)) return v->full = true, EV_BELL;
      *p = (Pos){p->r - 1, len};
    }
  } else {
    return EV_NOKEY;
  }
  v->uforce = true;
  return EV_CHANGED | EV_MOVED;
}

int ins_begin(Vi *v, int cmd, int n) {
  Buf *b = &v->buf;
  Pos from = v->cur;
  int len = b->row[v->cur.r].len, ev = 0;
  switch (cmd) {
  case 'a':
    if (len > 0) v->cur.c++;
    break;
  case 'A':
    v->cur.c = len;
    break;
  case 'I':
    v->cur.c = mot_first(b, v->cur.r);
    if (len > 0 && (b->row[v->cur.r].c[v->cur.c].ch == ' ' || b->row[v->cur.r].c[v->cur.c].ch == '\t')) v->cur.c = len; // a row of blanks
    break;
  case 'o': case 'O':
    if (!buf_ins_rows(b, v->cur.r + (cmd == 'o'), 1)) return v->full = true, vi_finish(v, EV_BELL);
    v->cur = (Pos){v->cur.r + (cmd == 'o'), 0};
    v->uforce = true;
    ev = EV_CHANGED;
    break;
  }
  if (cmd != 'o' && cmd != 'O' && cmd != 'c') v->ucur = v->cur;
  v->mode = MODE_INSERT;
  v->ins_cmd = cmd;
  v->ins_n = cmd == 'c' ? 1 : n;
  v->rec.ins = v->rec.n;
  v->count = v->opcount = v->op = v->wait = 0;
  v->show[0] = 0;
  return ev | (from.r != v->cur.r || from.c != v->cur.c ? EV_MOVED : 0);
}

int ins_key(Vi *v, int k) {
  if (k != K_ESC && k != K_CTRL_C) {
    int ev = type(v, k);
    if (ev & EV_CHANGED) vi_rec(v, k);
    return ev;
  }
  // a count: the typed text goes in that many times in all
  int end = v->rec.n;
  for (int i = 1; i < v->ins_n && v->rec.ok; i++) {
    if (v->ins_cmd == 'o' || v->ins_cmd == 'O') {
      if (!buf_ins_rows(&v->buf, v->cur.r + 1, 1)) {
        v->full = true;
        break;
      }
      v->cur = (Pos){v->cur.r + 1, 0};
    }
    for (int j = v->rec.ins; j < end; j++) type(v, v->rec.key[j]);
  }
  vi_rec(v, K_ESC);
  vi_commit(v);
  bool back = v->cur.c > 0;
  if (back) v->cur.c--;
  v->want = v->cur.c;
  v->mode = MODE_NORMAL;
  return vi_finish(v, back ? EV_MOVED : 0);
}
