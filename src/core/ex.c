// the line after :, read as vim reads it (ex_docmd.c: do_one_cmd, parse_cmd_address, get_address, ex_operators,
// ex_copymove, ex_join, ex_put, ex_mark, ex_normal. ex_cmds.c: do_sub, ex_global, global_exe, do_move, ex_copy).
// kept: a range of rows (. $ % * N 'x /pat/ ?pat? \/ \? \& +N -N and , ; between), a range alone, which goes to its
// last row, and the commands that edit by the row: s & && ~ g v d y m t co j pu norm k mark p u red noh sort > <, with | between.
// a name vi does not know at all is the host's to read, when the line was typed by hand (EV_HOST).
// left out, refused out loud (vi.gap): ! a i c and the rest of vim's that change text, a range given backwards
// (vim asks whether to swap it), a pattern this engine does not read or finds too much to try (where vim's NFA engine
// gives up and its backtracking one takes over), a lone / in a range with a letter offset kept from a search, the c flag of :s,
// \n \t \b and \= in what :s writes, the registers * + # after :d :y :pu, and . % = after :pu.
#include "vi.h"
#include "cell.h"
#include <string.h>

enum { MAXL = 1 << 24 }; // no address was given (MAXLNUM)
enum { NORM_DEEP = 20 };  // :normal inside :normal, no deeper (vim's 'maxmapdepth' is 1000)
enum { W_SEARCH, W_SUBST, W_LAST }; // which pattern a command with none of its own takes (RE_SEARCH, RE_SUBST, RE_LAST)

enum { X_NONE, X_HOST, X_GAP, X_GOTO, X_S, X_AMP, X_TILDE, X_G, X_V, X_D, X_Y, X_M, X_T, X_J, X_PU, X_NORM, X_K, X_P, X_U, X_RED, X_NOH, X_SORT, X_SHIFT, X_N };

// what each takes (ex_cmds.lua): a range, !, a register, a count, p l # after, | and " after it, row 0, any text,
// the whole text when no range is given, text it must have
enum { F_RANGE = 1, F_BANG = 2, F_REG = 4, F_COUNT = 8, F_FLAGS = 16, F_BAR = 32, F_ZERO = 64, F_EXTRA = 128, F_ALL = 256, F_NEED = 512 };
static const uint16_t takes[X_N] = {
  [X_S] = F_RANGE | F_EXTRA, [X_AMP] = F_RANGE | F_EXTRA, [X_TILDE] = F_RANGE | F_EXTRA,
  [X_G] = F_RANGE | F_BANG | F_EXTRA | F_ALL, [X_V] = F_RANGE | F_EXTRA | F_ALL,
  [X_D] = F_RANGE | F_REG | F_COUNT | F_BAR, [X_Y] = F_RANGE | F_REG | F_COUNT | F_BAR,
  [X_M] = F_RANGE | F_EXTRA | F_BAR, [X_T] = F_RANGE | F_EXTRA | F_BAR,
  [X_J] = F_RANGE | F_BANG | F_COUNT | F_FLAGS | F_BAR, [X_PU] = F_RANGE | F_BANG | F_REG | F_BAR | F_ZERO,
  [X_NORM] = F_RANGE | F_BANG | F_EXTRA | F_NEED, [X_K] = F_RANGE | F_EXTRA | F_BAR, [X_P] = F_RANGE | F_COUNT | F_FLAGS | F_BAR,
  [X_U] = F_RANGE | F_BANG | F_COUNT | F_ZERO | F_BAR, [X_RED] = F_BAR, [X_NOH] = F_BAR,
  [X_SORT] = F_RANGE | F_BANG | F_EXTRA | F_ALL, [X_SHIFT] = F_RANGE | F_COUNT | F_FLAGS | F_BAR,
};

typedef struct { const char *name; uint8_t min, id; } Name;
static const Name names[] = {
  {"delete", 1, X_D}, {"yank", 1, X_Y}, {"move", 1, X_M}, {"mark", 2, X_K}, {"t", 1, X_T}, {"copy", 2, X_T},
  {"join", 1, X_J}, {"put", 2, X_PU}, {"print", 1, X_P}, {"Print", 1, X_P}, {"global", 1, X_G}, {"vglobal", 1, X_V},
  {"normal", 4, X_NORM}, {"substitute", 1, X_S}, {"undo", 1, X_U}, {"redo", 3, X_RED}, {"nohlsearch", 3, X_NOH}, {"sort", 3, X_SORT},
  // vim's, left out
  {"append", 1, X_GAP}, {"insert", 1, X_GAP}, {"change", 1, X_GAP}, {"left", 2, X_GAP}, {"right", 2, X_GAP},
  {"center", 2, X_GAP}, {"retab", 3, X_GAP}, {"number", 2, X_GAP}, {"list", 1, X_GAP}, {"z", 1, X_GAP},
};

typedef struct {
  int id, l1, l2, n; // the command, its rows counted from 1 as vim counts them, how many addresses were given
  bool bang, up;     // up: the register was named in capitals
  bool stray;        // text that looks like a range was left unread before the name: :s and :g read their own
                     // letter there (eap->cmd), and find none
  int reg;           // REG_NONE: none named
  int amount;        // :> :<, so many times: one more for each > or < after the first
  char *arg;
} Cmd;

const char *ex_why(int err) {
  switch (err) {
  case EXE_RANGE: return "no such rows here. a range runs from an earlier row to a later one. (vim: E16)";
  case EXE_PAT: return "nothing here is named that. (vim: E486)";
  case EXE_NOPAT: return "no name to look for yet: none was given, and none was looked for before. (vim: E35)";
  case EXE_NOSUB: return "nothing was swapped yet, so there is no swap to do again. :s/a/b/ first. (vim: E33)";
  case EXE_MARK: return "no spot is marked with that letter. ma marks the one you stand on. (vim: E20)";
  case EXE_NAME: return "no such command. :keys lists the ones you hold. (vim: E492)";
  case EXE_TRAIL: return "there is more on that line than the command takes. (vim: E488)";
  case EXE_ARG: return "that command wants something after it. (vim: E471)";
  case EXE_BANG: return "that command takes no ! after it. (vim: E477)";
  case EXE_NORANGE: return "that command takes no rows before it. (vim: E481)";
  case EXE_SELF: return "rows cannot be moved into the middle of themselves. (vim: E134)";
  case EXE_DEEP: return ":norm ran itself too many times over, and was stopped. (vim: E192)";
  case EXE_REG: return "that bottle is empty. a cut or a copy fills one: d, x or y. (vim: E353)";
  case EXE_NOCMD: return "no line was typed after : yet, so there is none to run again. (vim: E30)";
  case EXE_DELIM: return "a letter cannot fence a name. use / or another sign: :s/a/b/ (vim: E146)";
  case EXE_NESTED: return "a :g inside a :g takes no rows before it. (vim: E147)";
  case EXE_ZERO: return "that count must be 1 or more. (vim: E939)";
  case EXE_GLOBAL: return ":g wants a name to look for: :g/name/ and then a command. (vim: E148)";
  case EXE_SLASH: return "after a \\ in a range comes /, ? or &. (vim: E10)";
  case EXE_MARKARG: return "a mark is named by a letter, or by ' or `. (vim: E191)";
  case EXE_EMPTY: return "there are no rows here to work on. (vim: E749)";
  case EXE_INVARG: return "what follows that command is not something it takes. (vim: E474)";
  case EXE_BADARG: return "what follows that command is not something it takes. (vim: E475)";
  case EXE_NODELIM: return "the sign that ends the name is missing: /name/ (vim: E654)";
  }
  return "";
}

static bool digit(int c) { return c >= '0' && c <= '9'; }
static bool alpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static char *white(char *p) {
  while (*p == ' ' || *p == '\t') p++;
  return p;
}
static int digits(char **pp) {
  int n = 0;
  for (; digit(**pp); (*pp)++) n = n < MAXL / 10 ? n * 10 + **pp - '0' : MAXL;
  return n;
}

static int fail(Vi *v, int err) {
  v->ex_err = err;
  return EV_BELL;
}
static int gap(Vi *v) {
  v->gap = true;
  return EV_BELL;
}

// beginline: the cursor onto a row's first thing, and the column held for j and k let go. it is read anew by whatever
// reads it next: a :g that moves on after this leaves it where it stops, and until then the old one stands, which a
// :s with no pattern after a | still takes for a $
static void begin(Vi *v, int line) {
  v->cur.r = line - 1;
  v->cur.c = mot_first(&v->buf, v->cur.r);
  v->want_due = true;
}

// check_cursor: on a row that is there, not past its last letter (with a selection open: its end)
static void fit(Vi *v) {
  if (v->cur.r >= v->buf.n) v->cur.r = v->buf.n - 1;
  if (v->cur.r < 0) v->cur.r = 0;
  int last = v->buf.row[v->cur.r].len - !v->vis;
  if (v->cur.c > last) v->cur.c = last < 0 ? 0 : last;
}

// a row command is done. each ends by beginline, which lets go of the column j and k aim for and reads no new one:
// the one from before it stands until something reads it, whatever the strokes it shares with normal mode made of it
static int rows(Vi *v, int want, int ev) {
  if (v->want_due) v->want = want;
  return ev;
}

// a change made: if it is the first while keys play on, u will put the cursor back where it put the cursor for it
static void held(Vi *v) {
  if (v->uopen && !v->uheld && (v->usaved_n || v->uforce)) v->uheld = true, v->uhold_cur = v->ucur;
}

// a search pattern is kept as vim keeps it (save_re_pat): copied in, unless it came from that very place
static void keep(Vi *v, bool subst, const char *pat) {
  char *to = subst ? v->spat : v->pat;
  if (pat == to) return;
  memmove(to, pat, strlen(pat) + 1);
  v->plast = subst;
}

// the pattern a command with none of its own takes. NULL: there is none
static const char *last(const Vi *v, int which) {
  const char *p = which == W_SEARCH ? v->pat : which == W_SUBST ? v->spat : find_used(v);
  return p[0] ? p : NULL;
}

// every match of a pattern over the text
static bool map(const Buf *b, const char *pat, Hits *h) {
  for (int r = 0; r < b->n; r++) {
    int got = find_row(pat, &b->row[r], h->end[r]);
    if (got < 0) return false;
    h->any[r] = got;
  }
  return true;
}

// one search for an address, from a row (counted from 1; 0: before the first) the way do_search walks:
// forward from the row's end, backward from its start, round the end of the text
static bool seek_row(Vi *v, const char *pat, bool back, int line, int *found) {
  Hits h;
  if (!map(&v->buf, pat, &h)) return v->gap = true, false;
  const Buf *b = &v->buf;
  if (line > b->n) line = b->n;
  // from row 0, before the first: every row is looked at whole, the first one first (or, going back, the last)
  Pos p = line >= 1 ? (Pos){line - 1, back ? 0 : MAXL} : back ? (Pos){0, 0} : (Pos){b->n - 1, MAXL};
  if (!find_step(&v->buf, &h, &p, 1, back, true, false)) return v->ex_err = EXE_PAT, false;
  *found = p.r + 1;
  return true;
}

// a mark's row, counted from 1. false: it is not set, and vim says so (or this engine left it out)
static bool mark_row(Vi *v, int k, int *row) {
  Spot s;
  if (!mark_get(v, k, &s)) return s.r == MISS_MARK_ODD ? gap(v), false : (v->ex_err = EXE_MARK, false);
  *row = s.r + 1;
  return true;
}

typedef struct { Vi *v; int cl; bool moved; } Addr; // the cursor's row as the range moves it (; does), counted from 1

// one address (get_address). *out: the row it names, MAXL when none was given. look: only read past it, nothing done.
// false: it failed, and vi.ex_err says why (or nothing does, as vim says nothing for a lone ')
static bool address(Addr *x, char **pp, bool look, int *out) {
  Vi *v = x->v;
  char *p = white(*pp);
  int lnum = MAXL;
  do {
    if (*p == '.') {
      p++, lnum = x->cl;
    } else if (*p == '$') {
      p++, lnum = v->buf.n;
    } else if (*p == '\'') {
      if (!*++p) return false; // a lone ': vim says nothing, and does nothing
      if (!look && !mark_row(v, (unsigned char)*p, &lnum)) return false;
      p++;
    } else if (*p == '/' || *p == '?') {
      int c = *p++;
      char pat[PAT_MAX + 1];
      int k = find_scan(p, c, pat);
      if (look) {
        p += k < 0 ? (int)strlen(p) : k;
        if (*p == c) p++;
      } else {
        if (k < 0) return gap(v), false;
        bool fresh = *p != 0; // anything after the / at all: do_search reads the offset afresh, rows only here
        p += k;
        bool closed = *p == c;
        if (closed) p++;
        if (fresh) p = (char *)find_off(v, p, false);
        else if (v->off_end || (!v->off_line && v->off)) return gap(v), false; // a letter offset kept from a search: left out
        if (pat[0]) keep(v, false, pat); // do_search: the pattern and its way are kept before it is looked for
        else if (!find_pat(v)[0]) return v->ex_err = EXE_NOPAT, false;
        else {
          if (closed && !v->pat[0]) v->wart = true; // vim's slip with // and only :s's pattern held, as a search makes it
          find_last(v);
        }
        v->pat_dir = c;
        if (!seek_row(v, v->pat, c == '?', lnum != MAXL && lnum > 0 ? lnum : x->cl, &lnum)) return false;
        v->want_due = true; // do_search found it: the column held for j and k is let go, wherever the cursor is then
        if (v->off_line) lnum = lnum + v->off < 1 ? 1 : lnum + v->off > v->buf.n ? v->buf.n : lnum + v->off; // and its rows, kept for n
      }
    } else if (*p == '\\') { // \/ \? \&: the search or the :s pattern again, from here
      int c = *++p;
      if (!c || !strchr("/?&", c)) return v->ex_err = EXE_SLASH, false;
      p++;
      if (!look) {
        const char *pat = last(v, c == '&' ? W_SUBST : W_SEARCH);
        if (!pat) return v->ex_err = c == '&' ? EXE_NOSUB : EXE_NOPAT, false;
        keep(v, false, pat);
        if (!seek_row(v, v->pat, c == '?', lnum != MAXL ? lnum : x->cl, &lnum)) return false;
      }
    } else if (digit(*p)) {
      lnum = digits(&p);
    }
    for (;;) { // + - and bare numbers: that many rows on, or back
      p = white(p);
      if (*p != '-' && *p != '+' && !digit(*p)) break;
      if (lnum == MAXL) lnum = x->cl;
      int sign = digit(*p) ? '+' : *p++, n = digit(*p) ? digits(&p) : 1;
      lnum = sign == '-' ? lnum - n : lnum + n > MAXL ? MAXL - 1 : lnum + n;
    }
  } while (*p == '/' || *p == '?');
  *pp = p;
  *out = lnum;
  return true;
}

// the range before a command (parse_cmd_address)
static bool range(Addr *x, char **pp, bool look, Cmd *c) {
  Vi *v = x->v;
  char *p = *pp;
  int lnum = MAXL;
  c->l2 = x->cl;
  for (;;) {
    c->l1 = c->l2;
    c->l2 = x->cl;
    p = white(p);
    if (!address(x, &p, look, &lnum)) return false;
    if (lnum == MAXL) {
      if (*p == '%') p++, c->l1 = 1, c->l2 = v->buf.n, c->n++;
      else if (*p == '*') { // the rows of the last selection, as vim reads * when 'cpo' has no *
        p++;
        if (!look && (!mark_row(v, '<', &c->l1) || !mark_row(v, '>', &c->l2))) return false;
        c->n++;
      }
    } else {
      c->l2 = lnum;
    }
    c->n++;
    if (*p == ';') { // the cursor goes to that row before the next address is read
      if (!look) {
        x->cl = c->l2 > v->buf.n ? v->buf.n : c->l2;
        x->moved = true;
      }
    } else if (*p != ',') {
      break;
    }
    p++;
  }
  if (c->n == 1) {
    c->l1 = c->l2;
    if (lnum == MAXL) c->n = 0;
  }
  *pp = p;
  return true;
}

// past all that looks like a range: vim finds the name there, whatever the range itself reads up to (skip_range)
static char *skip_range(char *p) {
  while (*p && strchr(" \t0123456789.$%'/?-+,;\\", *p)) {
    if (*p == '\\') {
      if (!p[1] || !strchr("?/&", p[1])) break;
      p++;
    } else if (*p == '\'') {
      p++;
    } else if (*p == '/' || *p == '?') {
      int d = *p++;
      while (*p && *p != d)
        if (*p++ == '\\' && *p) p++;
    }
    if (*p) p++;
  }
  while (*p == ' ' || *p == '\t' || *p == ':') p++;
  return *p == '*' ? white(p + 1) : p; // one * passed over: the last selection's rows
}

// the command's name (find_ex_command). *pp: past it
static int name(char **pp, bool *print) {
  char *p = *pp, *e = p;
  if (p[0] == 'k' && p[1] != 'e') return *pp = p + 1, X_K; // k and its letter, with nothing between
  if (p[0] == 's' && (p[1] == 'g' || p[1] == 'I' || (p[1] == 'r' && p[2] != 'e'))) return *pp = p + 1, X_S; // :sg is :s g
  bool scip = p[0] == 's' && p[1] == 'c' && p[2] && p[3] == 'i' && p[4] == 'p'; // :scriptnames and the like are not :s
  if (p[0] == 's' && ((p[1] == 'c' && p[2] != 's' && p[2] != 'r' && !scip) || (p[1] == 'i' && p[2] != 'm' && p[2] != 'l' && p[2] != 'g')))
    return X_GAP; // :sc :si: :s that asks at each match, or does not mind case
  while (alpha(*e)) e++;
  if (e == p) {
    if (*p == '&' || *p == '~') return *pp = p + 1, *p == '&' ? X_AMP : X_TILDE;
    if (*p == '<' || *p == '>') return *pp = p + 1, X_SHIFT;
    return *p && strchr("!=@*#", *p) ? X_GAP : X_HOST;
  }
  int len = (int)(e - p);
  if (*p == 'd' && (e[-1] == 'l' || e[-1] == 'p')) { // :dl :dp: delete, and show the row after
    int i = 0;
    while (i < len && p[i] == "delete"[i]) i++;
    if (i == len - 1) len--, *print = true;
  }
  *pp = e;
  for (unsigned i = 0; i < sizeof names / sizeof *names; i++)
    if (len >= names[i].min && len <= (int)strlen(names[i].name) && !strncmp(p, names[i].name, (size_t)len)) return names[i].id;
  return X_HOST;
}

// | ends a command that takes no text of its own, " begins a remark, and a \ before either keeps it as it is.
// ^V before anything keeps that too, and goes. the blanks that end what is left go (separate_nextcmd)
static char *bar(char *arg) {
  char *p = arg, *next = NULL;
  for (; *p; p++) {
    if (*p == K_CTRL_V) {
      memmove(p, p + 1, strlen(p));
      if (!*p) break;
    } else if (*p == '"' || *p == '|') {
      if (p[-1] == '\\') { // arg follows the command's name, so there is always a p[-1]
        memmove(p - 1, p, strlen(p) + 1);
        p--;
        continue;
      }
      if (*p == '|') next = p + 1;
      *p = 0;
      break;
    }
  }
  // all but the first: a blank can stand there only if a ^V kept it, and then it is the command's to choke on (del_trailing_spaces)
  for (char *q = arg + strlen(arg); q - 1 > arg && (q[-1] == ' ' || q[-1] == '\t') && q[-2] != '\\' && q[-2] != K_CTRL_V; q--) q[-1] = 0;
  return next;
}

static int run_line(Vi *v, char *line, bool *cut);

// ---- the commands ----

// :d and :y take whole rows (ex_operators). :d is a jump, and the cursor goes to the first row's first thing first
static int cut(Vi *v, Cmd *c) {
  Pos keep_cur = v->cur;
  int keep_want = v->want, ev;
  v->reg = c->reg;
  v->reg_up = c->up;
  Range g = {(Pos){c->l1 - 1, 0}, (Pos){c->l2 - 1, 0}, false, true, false, false, false};
  if (c->id == X_Y) {
    ev = op_run(v, 'y', g);
    v->cur = keep_cur;
    v->want = keep_want;
  } else {
    mark_jump(v);
    begin(v, c->l1);
    Pos at = v->cur;
    undo_open(v);
    ev = op_run(v, 'd', g);
    v->ucur = at; // where vim's cursor stood when it saved for undo
    held(v);
  }
  v->reg = REG_NONE;
  v->reg_up = false;
  return ev & (EV_CHANGED | EV_YANKED | EV_BELL);
}

// :> :< (ex_operators): a jump, and the cursor to the first row's first thing, then the rows shift and the cursor
// stays on the last, where the shift left it. '[ is the first row's first column
static int shift(Vi *v, Cmd *c, bool left) {
  mark_jump(v);
  begin(v, c->l1);
  undo_open(v);
  int ev = op_shift(v, left, c->amount, c->l1 - 1, c->l2 - 1, (Pos){c->l1 - 1, 0}, NULL, false);
  // vim's cursor stands past the indent the shift left, and in a row of blanks alone that is past the row's end
  // until the line is over. '' is looked at before then: the jump went nowhere only if it began just there
  // (set_indent, checkpcmark)
  const Line *l = &v->buf.row[v->cur.r];
  int ind = 0;
  while (ind < l->len && l->c[ind].ch == ' ') ind++;
  if (!(ev & EV_BELL) && l->len && ind == l->len && v->pc_was.r >= 0) {
    if (v->pc.r == v->cur.r && v->pc.c == l->len) v->pc = v->pc_was;
    v->pc_was.r = -1;
  }
  held(v);
  return ev & (EV_CHANGED | EV_BELL);
}

// the rows of a move or a copy, held aside
static Line aside[BUF_ROWS];

// :m (do_move). vim puts copies below the target and then cuts the rows: the marks go as that makes them go
static int move(Vi *v, int l1, int l2, int dest) {
  Buf *b = &v->buf;
  int num = l2 - l1 + 1;
  if (dest >= l1 && dest < l2) return fail(v, EXE_SELF);
  if (dest == l1 - 1 || dest == l2) { // they stand there already
    v->cur.r = (dest >= l1 ? dest : dest + num) - 1;
    return 0;
  }
  int extra = dest < l1 ? num : 0, last = b->n + num; // the rows vim has once the copies are in
  undo_open(v);
  v->uforce = true; // a change for u even when the rows come round to where they were (:g/./m$ over two rows)
  undo_save(v, dest, 0, num);
  memcpy(aside, &b->row[l1 - 1], (size_t)num * sizeof(Line));
  if (dest > l2) memmove(&b->row[l1 - 1], &b->row[l2], (size_t)(dest - l2) * sizeof(Line));
  else memmove(&b->row[dest + num], &b->row[dest], (size_t)(l1 - 1 - dest) * sizeof(Line));
  int at = dest > l2 ? dest - num : dest;
  memcpy(&b->row[at], aside, (size_t)num * sizeof(Line));
  for (int i = 0; i < num; i++) b->row[at + i].hit = false; // new rows to vim: :g does not run on them
  mark_rows(v, l1 - 1, l2 - 1, last - l2, 0);
  if (dest >= l2) {
    mark_rows(v, l2, dest - 1, -num, 0);
    mark_span(v, (Pos){dest - num, 0}, (Pos){dest - 1, 0});
  } else {
    mark_rows(v, dest, l1 - 2, num, 0);
    mark_span(v, (Pos){dest, 0}, (Pos){dest + num - 1, 0});
  }
  mark_rows(v, last - num, last - 1, -(last - dest - extra), 0);
  undo_save(v, l1 + extra - 1, num, 0);
  v->cur.r = (dest >= l1 ? dest : dest + num) - 1;
  held(v);
  return EV_CHANGED;
}

// :t and :co (ex_copy): the rows again below the target, as plain text, as a register pours it
static int copy(Vi *v, int l1, int l2, int dest) {
  Buf *b = &v->buf;
  int num = l2 - l1 + 1;
  if (b->n + num > BUF_ROWS) return v->full = FULL_PAGE, EV_BELL;
  mark_span(v, (Pos){dest, 0}, (Pos){dest + num - 1, 0});
  undo_open(v);
  undo_save(v, dest, 0, num);
  memcpy(aside, &b->row[l1 - 1], (size_t)num * sizeof(Line));
  buf_ins_rows(b, dest, num);
  for (int i = 0; i < num; i++) {
    Line *l = &b->row[dest + i];
    l->len = aside[i].len;
    for (int k = 0; k < l->len; k++) l->c[k] = (Cell){aside[i].c[k].ch, 0, 0};
  }
  b->bare = false;
  mark_rows(v, dest, INT16_MAX, num, 0);
  v->cur.r = dest + num - 1;
  held(v);
  return EV_CHANGED;
}

static int copymove(Vi *v, Cmd *c) {
  Addr x = {v, v->cur.r + 1, false};
  char *p = c->arg;
  int dest;
  if (!address(&x, &p, false, &dest)) return EV_BELL;
  if (dest == MAXL || dest < 0 || dest > v->buf.n) return fail(v, EXE_RANGE);
  int ev = c->id == X_M ? move(v, c->l1, c->l2, dest) : copy(v, c->l1, c->l2, dest);
  if (!(ev & EV_BELL)) undo_forget_line(v), begin(v, v->cur.r + 1); // U has no row to put back, even when none moved (ex_copymove)
  return ev;
}

// :sort (ex_sort): vim saves the rows for u before it reads what follows, puts them in again in their new order
// below the last and cuts the old ones. marks stay on their rows, but for the rows u took out
static int sort(Vi *v, Cmd *c, char **next) {
  Buf *b = &v->buf;
  int r1 = c->l1 - 1, n = c->l2 - c->l1 + 1;
  if (n <= 1) return 0; // all the rest of the line too goes unread
  undo_open(v);
  v->uforce = true;
  undo_save(v, r1, n, -1);
  held(v);
  uint8_t to[BUF_ROWS];
  int kept = sort_order(v, r1, c->l2 - 1, c->bang, c->arg, next, to);
  if (kept == SORT_GAP) return gap(v);
  if (kept < 0) return fail(v, -kept);
  bool changed = kept < n;
  for (int i = 0; i < kept; i++) aside[i] = b->row[r1 + to[i]], changed |= to[i] != i;
  for (int i = 0; i < kept; i++) b->row[r1 + i] = aside[i], b->row[r1 + i].hit = false; // new rows to vim: :g does not run on them
  if (kept < n) {
    int gone = n - kept, r2 = c->l2 - 1;
    buf_del_rows(b, r1 + kept, gone);
    mark_rows(v, r2 - gone, r2, MARK_GONE, -gone); // one row more than went, as vim has it
  }
  begin(v, c->l1);
  return changed ? EV_CHANGED : 0;
}

static int join(Vi *v, Cmd *c) {
  int l2 = c->l2;
  v->cur.r = c->l1 - 1;
  if (c->l1 == l2) {
    if (c->n >= 2) return 0; // :2,2j does nothing
    if (l2 == v->buf.n) return EV_BELL;
    l2++;
  }
  undo_open(v);
  int ev = op_join(v, l2 - c->l1 + 1, !c->bang);
  held(v);
  if (!(ev & EV_BELL)) begin(v, v->cur.r + 1);
  return ev & (EV_CHANGED | EV_BELL);
}

// :pu: the register as whole rows below the row (above it, with !, or for row 0), the cursor on the last
static int put(Vi *v, Cmd *c) {
  int line = c->l2;
  bool above = c->bang;
  if (line == 0) line = 1, above = true;
  v->cur.r = line - 1;
  fit(v);
  v->reg = c->reg;
  v->reg_up = false;
  Reg g;
  static uint8_t text[REG_POOL];
  bool have = reg_read(v, &g, text);
  v->reg = REG_NONE;
  undo_open(v);
  Pos first, end;
  int ev = op_pour(v, have ? &g : NULL, text, above, 1, PUT_ROWS, &first, &end);
  held(v);
  if (!have) return fail(v, EXE_REG);
  if (!(ev & EV_BELL)) begin(v, end.r + 1);
  return ev & (EV_CHANGED | EV_BELL);
}

static int mark(Vi *v, Cmd *c) {
  char *a = c->arg;
  if (!*a) return fail(v, EXE_ARG);
  if (a[1]) return fail(v, EXE_TRAIL);
  Pos keep_cur = v->cur;
  v->cur = (Pos){c->l2 - 1, mot_first(&v->buf, c->l2 - 1)};
  bool ok = vi_setmark(v, (unsigned char)*a);
  v->cur = keep_cur;
  v->want_due = true; // it went to the row by beginline and came back: the column j and k aim for is let go all the same (ex_mark)
  if (!ok) return *a == '"' || digit(*a) ? gap(v) : fail(v, EXE_MARKARG);
  return 0;
}

// :normal: the keys run on each row of the range from its start, or once where the cursor is
static int normal(Vi *v, Cmd *c) {
  if (v->norm_depth >= NORM_DEEP) return v->gap = true, fail(v, EXE_DEEP);
  v->norm_depth++;
  int ev = 0;
  for (int line = c->l1, row = 0;; row++) {
    if (c->n) v->cur = (Pos){line++ - 1, 0}, fit(v);
    // the column j and k aim for is read anew at the row's start when the last stroke run on the row before set it
    // (ex_normal moves the cursor, and exec_normal's update_curswant reads the column from there). one that kept it,
    // j or k or $, leaves it be, and so does the first row: the column was read before the line was typed
    if (c->n && row && !v->held) v->want = 0;
    v->held = true;
    vi_want(v);
    ev |= vi_norm(v, c->arg);
    if (!c->n || line > c->l2) break;
    // nvim's slip: its . of ~ p P ends in a stray stroke (see again), and as a row's last that stroke reads the column
    // where the cursor stands. vim reads it at the next row's start, and so does this
    size_t len = strlen(c->arg);
    if (len && c->arg[len - 1] == '.' && v->dot.n && !v->dot.vis && strchr("~pP", v->dot.key[0])) v->wart = true;
  }
  v->norm_depth--;
  fit(v);
  v->held = true; // whatever the last stroke made of that column, vim reads it here, where the cursor stopped (update_topline_cursor)
  return ev & (EV_CHANGED | EV_YANKED | EV_LOCKED);
}

// the text :s writes for one match, cell by cell (vim_regsub, then do_sub's pass that takes the backslashes out).
// & and \0: what matched. \1 to \9: what that group took, nothing when it took nothing. \u \l: the next letter's
// case, \U \L: every letter's after, \e \E: no more. \r, or a ^M as it is, breaks the row: -1 in out.
// 1: done, into out[*n]. 0: left out (\n \t \b, or another key that is no letter). -1: too long
enum { OUT_MAX = 3 * BUF_COLS };
static int writes(const char *sub, const Line *l, const Groups *g, int *out, int *n) {
  int one = 0, all = 0, k = 0;
  for (const char *s = sub; *s;) {
    int c = (unsigned char)*s++, no = -1;
    if (c == '&') no = 0;
    else if (c == '\\' && *s) {
      if (digit(*s)) no = *s++ - '0';
      else if (strchr("uUlLeE", *s)) {
        int f = *s++;
        if (f == 'u' || f == 'l') one = f;
        else if (f == 'U' || f == 'L') all = f;
        else one = all = 0;
        continue;
      }
    }
    int from = 0, to = 1;
    if (no >= 0) from = g->m[no] < 0 ? 0 : g->m[no], to = g->m[no] < 0 ? 0 : g->e[no];
    else if (c == '\\' && *s) {
      c = (unsigned char)*s++;
      if (c == 'r') c = K_ENTER;
      else if (c == 'n' || c == 't' || c == 'b' || c < 32 || c > 126) return 0; // a ^@ ^I ^H or the like in the text
    } else if (c != K_ENTER && (c < 32 || c > 126)) {
      return 0;
    }
    for (int i = from; i < to; i++) {
      int ch = no >= 0 ? (unsigned char)l->c[i].ch : c, f = one ? one : all;
      if ((f == 'u' || f == 'U') && ch >= 'a' && ch <= 'z') ch -= 32;
      else if ((f == 'l' || f == 'L') && ch >= 'A' && ch <= 'Z') ch += 32;
      one = 0;
      if (k == OUT_MAX) return -1;
      out[k++] = ch == K_ENTER ? -1 : ch;
    }
  }
  *n = k;
  return 1;
}

// ~ in what :s writes is what the last :s wrote, as written then. \~ is a plain ~ (regtilde)
static bool tilde(Vi *v, const char *sub, char *out) {
  int o = 0, prev = (int)strlen(v->sub_prev);
  for (const char *p = sub; *p; p++) {
    if (*p == '~') {
      if (o + prev > EXL_MAX) return false;
      memcpy(out + o, v->sub_prev, (size_t)prev);
      o += prev;
      continue;
    }
    if (o + 2 > EXL_MAX) return false;
    if (*p == '\\' && p[1]) out[o++] = *p++;
    out[o++] = *p;
  }
  out[o] = 0;
  memcpy(v->sub_prev, out, (size_t)o + 1);
  return true;
}

// the matches :s takes on a row, into at (do_sub): each the first from where the last one ended. an empty one just
// where the last one ended counts for nothing: the looking goes on one letter further, and at the row's end it
// stops (vi's own way). returns how many. -1: too much to try
static int sub_matches(const Vi *v, const Line *l, Groups *at) {
  int ns = 0, matchcol = 0, prev = -1;
  for (Groups g;;) {
    int got = find_next(v->spat, v->sub_ic, l, matchcol, &g);
    if (got <= 0) return got < 0 ? -1 : ns;
    if (matchcol == prev && g.e[0] == matchcol) {
      if (matchcol >= l->len) break;
      matchcol++;
    } else {
      matchcol = prev = g.e[0];
      at[ns++] = g;
    }
    if (!v->sub_all || matchcol >= l->len) break;
  }
  return ns;
}

// :s & && ~ (do_sub)
static int sub(Vi *v, Cmd *c, char **next) {
  Buf *b = &v->buf;
  char *cmd = c->arg, pat[PAT_MAX + 1] = "", typed[EXL_MAX + 1], text[EXL_MAX + 1];
  int which = c->id == X_TILDE ? W_LAST : W_SUBST;
  bool endcol = false, own = false;
  if (c->id == X_S && !c->stray && *cmd && *cmd != ' ' && *cmd != '\t' && !strchr("0123456789cegriIp|\"", *cmd)) {
    if (alpha(*cmd)) return fail(v, EXE_DELIM);
    int delim;
    if (*cmd == '\\') {
      cmd++;
      if (!*cmd || !strchr("/?&", *cmd)) return fail(v, EXE_SLASH);
      if (*cmd != '&') which = W_SEARCH;
      delim = (unsigned char)*cmd++;
    } else {
      which = W_LAST;
      delim = (unsigned char)*cmd++;
      int k = find_scan(cmd, delim, pat);
      if (k < 0) return gap(v);
      cmd += k;
      if (*cmd == delim) cmd++;
      own = pat[0] != 0;
    }
    char *s = cmd;
    while (*cmd && *cmd != delim) cmd += cmd[0] == '\\' && cmd[1] ? 2 : 1;
    int len = (int)(cmd - s);
    if (*cmd) cmd++;
    memcpy(v->sub_old, s, (size_t)len);
    v->sub_old[len] = 0;
    v->sub_had = true;
  } else if (!v->sub_had) {
    return fail(v, EXE_NOSUB);
  } else {
    endcol = v->want == WANT_END;
  }
  memcpy(typed, v->sub_old, sizeof typed);
  if (*cmd == '&') { // the flags of the last :s, and more after them
    cmd++;
  } else {
    v->sub_all = v->sub_count = v->sub_ic = false;
    v->sub_err = true;
  }
  for (; *cmd; cmd++) {
    if (*cmd == 'g') v->sub_all = !v->sub_all;
    else if (*cmd == 'n') v->sub_count = true;
    else if (*cmd == 'e') v->sub_err = !v->sub_err;
    else if (*cmd == 'r') which = W_LAST;
    else if (*cmd == 'i' || *cmd == 'I') v->sub_ic = *cmd == 'i'; // the case of letters: not counted, counted
    else if (*cmd == 'c') return gap(v);              // ask at each match: left out
    else if (!strchr("p#l", *cmd)) break;             // show the row: nothing to show it on
  }
  cmd = white(cmd);
  int l1 = c->l1, l2 = c->l2;
  if (digit(*cmd)) { // a count: that many rows from the last one
    int n = digits(&cmd);
    if (n <= 0 && v->sub_err) return fail(v, EXE_ZERO);
    l1 = l2;
    l2 += n - 1;
    if (l2 > b->n) l2 = b->n;
  }
  cmd = white(cmd);
  if (*cmd && *cmd != '"') {
    if (*cmd != '|') return fail(v, EXE_TRAIL);
    *next = cmd + 1;
  }
  // the pattern (search_regcomp): its own, or the last one, which becomes :s's
  if (own) {
    keep(v, true, pat);
  } else {
    const char *p = last(v, which);
    if (!p) return fail(v, which == W_SUBST ? EXE_NOSUB : EXE_NOPAT);
    keep(v, true, p);
  }
  if (!find_read(v->spat)) return gap(v);
  if (typed[0] == '\\' && typed[1] == '=') return gap(v); // an expression
  if (!tilde(v, typed, text)) return v->full = FULL_ROW, EV_BELL;

  int dummy, chk = writes(text, &(Line){0}, &(Groups){{0}, {0}}, (int[OUT_MAX]){0}, &dummy);
  if (!chk) return gap(v);
  static Line orig;
  static int out[OUT_MAX];
  static Groups at[BUF_COLS + 1];
  for (int line = l1; line <= l2 && line <= b->n; line++) // a pattern too slow to try on any row: nothing is changed
    if (sub_matches(v, &b->row[line - 1], at) < 0) return gap(v);

  Pos was = v->cur;
  bool got = false, saved = false;
  int subs = 0, ev = 0;
  for (int line = l1; line <= l2 && line <= b->n; line++) {
    int r = line - 1;
    orig = b->row[r];
    int len = orig.len, ns = sub_matches(v, &orig, at);
    if (ns <= 0) continue;
    if (!got) mark_jump(v), got = true;
    subs += ns;
    v->cur.r = r;
    if (v->sub_count) continue;
    // what it will read: no row too long, and room for the rows \r makes, or the row is left as it is
    int rows = 1, width = 0, copied = 0;
    for (int i = 0; i < ns; i++) {
      int n;
      if (writes(text, &orig, &at[i], out, &n) < 0) return v->full = FULL_ROW, ev | EV_BELL;
      width += at[i].m[0] - copied;
      for (int k = 0; k < n; k++) {
        if (out[k] >= 0) width++;
        else if (width > BUF_COLS) return v->full = FULL_ROW, ev | EV_BELL;
        else rows++, width = 0;
      }
      copied = at[i].e[0];
    }
    if (width + len - copied > BUF_COLS || b->n + rows - 1 > BUF_ROWS) return v->full = b->n + rows - 1 > BUF_ROWS ? FULL_PAGE : FULL_ROW, ev | EV_BELL;
    Line now = {.hit = orig.hit};
    copied = 0;
    for (int i = 0; i < ns; i++) {
      int n, m = at[i].m[0];
      writes(text, &orig, &at[i], out, &n);
      memcpy(&now.c[now.len], &orig.c[copied], (size_t)(m - copied) * sizeof(Cell));
      now.len += m - copied;
      v->cur.c = 0;
      undo_open(v); // the first time: u brings the cursor back here, to this row's first column
      for (int k = 0; k < n; k++) {
        if (out[k] >= 0) {
          now.c[now.len++] = (Cell){(char)out[k], 0, 0}; // what :s writes is plain text, as a register pours it
          continue;
        }
        undo_save(v, r, 0, 1); // a break: what is written so far becomes a row of its own above (u_inssub)
        buf_ins_rows(b, r, 1);
        b->row[r] = now;
        b->row[r].hit = false;
        mark_rows(v, r + 1, INT16_MAX, 1, 0);
        now.len = 0;
        r++, l2++, v->cur.r++;
      }
      if (!saved) undo_save(v, v->cur.r, 1, -1), saved = true; // u_save_cursor
      copied = at[i].e[0];
    }
    memcpy(&now.c[now.len], &orig.c[copied], (size_t)(len - copied) * sizeof(Cell));
    now.len += len - copied;
    undo_save(v, r, 1, 1); // u_savesub
    b->row[r] = now;
    b->bare = false;
    ev |= EV_CHANGED;
    line = r + 1;
  }
  if (v->sub_count) v->cur = was;
  if (subs) {
    if (!v->sub_count) v->uforce = true; // a change even when it wrote what was there
    mark_span(v, (Pos){l1 - 1, 0}, (Pos){l2 - 1, 0});
    if (v->gbusy) v->gline = true;
    else if (!endcol) begin(v, v->cur.r + 1);
    else v->cur.c = b->row[v->cur.r].len > 0 ? b->row[v->cur.r].len - 1 : 0; // after $, :s again stays at the end (vi)
    held(v);
    return ev;
  }
  if (!v->gbusy && v->sub_err) return fail(v, EXE_PAT);
  return ev;
}

// :g :v :g! (ex_global, global_exe)
// vim gave an error message, which ends a :g (emsg counts global_busy up): a line's, or a search's or a mark's that failed
static bool erred(const Vi *v) { return v->ex_err || v->miss == MISS_PAT || v->miss == MISS_OLD || v->miss == MISS_WORD || v->miss == MISS_MARK; }

static int global(Vi *v, Cmd *c) {
  Buf *b = &v->buf;
  if (v->gbusy && (c->l1 != 1 || c->l2 != b->n)) return fail(v, EXE_NESTED);
  bool not = c->bang || (c->id == X_V && !c->stray), any = c->bang || !c->stray; // any: g or v was read
  char *cmd = c->arg, pat[PAT_MAX + 1] = "";
  int which = W_LAST;
  if (*cmd == '\\') {
    cmd++;
    if (!*cmd || !strchr("/?&", *cmd)) return fail(v, EXE_SLASH);
    which = *cmd == '&' ? W_SUBST : W_SEARCH;
    cmd++;
  } else if (!*cmd) {
    return fail(v, EXE_GLOBAL);
  } else if (alpha(*cmd)) {
    return fail(v, EXE_DELIM);
  } else {
    int delim = (unsigned char)*cmd++, k = find_scan(cmd, delim, pat);
    if (k < 0) return gap(v);
    cmd += k;
    if (*cmd == delim) cmd++;
  }
  // the pattern becomes both the search pattern and :s's (RE_BOTH)
  const char *use = pat[0] ? pat : last(v, which);
  if (!use) return fail(v, EXE_NOPAT);
  char held_pat[PAT_MAX + 1];
  memcpy(held_pat, use, strlen(use) + 1);
  keep(v, false, use);
  keep(v, true, use == v->spat ? v->spat : v->pat);
  if (!find_read(held_pat)) return gap(v);
  uint8_t end[BUF_COLS + 1];
  if (v->gbusy) { // inside another :g: this row only
    int r = v->cur.r, got = any ? find_row(held_pat, &b->row[r], end) : 0;
    if (got < 0) return gap(v);
    if (any && got != not) {
      v->cur = (Pos){r, 0};
      return run_line(v, *cmd ? cmd : (char[]){"p"}, NULL);
    }
    return 0;
  }
  int done = 0;
  for (int r = c->l1 - 1; r < c->l2 && any; r++) {
    int got = find_row(held_pat, &b->row[r], end);
    if (got < 0) { // too slow to try: no row is marked
      for (int k = c->l1 - 1; k < r; k++) b->row[k].hit = false;
      return gap(v);
    }
    done += b->row[r].hit = got != not;
  }
  if (!done) return 0; // vim says so, and it is no error
  mark_jump(v);
  v->gline = false;
  v->gbusy = true;
  int ev = 0, was = v->ex_err, miss = v->miss;
  v->ex_err = v->miss = 0;
  for (;;) {
    int r = 0;
    while (r < b->n && !b->row[r].hit) r++;
    if (r == b->n) break;
    b->row[r].hit = false;
    v->cur = (Pos){r, 0};
    char line[EXL_MAX + 1];
    memcpy(line, *cmd ? cmd : "p", strlen(*cmd ? cmd : "p") + 1);
    ev |= run_line(v, line, NULL);
    if (erred(v)) break; // an error stops it
  }
  if (!v->miss) v->miss = miss;
  v->gbusy = false;
  for (int r = 0; r < b->n; r++) b->row[r].hit = false;
  if (v->gline) begin(v, v->cur.r + 1);
  else fit(v);
  if (!v->ex_err) v->ex_err = was;
  return ev;
}

// one command of a line. *next: the one after a |, NULL none. look: only find out what the first one is, into *id
static int one(Vi *v, char *p, char **next, int *id) {
  *next = NULL;
  while (*p == ' ' || *p == '\t' || *p == ':') p++;
  if (!*p || *p == '"') return id ? (*id = X_NONE, 0) : 0;
  Addr x = {v, v->cur.r + 1, false};
  Cmd c = {.reg = REG_NONE};
  bool print = false;
  char *named = skip_range(p); // the name is read past all that looks like a range, so what the range stops short of is passed over
  bool ranged = range(&x, &p, id != NULL, &c);
  if (x.moved) v->cur.r = x.cl < 1 ? 0 : x.cl - 1, fit(v); // a ; has moved the cursor by then, whatever comes of the range after it
  if (!ranged) {
    if (id) *id = X_GOTO;
    return v->ex_err || v->gap ? EV_BELL : 0;
  }
  while (*p == ' ' || *p == '\t' || *p == ':') p++;
  int k = X_GOTO;
  if (*p && *p != '"' && *p != '|') c.stray = p != named, p = named, k = *p ? name(&p, &print) : X_NONE;
  if (id) return *id = k == X_NONE ? X_HOST : k, 0;
  if (k == X_NONE) return fail(v, EXE_NAME); // a range that runs into nothing
  c.id = k;
  Buf *b = &v->buf;
  if (k == X_GOTO) { // a range alone: its last row. before a |: shown, which goes there too
    if (*p == '|') {
      *next = p + 1;
      if (c.l1 < 0 || c.l2 < 0 || c.l1 > c.l2 || c.l2 > b->n) return fail(v, EXE_RANGE);
      if (b->bare) return fail(v, EXE_EMPTY); // as :p: nothing to show, so no jump and nothing after the |
      mark_jump(v);
      begin(v, c.l2 < 1 ? 1 : c.l2);
      return 0;
    }
    if (!c.n) return 0;
    if (c.l2 > b->n) c.l2 = b->n;
    if (c.l2 < 0) return fail(v, EXE_RANGE);
    begin(v, c.l2 < 1 ? 1 : c.l2);
    return 0;
  }
  if (k == X_HOST && (v->playing || v->norm_depth)) return fail(v, EXE_NAME);
  if (k == X_HOST) { // typed by hand: the host reads it, from its name on (the range has done what it does)
    memmove(v->line, named, strlen(named) + 1);
    return EV_HOST;
  }
  if (k == X_GAP) return gap(v);
  int t = takes[k];
  if (*p == '!' && k != X_S) c.bang = true, p++;
  if (c.bang && !(t & F_BANG)) return fail(v, EXE_BANG);
  if (!(t & F_RANGE) && c.n > 0) return fail(v, EXE_NORANGE);
  if (t & F_RANGE) {
    if (!v->gbusy && c.l1 > c.l2) return gap(v); // vim asks whether to swap them
    if (c.l1 < 0 || c.l2 < 0 || c.l1 > c.l2 || c.l2 > b->n) return fail(v, EXE_RANGE);
  }
  if (!(t & F_ZERO)) {
    if (c.l1 == 0) c.l1 = 1;
    if (c.l2 == 0) c.l2 = 1;
  }
  c.arg = white(p);
  if (k == X_SHIFT) // the blanks after the name may stand before the next > or <, not between those that follow
    for (c.amount = 1; *c.arg == *named; c.arg++) c.amount++;
  c.arg = white(c.arg);
  if (t & F_BAR) *next = bar(c.arg);
  if ((t & F_ALL) && !c.n) c.l1 = 1, c.l2 = b->n;
  if ((t & F_REG) && *c.arg && !((t & F_COUNT) && digit(*c.arg))) { // a register
    int r = (unsigned char)*c.arg;
    if (alpha(r) || digit(r) || r == '"' || r == '-' || r == '_' || (k == X_PU && (r == ':' || r == '/'))) {
      c.reg = reg_name(r);
      c.up = r >= 'A' && r <= 'Z';
      c.arg = white(c.arg + 1);
    } else if (strchr("*+#", r) || (k == X_PU && strchr(".%=", r))) {
      return gap(v); // the clipboard, the other file, and what vim reads out of the last writing, the file and the rest
    }
  }
  if ((t & F_COUNT) && digit(*c.arg)) { // a count: that many rows from the last one
    int n = digits(&c.arg);
    c.arg = white(c.arg);
    if (n <= 0 && !(t & F_ZERO)) return fail(v, EXE_ZERO);
    if (k == X_U) return gap(v); // :u N goes to a change by its number
    c.l1 = c.l2;
    c.l2 = c.l2 + n - 1 > b->n ? b->n : c.l2 + n - 1;
    c.n++;
  }
  if (t & F_FLAGS)
    while (*c.arg && strchr("lp#", *c.arg)) c.arg = white(c.arg + 1);
  if (!(t & F_EXTRA) && *c.arg && *c.arg != '"' && !(*c.arg == '|' && (t & F_BAR))) return fail(v, EXE_TRAIL); // a | or " kept by a \ ends it all the same
  if ((t & F_NEED) && !*c.arg) return fail(v, EXE_ARG);
  int want = v->want;
  switch (k) {
  case X_S: case X_AMP: case X_TILDE: return sub(v, &c, next);
  case X_G: case X_V: return global(v, &c);
  case X_NORM: return normal(v, &c);
  case X_K: return mark(v, &c);
  case X_D: case X_Y: return rows(v, want, cut(v, &c));
  case X_M: case X_T: return rows(v, want, copymove(v, &c));
  case X_J: return rows(v, want, join(v, &c));
  case X_PU: return rows(v, want, put(v, &c));
  case X_SORT: return rows(v, want, sort(v, &c, next));
  case X_SHIFT: return rows(v, want, shift(v, &c, *named == '<'));
  case X_P:
    if (b->bare) return fail(v, EXE_EMPTY);
    mark_jump(v);
    begin(v, c.l2);
    return 0;
  case X_U: case X_RED:
    if (k == X_U && (c.bang || c.n)) return gap(v); // :u! forgets, :u N goes to a change by its number
    return vi_undo(v, 1, k == X_RED) & (EV_CHANGED | EV_BELL);
  }
  return 0; // :noh: nothing is lit to put out
}

// a whole line, its commands one after another. after an error the rest is passed over (do_cmdline). cut: there was
// a rest. vim finds the | only once a command's range is read, so an error in the range leaves none
static int run_line(Vi *v, char *line, bool *cut) {
  int ev = 0, was = v->ex_err;
  v->ex_err = 0;
  for (char *p = line, *next; p; p = next) {
    ev |= one(v, p, &next, NULL);
    if (!v->ex_err) continue;
    if (cut) *cut = next && *next;
    break;
  }
  if (!v->ex_err) v->ex_err = was;
  return ev;
}

static int line_do(Vi *v, const char *src, bool *cut) {
  char line[EXL_MAX + 1];
  size_t n = strlen(src);
  memcpy(line, src, n + 1);
  bool hold = v->uhold;
  Pos from = v->cur;
  if (!hold) v->uhold = true, v->uheld = false; // one change for u, however many the line makes (no u_sync)
  int ev = run_line(v, line, cut);
  if (!hold) {
    v->uhold = false;
    if (v->uheld) v->ucur = v->uhold_cur;
    undo_close(v);
  }
  if (v->mode == MODE_NORMAL) fit(v);
  if (from.r != v->cur.r || from.c != v->cur.c) ev |= EV_MOVED;
  bool kept = v->held && !v->want_due; // a line lets go of the column j and k aim for only where one of its commands does: :y and a :normal of j keep it
  vi_want(v);
  ev = vi_finish(v, ev);
  v->held = kept;
  return ev;
}

int ex_do(Vi *v, const char *src) { return line_do(v, src, NULL); }

int ex_enter(Vi *v) {
  char line[EXL_MAX + 1], look[EXL_MAX + 1], *next;
  memcpy(line, v->line, sizeof line); // a :normal in it may type lines of its own over v->line
  memcpy(look, line, sizeof look);
  bool keep = v->line_typed && line[0];
  int id, ev, lock;
  bool cut = false;
  one(v, look, &next, &id);
  if (keep) memcpy(v->cmd_new, line, sizeof line);
  if (id == X_NONE) ev = vi_finish(v, 0);
  else if (id != X_HOST && (lock = vi_gate(v, ':')) > 0) ev = lock; // the host's own words need no crown
  else ev = line_do(v, line, &cut);
  // after it has run, so @: in it plays the one before. and only when it ran to its last command: a line an error
  // cut short is not the last line typed, and @: plays the one before still (do_cmdline keeps it at the end).
  // but it waits: the next line that runs to its end makes it the last one, an empty line too, and one a
  // register or a :normal typed. so does a line dropped with esc, which waits the same way (line_key)
  if (v->cmd_new[0] && !cut) {
    memcpy(v->cmd_last, v->cmd_new, sizeof v->cmd_last);
    v->cmd_new[0] = 0;
  }
  return ev;
}
