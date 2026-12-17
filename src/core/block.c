// block mode: the commands over a block (^V), and a register that holds one. the rules are vim's
// (ops.c: block_prep, op_delete, op_change, op_insert, block_insert, op_replace, op_tilde;
// register.c: op_yank_reg, do_put). every cell is one column wide, so no tab is ever split.
#include "vi.h"
#include "cell.h"
#include <string.h>

static int moved(const Vi *v, Pos from) { return from.r != v->cur.r || from.c != v->cur.c ? EV_MOVED : 0; }

// normal mode never rests past the last character of a row
static void rest(Vi *v) {
  int last = v->buf.row[v->cur.r].len - 1;
  if (v->cur.c > last) v->cur.c = last < 0 ? 0 : last;
}

// one row of a block, as block_prep reads it: the cells from col, len of them, and pad blanks after.
// short: the row ends inside the block. how: y a copy, d a cut (and c and I), A an append, r a replace
typedef struct { int col, len, pad; bool shrt; } Cut;
static Cut prep(const Buf *b, int r, Blk k, int how) {
  int len = b->row[r].len;
  if (len < k.sc) return (Cut){len, 0, how == 'y' || how == 'A' ? k.ec - k.sc + 1 : 0, true};
  int end = len < k.ec + 1 ? len : k.ec + 1;
  Cut c = {k.sc, end - k.sc, 0, false};
  if (end <= k.ec && how != 'd') c.shrt = true, c.pad = how == 'A' ? k.ec - end + 1 : 0;
  return c;
}

// the blanks a row begins with (getwhitecols)
static int white(const Line *l) {
  int c = 0;
  while (c < l->len && (l->c[c].ch == ' ' || l->c[c].ch == '\t')) c++;
  return c;
}

// n cells of text, then pad blanks, go into row r at column c. false: the row is full, and nothing changed
static bool put_in(Buf *b, int r, int c, const Cell *text, int n, int pad) {
  Line *l = &b->row[r];
  if (l->len + n + pad > BUF_COLS) return false;
  memmove(&l->c[c + pad + n], &l->c[c], (size_t)(l->len - c) * sizeof(Cell));
  for (int i = 0; i < pad; i++) l->c[c + i] = (Cell){' ', 0, 0};
  for (int i = 0; i < n; i++) l->c[c + pad + i] = (Cell){text[i].ch, 0, 0}; // plain letters: nothing alive is copied
  l->len += n + pad;
  if (n + pad) b->bare = false; // a row written to is a real row again
  return true;
}

// the block goes into the registers: each row's part, short rows made up with blanks (op_yank_reg)
static void copy(Vi *v, Blk k, bool cut) {
  const Buf *b = &v->buf;
  uint8_t text[PACK_MAX];
  int o = 0, rows = k.bot - k.top + 1, w = k.ec - k.sc;
  for (int r = k.top; r <= k.bot; r++) {
    Cut c = prep(b, r, k, 'y');
    if (c.len + c.pad > BUF_COLS) c.pad = BUF_COLS - c.len, v->full = FULL_ROW; // . laid out a block wider than a row can be
    text[o] = (uint8_t)(c.len + c.pad);
    memcpy(text + o + 1, &b->row[r].c[c.col], (size_t)c.len * sizeof(Cell));
    for (int i = 0; i < c.pad; i++) memcpy(text + o + 1 + (c.len + i) * (int)sizeof(Cell), &(Cell){' ', 0, 0}, sizeof(Cell));
    o += 1 + (c.len + c.pad) * (int)sizeof(Cell);
  }
  if (k.max && w > 0) w--;
  reg_set(v, cut, rows > 1 || v->force_one, text, o, rows, false, w);
}

// d x X D: each row's part of the block goes. change: c, which may cut a row that is already empty
static int cut(Vi *v, Blk k, bool change) {
  Buf *b = &v->buf;
  if (b->bare) { // nothing to cut. c still counts as a change
    if (change) v->uforce = true, undo_save(v, 0, 1, -1);
    return 0;
  }
  if (!change && k.top == k.bot && !b->row[k.top].len) return 0; // one empty row: nothing happens, not even to the registers
  copy(v, k, true);
  int sc = k.sc < b->row[k.top].len ? k.sc : b->row[k.top].len; // the block's corner on its top row
  mark_span(v, (Pos){k.top, sc}, (Pos){k.bot, sc});
  v->uforce = true;
  if (k.top == k.bot) undo_keep(v, k.top, (Pos){k.top, sc}); // u_save of one row: U keeps it
  undo_save(v, k.top, k.bot - k.top + 1, k.bot - k.top + 1);
  bool changed = false;
  for (int r = k.top; r <= k.bot; r++) {
    Cut c = prep(b, r, k, 'd');
    if (!c.len) continue;
    if (r == k.top) v->cur.c = c.col;
    buf_del(b, r, c.col, c.len);
    changed = true;
  }
  rest(v);
  return changed ? EV_CHANGED : 0;
}

// c C s: the block goes, and what is written on its top row goes on the rest at esc
static int change(Vi *v, Blk k) {
  int at = v->cur.c, ev = cut(v, k, true);
  if (at > v->cur.c && v->buf.row[v->cur.r].len) v->cur.c++;
  ev |= ins_begin(v, 'c', 1);
  v->bins.ind = white(&v->buf.row[k.top]);
  v->bins.op = 'c';
  v->bins.col = v->cur.c;
  v->bins.pre = v->buf.row[k.top].len;
  v->bins.rows = v->buf.n;
  v->bins.k = k;
  return ev;
}

// I A: writing begins at the block's left edge on its top row, or after its right edge (op_insert).
// a top row that ends inside the block is first made up with blanks to its edge
static int edge_write(Vi *v, int op, int n, Blk k) {
  Buf *b = &v->buf;
  Cut c = prep(b, k.top, k, op == 'A' ? 'A' : 'd');
  int at = v->cur.c, pre = b->row[k.top].len - c.col - (op == 'A' ? c.len : 0), ev = 0, ind = white(&b->row[k.top]);
  Pos end = {-1, 0};
  if (op == 'A') {
    v->cur.c = c.col + c.len;
    if (c.shrt && !k.max) {
      if (b->row[k.top].len + c.pad > BUF_COLS) return v->full = FULL_ROW, EV_BELL;
      v->uforce = true;
      undo_save(v, k.top, 1, -1);
      end = v->cur;
      put_in(b, k.top, v->cur.c, NULL, 0, c.pad);
      v->cur.c += c.pad;
      c.len += c.pad;
      ev = EV_CHANGED;
    }
  }
  ev |= ins_begin(v, 'i', n);
  if (end.r >= 0) v->ucur = end; // vim saved for undo before the blanks went in: u and ^R come back to the row's old end
  v->bins.op = op;
  v->bins.col = c.col;
  v->bins.len = c.len;
  v->bins.pre = pre;
  v->bins.at = at;
  v->bins.from = v->cur.c;
  v->bins.ind = ind;
  v->bins.k = k;
  return ev;
}

void blk_esc(Vi *v, bool stop) {
  Buf *b = &v->buf;
  int op = v->bins.op, top = v->bins.k.top;
  Blk k = v->bins.k;
  v->bins.op = 0;
  if (!op || stop || top >= b->n) return; // a backspace took the top row's place away
  Cell text[BUF_COLS];
  int len = b->row[top].len, add, pre = v->bins.pre, ind = white(&b->row[top]) - v->bins.ind;
  if (op == 'c') {
    add = v->bins.col;
    if (add > v->bins.ind) add += ind, pre += ind; // the row's leading blanks grew or shrank: the text moved with them
    pre -= add; // c measured the whole row, I and A the part past the block
  } else {
    if (v->cur.r != top) return; // the writing left the row: vim does not know what to do, and does nothing
    Cut bd = {v->bins.col, v->bins.len, 0, false};
    Blk at = k;
    // more blanks lead the row than before, and the writing began past them: vim takes it for indent that
    // kicked in, and looks for the block that much further along
    if (v->bins.from > v->bins.ind && ind > 0) {
      bd.col += ind;
      if (bd.col - white(&b->row[top]) > 0) at.sc += ind, at.ec += ind;
    }
    Cut now = prep(b, top, at, op == 'A' ? 'A' : 'd');
    if (!k.max || now.len < bd.len) {
      if (op == 'A') {
        pre += now.len - bd.len;
        if (now.pad) now.len--;
      }
      bd = now;
    }
    add = bd.col + (op == 'A' ? bd.len : 0);
    if (add > len) add = len;
  }
  int n = len - add - pre;
  if ((op != 'c' && pre < 0) || n <= 0 || (op == 'c' && k.top == k.bot)) return;
  memcpy(text, &b->row[top].c[add], (size_t)n * sizeof(Cell));
  int last = k.bot < b->n ? k.bot : b->n - 1, pad[BUF_ROWS], at[BUF_ROWS];
  for (int r = top + 1; r <= last; r++) { // where it goes on each row: none, or every row has room
    Cut c = prep(b, r, k, op == 'A' ? 'A' : 'd');
    at[r] = op == 'A' ? c.col + c.len : c.col;
    pad[r] = op == 'A' && c.shrt && !k.max ? k.ec - b->row[r].len + 1 : 0;
    if (c.shrt && op != 'A') at[r] = -1;
    else if (b->row[r].len + n + pad[r] > BUF_COLS) {
      v->full = FULL_ROW;
      return;
    }
    // c, after a backspace pulled the rows up: vim saved the rows as they stood for u, and this one is past them
    else if (op == 'c' && r + v->bins.rows - b->n > k.bot) v->wart = true;
  }
  if (op != 'c' && last - top == 1) undo_keep(v, top + 1, v->cur); // I A save the rows below the first: one alone, U keeps it (op_insert). c saved them when it cut
  if (op != 'c') undo_save(v, top + 1, last - top, last - top); // the rows below the first, none on a block one row high. c saved them when it cut
  for (int r = top + 1; r <= last; r++) {
    if (at[r] < 0) continue;
    put_in(b, r, at[r], text, n, pad[r]);
    if (op != 'c' && r == k.bot) v->span[1] = (Spot){(int16_t)r, (int16_t)(at[r] + pad[r] + n)}; // '] past the last row's copy (block_insert)
  }
  if (op != 'c') v->cur.c = v->bins.at;
  rest(v);
}

// '[ and '] at the block's top left and bottom right, as far as each of those rows reaches. down: rows added below its top
static void corners(Vi *v, Blk k, int down) {
  const Buf *b = &v->buf;
  int top = b->row[k.top].len, bot = b->row[k.bot + down].len;
  mark_span(v, (Pos){k.top, k.sc < top ? k.sc : top}, (Pos){k.bot + down, k.ec < bot ? k.ec : bot});
}

// r and enter: each row that reaches the block loses its part of it and breaks there, the rest going on a new
// row below (op_replace). vim moves the marks from two rows down: one on the row just below stays, on the new row
static int split(Vi *v, Blk k) {
  Buf *b = &v->buf;
  int adds = 0;
  for (int r = k.top; r <= k.bot; r++) adds += prep(b, r, k, 'r').len > 0;
  if (b->n + adds > BUF_ROWS) return v->full = FULL_PAGE, EV_BELL;
  v->uforce = true;
  undo_save(v, k.top, k.bot - k.top + 1, -1);
  for (int r = k.top, bot = k.bot; r <= bot; r++) {
    Cut c = prep(b, r, k, 'r');
    if (!c.len) continue;
    buf_del(b, r, c.col, c.len);
    buf_split(b, r, c.col);
    mark_rows(v, r + 2, INT16_MAX, 1, 0);
    r++, bot++;
  }
  corners(v, k, adds);
  rest(v);
  return adds ? EV_CHANGED : 0;
}

// r ~ u U: every letter of the block's part of each row
static int over(Vi *v, int op, int ch, Blk k) {
  Buf *b = &v->buf;
  if (op == 'r' && b->bare) return 0;
  if (op == 'r' && ch == K_ENTER) return split(v, k);
  v->uforce = true;
  if (k.top == k.bot) undo_keep(v, k.top, (Pos){k.top, k.sc < b->row[k.top].len ? k.sc : b->row[k.top].len}); // u_save of one row: U keeps it
  undo_save(v, k.top, k.bot - k.top + 1, k.bot - k.top + 1);
  bool changed = false;
  for (int r = k.top; r <= k.bot; r++) {
    Cut c = prep(b, r, k, op == 'r' ? 'r' : 'y');
    for (int i = c.col; i < c.col + c.len; i++) {
      char *p = &b->row[r].c[i].ch, now = op_letter(op, ch, *p);
      changed |= now != *p;
      *p = now;
    }
  }
  corners(v, k, 0);
  rest(v);
  return changed ? EV_CHANGED : 0;
}

int blk_run(Vi *v, int op, int ch, int n, Blk k) {
  Pos from = v->cur;
  int ev;
  switch (op) {
  case 'y':
    copy(v, k, false);
    if (v->reg != REG_HOLE) corners(v, k, 0);
    rest(v);
    return EV_YANKED | moved(v, from);
  case 'd':
    ev = cut(v, k, false);
    break;
  case 'c':
    return change(v, k) | moved(v, from);
  case 'I': case 'A':
    return edge_write(v, op, n, k) | moved(v, from);
  default:
    ev = over(v, op, ch, k);
  }
  return ev | moved(v, from);
}

bool blk_spread(Vi *v, const uint8_t *text, int n, int col, int top, int bot) {
  Buf *b = &v->buf;
  Cell cells[BUF_COLS];
  int len = text[0];
  for (int j = 0; j < len; j++) memcpy(&cells[j], text + 1 + j * (int)sizeof(Cell), sizeof(Cell));
  for (int r = top + 1; r <= bot; r++) // room on every row it reaches, or nothing changes
    if (b->row[r].len >= col && b->row[r].len + len * n > BUF_COLS) return v->full = FULL_ROW, false;
  for (int r = top + 1; r <= bot; r++)
    if (b->row[r].len >= col) // a row too short to reach the column is passed over
      for (int j = 0; j < n; j++) put_in(b, r, col, cells, len, 0);
  return true;
}

// row i of a packed text
static const uint8_t *row_at(const uint8_t *s, int i) {
  while (i-- > 0) s += 1 + s[0] * sizeof(Cell);
  return s;
}

// a block register goes in at the cursor, one row of it on each row from here down, rows added at the
// end as needed. short rows are made up with blanks to reach it, and each copy is made up to the block's width
int blk_put(Vi *v, const Reg *g, const uint8_t *text, bool above, int n, Pos *first, Pos *last) {
  Buf *b = &v->buf;
  Pos from = v->cur;
  int r0 = v->cur.r, rows = g->rows, col = v->cur.c, add = r0 + rows > b->n ? r0 + rows - b->n : 0;
  if (!above && col < b->row[r0].len) col++;
  if (b->n + add > BUF_ROWS) return v->full = FULL_PAGE, EV_BELL;
  for (int i = 0; i < rows; i++) { // room on every row, or nothing changes
    const uint8_t *t = row_at(text, i);
    int len = r0 + i < b->n ? b->row[r0 + i].len : 0, spaces = g->width + 1 - t[0];
    if (spaces < 0) spaces = 0;
    long size = (long)len + (col > len ? col - len : 0) + (long)n * (t[0] + spaces) - (len <= col ? spaces : 0);
    if (size > BUF_COLS) return v->full = FULL_ROW, EV_BELL;
  }
  undo_save(v, r0, rows + 1 < b->n - r0 ? rows + 1 : b->n - r0, -1);
  if (add) buf_ins_rows(b, b->n, add);
  int textcol = 0, total = 0;
  for (int i = 0; i < rows; i++) {
    const uint8_t *t = row_at(text, i);
    int r = r0 + i, len = b->row[r].len, spaces = g->width + 1 - t[0], at;
    if (spaces < 0) spaces = 0;
    Cell cells[BUF_COLS];
    for (int j = 0; j < t[0]; j++) memcpy(&cells[j], t + 1 + j * (int)sizeof(Cell), sizeof(Cell));
    textcol = col < len ? col : len;
    int lead = col > len ? col - len : 0;
    bool shrt = len <= col;
    put_in(b, r, textcol, NULL, 0, lead);
    at = textcol + lead;
    for (int j = 0; j < n; j++) {
      int fill = j < n - 1 || !shrt ? spaces : 0;
      put_in(b, r, at, cells, t[0], 0);
      put_in(b, r, at + t[0], NULL, 0, fill);
      at += t[0] + fill;
    }
    total = at - textcol;
    if (i == 0) v->cur.c = col + lead;
  }
  *first = (Pos){r0, v->cur.c};
  *last = (Pos){r0 + rows - 1, textcol + total - 1 > 0 ? textcol + total - 1 : 0};
  mark_span(v, *first, *last);
  v->cur.r = r0;
  if (v->cur.c > b->row[r0].len) v->cur.c = b->row[r0].len;
  rest(v);
  v->want = v->cur.c;
  return EV_CHANGED | moved(v, from);
}
