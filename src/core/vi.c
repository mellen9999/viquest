// normal mode: counts, motions, x and X. operators and insert mode arrive with their items.
#include "vi.h"
#include "cell.h"
#include "item.h"
#include <stdio.h>

void vi_reset(Vi *v) {
  v->count = 0;
  v->show[0] = 0;
}

bool vi_idle(const Vi *v) { return v->count == 0; }

static int row_len(const Vi *v) { return v->buf.row[v->cur.r].len; }

// normal mode never rests past the last character of a row
static void clamp(Vi *v) {
  int last = row_len(v) - 1;
  if (v->cur.c > last) v->cur.c = last;
  if (v->cur.c < 0) v->cur.c = 0;
}

static int finish(Vi *v, int ev) {
  vi_reset(v);
  return ev;
}

static int need(Vi *v, int key) {
  if (v->keys & (1u << key)) return 0;
  v->locked = key;
  return finish(v, EV_LOCKED);
}

// want: 0 leave the aimed column alone (j k), 1 always take the new one, 2 only when the move worked (h l)
static int moved(Vi *v, Pos from, bool ok, int want) {
  clamp(v);
  if (want == 1 || (want == 2 && ok)) v->want = v->cur.c;
  int ev = ok ? 0 : EV_BELL;
  if (from.r != v->cur.r || from.c != v->cur.c) ev |= EV_MOVED;
  return finish(v, ev);
}

static int cut(Vi *v, int at, int n) {
  if (n <= 0) { // vim still takes the cursor's column as the new aim, even when nothing was cut
    v->want = v->cur.c;
    return finish(v, EV_BELL);
  }
  buf_del(&v->buf, v->cur.r, at, n);
  Pos from = v->cur;
  v->cur.c = at;
  clamp(v);
  v->want = v->cur.c;
  int ev = EV_CHANGED;
  if (from.c != v->cur.c) ev |= EV_MOVED;
  return finish(v, ev);
}

int vi_key(Vi *v, int k) {
  v->locked = -1;
  int lock;

  if (k == K_ESC || k == K_CTRL_C) {
    bool had = !vi_idle(v);
    return finish(v, had ? 0 : EV_NOKEY);
  }

  if ((k >= '1' && k <= '9') || (k == '0' && v->count > 0)) {
    if ((lock = need(v, SK_COUNT))) return lock;
    v->count = v->count * 10 + (k - '0');
    if (v->count > 9999) v->count = 9999;
    snprintf(v->show, sizeof v->show, "%d", v->count);
    return EV_PENDING;
  }

  int n = v->count ? v->count : 1;
  Pos from = v->cur;
  Pos *p = &v->cur;
  const Buf *b = &v->buf;
  bool big = k == 'W' || k == 'B' || k == 'E';

  switch (k) {
  case 'h': case 'l': case 'j': case 'k':
    if ((lock = need(v, SK_MOVE))) return lock;
    if (k == 'h') return moved(v, from, mot_left(b, p, n), 2);
    if (k == 'l') return moved(v, from, mot_right(b, p, n), 2);
    {
      bool ok = k == 'j' ? mot_down(b, p, n) : mot_up(b, p, n);
      p->c = v->want;
      return moved(v, from, ok, 0);
    }
  case 'w': case 'W':
    if ((lock = need(v, SK_WORD))) return lock;
    return moved(v, from, mot_word(b, p, n, big, false), 1);
  case 'b': case 'B':
    if ((lock = need(v, SK_WORD))) return lock;
    return moved(v, from, mot_back(b, p, n, big), 1);
  case 'e': case 'E':
    if ((lock = need(v, SK_WORD))) return lock;
    return moved(v, from, mot_end(b, p, n, big, false), 1);
  case 'x':
    if ((lock = need(v, SK_STRIKE))) return lock;
    return cut(v, p->c, n < row_len(v) - p->c ? n : row_len(v) - p->c);
  case 'X':
    if ((lock = need(v, SK_STRIKE))) return lock;
    return cut(v, p->c - (n < p->c ? n : p->c), n < p->c ? n : p->c);
  }

  // a count followed by something that is not a command is thrown away, like vim
  return finish(v, vi_idle(v) ? EV_NOKEY : EV_BELL);
}
