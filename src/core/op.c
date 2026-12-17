// operators and the other commands that change text. the range rules are vim's
// (ops.c: do_pending_operator, op_delete, op_change, op_yank, do_put, do_join).
#include "vi.h"
#include "cell.h"
#include <string.h>

static bool before(Pos a, Pos b) { return a.r < b.r || (a.r == b.r && a.c < b.c); }
static bool blank(int c) { return c == ' ' || c == '\t'; }
static int moved(const Vi *v, Pos from) { return from.r != v->cur.r || from.c != v->cur.c ? EV_MOVED : 0; }

char op_letter(int op, int ch, char was) {
  bool low = was >= 'a' && was <= 'z', up = was >= 'A' && was <= 'Z';
  if (op == 'r') return (char)ch;
  if (op == '?') return low ? (char)((was - 'a' + 13) % 26 + 'a') : up ? (char)((was - 'A' + 13) % 26 + 'A') : was;
  if (low && op != 'u') return (char)(was - 32);
  if (up && op != 'U') return (char)(was + 32);
  return was;
}

// cells c0 up to c1 of a row through op_letter. true if any changed
static bool recase(Line *l, int c0, int c1, int op, int ch) {
  bool changed = false;
  for (int c = c0; c < c1 && c < l->len; c++) {
    char was = l->c[c].ch, now = op_letter(op, ch, was);
    changed |= now != was;
    l->c[c].ch = now;
  }
  return changed;
}

// vim inindent(): nothing but blanks stands before p
static bool in_indent(const Buf *b, Pos p) {
  const Line *l = &b->row[p.r];
  int c = 0;
  while (c < l->len && blank(l->c[c].ch)) c++;
  return c >= p.c;
}

// normal mode never rests past the last character of a row
static void rest(Vi *v) {
  int last = v->buf.row[v->cur.r].len - 1;
  if (v->cur.c > last) v->cur.c = last < 0 ? 0 : last;
  v->want = v->cur.c;
}

// the text of a range, packed for a register. end: the first cell of the last row that is not taken
static int pack_range(const Buf *b, Pos a, int rows, int end, bool line, uint8_t *out) {
  int o = 0;
  for (int i = 0; i < rows; i++) {
    const Line *l = &b->row[a.r + i];
    int from = !line && i == 0 ? a.c : 0, to = !line && i == rows - 1 ? end : l->len;
    if (from > l->len) from = l->len;
    if (to < from) to = from;
    o += pack_cells(&l->c[from], to - from, out + o);
  }
  return o;
}

int op_run(Vi *v, int op, Range g) {
  Buf *b = &v->buf;
  Pos from = v->cur, a = g.a, z = g.z;
  bool incl = g.incl, line = g.line;
  if (before(z, a)) {
    Pos t = a;
    a = z;
    z = t;
  }
  int rows = z.r - a.r + 1;
  bool empty = !line && !incl && rows == 1 && a.c == z.c;
  bool shift = op == '<' || op == '>';
  bool change_case = !shift && op != 'd' && op != 'c' && op != 'y'; // g~ gu gU g?
  if (b->bare && !change_case && !shift && op != 'y') { // nothing is here to cut. c still counts as a change, one that u takes back
    if (op == 'c') v->uforce = true, undo_save(v, 0, 1, -1);
    rest(v);
    return 0;
  }

  // a move that stops in the first column of a later row does not take that row:
  // it ends on the row before, and takes whole rows if it began in the indent
  if (!g.vis && !g.keep && !line && !incl && z.c == 0 && rows > 1) {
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
  if (shift) { // > <: the rows the move reached, whole (op_shift). refused, the cursor stays
    int last = b->row[a.r].len - 1; // k aims past a short row's end and vim's cursor stops on its last letter: '[ is there, however far the row is pushed
    if (!g.vis && a.c > last) a.c = last < 0 ? 0 : last;
    v->cur = a;
    int ev = op_shift(v, op == '<', 1, a.r, z.r, a, NULL, true);
    if (ev & EV_BELL) v->cur = from;
    return ev | moved(v, from);
  }
  // vi's old habit: a cut over several rows that would leave only blanks takes the rows whole
  if (op == 'd' && !g.vis && !v->force && !line && rows > 1) {
    const Line *l = &b->row[z.r];
    int c = z.c;
    if (c < l->len) c += incl;
    while (c < l->len && blank(l->c[c].ch)) c++;
    if (c >= l->len && in_indent(b, a)) line = true;
  }
  if (change_case) { // the letters change case (op_tilde)
    v->cur = v->ucur = a;
    if (!empty) return op_over(v, op, 0, (Range){a, z, incl, line, false, false, false});
    // a range of nothing still runs (cpo has no E): vim steps its end back one cell first. from a row's first
    // column that lands on the row above, and vim then changes this whole row
    if (a.c > 0) {
      v->uforce = true;
      undo_keep(v, a.r, a);
      undo_save(v, a.r, 1, 1);
      mark_span(v, a, (Pos){a.r, a.c - 1});
      rest(v); // and aims at where it stands, as after any operator (do_pending_operator)
      return 0;
    }
    if (!a.r) return op_over(v, op, 0, (Range){a, a, true, false, false, false, false}); // the first cell: it cannot step back
    int ev = op_over(v, op, 0, (Range){a, (Pos){a.r, b->row[a.r].len}, false, false, false, false, false});
    mark_span(v, a, mark_dec(b, a));
    return ev;
  }

  int end = z.c + incl; // the first cell of the last row that stays
  if (end > b->row[z.r].len) end = b->row[z.r].len;
  if (rows == 1 && end < a.c) end = a.c;
  // j and k aim past a short row's end, but vim's cursor stood on its last letter when the cut began: undo and '[ go
  // by that. a selection may stand one past it, and after <BS> it stood past the end on purpose
  int alast = b->row[a.r].len - !g.vis;
  Pos stood = {a.r, a.c <= alast || g.keep ? a.c : alast > 0 ? alast : 0};
  v->ucur = stood;
  if (op == 'd' && !line && !empty && rows == 1 && b->row[a.r].len == 0) { // D on an empty row: nothing at all happens
    rest(v);
    return 0;
  }
  v->uforce = op != 'y';

  if (!(empty && op != 'y')) { // a cut of nothing leaves the registers alone, and '[ and ']
    uint8_t text[PACK_MAX];
    // from a first column to a first column, by the letter, the end left where it was (<BS>): the register takes
    // the rows before the end whole, though the cut is by the letter (op_yank_reg)
    bool whole = line || (g.keep && !incl && a.c == 0 && z.c == 0 && rows > 1);
    int took = rows - (whole && !line);
    int len = pack_range(b, a, took, end, whole, text);
    reg_set(v, op != 'y', line || rows > 1 || g.one, text, len, took, whole, -1);
    if (op != 'y') mark_span(v, stood, stood); // a cut marks where it began
  }
  if (op == 'y') { // a copy marks what it took: rows whole, else up to the last letter. into the black hole it marks nothing
    Pos till = incl ? z : mark_decl(b, z); // stepped back over a row's end: onto its last letter, not past it
    if (v->reg != REG_HOLE) mark_span(v, line ? (Pos){a.r, 0} : a, line ? (Pos){z.r, MARK_EOL} : till);
    v->cur = a;
    rest(v);
    return moved(v, from) | EV_YANKED;
  }

  bool changed = false;
  if (line && op == 'c') { // the rows go, one empty row stays to write on
    if (rows > 1) {
      undo_save(v, a.r + 1, rows - 1, 0);
      buf_del_rows(b, a.r + 1, rows - 1);
      mark_rows(v, a.r + 1, a.r + rows - 1, MARK_GONE, 1 - rows);
      int last = b->row[a.r].len - 1; // where vim's cursor is when it first saves for undo: a row down, in a column of the first row
      v->ucur = (Pos){a.r + 1, g.vis || a.c <= last ? a.c : last < 0 ? 0 : last}; // a selection's cursor may stand one further
    }
    undo_keep(v, a.r, g.vis && !v->vis_redo ? (Pos){a.r, 0} : a); // a selection's rows begin in the first column, but not when . lays them out: then where . was typed
    undo_save(v, a.r, 1, -1);
    if (rows > 1) undo_forget_line(v); // U cannot put back a 2cc
    changed = rows > 1 || b->row[a.r].len > 0;
    b->row[a.r].len = 0;
    v->cur = (Pos){a.r, 0};
  } else if (line) {
    undo_save(v, a.r, rows, rows == b->n);
    buf_del_rows(b, a.r, rows);
    mark_rows(v, a.r, a.r + rows - 1, MARK_GONE, -rows);
    undo_forget_line(v); // nor a dd
    changed = true;
    v->cur.r = a.r < b->n ? a.r : b->n - 1;
    v->cur.c = mot_first(b, v->cur.r);
  } else {
    Line *la = &b->row[a.r], *lz = &b->row[z.r];
    if (rows == 1) {
      undo_keep(v, a.r, a); // vim's cursor stands where the cut begins
      undo_save(v, a.r, 1, -1);
      if (end > a.c) {
        buf_del(b, a.r, a.c, end - a.c);
        changed = true;
      }
    } else {
      int tail = lz->len - end;
      if (a.c + tail > BUF_COLS) return v->full = FULL_ROW, EV_BELL; // the joined row would not fit: refuse, change nothing
      undo_save(v, a.r, rows, -1);
      memmove(&la->c[a.c], &lz->c[end], (size_t)tail * sizeof(Cell));
      la->len = a.c + tail;
      buf_del_rows(b, a.r + 1, rows - 1);
      // as vim does it: the rows between go, then the last row is joined on. its marks keep their columns
      // and gain the length of the first row's stump, whatever was cut from its front
      if (rows > 2) mark_rows(v, a.r + 1, a.r + rows - 2, MARK_GONE, 2 - rows);
      mark_cols(v, a.r + 1, -1, a.c, 0);
      mark_rows(v, a.r + 1, a.r + 1, MARK_GONE, -1);
      changed = true;
    }
    v->cur = a;
  }
  if (op == 'c') { // the cursor may rest past the end: writing begins there
    if (v->cur.c > b->row[v->cur.r].len) v->cur.c = b->row[v->cur.r].len;
  } else {
    rest(v);
  }
  return (changed ? EV_CHANGED : 0) | moved(v, from);
}

// row i of a packed text
static const uint8_t *row_at(const uint8_t *s, int i) {
  while (i-- > 0) s += 1 + s[0] * sizeof(Cell);
  return s;
}

// what a register pours out is plain text: the letters, never the thing they were cut from.
// so nothing alive, no door and no heart can be copied
static void put_cells(Line *l, int c, const uint8_t *row) {
  int n = row[0];
  memmove(&l->c[c + n], &l->c[c], (size_t)(l->len - c) * sizeof(Cell));
  for (int i = 0; i < n; i++) l->c[c + i] = (Cell){(char)row[1 + i * (int)sizeof(Cell)], 0, 0};
  l->len += n;
}

// the text of a register goes in at the cursor (do_put). how: PUT_ROWS, it goes in as whole rows whatever
// it was. PUT_SPLIT: whole rows go in where the cursor's row is broken in two. first, last: where what came
// in begins and ends, vim's '[ and ']
int op_pour(Vi *v, const Reg *g, const uint8_t *text, bool above, int n, int how, Pos *first, Pos *last) {
  Buf *b = &v->buf;
  Pos from = v->cur;
  bool past = how & PUT_END; // gp: the cursor goes just past what came in, onto the row after rows
  how &= ~PUT_END;
  *first = *last = v->cur;
  mark_span(v, v->cur, v->cur); // do_put sets '[ and '] here before it looks in the register
  v->uforce = true; // and saves for undo before it looks: nothing, below the cursor's row. u finds its '[ and '] by it
  undo_save(v, v->cur.r + 1, 0, 0);
  if (!g) return v->ex_err = EXE_REG, EV_BELL;
  if (g->block && how != PUT_ROWS) {
    int ev = blk_put(v, g, text, above, n, first, last);
    if (past && !(ev & EV_BELL)) v->cur = (Pos){last->r, last->c + 1}, rest(v);
    return ev;
  }
  int rows = g->rows, split = 0;

  if (g->line || how == PUT_ROWS) {
    if (b->n + rows * n + (how == PUT_SPLIT) > BUF_ROWS) return v->full = FULL_PAGE, EV_BELL;
    if (how == PUT_SPLIT) { // the row breaks at the cursor, or after it, and the rows go in between
      undo_save(v, v->cur.r, 1, -1);
      buf_split(b, v->cur.r, v->cur.c + (!above && v->cur.c < b->row[v->cur.r].len));
      split = 1;
      above = false;
    }
    int at = above ? v->cur.r : v->cur.r + 1, end = row_at(text, rows - 1)[0];
    if (b->n == 1 && !b->row[0].len) undo_save(v, 0, 1, -1); // vim counts the one empty row in
    else undo_save(v, at, 0, -1);
    buf_ins_rows(b, at, rows * n);
    for (int i = 0; i < rows * n; i++) put_cells(&b->row[at + i], 0, row_at(text, i % rows));
    mark_rows(v, at, INT16_MAX, rows * n + split, 0);
    *first = (Pos){at, 0};
    *last = (Pos){at + rows * n - 1, end > 1 ? end - 1 : 0};
    mark_span(v, *first, *last);
    v->cur = past ? (Pos){at + rows * n < b->n ? at + rows * n : b->n - 1, 0} : (Pos){at, mot_first(b, at)};
    v->want = v->cur.c;
    return EV_CHANGED | moved(v, from);
  }

  Line *l = &b->row[v->cur.r];
  int col = v->cur.c + (!above && v->cur.c < l->len);
  undo_save(v, v->cur.r, 1, -1);
  if (text[0]) first->c = col;
  if (rows == 1) {
    int len = text[0];
    if (l->len + len * n > BUF_COLS) return v->full = FULL_ROW, EV_BELL;
    for (int i = 0; i < n; i++) put_cells(l, col, text);
    if (len) b->bare = false; // nothing put in leaves an empty buffer as empty as it was
    if (len) v->cur.c = col + len * n - 1;
    *last = v->cur;
    if (len && past) v->cur.c++;
    if (len) mark_span(v, *first, *last);
    rest(v);
    return (len ? EV_CHANGED : 0) | moved(v, from);
  }
  // text with row ends in it: the row splits around it. several copies run on, each from the end of the one before
  int total = (rows - 1) * n, head = text[0], tail = row_at(text, rows - 1)[0];
  if (b->n + total > BUF_ROWS || col + head > BUF_COLS || tail + head > BUF_COLS || tail + (l->len - col) > BUF_COLS) return v->full = b->n + total > BUF_ROWS ? FULL_PAGE : FULL_ROW, EV_BELL;
  int r = v->cur.r;
  buf_split(b, r, col);
  buf_ins_rows(b, r + 1, total - 1);
  mark_rows(v, r + 1, INT16_MAX, total, 0);
  for (int k = 0; k < n; k++) {
    int base = r + k * (rows - 1);
    put_cells(&b->row[base], b->row[base].len, text);
    for (int i = 1; i < rows; i++) put_cells(&b->row[base + i], 0, row_at(text, i));
  }
  *last = (Pos){r + total, tail > 1 ? tail - 1 : past ? tail : 0}; // gp ends one cell further when one came in (do_put): '] and gv both go by it
  mark_span(v, *first, *last);
  v->cur = past ? (Pos){r + total, tail} : (Pos){r, col};
  rest(v);
  return EV_CHANGED | moved(v, from);
}

int op_put(Vi *v, bool above, int n, bool end) {
  Reg g;
  uint8_t text[REG_POOL];
  Pos first, last;
  return op_pour(v, reg_read(v, &g, text) ? &g : NULL, text, above, n, PUT_PLAIN | (end ? PUT_END : 0), &first, &last);
}

int op_join(Vi *v, int n, bool spaces) {
  Buf *b = &v->buf;
  Pos from = v->cur;
  int r = v->cur.r;
  if (n < 2) n = 2;
  if (r + n > b->n) {
    if (n <= 2) return EV_BELL;
    n = b->n - r;
    v->rec.count = n; // vim repeats it with the number of rows it found, not the number asked for
  }
  // how the joined row will read: each next row loses its leading blanks and gains one space,
  // unless it is empty, opens with ), or the text so far ends in a space
  Line out = b->row[r];
  int col = 0, e1 = out.len > 0 ? out.c[out.len - 1].ch : 0;
  int moved_by[BUF_ROWS], lost[BUF_ROWS]; // for the marks of each row joined on (do_join): how far along its letters went, the blanks it lost
  for (int t = 1; t < n; t++) {
    const Line *l = &b->row[r + t];
    int s = 0, space = 0;
    while (spaces && s < l->len && blank(l->c[s].ch)) s++;
    if (spaces && s < l->len && l->c[s].ch != ')' && out.len != 0 && e1 != '\t' && e1 != ' ') space = 1;
    if (out.len + space + l->len - s > BUF_COLS) return v->full = FULL_ROW, EV_BELL;
    col = out.len;
    lost[t] = s - space;
    moved_by[t] = out.len - lost[t];
    if (space) out.c[out.len++] = (Cell){' ', 0, 0};
    memcpy(&out.c[out.len], &l->c[s], (size_t)(l->len - s) * sizeof(Cell));
    out.len += l->len - s;
    e1 = l->len - s > 0 ? l->c[l->len - 1].ch : 0;
  }
  v->uforce = true;
  undo_save(v, r, n, -1);
  mark_span(v, (Pos){r, b->row[r].len}, (Pos){r, out.len}); // from where the first row ended to where the joined one does
  b->row[r] = out;
  b->bare = false; // a row written back, even as it was: the buffer no longer counts as empty (ml_replace)
  if (n > 1) buf_del_rows(b, r + 1, n - 1);
  for (int t = 1; t < n; t++) mark_cols(v, r + t, -t, moved_by[t], lost[t]);
  if (n > 1) mark_rows(v, r + 1, r + n - 1, MARK_GONE, 1 - n);
  v->cur.c = col;
  rest(v);
  return (n > 1 ? EV_CHANGED : 0) | moved(v, from);
}

int op_tilde(Vi *v, int n) {
  Line *l = &v->buf.row[v->cur.r];
  Pos from = v->cur;
  if (!l->len) return EV_BELL;
  bool changed = false;
  v->uforce = true;
  undo_save(v, v->cur.r, 1, -1);
  for (; n > 0 && v->cur.c < l->len; n--, v->cur.c++) {
    char *c = &l->c[v->cur.c].ch;
    if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 32), changed = true;
    else if (*c >= 'A' && *c <= 'Z') *c = (char)(*c + 32), changed = true;
  }
  rest(v);
  if (changed) mark_span(v, from, (Pos){v->cur.r, v->cur.c > 0 ? v->cur.c - 1 : 0}); // vim marks one short of where it rests (n_swapchar)
  return (changed ? EV_CHANGED : 0) | moved(v, from);
}

int op_replace(Vi *v, int ch, int n) {
  Buf *b = &v->buf;
  Line *l = &b->row[v->cur.r];
  Pos from = v->cur;
  if (v->cur.c + n > l->len) return EV_BELL;
  if (ch == K_ENTER) { // the letters go and the row breaks there
    if (b->n >= BUF_ROWS) return v->full = FULL_PAGE, EV_BELL;
    v->uforce = true;
    undo_save(v, v->cur.r, 1, -1);
    buf_del(b, v->cur.r, v->cur.c, n);
    buf_split(b, v->cur.r, v->cur.c);
    mark_rows(v, v->cur.r + 1, INT16_MAX, 1, 0);
    undo_forget_line(v); // a row came: U has none to put back (open_line)
    v->cur = (Pos){v->cur.r + 1, 0};
    v->want = 0;
    v->rsp = 0; // the enter is typed in insert mode, and leaving it empties R's stack
    mark_span(v, from, v->cur); // vim types the enter in insert mode: '^ too
    v->stop = (Spot){(int16_t)v->cur.r, 0};
    return EV_CHANGED | EV_MOVED;
  }
  if (ch < 32 || ch > 126) return EV_BELL;
  v->uforce = true;
  undo_save(v, v->cur.r, 1, -1);
  bool changed = false;
  for (int i = 0; i < n; i++) {
    changed |= l->c[v->cur.c + i].ch != ch;
    ins_over(v, (uint8_t)l->c[v->cur.c + i].ch); // r writes in replace mode: R's backspace can put these back (nv_replace)
    l->c[v->cur.c + i].ch = (char)ch;
  }
  v->cur.c += n - 1;
  v->want = v->cur.c;
  mark_span(v, from, v->cur);
  return (changed ? EV_CHANGED : 0) | moved(v, from);
}

// r ~ u U ? over a selection: every letter from a to z (op_replace, op_tilde). the cursor is left where the caller put it
int op_over(Vi *v, int op, int ch, Range g) {
  Buf *b = &v->buf;
  Pos from = v->cur, a = g.a, z = g.z;
  bool empty = !g.line && !g.incl && a.r == z.r && a.c == z.c;
  if (op == 'r' && (b->bare || empty)) return rest(v), 0; // nothing to do, and nothing for u to take back
  v->uforce = true;
  if (a.r == z.r) undo_keep(v, a.r, g.line && g.vis && !v->vis_redo ? (Pos){a.r, 0} : a); // u_save of one row: U keeps it, vim's cursor at the start (V's at 0, but where . was typed when . lays the rows out)
  undo_save(v, a.r, z.r - a.r + 1, z.r - a.r + 1);
  bool changed = false;
  for (int r = a.r; r <= z.r; r++)
    changed |= recase(&b->row[r], g.line || r > a.r ? 0 : a.c, g.line || r < z.r ? b->row[r].len : z.c + g.incl, op, ch);
  if (op == 'r' && g.line) v->cur.c = 0;
  int zlen = b->row[z.r].len;
  mark_span(v, g.line ? (Pos){a.r, 0} : a, g.line ? (Pos){z.r, zlen > 0 ? zlen - 1 : 0} : g.incl ? z : mark_dec(b, z));
  rest(v);
  return (changed ? EV_CHANGED : 0) | moved(v, from);
}
