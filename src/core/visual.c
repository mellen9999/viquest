// visual mode: v V and ^V open a selection, moves stretch it, and the next operator works on what it covers.
// the rules are vim's (normal.c: nv_visual, nv_esc, v_swap_corners, nv_gv_cmd, v_visop, nv_subst, nv_edit;
// ops.c: do_pending_operator, get_op_vcol, op_insert; getchar.c: start_redo). a block's own commands are in block.c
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

static int min(int a, int b) { return a < b ? a : b; }
static int max(int a, int b) { return a > b ? a : b; }

// the block a ^V selection covers (get_op_vcol). . lays one out from where it began, as wide as the first.
// aimed at row ends ($), it reaches the end of the longest of its rows
static Blk blk_of(const Vi *v) {
  const Buf *b = &v->buf;
  Pos s = v->vis_at, e = v->cur;
  Blk k = {min(s.r, e.r), max(s.r, e.r), min(s.c, e.c), max(s.c, e.c), v->want == WANT_END};
  if (v->vis_redo) k.sc = s.c, k.ec = s.c + v->vis_w - 1;
  if (k.max)
    for (int r = k.top + (k.ec = 0); r <= k.bot; r++) k.ec = max(k.ec, b->row[r].len);
  return k;
}

bool vi_lit(const Vi *v, int r, int *a, int *z) {
  if (!v->vis) return false;
  if (v->vis == K_CTRL_V) {
    Blk k = blk_of(v);
    if (r < k.top || r > k.bot) return false;
    int len = v->buf.row[r].len;
    *a = min(k.sc, len);
    *z = max(*a, min(k.max ? len : k.ec + 1, len));
    return true;
  }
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
  int ev = vi_finish(v, moved(v, from));
  v->held = true; // the column that selection had is the one aimed for now, and nothing reads it anew (nv_g_cmd)
  return ev;
}

void vis_redo(Vi *v, const Rec *d) {
  const Buf *b = &v->buf;
  v->vis = d->vis;
  v->vis_at = v->cur;
  v->vis_redo = true;
  v->vis_w = d->cols;
  v->cur.r = v->cur.r + d->rows - 1 < b->n ? v->cur.r + d->rows - 1 : b->n - 1;
  if (d->vis == K_CTRL_V && d->cols == WANT_END) v->want = WANT_END;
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
    v->was_mode = v->vis_orig ? v->vis_orig : v->vis; // gv draws it again as it was drawn, not as the operator took it
    v->vis_orig = 0;
    v->was_want = v->want;
    if (mode == 'V') s.c = 0;
  }
  Pos a = before(s, v->cur) ? s : v->cur, z = before(s, v->cur) ? v->cur : s;
  int rows = z.r - a.r + 1, cols = v->want == WANT_END ? WANT_END : z.r == a.r ? z.c - a.c + 1 : z.c;
  if (!v->vis_gn) {
    v->rec.vis = mode;
    v->rec.rows = rows;
    v->rec.cols = cols;
    v->rec.count = 0;
  }
  if (!v->vis_redo) { // what a count before v will take again, and the columns vim's operator keeps measuring. gn's too
    v->sel_mode = mode;
    v->sel_rows = rows;
    v->sel_cols = cols;
    if (v->want != WANT_END) {
      v->evcol = z.c;
      if (z.r == a.r) v->svcol = a.c;
    }
  }
  Range g = {a, z, true, mode == 'V', false, true, false};
  if (mode == 'v' && z.c >= b->row[z.r].len) { // it ends on a row's end: the break goes too, when a row follows
    g.incl = false;
    if (!whole && z.r < b->n - 1) g.z = (Pos){z.r + 1, 0};
  }
  v->vis = 0;
  v->lit = mode;
  v->cur = a;
  return g;
}

// the same for a block: it is remembered, the selection closes, and the cursor goes to the block's top left
static Blk take_blk(Vi *v) {
  Blk k = blk_of(v);
  if (!v->vis_redo) {
    v->was[0] = spot(v->vis_at);
    v->was[1] = spot(v->cur);
    v->was_mode = v->vis_orig ? v->vis_orig : v->vis;
    v->vis_orig = 0;
    v->was_want = v->want;
  }
  if (!v->force) { // after d^V, . types the move again
    v->rec.vis = K_CTRL_V;
    v->rec.rows = k.bot - k.top + 1;
    v->rec.cols = k.max ? WANT_END : k.ec - k.sc + 1;
    v->rec.count = 0;
  }
  int rows = k.bot - k.top + 1, cols = k.max ? WANT_END : k.ec - k.sc + 1;
  if (!v->vis_redo) v->sel_mode = K_CTRL_V, v->sel_rows = rows, v->sel_cols = cols;
  v->svcol = k.sc;
  v->evcol = k.ec;
  v->vis = 0;
  v->lit = K_CTRL_V;
  v->cur = (Pos){k.top, min(k.sc, v->buf.row[k.top].len)};
  return k;
}

int vis_colon(Vi *v) {
  Pos from = v->cur;
  if (v->vis == K_CTRL_V) take_blk(v); // closed as y closes it, and remembered as y remembers it (op_colon)
  else take(v, v->vis, false);
  int last = v->buf.row[v->cur.r].len - 1;
  if (v->cur.c > last) v->cur.c = last < 0 ? 0 : last;
  v->want = v->cur.c;
  vi_reset(v);
  v->mode = MODE_SEARCH;
  v->line_dir = ':';
  v->line_typed = v->line_lit = v->line_over = false;
  memcpy(v->line, "'<,'>", 6);
  return EV_PENDING | moved(v, from);
}

// whatever came of it, the cursor is back under normal mode's rule
static int land(Vi *v, int ev, Pos from) {
  int last = v->buf.row[v->cur.r].len - 1;
  if (v->cur.c > last) v->cur.c = last < 0 ? 0 : last;
  v->want = v->cur.c;
  ev = vi_finish(v, (ev & ~EV_MOVED) | moved(v, from));
  v->held = false; // an operator lets go of the column j and k aim for, even one that changed nothing (do_pending_operator)
  return ev;
}

// an operator typed over the selection. ch: the letter for r, the count typed before > < (0: none)
static int over(Vi *v, int cmd, int ch) {
  const Buf *b = &v->buf;
  Pos from = v->cur;
  int op = in("xXdD", cmd) ? 'd' : in("cCsS", cmd) ? 'c' : in("yY", cmd) ? 'y' : cmd, ev;
  if (v->vis == K_CTRL_V && cmd != 'S') { // in a block, D and C reach each row's end, and X and Y are x and y
    if (cmd == 'D' || cmd == 'C') v->want = WANT_END;
    Blk k = take_blk(v);
    undo_open(v);
    if (op == '<' || op == '>') {
      if (!v->force && !v->vis_gn) v->rec.count = ch; // . shifts as far again
      ev = op_shift(v, op == '<', ch ? ch : 1, k.top, k.bot, v->cur, &k, false);
    } else if (op == 'J' || op == CMD_GJ) {
      int n = max(k.bot - k.top + 1, 2);
      bool last = k.top + n == b->n; // the rows joined reach the text's last row
      ev = k.top + n > b->n ? EV_BELL : op_join(v, n, op == 'J');
      // vim's slip: its cursor stood past the top row's end, just where the join leaves it, and the text's last row
      // went. nothing tells vim to measure the column anew, and it takes the block's left edge for it: k and a
      // count before ^V go by that until the cursor moves (coladvance in do_pending_operator, del_lines)
      if (last && !(ev & EV_BELL) && v->cur.r == from.r && v->cur.c == from.c && k.sc != from.c) v->wart = true;
    } else {
      ev = blk_run(v, op, ch, 1, k);
      if (op == 'c' && !(ev & EV_BELL)) return (ev & ~EV_MOVED) | moved(v, from);
    }
    if (op != 'y') vi_commit(v);
    return land(v, ev, from);
  }
  // these take the rows whole. vim notes the kind they were typed over, for gv. . runs them as x c y over rows
  if (in("XDCSY", cmd) && !v->vis_redo) v->vis_orig = v->vis, v->vis_kind = 'V';
  Range g = take(v, in("XDCSY", cmd) ? 'V' : v->vis, in("J<>", op) || op == CMD_GJ);
  undo_open(v);
  if (in("dcy", op)) {
    ev = op_run(v, op, g);
    if (op == 'c' && !(ev & EV_BELL)) return (ev & ~EV_MOVED) | ins_begin(v, 'c', 1) | moved(v, from);
  } else if (op == '<' || op == '>') {
    if (!v->vis_gn) v->rec.count = ch;
    ev = op_shift(v, op == '<', ch ? ch : 1, g.a.r, g.z.r, g.a, NULL, true);
  } else if (op == 'J' || op == CMD_GJ) {
    int n = g.z.r - g.a.r + 1 < 2 ? 2 : g.z.r - g.a.r + 1;
    ev = g.a.r + n > b->n ? EV_BELL : op_join(v, n, op == 'J');
  } else {
    ev = op_over(v, op, ch, g);
  }
  if (op != 'y') vi_commit(v);
  return land(v, ev, from);
}

// dgn cgn ygn g~gn and the rest (do_pending_operator): as the operator would take the selection gn lit, but .
// does it again by its keys, so it finds the next match for itself
int vis_gn(Vi *v, int op, Pos from) {
  v->vis_gn = true;
  int ev = over(v, op, 0);
  v->vis_gn = false;
  return ev | moved(v, from);
}

// ^A ^X over the selection: the first number on each of its rows (op_addsub). the cursor goes to its start
static int numbers(Vi *v, int cmd, int n, bool counted) {
  Pos from = v->cur;
  int mode = v->vis;
  Blk k = {0};
  Range g;
  if (mode == K_CTRL_V) k = take_blk(v), g = (Range){{k.top, k.sc}, {k.bot, k.sc}, true, false, false, true, false};
  else g = take(v, mode, false);
  v->rec.count = counted ? n : 0; // . does it by as much again, whatever count it is given
  undo_open(v);
  int ev = num_over(v, (cmd & 0xff) == K_CTRL_X, cmd >> 8 == 'g', n, g, mode == K_CTRL_V ? &k : NULL);
  if (mode == 'V') v->cur.c = 0; // after u has noted where it stood
  vi_commit(v);
  return land(v, ev, from);
}

int vis_forced(Vi *v, int op, Pos from, Pos to, int want, bool empty) {
  v->vis = v->vis_kind = K_CTRL_V;
  v->vis_at = from;
  v->cur = to;
  v->want = want;
  if (!empty || !in("dc", op)) return over(v, op, 0); // a block one column wide is still there to copy or change case in
  take_blk(v); // remembered for gv all the same
  undo_open(v);
  int ev = op_run(v, op, (Range){v->cur, v->cur, false, false, false, false, false});
  if (op == 'c') return ev | ins_begin(v, 'c', 1);
  vi_commit(v);
  return land(v, ev, from);
}

// p and P: the selection is cut and the register goes in where it was (nv_put). the register is read first,
// for the cut may well land in it. P leaves every register as it is, gP does not
static int pour(Vi *v, int cmd, int n) {
  Buf *b = &v->buf;
  int past = cmd >> 8 == 'g' ? PUT_END : 0; // gp gP: the cursor goes just past what came in
  bool keep = cmd == 'P'; // P leaves the registers be. gP does not: vim asks for P by the first key alone (nv_put)
  cmd &= 0xff;
  Pos from = v->cur, first, last;
  Reg g;
  uint8_t text[REG_POOL];
  if (v->reg == REG_DOT) return v->gap = true, vi_finish(v, EV_BELL); // left out: ". over a selection, typed after c (do_put)
  bool have = reg_read(v, &g, text);
  // left out: ": or "/ with nothing in it yet. vim cuts the selection, says so, and leaves it lit
  if (!have && (v->reg == REG_COLON || v->reg == REG_SLASH)) return v->wart = true, vi_finish(v, EV_BELL);
  int mode = v->vis, hole = keep ? REG_HOLE : REG_NONE, ev, top = 0, bot = 0;
  Pos end = v->cur; // where the selection's cursor stood: p of rows over a block puts them below its row
  bool after;
  if (mode == K_CTRL_V) {
    Blk k = take_blk(v);
    Pos a = v->cur;
    v->reg = hole;
    v->reg_up = false;
    undo_open(v);
    // left out: P of rows over a block that had nothing to cut. vim then goes by where an older command left its '[ mark
    if (cmd == 'P' && have && g.line && (b->bare || (k.top == k.bot && !b->row[k.top].len))) return v->gap = true, vi_finish(v, EV_BELL);
    ev = blk_run(v, 'd', 0, 1, k);
    after = v->cur.c < a.c;
    top = k.top, bot = k.bot;
    if (have && g.line && cmd == 'p') v->cur = end, after = true;
  } else {
    Range r = take(v, mode, false);
    v->reg = hole;
    v->reg_up = false;
    undo_open(v);
    bool none = b->bare || (!r.line && !r.incl && r.a.r == r.z.r && r.a.c == r.z.c);
    ev = op_run(v, 'd', r);
    if (none) v->cur = r.a; // nothing was there to cut: vim's cursor stays where the selection began, past the row's end or not
    // the cut took the row's end, or the last rows: the cursor fell back, and the text goes in after it
    after = mode == 'V' ? v->cur.r < r.a.r : v->cur.c < r.a.c;
  }
  bool bare = b->bare;
  ev |= op_pour(v, have ? &g : NULL, text, !after, n, (mode == 'V' ? PUT_ROWS : mode == 'v' ? PUT_SPLIT : PUT_PLAIN) | past, &first, &last);
  // a plain run of text over a block goes on each of its rows (do_put)
  if (mode == K_CTRL_V && have && !g.line && !g.block && g.rows == 1 && text[0] && !(ev & EV_BELL) && !blk_spread(v, text, n, first.c, top, bot)) ev |= EV_BELL;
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

// a count before v V ^V: a selection as big as the last one an operator worked on, that many times over,
// and of its kind, whichever of the three was typed. with none yet: n cells, or n rows (nv_visual)
static int again_n(Vi *v, int cmd, int n) {
  const Buf *b = &v->buf;
  Pos from = v->cur;
  int mode = v->sel_mode, rows = v->sel_rows, cols = v->sel_cols;
  v->vis_at = v->cur;
  if (!mode) { // no operator has worked on a selection yet: so many cells from here, or so many rows (nv_visual)
    v->vis = cmd;
    bool stuck = n > 1 && (cmd == 'V' ? v->cur.r == b->n - 1 : !b->row[v->cur.r].len); // nowhere to go: it beeps, and the selection is open all the same
    if (n > 1 && !stuck && cmd == 'V') { // down like j, to the column j and k aim for: a $ before it reaches the row's end (cursor_down)
      v->cur.r = min(v->cur.r + n - 1, b->n - 1);
      v->cur.c = min(v->want, b->row[v->cur.r].len);
    } else if (n > 1 && !stuck) { // right like l, and like l it lets go of that column only if it moved
      v->cur.c = min(v->cur.c + n - 1, b->row[v->cur.r].len);
      v->want = v->cur.c;
    }
    int ev = vi_finish(v, moved(v, from) | (stuck ? EV_BELL : 0));
    if (cmd == 'V') v->held = true;
    return ev;
  }
  v->vis = mode;
  if (mode != 'v' || rows > 1) {
    long to = (long)v->cur.r + (long)rows * n - 1;
    v->cur.r = to < b->n ? (int)to : b->n - 1;
  }
  int len = b->row[v->cur.r].len, c = min(v->cur.c, len);
  if (cols == WANT_END) {
    v->want = WANT_END;
    v->cur.c = len;
  } else if (mode == K_CTRL_V) {
    v->want = min(c + cols * n - 1, WANT_END - 1); // far past any row, but never mistaken for $
    v->cur.c = min(v->want, len);
  } else {
    int to = mode == 'V' ? c : rows > 1 ? cols : c + cols * n - 1;
    // vim's slip: it goes there by the column and takes that column as measured, though the cursor's place was last
    // checked at the stroke's start. a :normal that then puts the cursor back on that very spot, a row's first
    // column, finds nothing moved and reads the stale measure for the column j and k aim for (coladvance, nv_visual)
    if (v->norm_depth && !from.c && to && to <= len) v->wart = true;
    v->cur.c = min(to, len);
    v->want = v->cur.c;
  }
  int ev = vi_finish(v, moved(v, from));
  v->held = cols == WANT_END || mode == K_CTRL_V; // a block's far edge and a $ are aimed for outright. by the letter or the row, it is read anew (nv_visual)
  return ev;
}

// O in a block: the cursor goes to the other corner of its own row (v_swap_corners)
static void corner(Vi *v) {
  Pos old = v->cur;
  int left = min(old.c, v->vis_at.c), right = max(old.c, v->vis_at.c), at = v->vis_at.r;
  v->vis_at.c = min(left, v->buf.row[at].len);
  v->cur.c = min(right, v->buf.row[old.r].len);
  v->want = right;
  if (v->cur.c == old.c) {
    v->vis_at.c = min(right, v->buf.row[at].len);
    v->cur.c = min(left, v->buf.row[old.r].len);
    v->want = left;
  }
}

// I A over v or V: the rows are taken whole, and writing begins at the front of the first, or after the end
// of the last (op_insert). vim steps past the end only when the columns it last measured differ
static int rows_write(Vi *v, int cmd, int n, bool counted) {
  const Buf *b = &v->buf;
  Pos from = v->cur;
  // under . too, where vim leaves this note behind for the next selection to take. it then notes the kind
  // of the last selection, whatever it was, and nothing when that was a block (v_visop)
  if (!v->vis_redo) v->vis_orig = v->vis;
  else if (v->vis_kind != K_CTRL_V) v->vis_orig = v->vis_kind;
  v->vis_kind = 'V';
  Range g = take(v, 'V', false);
  v->rec.count = counted ? n : 0; // . writes it as many times again, whatever count it is given
  if (cmd == 'A') {
    int len = b->row[g.z.r].len;
    v->cur = (Pos){g.z.r, min(g.z.c, len > 0 ? len - 1 : 0)};
    if (len > 0 && v->svcol != v->evcol) v->cur.c++;
  }
  undo_open(v);
  return ins_begin(v, 'i', n) | moved(v, from);
}

int vis_key(Vi *v, int cmd, int key, int n, bool counted) {
  int lock;
  Pos from = v->cur;
  if (cmd == 'v' || cmd == 'V' || cmd == K_CTRL_V) {
    if ((lock = vi_gate(v, cmd)) > 0) return lock;
    if (!v->vis && counted) return again_n(v, cmd, n);
    if (!v->vis) v->vis = cmd, v->vis_at = v->cur;
    else if (v->vis == cmd) done(v);
    else v->vis = cmd;
    int ev = vi_finish(v, moved(v, from));
    v->held = true; // off a row's end onto its last letter, and the column j and k aim for is as it was (end_visual_mode)
    return ev;
  }
  if (cmd == CMD_GV) {
    if ((lock = vi_gate(v, cmd)) > 0) return lock;
    return again(v);
  }
  if (!v->vis) return VIS_MOVE;
  if (cmd == K_ESC) {
    done(v);
    v->want = v->cur.c;
    int ev = vi_finish(v, moved(v, from));
    v->held = false; // esc lets go of that column wherever the cursor is (nv_esc), and a :normal's next row reads it anew
    return ev;
  }
  if (cmd == 'O' && v->vis == K_CTRL_V) {
    corner(v);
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
    Jumps j = {0};
    bool ok = obj_find(&v->buf, v->cur, cmd >> 8 & 0xff, cmd & 0xff, n, &a, &z, &incl, &line, &s, &j);
    mark_jumps(v, &j);
    v->cur = z;
    v->vis_at = s.at;
    v->vis = s.mode;
    v->want = v->cur.c;
    int ev = vi_finish(v, (ok ? 0 : EV_BELL) | moved(v, from));
    v->held = false; // found or not, and wherever it ends (nv_object)
    return ev;
  }
  if (cmd == '.' || cmd == K_CTRL_R) return vi_finish(v, EV_BELL); // vim will not repeat or redo with a selection open (checkclearopq)
  if (in("IA", cmd)) {
    if ((lock = vi_gate(v, cmd)) > 0) return lock;
    // left out: vim writes it again by reading back its own record of the command, which stops at the first
    // a i o r it meets: a register of one of those names gets written in too
    int name = v->reg >= REG_A ? 'a' + v->reg - REG_A : 0;
    if (n > 1 && name && strchr("airo", name)) return v->gap = true, vi_finish(v, EV_BELL);
    if (v->vis != K_CTRL_V) return rows_write(v, cmd, n, counted);
    Pos was = v->cur;
    Blk k = take_blk(v);
    v->rec.count = counted ? n : 0;
    undo_open(v);
    int ev = blk_run(v, cmd, 0, n, k);
    return v->mode == MODE_INSERT ? ev | moved(v, was) : land(v, ev, was); // no room to make the top row up to the block's edge
  }
  if (cmd == K_CTRL_A || cmd == K_CTRL_X || cmd == CMD_GCA || cmd == CMD_GCX) {
    if ((lock = vi_gate(v, cmd)) > 0) return lock;
    return numbers(v, cmd, n, counted);
  }
  if (cmd == '<' || cmd == '>') { // shifted as many times as the count says
    if ((lock = vi_gate(v, cmd)) > 0) return lock;
    return over(v, cmd, counted ? n : 0);
  }
  if (cmd == 'R') cmd = 'S'; // R over a selection writes over its rows, as S does (nv_Replace)
  if (in("dxXDcsCSyYJ~uUr", cmd) || cmd == CMD_GJ || cmd == CMD_GROT) {
    if ((lock = vi_gate(v, cmd == 'u' || cmd == 'U' ? '~' : cmd)) > 0) return lock;
    if (cmd == CMD_GROT) cmd = '?';
    // enter breaks the rows of a block. over v or V, vim would put a ^M in every cell: left out
    if (cmd == 'r' && (key < 32 || key > 126) && !(key == K_ENTER && v->vis == K_CTRL_V)) return v->gap = true, vi_finish(v, EV_BELL);
    return over(v, cmd, key);
  }
  if (in("pP", cmd) || cmd == CMD_GP || cmd == CMD_GPP) {
    if ((lock = vi_gate(v, cmd)) > 0) return lock;
    return pour(v, cmd, n);
  }
  return VIS_MOVE;
}
