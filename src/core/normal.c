// normal mode: reads keys into commands (register, count, operator, count, move) and runs them.
// the rules for what each move means to an operator are vim's (normal.c: nv_left, nv_right,
// nv_wordcmd, nv_dollar, nv_csearch, nv_goto, nv_findpar, nv_percent, nv_lineop, nv_object).
#include "vi.h"
#include "cell.h"
#include "item.h"
#include <string.h>

enum { MO_OK, MO_SOFT, MO_FAIL };                    // soft: a plain move beeps, an operator still runs
enum { W_KEEP, W_SET, W_OK, W_END, W_COL };         // what the move does to the aimed column. W_COL: aims at Mo.col

typedef struct {
  Pos from, to;
  int res, want;
  bool incl, line, one;
  int col;
  bool keep; // see Range
  Jumps j;   // the jumps an object made on its way (is as)
  bool odd;  // vim's answer proves nothing: a search failed on a pattern this engine does not read, or ]] ran off the end
  bool twice; // n or N landed where it began and went one further: two jumps from the one place (find_go)
} Mo;

static const char gkeys[] = "gvieEJpP~uU?&_I*#nN\x01\x18"; // the keys that may follow g. the last two are ^A ^X
static const char gleft[] = "08adDfFhHjkmMoOqQrRstTVwx^$<@+-,;'`c\x07\x08\t"; // and vim's that are left out here: select mode, screen rows, formatting, the change list and more
enum { CMD_GAMP = 'g' << 8 | '&' };

void vi_init(Vi *v) {
  memset(v, 0, sizeof *v);
  buf_clear(&v->buf);
  v->uline_r = -1;
  v->reg_last = REG_NONE;
  v->locked = -1;
  v->vis_kind = 'v';
  v->taping = -1;
  mark_reset(v);
  vi_reset(v);
}

void vi_fresh(Vi *v) {
  v->un_n = v->un_at = v->uused = 0;
  v->uopen = false;
  v->mode = MODE_NORMAL;
  v->vis = 0;
  v->bins.op = 0;
  v->rsp = 0; // new text: nothing written over to put back, and no row for U
  v->uline_r = -1;
  vi_reset(v);
}

void vi_reset(Vi *v) {
  v->count = v->opcount = v->op = v->force = v->wait = 0;
  v->force_one = false;
  v->reg = REG_NONE;
  v->reg_up = false;
  v->rec.n = v->rec.ins = v->rec.vis = 0;
  v->rec.ok = true;
  v->show[0] = 0;
  if (v->mode == MODE_SEARCH) v->mode = MODE_NORMAL;
}

// the column j and k aim for, read anew from where the cursor is if a name found for a range let go of it: before
// the first stroke a :normal runs, and when the line is done (update_curswant)
void vi_want(Vi *v) {
  if (v->want_due) v->want = v->cur.c;
  v->want_due = false;
}

bool vi_idle(const Vi *v) { return !v->count && !v->op && !v->wait && v->reg == REG_NONE && v->mode == MODE_NORMAL; }

static bool in(const char *set, int k) { return k > 0 && k < 127 && strchr(set, k); }

bool vi_hooked(const Vi *v) { return in("ftFT;,", v->via); }
bool vi_called(const Vi *v) { return in("/?nN*#", v->via); }
bool vi_marked(const Vi *v) { return in("'`", v->via); }

static int row_len(const Vi *v, int r) { return v->buf.row[r].len; }
static bool blank(int c) { return c == ' ' || c == '\t'; }

// normal mode never rests past the last character of a row. a selection may reach one further, onto the row's end
static void clamp(Vi *v) {
  int last = row_len(v, v->cur.r) - !v->vis;
  if (v->cur.c > last) v->cur.c = last;
  if (v->cur.c < 0) v->cur.c = 0;
}

int vi_finish(Vi *v, int ev) {
  if (v->mode == MODE_NORMAL) {
    if (!v->uhold) undo_close(v);
    else if (v->uopen && !v->uheld && (v->usaved_n || v->uforce)) v->uheld = true, v->uhold_cur = v->ucur; // u goes back to where the first change began
    mark_check(v);
  }
  if (ev & (EV_CHANGED | EV_YANKED | EV_MOVED)) v->held = false; // a move that keeps the column says so itself (go)
  vi_reset(v);
  return ev;
}

// q and a register: what is typed from now on is written down. q alone again stops it, and the register takes the
// keys, less that q (do_record). " records into 0
static int tape_start(Vi *v, int k) {
  if (k == ':' || k == '/' || k == '?') return v->gap = true, vi_finish(v, EV_BELL); // the command-line window
  bool ok = (k >= 'a' && k <= 'z') || (k >= 'A' && k <= 'Z') || (k >= '0' && k <= '9') || k == '"';
  if (!ok) return vi_finish(v, EV_BELL);
  v->taping = k == '"' ? 0 : reg_name(k);
  v->tape_up = k >= 'A' && k <= 'Z';
  v->tape_as = (char)k;
  v->tape_n = 0;
  v->tape_full = false;
  return vi_finish(v, EV_REEL);
}

static int tape_stop(Vi *v) {
  int i = v->taping;
  v->taping = -1;
  int n = v->tape_n - !v->norm_depth; // less the q that stopped it, when that was typed: one in :normal is not kept
  if (v->tape_full || !reg_tape(v, i, v->tape_up, v->tape, n < 0 ? 0 : n)) return v->full = FULL_REEL, vi_finish(v, EV_BELL);
  return vi_finish(v, EV_REEL);
}

static void tape(Vi *v, int k) {
  int n = k == K_BS ? 3 : k > 0 && k < 256 ? 1 : 0;
  if (v->tape_n + n > TAPE_MAX) {
    v->tape_full = true;
    return;
  }
  if (k == K_BS) memcpy(v->tape + v->tape_n, "\x80kb", 3);
  else if (n) v->tape[v->tape_n] = (uint8_t)k;
  v->tape_n += n;
}

// @: the last line typed after : is typed again, : to enter, count times over. a key that is no letter goes in
// after a ^V, as it went in. the line running now, if this is in it, will not become the last one (do_execreg)
static int play_line(Vi *v, int n) {
  v->played = ':';
  if (!v->cmd_last[0]) return v->ex_err = EXE_NOCMD, vi_finish(v, EV_BELL);
  v->cmd_new[0] = 0;
  const char *s = v->cmd_last;
  if (v->vis && !strncmp(s, "'<,'>", 5)) s += 5; // the selection's range goes in by itself
  int keys[2 * EXL_MAX + 2], len = 0;
  keys[len++] = ':';
  for (; *s; s++) {
    if ((unsigned char)*s < 32 || (unsigned char)*s > 126) keys[len++] = K_CTRL_V;
    keys[len++] = (unsigned char)*s;
  }
  keys[len++] = K_NL;
  if ((long)len * n > AHEAD_MAX - v->ahead_n) return v->full = FULL_PLAY, vi_finish(v, EV_BELL);
  while (n-- > 0)
    for (int j = len - 1; j >= 0; j--) v->ahead[v->ahead_n++] = (uint8_t)keys[j];
  return vi_finish(v, 0);
}

// @. : the last writing typed as keys, less its esc, count times over (do_execreg)
static int play_dot(Vi *v, int n) {
  v->played = '.';
  if (v->li_has <= 0) return v->gap |= v->li_has < 0, vi_finish(v, EV_BELL); // none yet (E29), or too long to keep
  if ((long)v->li_n * n > AHEAD_MAX - v->ahead_n) return v->full = FULL_PLAY, vi_finish(v, EV_BELL);
  while (n-- > 0)
    for (int j = v->li_n - 1; j >= 0; j--) v->ahead[v->ahead_n++] = v->li[j];
  return vi_finish(v, 0);
}

// @ and a register: its text is typed as keys, count times over, before anything typed after (do_execreg).
// @@ plays the last one played. _ plays nothing
static int play(Vi *v, int k) {
  int n = v->count ? v->count : 1;
  if (k == '@' && !v->played) return vi_finish(v, EV_BELL);
  if (k == '@') k = v->played;
  if (k == ':') return play_line(v, n);
  if (k == '.') return play_dot(v, n);
  if (k > 0 && k < 127 && strchr("=/*+", k)) return v->gap = true, vi_finish(v, EV_BELL); // an expression, the clipboard
  int i = k == '"' ? v->reg_last : reg_name(k);
  if (i == REG_HOLE) return v->played = k, vi_finish(v, 0);
  if (i < REG_QUOTE || k == K_NL) return vi_finish(v, EV_BELL); // a register that is none, or ": "/ from inside a register
  v->played = k;
  int keys[AHEAD_MAX];
  int len = reg_keys(v, i, keys, AHEAD_MAX);
  if (len == -1) return vi_finish(v, EV_BELL);
  if (len < 0 || (long)len * n > AHEAD_MAX - v->ahead_n) return v->full = FULL_PLAY, vi_finish(v, EV_BELL);
  while (n-- > 0)
    for (int j = len - 1; j >= 0; j--) v->ahead[v->ahead_n++] = (uint8_t)keys[j];
  return vi_finish(v, 0);
}

void vi_rec(Vi *v, int k) {
  if (v->rec.n < REC_MAX && k > 0 && k < 256) v->rec.key[v->rec.n++] = (uint8_t)k;
  else v->rec.ok = false; // too long to repeat
}

void vi_commit(Vi *v) {
  if (v->rec.ok) v->dot = v->rec;
  else v->dot.n = 0;
  v->dot_lost = !v->rec.ok;
}

static int pending(Vi *v, int k) {
  size_t n = strlen(v->show);
  if (n + 1 < sizeof v->show) {
    v->show[n] = (char)k;
    v->show[n + 1] = 0;
  }
  return EV_PENDING;
}

// the skill a command asks for. -1: no such command
static int skill(int cmd) {
  char tok[4] = {(char)cmd, 0, 0, 0};
  if (cmd >> 8 == 'g' || cmd >> 8 == '[' || cmd >> 8 == ']') tok[0] = (char)(cmd >> 8), tok[1] = (char)cmd;
  if (cmd == K_ENTER) tok[0] = '+'; // enter is +
  if (cmd == ' ') tok[0] = 'l';     // space is l, and backspace h, that run on over a row's end
  if (cmd == K_BS) tok[0] = 'h';
  if (cmd & CMD_OBJ) tok[0] = (char)(cmd >> 8), tok[1] = (char)cmd;
  if (cmd > 0 && cmd < 32 && cmd != K_ENTER) tok[0] = '^', tok[1] = (char)(cmd + '@'); // ^R ^V ^A ^X ^O ^I
  if (cmd == CMD_GCA || cmd == CMD_GCX) tok[0] = 'g', tok[1] = '^', tok[2] = (char)((cmd & 0xff) + '@');
  return key_skill(tok);
}

static bool holds(const Vi *v, int cmd) {
  int sk = skill(cmd);
  return sk >= 0 && (v->keys & (1ull << sk));
}

// 0 when the hero may use the command, else the event to return. -1: no such command
int vi_gate(Vi *v, int cmd) {
  int sk = skill(cmd);
  if (sk < 0) return -1;
  if (v->keys & (1ull << sk)) return v->used |= cmd == 'm' ? 0 : 1ull << sk, 0; // chalking a mark steers no stroke
  v->locked = sk;
  return vi_finish(v, EV_LOCKED);
}

static bool before(Pos a, Pos b) { return a.r < b.r || (a.r == b.r && a.c < b.c); }

// where a move would take the cursor, and how an operator should read it. op: the operator waiting, 0 none
static Mo motion(const Vi *v, int cmd, int n, bool counted, int op) {
  const Buf *b = &v->buf;
  Mo m = {v->cur, v->cur, MO_OK, W_SET, false, false, false, 0, false, {{{0}}, 0}, false, false};
  Pos *p = &m.to;
  bool big = cmd == 'W' || cmd == 'B' || cmd == 'E';
  int last = row_len(v, p->r) - 1;

  if (cmd & CMD_OBJ) {
    if (!obj_find(b, v->cur, cmd >> 8 & 0xff, cmd & 0xff, n, &m.from, &m.to, &m.incl, &m.line, NULL, &m.j)) m.res = MO_FAIL;
    return m;
  }
  switch (cmd) {
  case 'h':
    m.want = W_OK;
    if (!mot_left(b, p, n)) m.res = MO_SOFT;
    break;
  case 'l':
    m.want = W_OK;
    if (v->vis) { // a selection may step onto the row's end, and no further
      if (p->c > last) m.res = MO_SOFT;
      else p->c = p->c + n <= last ? p->c + n : last + 1;
    } else if (!op) {
      if (!mot_right(b, p, n)) m.res = MO_SOFT;
    } else if (p->c + n <= last) {
      p->c += n;
    } else { // an operator reaches through the last character
      p->c = last < 0 ? 0 : last;
      m.incl = last >= 0;
    }
    break;
  case ' ': // l that runs on to the next row ('whichwrap' s). an operator takes a row's last letter first (nv_right)
    m.want = W_OK;
    for (int k = n; k > 0; k--) {
      int len = row_len(v, p->r);
      if (v->vis ? p->c < len : p->c + 1 < len) {
        p->c++;
      } else if (p->r < b->n - 1) {
        if (op && !m.incl && len > 0) m.incl = true;
        else p->r++, p->c = 0, m.incl = false;
      } else {
        if (op && len > 0) m.incl = true;
        else if (!op && k == n) m.res = MO_SOFT;
        break;
      }
    }
    break;
  case K_BS: // h that runs back onto the end of the row above ('whichwrap' b). d and c take that row's end too (nv_left)
    m.want = W_OK;
    for (int k = n; k > 0; k--) {
      if (p->c > 0) {
        p->c--;
      } else if (p->r > 0) {
        int len = row_len(v, --p->r);
        p->c = len > 0 ? len - !v->vis : 0;
        if ((op == 'd' || op == 'c') && len > 0) p->c = len, m.keep = true;
      } else {
        if (!op && k == n) m.res = MO_SOFT;
        break;
      }
    }
    break;
  case 'j': case 'k':
    m.want = W_KEEP;
    m.line = true;
    if (!(cmd == 'j' ? mot_down(b, p, n) : mot_up(b, p, n))) m.res = MO_FAIL;
    else p->c = v->want;
    break;
  case 'w': case 'W':
    if (op == 'c' && buf_ch(b, *p) && !blank(buf_ch(b, *p))) { // cw on a word is ce: it leaves the blanks after it
      m.incl = true;
      if (!mot_end(b, p, n, big, true, false)) m.res = MO_SOFT;
    } else if (!mot_word(b, p, n, big, op)) {
      m.res = MO_SOFT;
    }
    break;
  case 'e': case 'E':
    m.incl = true;
    if (!mot_end(b, p, n, big, false, false)) m.res = MO_SOFT;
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
  case CMD_GUND: { // g_: the row's last thing, n - 1 rows down (nv_g_underscore_cmd)
    m.incl = true;
    if (n > 1 && !mot_down(b, p, n - 1)) {
      m.res = MO_FAIL, m.want = W_END; // vim aims at the row's end before it tries, and keeps that when it fails
      break;
    }
    const Line *l = &b->row[p->r];
    int c = l->len - 1;
    while (c > 0 && blank(l->c[c].ch)) c--;
    p->c = c > 0 ? c : 0;
    break;
  }
  case '$':
    m.want = W_END;
    m.incl = true;
    if (n > 1 && !mot_down(b, p, n - 1)) m.res = MO_FAIL;
    else p->c = row_len(v, p->r) > 0 ? row_len(v, p->r) - !v->vis : 0;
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
  case 'H': case 'M': case 'L': // the room is the window: its top row, its middle one, its bottom one (nv_scroll)
    m.line = true;
    m.odd = v->rolled; // nvim's window may stand lower by now: its rows are not the room's
    p->r = cmd == 'H' ? (n < b->n ? n - 1 : b->n - 1) : cmd == 'L' ? (n < b->n ? b->n - n : 0) : (b->n + 1) / 2 - 1;
    p->c = mot_first(b, p->r);
    break;
  case '+': case '-': case K_ENTER: case '_': // a row down or up, onto its first thing. _ goes one row fewer: _ alone stays
    m.line = true;
    if (cmd == '_' ? n > 1 && !mot_down(b, p, n - 1) : !(cmd == '-' ? mot_up(b, p, n) : mot_down(b, p, n))) m.res = MO_FAIL, m.want = W_KEEP;
    else p->c = mot_first(b, p->r);
    break;
  case '|': { // a column. it aims there even when the row falls short (nv_pipe)
    int end = row_len(v, p->r) - !v->vis;
    m.want = W_COL;
    m.col = n - 1;
    p->c = m.col < end ? m.col : end > 0 ? end : 0;
    break;
  }
  case CMD_GE: case CMD_GEE:
    m.incl = true;
    if (!mot_bend(b, p, n, cmd == CMD_GEE)) m.res = MO_FAIL;
    break;
  case 'G': case CMD_GG:
    m.line = true;
    p->r = counted ? n - 1 : cmd == 'G' ? b->n - 1 : 0;
    if (p->r > b->n - 1) p->r = b->n - 1;
    p->c = mot_first(b, p->r);
    break;
  case '{': case '}': // the held column is let go even when the move fails (nv_findpar)
    m.one = true;
    if (!mot_para(b, p, n, cmd == '}', 0, false, &m.incl)) m.res = MO_FAIL;
    break;
  case '[' << 8 | '[': case '[' << 8 | ']': case ']' << 8 | ']': case ']' << 8 | '[': { // sections: [[ ]] to a row that opens with {, [] ][ with } (nv_brackets)
    bool fwd = cmd >> 8 == ']';
    int what = cmd >> 8 == (cmd & 0xff) ? '{' : '}';
    int got = mot_para(b, p, n, fwd, what, op && fwd && what == '{', &m.incl); // vi's way: ]] after an operator stops at a } too
    if (!got) m.res = MO_FAIL;
    else if (!op) p->c = mot_first(b, p->r);
    m.odd = got < 0;
    break;
  }
  case '[' << 8 | '(': case '[' << 8 | '{': case ']' << 8 | ')': case ']' << 8 | '}': { // out to the bracket not yet closed (nv_bracket_block)
    m.want = W_OK;
    int find = cmd & 0xff, init = find == '(' ? ')' : find == '{' ? '}' : find == ')' ? '(' : '{';
    Pos at = *p;
    int k = 0;
    while (k < n && mot_pair(b, &at, init, find, cmd >> 8 == '[', true, false)) k++;
    if (!k) m.res = MO_FAIL;
    else *p = at; // a count past the last one there is stops at that one
    break;
  }
  case '(': case ')': // a cut of any size goes to "1 (nv_brace). left on a row's end, the move takes its last letter
    m.one = true;
    if (!mot_sent(b, p, n, cmd == ')')) m.res = MO_FAIL;
    else if (!v->vis && p->c > 0 && p->c >= row_len(v, p->r)) p->c--, m.incl = true;
    break;
  case '%':
    m.want = W_OK;
    m.incl = true; // N% too, though it takes rows: d^V reads it (nv_percent)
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
      m.one = true;
      if (!mot_match(b, p)) m.res = MO_FAIL;
    }
    break;
  case '\'': case '`': { // ' is the mark's row, ` the very place
    Spot s;
    if (!mark_get(v, v->mark_ch, &s)) {
      m.res = MO_FAIL;
      break;
    }
    int end = b->row[s.r].len - !v->vis;
    *p = (Pos){s.r, cmd == '`' ? (s.c > end ? (end < 0 ? 0 : end) : s.c) : mot_first(b, s.r)};
    m.line = cmd == '\'';
    m.one = !m.line;
    break;
  }
  case '/': case '?': case 'n': case 'N': case '*': case '#': { // * and # look from where their word begins
    int len;
    bool rows = false;
    m.one = true;
    int got = in("*#", cmd) && !find_ident(b, *p, &p->c, &len) ? 0 : find_go(v, p, n, cmd == 'N', in("nN", cmd), &rows);
    if (got <= 0) {
      m.res = MO_FAIL;
      m.odd = got < 0;
      *p = v->cur;
    }
    m.twice = got == 2;
    m.line = rows;          // /pat/+N goes by rows
    m.incl = v->off_end;    // and /pat/e takes the letter it lands on
    break;
  }
  }
  // w and e may stop past the end of a row. vim pulls the cursor back and takes that last character
  if (!v->vis && in("wWeE", cmd) && before(v->cur, *p) && p->c > 0 && p->c >= row_len(v, p->r)) {
    p->c--;
    m.incl = true;
  }
  return m;
}

bool vi_peek(Vi *v, int cmd, int n, bool counted, int ch, Pos *to) {
  char tok[3] = {(char)cmd, cmd == 'g' ? 'g' : 0, 0};
  int sk = key_skill(tok);
  if (sk < 0 || !(v->keys & (1ull << sk)) || (counted && !(v->keys & (1ull << SK_COUNT)))) return false;
  int find = v->find, find_ch = v->find_ch, dir = v->pat_dir, miss = v->miss;
  bool plast = v->plast, star = in("*#", cmd);
  char pat[sizeof v->pat];
  if (in("ftFT", cmd)) v->find = cmd, v->find_ch = ch;
  if (star) memcpy(pat, v->pat, sizeof pat);
  Mo m = {v->cur, v->cur, MO_FAIL, W_SET, false, false, false, 0, false, {{{0}}, 0}, false, false};
  if (!star || find_star(v, cmd, true)) m = motion(v, cmd == 'g' ? CMD_GG : cmd, n, counted, 0);
  if (star) memcpy(v->pat, pat, sizeof pat), v->plast = plast;
  v->find = find;
  v->find_ch = find_ch;
  v->pat_dir = dir;
  v->miss = miss;
  if (m.res != MO_OK) return false;
  int last = row_len(v, m.to.r) - 1;
  if (m.to.c > last) m.to.c = last;
  if (m.to.c < 0) m.to.c = 0;
  *to = m.to;
  return to->r != v->cur.r || to->c != v->cur.c;
}

static int go(Vi *v, int cmd, Mo m) {
  Pos from = v->cur;
  v->cur = m.to; // a move that fails partway (4b near the top) still leaves the cursor where it got to
  clamp(v);
  if (m.want == W_END) v->want = WANT_END;
  else if (m.want == W_COL) v->want = m.col;
  else if (m.want == W_SET || (m.want == W_OK && m.res == MO_OK)) v->want = v->cur.c;
  bool moved = from.r != v->cur.r || from.c != v->cur.c;
  int ev = (m.res == MO_OK ? 0 : EV_BELL) | (moved ? EV_MOVED : 0);
  ev = vi_finish(v, ev);
  v->held = !(m.want == W_SET || (m.want == W_OK && m.res == MO_OK));
  v->via = moved || (m.res == MO_OK && in("/?nN*#'`", cmd)) ? cmd : 0; // a search may find the very place it began at, and so may a mark
  return ev;
}

// d c y over what a move covered. after dv dV d^V the move is taken by the letter (an inclusive move goes
// exclusive and back, rows go by the letter), by rows, or as a block (do_pending_operator: motion_force)
static int operate(Vi *v, int op, Mo m) {
  if (v->force && !m.keep) { // the move's end is a real place now: in its row, not past it (coladvance). <BS> left it past on purpose
    int last = row_len(v, m.to.r) - 1;
    m.to.c = m.to.c > last ? (last < 0 ? 0 : last) : m.to.c;
  }
  if (v->force == 'V') m.line = true;
  if (v->force == 'v') m.incl = !m.line && !m.incl, m.line = false;
  if (v->force == K_CTRL_V) { // vim reads the column it aims for before the move has set it: only $ and | (and a $ before) set it at once
    int want = m.want == W_END ? WANT_END : m.want == W_COL ? m.col : v->want;
    v->force_one = m.one;
    // empty: an exclusive move whose block's two corners meet. aimed at the rows' ends, the far corner is past the
    // row's last character, so they meet only on an empty row (get_op_vcol)
    bool meet = m.from.r == m.to.r && (want == WANT_END ? !row_len(v, m.to.r) : m.from.c == m.to.c);
    Spot *z = &v->span[1];
    bool hole = v->reg == REG_HOLE;
    int ev = vis_forced(v, op, m.from, m.to, want, !m.incl && meet);
    if (op == 'y' && !hole && !m.incl && !(ev & EV_BELL)) { // an exclusive move, rows among them: '] one short of the far corner (op_yank)
      Pos p = mark_decl(&v->buf, (Pos){z->r, z->c});
      *z = (Spot){(int16_t)p.r, (int16_t)p.c};
    }
    return ev;
  }
  undo_open(v);
  int ev = op_run(v, op, (Range){m.from, m.to, m.incl, m.line, m.one, false, m.keep});
  if (op == 'c' && !(ev & EV_BELL)) return ev | ins_begin(v, 'c', 1);
  if (op != 'y' && !(ev & EV_BELL)) vi_commit(v);
  ev = vi_finish(v, ev);
  if (!(ev & EV_BELL)) v->held = false; // an operator that ran lets go of the column j and k aim for, even one that changed nothing (do_pending_operator)
  return ev;
}

// ". p P gp gP: the last writing typed again, after a (p) or i (P), count times over, then an esc (do_put). gp and
// gP then step past it with l, unless the cursor stands on its row's last letter, or on the last row and it is
// empty. vim saves for undo before the a moves, though no row: u puts the cursor back where it stood, and when
// nothing was written, below it. what follows makes one change with it
static int put_dot(Vi *v, int cmd, int n) {
  bool after = cmd == 'p' || cmd == CMD_GP;
  int len = row_len(v, v->cur.r);
  bool past = cmd >> 8 == 'g' && (len ? v->cur.c < len - 1 : v->cur.r < v->buf.n - 1);
  int ev = ins_again(v, after ? 'a' : 'i', n, false, past ? 'l' : 0);
  if (ev) return vi_finish(v, ev);
  if (after) {
    v->ucur = v->cur;
    undo_save(v, v->cur.r + 1, 0, -1); // u_save(lnum, lnum + 1): no row, below the cursor's
    v->uforce = true;
  }
  if (!v->uhold) v->uhold = true, v->uheld = false;
  return vi_finish(v, 0);
}

static int step(Vi *v, int k);

// . : the last change again. a count given here replaces the one it had, for good if the command runs
static int again(Vi *v, int n, bool counted) {
  if (!v->dot.n) return v->gap |= v->dot_lost, vi_finish(v, EV_BELL);
  Rec was = v->dot, d = was;
  if (counted && !d.vis) d.count = n; // over a selection, vim keeps the count it was first given
  if (d.reg >= 1 && d.reg < 9) d.reg++; // "1p then . walks back through the cuts
  vi_reset(v);
  v->count = d.count;
  v->reg = d.reg;
  v->reg_up = d.up;
  v->dot.n = 0; // set again by the command, if it gets as far as being a change
  if (d.vis) vis_redo(v, &d);
  if ((v->playing || v->norm_depth) && v->ahead_n && !d.vis && in("~pP", d.key[0])) v->wart = true; // nvim's . of these ends in a stray NUL whose beep drops the rest of a reel or a :normal (prep_redo_cmd). vim plays on, and so does this
  int ev = 0, lit = 0;
  for (int i = 0; i < d.n; i++) {
    if (d.ins && i == d.ins && v->mode != MODE_INSERT) break; // the command failed this time: its text is not typed
    bool writing = v->mode == MODE_INSERT;
    int got = step(v, d.key[i]);
    ev |= writing ? got & ~EV_BELL : got; // a key that fails while writing only beeps, as when typed: the . has not failed
    if (v->lit) lit = v->lit;
  }
  if (v->mode != MODE_NORMAL) ev |= step(v, K_ESC);
  v->lit = lit; // what it worked on was lit, whatever was typed after
  if (d.vis) v->vis_kind = d.vis;
  v->vis = 0;
  v->vis_redo = false;
  vi_finish(v, 0);
  bool took = v->dot.n != 0;
  int found = v->dot.count;
  Rec typed = v->dot;
  v->dot = took ? d : was; // the new count and register stay only when the command ran, like vim
  if (took && d.ins) { // and the text as typed this time: a backspace that found nothing to take is left out (ins_bs)
    memcpy(v->dot.key, typed.key, (size_t)typed.n);
    v->dot.n = typed.n;
  }
  if (took && !d.vis) v->dot.count = found; // and a J that found fewer rows than it was asked for keeps the number it found
  v->locked = -1;
  return ev & (EV_MOVED | EV_CHANGED | EV_BELL);
}

int vi_undo(Vi *v, int n, bool redo) {
  if (v->uopen) { // a register playing: what it has changed so far is one change, and u takes back only that (u_undo)
    if (v->uheld) v->ucur = v->uhold_cur;
    undo_close(v);
    v->uheld = false;
    if (v->ufresh) n = 1;
  }
  bool any = false, out = false; // out: asked for more than there was. it beeps, and a register playing stops (u_doit)
  while (n-- > 0 && !(out = !undo_step(v, redo))) any = true;
  if (out && !any) v->miss = redo ? MISS_REDO : MISS_BACK; // said only when none was taken back at all (u_doit)
  return (any ? EV_CHANGED | EV_MOVED : 0) | (out ? EV_BELL : 0);
}

// a number into text, at o. returns where it ends
static int put_num(char *s, int o, int x) {
  char d[8];
  int k = 0;
  do d[k++] = (char)('0' + x % 10); while (x /= 10);
  while (k) s[o++] = d[--k];
  s[o] = 0;
  return o;
}

// & is :s again on this row, as typed (nv_optrans), and a count makes it that many rows. g& is :%s//~/& (nv_g_cmd).
// neither is a change . repeats
static int amp(Vi *v, int cmd) {
  if (v->op && cmd == CMD_GAMP) v->wart = true; // vim's slip: the :s runs, and the operator then takes the jump it made, by the kind of the last move made
  if (v->op || (v->vis && cmd == '&')) return vi_finish(v, EV_BELL); // and a selection stays open (checkclearopq). g& runs under one
  int lock = vi_gate(v, cmd);
  if (lock) return lock > 0 ? lock : vi_finish(v, EV_BELL);
  char line[24] = "s";
  int n = v->count;
  if (cmd == CMD_GAMP) memcpy(line, "%s//~/&", 8);
  else if (n == 1) memcpy(line, ".s", 3);
  else if (n > 1) memcpy(line, ".,.+", 4), memcpy(line + put_num(line, 4, n - 1), "s", 2);
  vi_reset(v);
  // & types its :s as a line: typed by hand that is the last line typed, and @: plays it. and the line runs to its
  // end, so one a register played makes a line that waited the last one
  if (cmd == '&' && !v->playing && !v->norm_depth) memcpy(v->cmd_new, line, sizeof line);
  if (cmd == '&' && v->cmd_new[0]) memcpy(v->cmd_last, v->cmd_new, sizeof v->cmd_last), v->cmd_new[0] = 0;
  int ev = ex_do(v, line);
  if (v->vis) { // the row the light began in may be shorter now: past its end is its end
    if (v->vis_at.r >= v->buf.n) v->vis_at.r = v->buf.n - 1;
    if (v->vis_at.c > row_len(v, v->vis_at.r)) v->vis_at.c = row_len(v, v->vis_at.r);
  }
  return ev;
}

// a whole command has been read: k is its last key, cmd what it asks for
static int run(Vi *v, int k, int cmd) {
  int lock;
  int n = (v->opcount ? v->opcount : 1) * (v->count ? v->count : 1);
  if (n > 9999) n = 9999;
  bool counted = v->opcount || v->count;
  v->rec.count = counted ? n : 0;
  v->rec.reg = v->reg;
  v->rec.up = v->reg_up;

  if (cmd == '&' || cmd == CMD_GAMP) return amp(v, cmd);
  bool whole = cmd != CMD_GSTAR && cmd != CMD_GHASH; // g* g#: * and # with no \< \> about the word (nv_ident)
  if (!whole) cmd &= 0xff;
  if (cmd == CMD_GII) { // gI: i in the row's first cell. vim goes there before it sees an operator or a selection, and beeps at those
    if ((lock = vi_gate(v, cmd)) > 0) return lock;
    Pos was = v->cur;
    v->cur.c = 0;
    v->want = 0;
    int ev = was.c ? EV_MOVED : 0;
    if (v->op || v->vis) return vi_finish(v, ev | EV_BELL);
    undo_open(v);
    return ins_begin(v, 'i', n) | ev;
  }
  if (cmd == K_CTRL_O || cmd == K_TAB) { // ^O ^I (tab): back along the jump list, or on (nv_pcmark)
    if ((lock = vi_gate(v, cmd)) > 0) return lock;
    if (v->op || v->vis) return vi_finish(v, EV_BELL); // and a selection stays open (checkclearopq)
    if (v->jl_lost) return v->gap = true, vi_finish(v, EV_BELL);
    Spot to;
    Pos was = v->cur;
    if (!mark_jumplist(v, cmd == K_CTRL_O ? -n : n, &to) || to.r >= v->buf.n) return vi_finish(v, EV_BELL); // past the text's end: E19
    v->cur = (Pos){to.r, to.c};
    clamp(v);
    v->want = v->cur.c;
    return vi_finish(v, was.r != v->cur.r || was.c != v->cur.c ? EV_MOVED : 0);
  }
  if (cmd == CMD_GN || cmd == CMD_GNN) { // gn gN: the match lit, and an operator takes it as it takes a selection (current_search)
    if ((lock = vi_gate(v, cmd)) > 0) return lock;
    Pos was = v->cur, at = v->vis ? v->vis_at : v->cur;
    int got = find_gn(v, n, cmd == CMD_GN, &v->cur, &at);
    if (got <= 0) return v->gap |= got < 0, vi_finish(v, EV_BELL); // nothing moves, and a selection stays as it was
    v->vis = 'v';
    v->vis_at = at;
    if (!v->op) return vi_finish(v, (was.r != v->cur.r || was.c != v->cur.c ? EV_MOVED : 0));
    int op = v->op;
    v->op = 0;
    return vis_gn(v, op, was);
  }
  if ((v->reg == REG_COLON || v->reg == REG_SLASH || v->reg == REG_DOT) && (in("dcy", v->op) || (v->vis ? in("dxXDcsCSyYR", cmd) : !v->op && in("xXDCsSY", cmd))))
    return v->wart = true, vi_finish(v, EV_BELL); // ": "/ ". are read only. vim beeps, yet c writes on and a cut may move first (op_delete)
  if (!v->op && (v->vis || cmd == 'v' || cmd == 'V' || cmd == K_CTRL_V || cmd == CMD_GV)) { // a selection is open, or is asked for
    int ev = vis_key(v, cmd, k, n, counted);
    if (ev != VIS_MOVE) return ev;
  }

  if (cmd == K_CTRL_A || cmd == K_CTRL_X || cmd == CMD_GCA || cmd == CMD_GCX) { // ^A ^X (nv_addsub). g^A g^X want a selection
    if ((lock = vi_gate(v, cmd)) > 0) return lock;
    if (cmd >> 8 == 'g' || v->op) return vi_finish(v, cmd >> 8 == 'g' ? EV_BELL : 0); // after an operator it is quietly dropped (clearop)
    undo_open(v);
    int ev = num_add(v, cmd == K_CTRL_X, n);
    vi_commit(v); // . does it again even where there was no number: vim noted it for . first (prep_redo_cmd)
    return vi_finish(v, ev);
  }

  // the short forms: x X D C s are dl dh d$ c$ cl, S and Y are cc and yy
  int op = v->op;
  bool rows = op && ((k == op && cmd == k) || cmd == '_'); // dd is d_
  if (!op && in("xXDCsSY", cmd)) {
    if ((lock = vi_gate(v, cmd)) > 0) return lock;
    op = in("xXD", cmd) ? 'd' : cmd == 'Y' ? 'y' : 'c';
    rows = cmd == 'S' || cmd == 'Y';
    cmd = cmd == 'x' || cmd == 's' ? 'l' : cmd == 'X' ? 'h' : '$';
  }
  if (rows) { // dd cc yy: whole rows
    Mo m = {v->cur, v->cur, MO_OK, W_SET, false, true, false, 0, false, {{{0}}, 0}, false, false};
    if (n > 1 && !mot_down(&v->buf, &m.to, n - 1)) return vi_finish(v, EV_BELL);
    if (op != 'y') m.to.c = mot_first(&v->buf, m.to.r);
    else m.to.c = v->want < row_len(v, m.to.r) ? v->want : row_len(v, m.to.r) > 0 ? row_len(v, m.to.r) - 1 : 0; // y goes to the column j and k aim for, on its own row too (cursor_down): yv y^V read it
    // vim's slip: g~~ gu_ and the like first go to the column j and k aim for, then to the row's first thing. when
    // that is where the cursor stood already and no letter changed, vim takes the column it measured on the way
    // for the cursor's own, and j and k go on aiming there (coladvance in cursor_down, update_curswant)
    bool stale = n == 1 && !in("dcy<>", op) && !v->want_due && v->cur.c == m.to.c && v->want != v->cur.c && v->want < row_len(v, v->cur.r);
    int ev = operate(v, op, m);
    if (stale && !(ev & (EV_CHANGED | EV_BELL))) v->wart = true;
    return ev;
  }

  if (!op && (in("iaIAoOpPuU.J~R", cmd) || cmd == K_CTRL_R || cmd == CMD_GI || cmd == CMD_GJ || cmd == CMD_GP || cmd == CMD_GPP)) {
    if ((lock = vi_gate(v, cmd)) > 0) return lock;
    if (cmd == '.') return again(v, n, counted);
    if (cmd == CMD_GI) { // gi: i, from where writing last stopped. . repeats it as i
      Pos was = v->cur;
      if (v->stop.r >= 0) {
        v->cur.r = v->stop.r < v->buf.n ? v->stop.r : v->buf.n - 1;
        v->cur.c = v->stop.c < row_len(v, v->cur.r) ? v->stop.c : row_len(v, v->cur.r);
      }
      v->rec.n = 0;
      vi_rec(v, 'i');
      undo_open(v);
      return ins_begin(v, 'i', n) | (was.r != v->cur.r || was.c != v->cur.c ? EV_MOVED : 0);
    }
    if (cmd == 'U') { // the row U keeps back as it was, a change u takes back. a count means nothing to it
      undo_open(v);
      int ev = undo_line(v);
      if (ev & EV_BELL) v->miss = MISS_BACK;
      v->unrow = true;
      v->want = v->cur.c; // even when there is none: j and k aim at this column now (nv_Undo)
      v->held = false;    // and a :normal that goes on to another row reads it anew at that row's start
      return vi_finish(v, ev);
    }
    if (cmd == 'u' || cmd == K_CTRL_R) {
      int ev = vi_undo(v, n, cmd != 'u');
      v->want = v->cur.c; // even with nothing to take back, the column held for j and k is let go (nv_kundo). :u keeps it
      v->held = false;    // and a :normal that goes on to another row reads it anew at that row's start
      return vi_finish(v, ev);
    }
    undo_open(v);
    if (in("iaIAoOR", cmd)) return ins_begin(v, cmd, n);
    bool put = in("pP", cmd) || cmd == CMD_GP || cmd == CMD_GPP;
    if (put && v->reg == REG_DOT) return put_dot(v, cmd, n);
    int ev = cmd == 'J' || cmd == CMD_GJ ? op_join(v, counted ? n : 2, cmd == 'J') : cmd == '~' ? op_tilde(v, n) : op_put(v, cmd == 'P' || cmd == CMD_GPP, n, cmd >> 8 == 'g');
    if (!(ev & EV_BELL) || put) vi_commit(v);
    ev = vi_finish(v, ev);
    if (cmd == '~' && !(ev & EV_BELL)) v->held = false; // on a row's last thing, and no letter: nothing moved or changed, and the column is let go all the same (n_swapchar)
    return ev;
  }

  lock = vi_gate(v, cmd);
  if (lock < 0 && in("!=KQz\x02\x04\x05\x06\x15\x19", cmd)) v->gap = true; // vim's, left out: filters, ex mode, folds, the scrolls ^B ^D ^E ^F ^U ^Y
  // a count or an operator followed by something that is not a move is thrown away, like vim
  if (lock < 0 || in("xXDCsSYdcy<>iaIAoOpPuU.J~rmR\"vV", cmd) || cmd == K_CTRL_R || cmd == K_CTRL_V || cmd == CMD_GV || cmd == CMD_GJ || cmd == CMD_GP || cmd == CMD_GPP) return vi_finish(v, vi_idle(v) ? EV_NOKEY : EV_BELL);
  if (lock > 0) return lock;

  if (in("*#", cmd) && !find_star(v, cmd, whole)) return vi_finish(v, EV_BELL);
  if (in("nN", cmd) && find_pat(v)[0]) find_last(v); // n takes up :s's pattern when that was used last, for good
  Mo m = motion(v, cmd, n, counted, op);
  if (m.res == MO_FAIL && in("/?nN*#", cmd)) v->miss = !find_pat(v)[0] ? MISS_OLD : m.odd ? MISS_ODD : MISS_PAT;
  if (m.res != MO_FAIL && m.odd) v->wart = true;
  if (m.res != MO_FAIL && counted && in("'`", cmd)) v->rolled = true; // nvim's own: a count before a mark's jump brings back the window as it stood (nv_gomark, mark_view_restore). vim's is thrown away, and so is this one
  if (m.res == MO_FAIL && in("'`", cmd)) {
    Spot why;
    mark_get(v, v->mark_ch, &why);
    v->miss = why.r;
    v->miss_mark = v->mark_ch;
    v->miss_by = op ? 0 : cmd;
  }
  if (m.res != MO_FAIL && (in("G{}()%/?nN*#'`HML", cmd) || cmd == CMD_GG || cmd >> 8 == '[' || cmd >> 8 == ']')) mark_jump(v); // these are jumps: '' leads back
  if ((cmd & CMD_OBJ) && in("()b[]{}B<>", cmd & 0xff)) mark_jump(v); // and so is looking for a block, found or not (current_block)
  if (m.twice) mark_jump(v); // the mark '' leads back to is then this very place, whatever it was before (setpcmark, twice)
  mark_jumps(v, &m.j); // and each step of looking for a sentence
  if (!op || m.res == MO_FAIL) return go(v, cmd, m); // an operator whose move fails is dropped: only the move's own effect stays
  return operate(v, op, m);
}


bool vi_setmark(Vi *v, int k) {
  Spot here = {(int16_t)v->cur.r, (int16_t)v->cur.c};
  if (mark_index(k) >= 0) {
    v->mark[mark_index(k)] = here;
  } else if (k == '[' || k == ']') {
    v->span[k == ']'] = here;
  } else if (k == '<' || k == '>') { // an end of the last selection. a kind it never had is by the letter
    v->was[k == '>'] = here;
    if (!v->was_mode) v->was_mode = 'v';
  } else if (k == '\'' || k == '`') {
    mark_jump(v);
    v->pc_was = v->pc; // it holds even though the cursor has not moved
  } else {
    return false;
  }
  return true;
}

// : opens a line of ex (nv_colon). a count before it is that many rows from this one, as the range
static int colon(Vi *v) {
  if (v->op) return v->gap = true, vi_finish(v, EV_BELL); // : as the move an operator waits for
  if (v->vis) return vis_colon(v);
  int n = v->count;
  vi_reset(v);
  v->mode = MODE_SEARCH;
  v->line_dir = ':';
  v->line_typed = v->line_lit = v->line_over = false;
  v->line[0] = 0;
  if (n == 1) memcpy(v->line, ".", 2);
  else if (n > 1) memcpy(v->line, ".,.+", 4), put_num(v->line, 4, n - 1);
  return EV_PENDING;
}

static int normal(Vi *v, int k) {
  int lock, cmd = k;

  if (k == K_ESC || k == K_CTRL_C) {
    bool had = !vi_idle(v);
    if (v->vis && !v->wait) return vis_key(v, K_ESC, k, 1, false); // a key waiting for its second key is dropped. anything else: the selection closes
    return vi_finish(v, had || v->vis ? 0 : EV_NOKEY);
  }

  if (v->wait) { // the second key of f t F T g r " [ ] Z and of an object
    int first = v->wait;
    v->wait = 0;
    if (first == 'r' && k == K_NL) k = K_ENTER; // r and a line feed breaks the row, as r and enter
    if (first == 'q') return tape_start(v, k);
    if (first == '@') return play(v, k);
    if (first == '"') {
      if (k > 0 && k < 127 && strchr("%#=*+", k)) return v->gap = true, vi_finish(v, EV_BELL); // the file, an expression, the clipboard
      int r = reg_name(k);
      if (r == REG_BAD) return vi_finish(v, EV_BELL);
      v->reg = r;
      v->reg_up = k >= 'A' && k <= 'Z';
      return pending(v, k);
    }
    vi_rec(v, k);
    if (first == 'g') {
      if (k == 'i' && (v->op || v->vis)) return v->gap = true, vi_finish(v, EV_BELL); // vim reads gi there as an object, from where writing stopped
      if (!in(gkeys, k)) return v->gap |= in(gleft, k), vi_finish(v, EV_BELL);
      cmd = 'g' << 8 | k;
      if (in("~uU?", k)) { // g~ gu gU g?: operators that change the letters. over a selection they are ~ u U ?
        if (v->vis) {
          if (k != '?') cmd = k; // g? stays g?: a ? there is a search
        } else if (v->op) { // twice: whole rows. after another operator: nothing
          if (v->op != k) return vi_finish(v, EV_BELL);
          cmd = k;
        } else {
          if ((lock = vi_gate(v, cmd)) > 0) return lock;
          v->op = k;
          v->opcount = v->count;
          v->count = 0;
          return pending(v, k);
        }
      }
    } else if (first == 'r' && v->vis) {
      return vis_key(v, 'r', k, 1, false);
    } else if (first == 'r') {
      undo_open(v);
      int n = v->count ? v->count : 1;
      v->rec.count = v->count;
      v->rec.reg = REG_NONE;
      int ev = op_replace(v, k, n);
      if (!(ev & EV_BELL)) { // its letter, once, is the last writing too: an enter as insert mode typed it (set_last_insert)
        vi_commit(v);
        v->li[0] = k == K_ENTER ? K_NL : k, v->li_n = 1, v->li_has = 1;
      }
      ev = vi_finish(v, ev);
      if (!(ev & EV_BELL)) v->held = false; // a letter written over itself changes nothing, and the column j and k aim for is let go all the same (nv_replace)
      return ev;
    } else if (first == 'i' || first == 'a') {
      cmd = CMD_OBJ | first << 8 | k;
    } else if (first == 'Z') { // ZZ is :x and ZQ is :q! (nv_Zet): the host's to read. vim will not under a selection
      if (v->vis || (k != 'Z' && k != 'Q')) return vi_finish(v, EV_BELL);
      if (v->playing || v->norm_depth) return v->gap = true, vi_finish(v, EV_BELL); // vim would quit from inside a register
      strcpy(v->line, k == 'Z' ? "x" : "q!");
      return vi_finish(v, EV_HOST);
    } else if (first == '[' || first == ']') {
      if (!in(first == '[' ? "({[]" : ")}[]", k)) { // vim's other [ and ] commands, and nvim's own ([q [<space>): left out
        if (in("*/#mM'`fiIdDpPzcrsSqQlLtTaAbB \t\x04\x0c\x11\x14", k)) v->gap = true;
        return vi_finish(v, EV_BELL);
      }
      cmd = first << 8 | k;
    } else if (first == 'm') {
      if (!vi_setmark(v, k)) return v->miss = MISS_MARK_ODD, vi_finish(v, EV_BELL);
      return vi_finish(v, EV_MARKED);
    } else if (first == '\'' || first == '`') {
      v->mark_ch = k;
      cmd = first;
    } else {
      if (k < 32 || k > 126) return vi_finish(v, EV_BELL);
      v->find = first;
      v->find_ch = k;
      cmd = first;
    }
  } else {
    if (k == K_NL) k = cmd = 'j'; // a line feed is j (a register's rows end in one)
    if ((k >= '1' && k <= '9') || (k == '0' && v->count > 0)) {
      if (!(v->keys & (1ull << SK_COUNT))) {
        v->locked = SK_COUNT;
        return vi_finish(v, EV_LOCKED);
      }
      v->used |= 1ull << SK_COUNT;
      v->count = v->count * 10 + (k - '0');
      if (v->count > 9999) v->count = 9999;
      return pending(v, k);
    }
    if (k == '"' && !v->op) {
      if ((lock = vi_gate(v, k)) > 0) return lock;
      v->wait = k;
      return pending(v, k);
    }
    if (k == 'q' || k == '@') { // with a selection open too, which stays. not after an operator (checkclearop)
      if ((lock = vi_gate(v, k)) > 0) return lock;
      if (v->op) return vi_finish(v, EV_BELL);
      if (k == 'q' && v->playing) return vi_finish(v, 0); // a register playing cannot start or stop a recording
      if (k == 'q' && v->taping >= 0) return tape_stop(v);
      v->wait = k;
      return pending(v, k);
    }
    if (k == 'Z') { // after an operator vim drops both, and the next key is a command of its own
      if (v->op) return vi_finish(v, EV_BELL);
      v->wait = k;
      return pending(v, k);
    }
    if (k == '[' || k == ']') { // [( [[ and the rest: the second key says which (nv_brackets)
      v->wait = k;
      vi_rec(v, k);
      return pending(v, k);
    }
    bool obj = (v->op || v->vis) && (k == 'i' || k == 'a'); // an object's first key
    if (in("ftFTg'`", k) || (in("rm", k) && !v->op) || obj) {
      bool held = false; // g may be the start of anything held that begins with g
      for (const char *g = gkeys; k == 'g' && *g && !held; g++) held = holds(v, 'g' << 8 | *g);
      if (!obj && !held && (lock = vi_gate(v, k == 'g' ? CMD_GG : k)) > 0) return lock;
      v->wait = k;
      vi_rec(v, k);
      return pending(v, k);
    }
    if (v->op && (k == 'v' || k == 'V' || k == K_CTRL_V)) { // dv dV d^V. the last one typed wins, and a count typed before it multiplies
      if ((lock = vi_gate(v, k)) > 0) return lock;
      v->force = k;
      if (v->count) v->opcount = (v->opcount ? v->opcount : 1) * v->count > 9999 ? 9999 : (v->opcount ? v->opcount : 1) * v->count;
      v->count = 0;
      vi_rec(v, k);
      if (k == K_CTRL_V) pending(v, '^');
      return pending(v, k == K_CTRL_V ? 'V' : k);
    }
    if (in("dcy<>", k) && !v->op && !v->vis) {
      if ((lock = vi_gate(v, k)) > 0) return lock;
      v->op = k;
      v->opcount = v->count;
      v->count = 0;
      vi_rec(v, k);
      return pending(v, k);
    }
    if (k == ':') return colon(v);
    if (k == '?' && v->op == '?') return vi_rec(v, k), run(v, k, cmd); // g?? is g?g? (nv_search)
    if (k == '/' || k == '?') { // the rest of the command is a line of text
      if ((lock = vi_gate(v, k)) > 0) return lock;
      vi_rec(v, k);
      v->mode = MODE_SEARCH;
      v->line_dir = k;
      v->line[0] = 0;
      v->line_typed = v->line_lit = v->line_over = false;
      return EV_PENDING;
    }
    vi_rec(v, k);
  }
  return run(v, k, cmd);
}

// vim mb_get_class: 0 blank, 2 a word's letter, 1 anything else
static int line_class(int c) {
  if (c == ' ' || c == '\t' || !c) return 0;
  return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') || c == '_' ? 2 : 1;
}

// the line after / ? or :. enter runs a search as a move, so d/word and 3/word work like any other, and a line
// after : as ex (ex.c). ^V and a key: that key goes in as it is
static int line_key(Vi *v, int k) {
  size_t n = strlen(v->line);
  bool lit = v->line_lit;
  if (!v->playing && !v->norm_depth) v->line_typed = true;
  v->line_lit = false;
  if (!lit && k == K_ESC && (v->playing || v->norm_depth)) k = K_ENTER; // an esc not typed by hand runs the line
  if (lit) {
    if (k < 1 || k > 255) return EV_BELL;
  } else if (k == K_CTRL_V) {
    v->line_lit = true;
    return EV_PENDING;
  } else if (k == K_ESC || k == K_CTRL_C || (k == K_BS && !n)) {
    // a line after : dropped with something on it still waits to become the last line typed (ex_enter)
    if (v->line_dir == ':' && v->line_typed && n) memcpy(v->cmd_new, v->line, sizeof v->cmd_new);
    return vi_finish(v, 0);
  } else if (k == K_BS) {
    v->line[n - 1] = 0;
    return EV_PENDING;
  } else if (k == K_CTRL_U) { // all of it goes, and the line stays open
    v->line[0] = 0;
    v->line_over = false; // empty here and in vim alike
    return EV_PENDING;
  } else if (k == K_CTRL_W) { // the word before goes, with the blanks after it. on an empty line nothing happens
    if (n) {
      size_t p = n - 1;
      while (p > 0 && strchr(" \t\n\v\f\r", v->line[p])) p--;
      int kind = line_class(v->line[p]);
      while (p > 0 && line_class(v->line[p]) == kind) p--;
      if (line_class(v->line[p]) != kind) p++;
      v->line[p] = 0;
    }
    return EV_PENDING;
  } else if (k == K_ENTER) {
    // a key was dropped for lack of room: what stands is not what was typed, and vim's line has no end. none of it
    // runs, even cut back by hand: vim's would still hold the keys dropped here. ^U empties both, and begins anew
    if (v->line_over) return v->full = FULL_LINE, vi_finish(v, EV_BELL);
    v->mode = MODE_NORMAL;
    if (v->line_dir == ':') return ex_enter(v);
    for (const char *s = v->line; *s; s++) vi_rec(v, *s); // . types the line as it stood, not the slips on the way
    vi_rec(v, k);
    if (!find_set(v, v->line_dir, v->line)) {
      v->want = v->cur.c; // a search that cannot even begin still lets go of the column held for j and k
      return vi_finish(v, EV_BELL);
    }
    return run(v, k, v->line_dir);
  } else if (k < 32 || k > 126) {
    return EV_NOKEY;
  }
  if (n + 1 >= sizeof v->line) return v->line_over = true, EV_BELL;
  v->line[n] = (char)k;
  v->line[n + 1] = 0;
  return EV_PENDING;
}

static int step(Vi *v, int k) {
  v->ufresh = false;
  v->locked = -1;
  v->via = v->lit = 0;
  if (vi_idle(v)) v->held = true; // a stroke begins: vim has read the column by now (update_curswant), and only this stroke can set it anew
  if (k == K_NL && v->mode != MODE_NORMAL) k = K_ENTER; // writing, or on the search line, a line feed is enter
  int ev = v->mode == MODE_INSERT ? ins_key(v, k) : v->mode == MODE_SEARCH ? line_key(v, k) : normal(v, k);
  if (v->vis) v->vis_kind = v->vis;
  return ev;
}

// a key that failed drops what a register was about to type. an esc in normal mode only beeps (nv_esc), and so
// does a key that fails while writing (a backspace at the very start)
static bool failed(int ev, int k, bool writing) {
  return !writing && ((ev & (EV_BELL | EV_LOCKED)) || ((ev & EV_NOKEY) && k != K_ESC && k != K_CTRL_C));
}

// :normal (ex_normal, exec_normal_cmd). its keys wait in front of whatever else waits, and a failure drops only
// them (vim puts the rest aside). they are not typed by hand: q does not keep them. when they run out with a command
// half typed, it gets an esc, or ^C on a line, as vim's typeahead gives then. a selection stays open
int vi_norm(Vi *v, const char *keys) {
  int base = v->ahead_n, len = (int)strlen(keys), ev = 0;
  if (len > AHEAD_MAX - base) return v->full = FULL_PLAY, EV_BELL;
  for (int j = len - 1; j >= 0; j--) v->ahead[v->ahead_n++] = (uint8_t)keys[j];
  for (int n = 0; v->ahead_n > base; n++) {
    if (n == PLAY_MAX) { // it plays itself and never fails
      v->ahead_n = base;
      break;
    }
    int key = v->ahead[--v->ahead_n];
    bool writing = v->mode == MODE_INSERT;
    int last = step(v, key);
    ev |= last;
    if (failed(last, key, writing)) v->ahead_n = base;
  }
  for (int i = 0; i < 4 && (!vi_idle(v) || v->line_lit); i++) ev |= step(v, v->mode == MODE_SEARCH ? K_CTRL_C : K_ESC);
  return ev;
}

int vi_key(Vi *v, int k) {
  if (v->taping >= 0) tape(v, k);
  bool writing = v->mode == MODE_INSERT;
  int ev = step(v, k), last = ev;
  if (failed(ev, k, writing)) v->ahead_n = 0;
  if (!v->ahead_n) return ev;
  if (!v->uhold) v->uhold = true, v->uheld = false; // vim makes a new change for u only when it reads a key typed by hand (may_sync_undo). ".p began it already
  for (int n = 0; v->ahead_n; n++) {
    if (n == PLAY_MAX) { // it plays itself and never fails: vim would wait for ctrl-c
      v->ahead_n = 0;
      ev |= EV_BELL;
      break;
    }
    int key = v->ahead[--v->ahead_n];
    writing = v->mode == MODE_INSERT;
    v->playing = true;
    last = step(v, key);
    v->playing = false;
    ev |= last;
    if (failed(last, key, writing)) v->ahead_n = 0;
  }
  v->uhold = false;
  if (v->uheld) v->ucur = v->uhold_cur;
  if (v->mode == MODE_NORMAL) undo_close(v);
  // what the strokes did, a key held back among them, and whether the last left a command half made. a mark or a
  // key that is no key here, inside, is the reel's business
  return (ev & (EV_MOVED | EV_CHANGED | EV_BELL | EV_LOCKED | EV_YANKED)) | EV_REEL | (last & EV_PENDING);
}
