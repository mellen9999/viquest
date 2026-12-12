// normal mode: reads keys into commands (count, operator, count, move) and runs them.
// the rules for what each move means to an operator are vim's (normal.c: nv_left, nv_right,
// nv_wordcmd, nv_dollar, nv_csearch, nv_goto, nv_findpar, nv_percent).
#include "vi.h"
#include "cell.h"
#include "item.h"
#include <string.h>

enum { CMD_GG = 'g' << 8 | 'g' };
enum { MO_OK, MO_SOFT, MO_FAIL };         // soft: a plain move beeps, an operator still runs
enum { W_KEEP, W_SET, W_OK, W_END };      // what the move does to the aimed column

typedef struct {
  Pos to;
  int res, want;
  bool incl, line;
} Mo;

void vi_reset(Vi *v) {
  v->count = v->opcount = v->op = v->wait = 0;
  v->show[0] = 0;
}

bool vi_idle(const Vi *v) { return !v->count && !v->op && !v->wait; }

static bool in(const char *set, int k) { return k > 0 && k < 127 && strchr(set, k); }

bool vi_hooked(const Vi *v) { return in("ftFT;,", v->via); }

static int row_len(const Vi *v, int r) { return v->buf.row[r].len; }

// normal mode never rests past the last character of a row
static void clamp(Vi *v) {
  int last = row_len(v, v->cur.r) - 1;
  if (v->cur.c > last) v->cur.c = last;
  if (v->cur.c < 0) v->cur.c = 0;
}

static int finish(Vi *v, int ev) {
  vi_reset(v);
  return ev;
}

static int pending(Vi *v, int k) {
  size_t n = strlen(v->show);
  if (n + 1 < sizeof v->show) {
    v->show[n] = (char)k;
    v->show[n + 1] = 0;
  }
  return EV_PENDING;
}

// 0 when the hero may use the command, else the event to return. -1: no such command
static int gate(Vi *v, int cmd) {
  char tok[3] = {(char)cmd, 0, 0};
  if (cmd == CMD_GG) tok[1] = 'g';
  int sk = key_skill(tok);
  if (sk < 0) return -1;
  if (v->keys & (1u << sk)) return 0;
  v->locked = sk;
  return finish(v, EV_LOCKED);
}

static bool before(Pos a, Pos b) { return a.r < b.r || (a.r == b.r && a.c < b.c); }

// where a move would take the cursor, and how an operator should read it
static Mo motion(const Vi *v, int cmd, int n, bool counted, bool op) {
  const Buf *b = &v->buf;
  Mo m = {v->cur, MO_OK, W_SET, false, false};
  Pos *p = &m.to;
  bool big = cmd == 'W' || cmd == 'B' || cmd == 'E';
  int last = row_len(v, p->r) - 1;

  switch (cmd) {
  case 'h':
    m.want = W_OK;
    if (!mot_left(b, p, n)) m.res = MO_SOFT;
    break;
  case 'l':
    m.want = W_OK;
    if (!op) {
      if (!mot_right(b, p, n)) m.res = MO_SOFT;
    } else if (p->c + n <= last) {
      p->c += n;
    } else { // an operator reaches through the last character
      p->c = last < 0 ? 0 : last;
      m.incl = last >= 0;
    }
    break;
  case 'j': case 'k':
    m.want = W_KEEP;
    m.line = true;
    if (!(cmd == 'j' ? mot_down(b, p, n) : mot_up(b, p, n))) m.res = MO_FAIL;
    else p->c = v->want;
    break;
  case 'w': case 'W':
    if (!mot_word(b, p, n, big, op)) m.res = MO_SOFT;
    break;
  case 'e': case 'E':
    m.incl = true;
    if (!mot_end(b, p, n, big, false)) m.res = MO_SOFT;
    break;
  case 'b': case 'B':
    if (!mot_back(b, p, n, big)) m.res = MO_FAIL;
    break;
  case '0':
    p->c = 0;
    break;
  case '^':
    p->c = mot_first(b, p->r);
    break;
  case '$':
    m.want = W_END;
    m.incl = true;
    if (n > 1 && !mot_down(b, p, n - 1)) m.res = MO_FAIL;
    else p->c = row_len(v, p->r) > 0 ? row_len(v, p->r) - 1 : 0;
    break;
  case 'f': case 't': case 'F': case 'T': case ';': case ',': {
    m.want = W_OK;
    bool again = cmd == ';' || cmd == ',';
    int f = again ? v->find : cmd;
    bool fwd = (f == 'f' || f == 't') == (cmd != ',');
    m.incl = fwd;
    if (!f || !mot_find(b, p, n, v->find_ch, fwd, f == 't' || f == 'T', again)) m.res = MO_FAIL;
    break;
  }
  case 'G': case CMD_GG:
    m.line = true;
    p->r = counted ? n - 1 : cmd == 'G' ? b->n - 1 : 0;
    if (p->r > b->n - 1) p->r = b->n - 1;
    p->c = mot_first(b, p->r);
    break;
  case '{': case '}':
    m.want = W_OK;
    if (!mot_para(b, p, n, cmd == '}', &m.incl)) m.res = MO_FAIL;
    break;
  case '%':
    m.want = W_OK;
    if (counted) { // N%: the row that far down the buffer
      m.line = true;
      if (n > 100) {
        m.res = MO_FAIL;
        break;
      }
      p->r = (b->n * n + 99) / 100 - 1;
      if (p->r > b->n - 1) p->r = b->n - 1;
      p->c = mot_first(b, p->r);
    } else {
      m.incl = true;
      if (!mot_match(b, p)) m.res = MO_FAIL;
    }
    break;
  }
  // w and e may stop past the end of a row. vim pulls the cursor back and takes that last character
  if (in("wWeE", cmd) && before(v->cur, *p) && p->c > 0 && p->c >= row_len(v, p->r)) {
    p->c--;
    m.incl = true;
  }
  return m;
}

static int go(Vi *v, int cmd, Mo m) {
  Pos from = v->cur;
  v->cur = m.to; // a move that fails partway (4b near the top) still leaves the cursor where it got to
  clamp(v);
  if (m.want == W_END) v->want = WANT_END;
  else if (m.want == W_SET || (m.want == W_OK && m.res == MO_OK)) v->want = v->cur.c;
  bool moved = from.r != v->cur.r || from.c != v->cur.c;
  int ev = (m.res == MO_OK ? 0 : EV_BELL) | (moved ? EV_MOVED : 0);
  ev = finish(v, ev);
  v->via = moved ? cmd : 0;
  return ev;
}

int vi_key(Vi *v, int k) {
  v->locked = -1;
  v->via = 0;
  int lock, cmd = k;

  if (k == K_ESC || k == K_CTRL_C) {
    bool had = !vi_idle(v);
    return finish(v, had ? 0 : EV_NOKEY);
  }

  if (v->wait) { // the second key of f t F T g
    int first = v->wait;
    v->wait = 0;
    if (first == 'g') {
      if (k != 'g') return finish(v, EV_BELL);
      cmd = CMD_GG;
    } else {
      if (k < 32 || k > 126) return finish(v, EV_BELL);
      v->find = first;
      v->find_ch = k;
      cmd = first;
    }
  } else {
    if ((k >= '1' && k <= '9') || (k == '0' && v->count > 0)) {
      if (!(v->keys & (1u << SK_COUNT))) {
        v->locked = SK_COUNT;
        return finish(v, EV_LOCKED);
      }
      v->count = v->count * 10 + (k - '0');
      if (v->count > 9999) v->count = 9999;
      return pending(v, k);
    }
    if (in("ftFTg", k)) {
      if ((lock = gate(v, k == 'g' ? CMD_GG : k)) > 0) return lock;
      v->wait = k;
      return pending(v, k);
    }
    if (k == 'd' && !v->op) {
      if ((lock = gate(v, k)) > 0) return lock;
      v->op = k;
      v->opcount = v->count;
      v->count = 0;
      return pending(v, k);
    }
  }

  int n = (v->opcount ? v->opcount : 1) * (v->count ? v->count : 1);
  if (n > 9999) n = 9999;
  bool counted = v->opcount || v->count;

  if (v->op && k == v->op && cmd == k) { // dd: whole rows
    Pos z = v->cur;
    if (n > 1 && !mot_down(&v->buf, &z, n - 1)) return finish(v, EV_BELL);
    return finish(v, op_delete(v, v->cur, z, false, true));
  }

  // x X D are short for dl dh d$
  int op = v->op;
  if (!op && (cmd == 'x' || cmd == 'X' || cmd == 'D')) {
    if ((lock = gate(v, cmd)) > 0) return lock;
    op = 'd';
    cmd = cmd == 'x' ? 'l' : cmd == 'X' ? 'h' : '$';
  } else {
    lock = gate(v, cmd);
    // a count or an operator followed by something that is not a move is thrown away, like vim
    if (lock < 0 || in("xXDd", cmd)) return finish(v, vi_idle(v) ? EV_NOKEY : EV_BELL);
    if (lock > 0) return lock;
  }

  Mo m = motion(v, cmd, n, counted, op != 0);
  if (!op || m.res == MO_FAIL) return go(v, cmd, m); // an operator whose move fails is dropped: only the move's own effect stays
  return finish(v, op_delete(v, v->cur, m.to, m.incl, m.line));
}
