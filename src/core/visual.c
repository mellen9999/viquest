// visual mode: v and V open a selection, moves stretch it, and the next operator works on what it covers.
// the rules are vim's (normal.c: nv_visual, nv_esc, v_swap_corners, nv_gv_cmd, v_visop, nv_subst;
// ops.c: do_pending_operator; getchar.c: start_redo).
#include "vi.h"
#include "cell.h"
#include <string.h>

static bool in(const char *set, int k) { return k > 0 && k < 127 && strchr(set, k); }
static bool before(Pos a, Pos b) { return a.r < b.r || (a.r == b.r && a.c < b.c); }
static Spot spot(Pos p) { return (Spot){(int16_t)p.r, (int16_t)p.c}; }
static int moved(const Vi *v, Pos from) { return from.r != v->cur.r || from.c != v->cur.c ? EV_MOVED : 0; }

// with a selection open the cursor may stand on a row's end, one past its last character
static Pos fit(const Vi *v, Spot s) {
  Pos p = {s.r, s.c};
  if (p.r > v->buf.n - 1) p.r = v->buf.n - 1;
  if (p.c > v->buf.row[p.r].len) p.c = v->buf.row[p.r].len;
  return p;
}

bool vi_lit(const Vi *v, int r, int *a, int *z) {
  if (!v->vis) return false;
  Pos s = v->vis_at, e = v->cur;
  if (before(e, s)) s = v->cur, e = v->vis_at;
  if (r < s.r || r > e.r) return false;
  bool rows = v->vis == 'V';
  *a = rows || r > s.r ? 0 : s.c;
  *z = rows || r < e.r ? v->buf.row[r].len + 1 : e.c + 1;
  return true;
}

// the selection closes and is remembered for gv (end_visual_mode). the cursor steps back off a row's end
static void done(Vi *v) {
  v->was[0] = spot(v->vis_at);
  v->was[1] = spot(v->cur);
  v->was_mode = v->vis;
  v->was_want = v->want;
  v->vis = 0;
  if (v->cur.c > 0 && v->cur.c >= v->buf.row[v->cur.r].len) v->cur.c = v->buf.row[v->cur.r].len - 1;
}

// gv: the last selection again. with one open, the two change places
static int again(Vi *v) {
  if (v->was[0].r < 0 || v->was[0].r >= v->buf.n || v->was[1].r < 0) return vi_finish(v, EV_BELL);
  Pos from = v->cur;
  Spot a = v->was[0], z = v->was[1];
  int mode = v->was_mode, want = v->was_want;
  if (v->vis) {
    v->was[0] = spot(v->vis_at);
    v->was[1] = spot(v->cur);
    v->was_mode = v->vis;
    v->was_want = v->want;
  }
  v->vis = mode;
  v->want = want;
  v->vis_at = fit(v, a);
  v->cur = fit(v, z);
  return vi_finish(v, moved(v, from));
}

void vis_redo(Vi *v, const Rec *d) {
  const Buf *b = &v->buf;
  v->vis = d->vis;
  v->vis_at = v->cur;
  v->vis_redo = true;
  v->cur.r = v->cur.r + d->rows - 1 < b->n ? v->cur.r + d->rows - 1 : b->n - 1;
  if (d->cols != WANT_END && d->vis != 'v') return;
  int len = b->row[v->cur.r].len, want = d->vis != 'v' ? len : d->rows > 1 ? d->cols : v->cur.c + d->cols - 1;
  // vim's own slip, kept: on one row, "up to the row's end" is added to the cursor's column as a number, and
  // from the third column on the sum runs over and lands in the first column
  if (d->vis == 'v' && d->rows <= 1 && d->cols == WANT_END) want = v->cur.c < 2 ? len : 0;
  v->cur.c = want < len ? want : len;
}

// the selection becomes a range, is remembered for gv and for ., and closes. the cursor goes to its front end
// (do_pending_operator). whole: the operator works on rows, whatever is lit
static Range take(Vi *v, int mode, bool whole) {
  const Buf *b = &v->buf;
  Pos s = v->vis_at;
  if (!v->vis_redo) {
    v->was[0] = spot(v->vis_at);
    v->was[1] = spot(v->cur);
    v->was_mode = v->vis; // gv draws it again as it was drawn, not as the operator took it
    v->was_want = v->want;
    if (mode == 'V') s.c = 0;
  }
  Pos a = before(s, v->cur) ? s : v->cur, z = before(s, v->cur) ? v->cur : s;
  v->rec.vis = mode;
  v->rec.rows = z.r - a.r + 1;
  v->rec.cols = v->want == WANT_END ? WANT_END : z.r == a.r ? z.c - a.c + 1 : z.c;
  v->rec.count = 0;
  Range g = {a, z, true, mode == 'V', false, true};
  if (mode == 'v' && z.c >= b->row[z.r].len) { // it ends on a row's end: the break goes too, when a row follows
    g.incl = false;
    if (!whole && z.r < b->n - 1) g.z = (Pos){z.r + 1, 0};
  }
  v->vis = 0;
  v->lit = mode;
  v->cur = a;
  return g;
}

// whatever came of it, the cursor is back under normal mode's rule
static int land(Vi *v, int ev, Pos from) {
  int last = v->buf.row[v->cur.r].len - 1;
  if (v->cur.c > last) v->cur.c = last < 0 ? 0 : last;
  v->want = v->cur.c;
  return vi_finish(v, (ev & ~EV_MOVED) | moved(v, from));
}

// an operator typed over the selection
static int over(Vi *v, int cmd, int ch) {
  const Buf *b = &v->buf;
  Pos from = v->cur;
  int op = in("xXdD", cmd) ? 'd' : in("cCsS", cmd) ? 'c' : in("yY", cmd) ? 'y' : cmd, ev;
  Range g = take(v, in("XDCSY", cmd) ? 'V' : v->vis, op == 'J'); // these take the rows whole
  undo_open(v);
  if (in("dcy", op)) {
    ev = op_run(v, op, g);
    if (op == 'c' && !(ev & EV_BELL)) return (ev & ~EV_MOVED) | ins_begin(v, 'c', 1) | moved(v, from);
  } else if (op == 'J') {
    int n = g.z.r - g.a.r + 1 < 2 ? 2 : g.z.r - g.a.r + 1;
    ev = g.a.r + n > b->n ? EV_BELL : op_join(v, n);
  } else {
    ev = op_over(v, op, ch, g);
  }
  if (op != 'y') vi_commit(v);
  return land(v, ev, from);
}

// p and P: the selection is cut and the register goes in where it was (nv_put). the register is read first,
// for the cut may well land in it. P leaves every register as it is
static int pour(Vi *v, int cmd, int n) {
  Buf *b = &v->buf;
  Pos from = v->cur, first, last;
  Reg g;
  uint8_t text[REG_POOL];
  bool have = reg_read(v, &g, text);
  int mode = v->vis, hole = cmd == 'P' ? REG_HOLE : REG_NONE;
  Range r = take(v, mode, false);
  v->reg = hole;
  v->reg_up = false;
  undo_open(v);
  bool none = b->bare || (!r.line && !r.incl && r.a.r == r.z.r && r.a.c == r.z.c);
  int ev = op_run(v, 'd', r);
  bool bare = b->bare;
  if (none) v->cur = r.a; // nothing was there to cut: vim's cursor stays where the selection began, past the row's end or not
  // the cut took the row's end, or the last rows: the cursor fell back, and the text goes in after it
  bool after = mode == 'V' ? v->cur.r < r.a.r : v->cur.c < r.a.c;
  ev |= op_pour(v, have ? &g : NULL, text, !after, n, mode == 'V' ? PUT_ROWS : PUT_SPLIT, &first, &last);
  v->was[0] = spot(first); // gv now lights what came in
  v->was[1] = spot(last);
  if (bare && b->n > 1 && !b->row[b->n - 1].len) { // every row was lit: the empty row their cut left behind goes too
    buf_del_rows(b, b->n - 1, 1);
    if (v->cur.r > b->n - 1) v->cur = (Pos){b->n - 1, b->row[b->n - 1].len};
  }
  // vim's redo buffer heard of the cut last: . cuts as much again and puts nothing
  v->rec.key[0] = 'd';
  v->rec.n = 1;
  v->rec.reg = hole;
  v->rec.up = false;
  vi_commit(v);
  return land(v, ev, from);
}

int vis_key(Vi *v, int cmd, int key, int n, bool counted) {
  int lock;
  Pos from = v->cur;
  if (cmd == 'v' || cmd == 'V') {
    if ((lock = vi_gate(v, cmd)) > 0) return lock;
    if (!v->vis && counted) return v->gap = true, vi_finish(v, EV_BELL); // left out: vim would select as much as the last selection held
    if (!v->vis) v->vis = cmd, v->vis_at = v->cur;
    else if (v->vis == cmd) done(v);
    else v->vis = cmd;
    return vi_finish(v, moved(v, from));
  }
  if (cmd == CMD_GV) {
    if ((lock = vi_gate(v, cmd)) > 0) return lock;
    return again(v);
  }
  if (!v->vis) return VIS_MOVE;
  if (cmd == K_ESC) {
    done(v);
    v->want = v->cur.c;
    return vi_finish(v, moved(v, from));
  }
  if (cmd == 'o' || cmd == 'O') { // the cursor goes to the other end
    v->cur = v->vis_at;
    v->vis_at = from;
    v->want = v->cur.c;
    return vi_finish(v, moved(v, from));
  }
  if (cmd & CMD_OBJ) { // an object stretches the selection, or takes its place (nv_object)
    if ((lock = vi_gate(v, cmd)) != 0) return lock > 0 ? lock : vi_finish(v, EV_BELL);
    Sel s = {v->vis_at, v->vis};
    Pos a, z;
    bool incl, line, fresh = s.at.r == v->cur.r && s.at.c == v->cur.c;
    if (fresh && in("()b[]{}B<>", cmd & 0xff)) mark_jump(v); // looking for a block from one cell is a jump, found or not
    bool ok = obj_find(&v->buf, v->cur, cmd >> 8 & 0xff, cmd & 0xff, n, &a, &z, &incl, &line, &s);
    v->cur = z;
    v->vis_at = s.at;
    v->vis = s.mode;
    v->want = v->cur.c;
    return vi_finish(v, (ok ? 0 : EV_BELL) | moved(v, from));
  }
  if (in("IA.", cmd) || cmd == K_CTRL_R) return v->gap = true, vi_finish(v, EV_BELL); // left out
  if (in("dxXDcsCSyYJ~uUr", cmd)) {
    if ((lock = vi_gate(v, cmd == 'u' || cmd == 'U' ? '~' : cmd)) > 0) return lock;
    if (cmd == 'r' && (key < 32 || key > 126)) return v->gap = true, vi_finish(v, EV_BELL); // enter too: vim would put a ^M in every cell
    return over(v, cmd, key);
  }
  if (in("pP", cmd)) {
    if ((lock = vi_gate(v, cmd)) > 0) return lock;
    return pour(v, cmd, n);
  }
  return VIS_MOVE;
}
