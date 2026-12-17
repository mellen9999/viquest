// insert mode: typed text goes into the buffer until <Esc>. what the keys do is vim's
// (edit.c: edit, ins_bs, ins_eol, ins_esc), with 'backspace' set to cross everything. ^W cuts back a word, ^U to the
// row's start, and both stop once where the writing began. ^T and ^D push the row's indent out or pull it in, and a tab
// writes blanks to the next multiple of 8, as vim does with 'expandtab'. ^V and a number writes the letter of that
// number. what was written is kept when the writing stops, and ^A (and ^R .) types it again, as ". and @. do.
// R is insert mode that writes over the letters in its way, and a backspace puts back what it wrote over.
// what it wrote over goes on vim's replace stack (edit.c, change.c): a 0 for each letter written, then the letter
// that stood there, if one did. an enter puts two 0s. r puts its letters there too, and only leaving insert mode
// empties it, so a backspace in R can put back what an r wrote over before it began
#include <string.h>
#include "vi.h"
#include "cell.h"
#include "item.h"

// the first key that changes the text saves its row for undo (stop_arrow)
static void save(Vi *v) {
  if (v->ins_save) undo_save(v, v->cur.r, 1, -1);
  v->ins_save = false;
}

static void push(Vi *v, int c) {
  if (v->rsp == (int)sizeof v->rstack) { // full: the oldest letter written goes, with what it wrote over
    int k = 1;
    while (k < v->rsp && v->rstack[k]) k++;
    memmove(v->rstack, v->rstack + k, (size_t)(v->rsp - k));
    v->rsp -= k;
  }
  v->rstack[v->rsp++] = (uint8_t)c;
}

void ins_over(Vi *v, int was) {
  push(v, 0);
  if (was) push(v, was);
}

// the top of the stack: -1 empty, 0 (taken off), or a letter (left on)
static int peek(Vi *v) {
  if (!v->rsp) return -1;
  if (!v->rstack[v->rsp - 1]) return v->rsp--, 0;
  return v->rstack[v->rsp - 1];
}

// the letters down to the next 0 go back in at the cursor, the cursor staying where it is (replace_pop_ins)
static void put_back(Vi *v) {
  while (peek(v) > 0) buf_ins(&v->buf, v->cur.r, v->cur.c, (Cell){(char)v->rstack[--v->rsp], 0, 0});
}

static bool space(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
static bool word(int c) { return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') || c == '_'; } // 'iskeyword'

// ^T ^D (ins_shift, change_indent): the indent SHIFT_W more or less, to a multiple of SHIFT_W. 0^D and ^^D: none, and
// the 0 or ^ just typed goes. the cursor keeps its place in the text, or in the indent its distance from the text,
// and where the writing began moves with the text
static int reindent(Vi *v, bool less, int lastc) {
  Buf *b = &v->buf;
  Pos *p = &v->cur;
  Line *l = &b->row[p->r];
  for (int c = 0; c < l->len; c++)
    if (l->c[c].ch == '\t') return v->gap = true, EV_BELL;
  bool none = less && (lastc == '0' || lastc == '^') && p->c > 0;
  if (none) save(v), buf_del(b, p->r, --p->c, 1);
  if (none && v->ins_cmd == 'R') put_back(v); // what the 0 wrote over comes back
  int ind = 0;
  while (ind < l->len && l->c[ind].ch == ' ') ind++;
  int want = none ? 0 : !less ? (ind / SHIFT_W + 1) * SHIFT_W : ind % SHIFT_W ? ind / SHIFT_W * SHIFT_W : ind > SHIFT_W ? ind - SHIFT_W : 0;
  if (l->len - ind + want > BUF_COLS) return v->full = FULL_ROW, EV_BELL;
  save(v);
  buf_del(b, p->r, 0, ind);
  for (int i = 0; i < want; i++) buf_ins(b, p->r, 0, (Cell){' ', 0, 0});
  int off = p->c - ind, less_by = off > 0 ? ind - want : INT16_MAX; // how far the start of the writing moves back
  int was = p->c;
  p->c = off >= 0 ? want + off : want + off > 0 ? want + off : 0;
  // R from the indent: as many letters more or fewer stand written before the cursor. fewer: the top two groups of
  // the stack are made one (replace_join). more: written over nothing
  for (; v->ins_cmd == 'R' && off <= 0 && was > p->c; was--)
    for (int i = v->rsp - 1; i >= 0; i--)
      if (!v->rstack[i]) {
        memmove(v->rstack + i, v->rstack + i + 1, (size_t)(--v->rsp - i));
        break;
      }
  for (; v->ins_cmd == 'R' && off <= 0 && was < p->c; was++) push(v, 0);
  if (p->r == v->ins_from.r && v->ins_from.c) v->ins_from.c = v->ins_from.c <= less_by ? 0 : v->ins_from.c - less_by;
  v->uforce = true;
  return EV_CHANGED | EV_MOVED;
}

static int type(Vi *v, int k) {
  Buf *b = &v->buf;
  Pos *p = &v->cur;
  bool over = v->ins_cmd == 'R';
  int lastc = v->ins_last;
  v->ins_last = k;
  if (k == K_CTRL_T || k == K_CTRL_D) {
    if (v->bins.op) return v->gap = true, EV_BELL; // a block's writing keeps more books than this does
    return reindent(v, k == K_CTRL_D, lastc);
  }
  if (k >= 32 && k <= 126) {
    save(v);
    Line *l = &b->row[p->r];
    if (over && p->c < l->len) { // the letter under the cursor gives way. what stood there stays, as r leaves it
      ins_over(v, (uint8_t)l->c[p->c].ch);
      l->c[p->c].ch = (char)k;
    } else {
      if (!buf_ins(b, p->r, p->c, (Cell){(char)k, 0, 0})) return v->full = FULL_ROW, EV_BELL;
      if (over) ins_over(v, 0);
    }
    p->c++;
  } else if (k == K_TAB) { // 'expandtab': blanks to the next multiple of 8 (ins_tab). in R the first writes over a letter
    Line *l = &b->row[p->r];
    for (int c = 0; c < p->c; c++)
      if (l->c[c].ch == '\t') return v->gap = true, EV_BELL;
    int n = 8 - p->c % 8;
    if (l->len + n - (over && p->c < l->len) > BUF_COLS) return v->full = FULL_ROW, EV_BELL;
    save(v);
    if (over && p->c < l->len) ins_over(v, (uint8_t)l->c[p->c].ch), l->c[p->c++].ch = ' ', n--;
    for (; n > 0; n--) {
      buf_ins(b, p->r, p->c++, (Cell){' ', 0, 0});
      if (over) ins_over(v, 0);
    }
  } else if (k == K_ENTER) {
    save(v);
    if (!buf_split(b, p->r, p->c)) return v->full = FULL_PAGE, EV_BELL;
    if (over) push(v, 0), push(v, 0); // R writes over no letter with an enter (ins_eol, open_line)
    mark_rows(v, p->r + 1, INT16_MAX, 1, 0); // the marks on the row stay on it, even those past the break
    undo_forget_line(v); // a row came: U has none to put back (open_line)
    *p = (Pos){p->r + 1, 0};
  } else if (k == K_BS || k == K_CTRL_W || k == K_CTRL_U) {
    if (p->c > 0) { // ^W back over a word, the blanks after it first. ^U to the row's start. both stop where the writing began
      save(v);
      bool text = false, kind = false;
      do {
        int c = b->row[p->r].c[--p->c].ch;
        if (k == K_CTRL_W && !text && !space(c)) {
          text = true, kind = word(c);
        } else if (k == K_CTRL_W && text && (space(c) || word(c) != kind)) {
          p->c++;
          break;
        }
        int was = over ? peek(v) : 0; // R with nothing written: the cursor only steps back (replace_do_bs)
        if (was >= 0) buf_del(b, p->r, p->c, 1);
        if (was > 0) put_back(v);
      } while (k != K_BS && p->c > 0 && (p->r != v->ins_from.r || p->c != v->ins_from.c));
    } else {
      if (p->r == 0) return EV_BELL;
      save(v);
      int len = b->row[p->r - 1].len;
      bool top = p->r <= v->ins_row; // R on the row the writing began on, or above it, only steps back
      if (p->r == v->ins_row) { // back over the row the writing began on: it begins at the end of the row above now
        undo_save(v, --v->ins_row, 2, -1);
        v->ins_from = (Pos){p->r - 1, len};
      }
      int was = over ? peek(v) : -1;
      if (over && top) {
        *p = (Pos){p->r - 1, len};
        v->uforce = true;
        return EV_CHANGED | EV_MOVED;
      }
      if (!buf_join(b, p->r - 1)) return v->full = FULL_ROW, EV_BELL;
      mark_cols(v, p->r, -1, len, 0);
      mark_rows(v, p->r, p->r, MARK_GONE, -1);
      *p = (Pos){p->r - 1, len};
      for (; was > 0; was = peek(v)) buf_ins(b, p->r, p->c, (Cell){(char)v->rstack[--v->rsp], 0, 0}); // what the enter wrote over
      if (over) put_back(v);
    }
  } else {
    return EV_NOKEY;
  }
  v->uforce = true;
  return EV_CHANGED | EV_MOVED;
}

// the keys after ^V make one letter (get_literal): up to three digits, o and three octal ones, x and two hex ones, u
// and four, U and eight, the letter of that number, or else the key itself. a key that ends a number short is read
// after it, as typed (*k, else 0). . keeps ^V and the letter, a digit as its number in three digits (redo_literal),
// and a ^D next is no 0^D
static int literal(Vi *v, int *k, bool keep) {
  Lit *l = &v->ins_lit;
  int nc = *k;
  *k = 0;
  bool end = false;
  if (nc == 'x' || nc == 'X') {
    l->hex = true;
  } else if (nc == 'o' || nc == 'O') {
    l->oct = true;
  } else if (nc == 'u' || nc == 'U') {
    l->uni = nc;
  } else {
    int d = nc >= '0' && nc <= '9' ? nc - '0' : (nc | 32) >= 'a' && (nc | 32) <= 'f' ? (nc | 32) - 'a' + 10 : 99;
    int base = l->hex || l->uni ? 16 : l->oct ? 8 : 10;
    if (d >= base) end = true;
    else l->cc = l->cc < 1 << 24 ? l->cc * base + d : l->cc, l->i++; // past 1 << 24 it is no letter here either way
  }
  if (!end) {
    if (l->cc > 255 && !l->uni) l->cc = 255;
    nc = 0;
    if (!(l->hex ? l->i >= 2 : l->uni ? l->i >= (l->uni == 'u' ? 4 : 8) : l->i >= 3)) return EV_PENDING;
  }
  int cc = l->i ? l->cc : nc;
  if (!l->i) nc = 0;
  *l = (Lit){0};
  if (cc < 32 || cc > 126) return v->gap = true, EV_BELL; // a sign, an esc, a tab as it is, a letter past ascii
  int ev = type(v, cc);
  v->ins_last = K_CTRL_V;
  if (keep && (ev & EV_CHANGED)) {
    vi_rec(v, K_CTRL_V);
    if (cc >= '0' && cc <= '9') vi_rec(v, '0' + cc / 100), vi_rec(v, '0' + cc / 10 % 10), vi_rec(v, '0' + cc % 10);
    else vi_rec(v, cc);
  }
  *k = nc;
  return ev;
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
    undo_save(v, v->cur.r + (cmd == 'o'), 0, -1);
    if (!buf_ins_rows(b, v->cur.r + (cmd == 'o'), 1)) return v->full = FULL_PAGE, vi_finish(v, EV_BELL);
    mark_rows(v, v->cur.r + (cmd == 'o'), INT16_MAX, 1, 0);
    undo_forget_line(v);
    v->cur = (Pos){v->cur.r + (cmd == 'o'), 0};
    v->uforce = true;
    ev = EV_CHANGED;
    break;
  }
  if (cmd != 'o' && cmd != 'O' && cmd != 'c') v->ucur = v->cur;
  v->bins.op = 0; // a block's I A c sets its own, once this is done
  v->mode = MODE_INSERT;
  v->ins_row = v->cur.r;
  v->ins_from = v->cur;
  v->ins_save = true;
  v->ins_cmd = cmd;
  v->ins_lit = (Lit){0};
  v->ins_reg = 0;
  v->ins_last = 0;
  v->ins_n = cmd == 'c' ? 1 : n;
  v->rec.ins = v->rec.n;
  v->count = v->opcount = v->op = v->wait = 0;
  v->show[0] = 0;
  return ev | (from.r != v->cur.r || from.c != v->cur.c ? EV_MOVED : 0);
}

// ^R and a register's name: its text is typed, as if by hand (ins_reg, insert_reg). ^R^R: as it is. what vim
// would read as more than writing (an esc, a tab, a key of its own) is left out, and so are the registers vim
// fills itself (= and the rest) but : / and .
static int ins_paste(Vi *v, int k) {
  bool as_is = v->ins_reg == 2;
  v->ins_reg = 0;
  if (k == K_CTRL_R && !as_is) return v->ins_reg = 2, EV_PENDING;
  if (k == '.') return ins_again(v, 0, 1, true, 0); // the last writing, as ^A types it
  if (k > 0 && k < 127 && strchr("=%#*+~", k)) return v->gap = true, EV_BELL;
  int i = k == '"' ? v->reg_last : reg_name(k);
  if (i == REG_HOLE) return 0;
  if (i == REG_BAD || k == K_NL) return EV_BELL;
  int keys[AHEAD_MAX], len = -1;
  if (i == REG_COLON || i == REG_SLASH) { // the last line typed after :, the last pattern
    const char *s = i == REG_COLON ? v->cmd_last : find_used(v);
    for (len = 0; s[len] && len < AHEAD_MAX; len++) keys[len] = (unsigned char)s[len];
    if (!len) len = -1;
  } else {
    len = reg_keys(v, i, keys, AHEAD_MAX);
  }
  if (len == -1) return EV_BELL;
  // where vim and nvim part, left out: "- is poured as P pours it (and nvim cuts as many letters first in R), a
  // register named by a letter or a digit nvim writes as it is, and one of many rows it pours as P does
  bool named = k != '"';
  if (i == REG_SMALL || (named && i >= 0 && v->regs[i].rows > 1)) return v->gap = true, EV_BELL;
  if (len < 0 || len > AHEAD_MAX - v->ahead_n) return v->full = FULL_PLAY, EV_BELL;
  for (int j = 0; j < len; j++)
    if (!(keys[j] >= 32 && keys[j] <= 126) && keys[j] != K_NL && (keys[j] != K_BS || as_is || named)) return v->gap = true, EV_BELL;
  for (int j = len - 1; j >= 0; j--) v->ahead[v->ahead_n++] = (uint8_t)keys[j]; // they come next, before anything else waiting
  return 0;
}

int ins_key(Vi *v, int k) {
  int ev = 0;
  if (v->ins_lit.on) {
    ev = literal(v, &k, true);
    if (!k) return ev;
  }
  if (v->ins_reg) return ev | ins_paste(v, k);
  if (k == K_CTRL_R || k == K_CTRL_A) { // ^R and a register's name, ^A the last writing: what they type is typed
    if (!(v->keys & (1ull << SK_IREG))) {
      v->locked = SK_IREG;
      return ev | EV_LOCKED;
    }
    v->used |= 1ull << SK_IREG;
    v->ins_last = k;
    if (k == K_CTRL_A) return ev | ins_again(v, 0, 1, true, 0);
    return v->ins_reg = 1, ev | EV_PENDING;
  }
  if (k == K_CTRL_V) {
    v->ins_lit = (Lit){.on = true};
    v->ins_last = k;
    return ev | EV_PENDING;
  }
  if (k == K_CTRL_X || k == K_CTRL_O) return v->gap = true, ev | EV_NOKEY; // vim's, left out: completion, one command
  if ((k == K_CTRL_T || k == K_CTRL_D) && !(v->keys & (1ull << SK_SHIFT))) {
    v->locked = SK_SHIFT;
    return ev | EV_LOCKED;
  }
  if (k != K_ESC && k != K_CTRL_C) {
    int got = type(v, k);
    if (got & EV_CHANGED) vi_rec(v, k);
    return ev | got;
  }
  // a count: the typed text goes in that many times in all
  int end = v->rec.n;
  if (v->ins_n > 1 && !v->rec.ok) v->gap = true; // more keys than are kept: the other times cannot be typed
  for (int i = 1; i < v->ins_n && v->rec.ok; i++) {
    if (v->ins_cmd == 'o' || v->ins_cmd == 'O') { // vim types an enter at the end of the row, then the text again
      save(v);
      if (!buf_ins_rows(&v->buf, v->cur.r + 1, 1)) {
        v->full = FULL_PAGE;
        break;
      }
      mark_rows(v, v->cur.r + 1, INT16_MAX, 1, 0);
      undo_forget_line(v);
      v->cur = (Pos){v->cur.r + 1, 0};
    }
    v->ins_last = K_ESC; // what it read last was the esc: a ^D first is no 0^D
    for (int j = v->rec.ins; j < end; j++) { // through ^V as typed: a digit after it is part of a number
      int key = v->rec.key[j];
      if (v->ins_lit.on) literal(v, &key, false);
      else if (key == K_CTRL_V) v->ins_lit = (Lit){.on = true}, key = 0;
      if (key) type(v, key);
    }
  }
  v->ins_lit = (Lit){0};
  // the last writing, for ^A ". @. (stop_insert): the keys typed once, an enter kept as a line feed, as vim keeps it
  v->li_has = v->rec.ok ? 1 : -1;
  v->li_n = v->rec.ok ? end - v->rec.ins : 0;
  for (int j = 0; j < v->li_n; j++) v->li[j] = v->rec.key[v->rec.ins + j] == K_ENTER ? K_NL : v->rec.key[v->rec.ins + j];
  vi_rec(v, K_ESC);
  vi_commit(v);
  v->rsp = 0; // stop_insert
  mark_span(v, v->ins_from, v->cur); // '[ where the writing began, '] and '^ where it stopped (ins_esc)
  v->stop = (Spot){(int16_t)v->cur.r, (int16_t)v->cur.c};
  bool back = v->cur.c > 0;
  if (back) v->cur.c--;
  v->mode = MODE_NORMAL;
  Pos at = v->cur;
  blk_esc(v, k == K_CTRL_C);
  v->want = v->cur.c;
  return ev | vi_finish(v, back || at.c != v->cur.c ? EV_MOVED : 0);
}

// the last writing typed again (stuff_inserted): after cmd if one is given, count times over, an esc after unless
// no_esc, then tail if one is given. a 0 or ^ at its end goes in after a ^V when no esc follows, or when it begins
// with ^D and goes in more than once: a ^D after it would read it as 0^D or ^^D
int ins_again(Vi *v, int cmd, int count, bool no_esc, int tail) {
  if (!v->li_has) return EV_BELL; // none yet (E29)
  if (v->li_has < 0) return v->gap = true, EV_BELL;
  int n = v->li_n, last = 0;
  if (n && (v->li[n - 1] == '0' || v->li[n - 1] == '^') && (no_esc || (v->li[0] == K_CTRL_D && count > 1))) last = v->li[--n];
  long len = (cmd != 0) + (long)count * (n + (last == '0' ? 4 : last ? 2 : 0)) + !no_esc + (tail != 0);
  if (len > AHEAD_MAX - v->ahead_n) return v->full = FULL_PLAY, EV_BELL;
  uint8_t *a = v->ahead; // read from the top down: the first key goes on last
  if (tail) a[v->ahead_n++] = (uint8_t)tail;
  if (!no_esc) a[v->ahead_n++] = K_ESC;
  while (count-- > 0) {
    if (last == '0') a[v->ahead_n++] = '8', a[v->ahead_n++] = '4', a[v->ahead_n++] = '0';
    else if (last) a[v->ahead_n++] = '^';
    if (last) a[v->ahead_n++] = K_CTRL_V;
    for (int j = n - 1; j >= 0; j--) a[v->ahead_n++] = v->li[j];
  }
  if (cmd) a[v->ahead_n++] = (uint8_t)cmd;
  return 0;
}
