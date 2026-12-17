// search: / ? n N * #. where a match may land is vim's (search.c: searchit, do_search. normal.c: nv_ident),
// and so is how a pattern reads (regexp.c: peekchr, nfa_reg down to nfa_regatom, skip_anyof. search.c:
// skip_regexp), for the part of it this engine knows: plain text, \ before a sign, . * \+ \= \? \{n,m} \{-n,m},
// \( \) \%( \) \| and \1 to \9, ^ and $ where vim reads them so, \< \>, [abc] [a-z] [^x], \s \d \w \a \l \u
// and their capitals, \zs \ze, \c \C \m. the rest (\v \@ \& \n, offsets after a closing / and so on) is refused out
// loud as MISS_ODD, never misread, and so is a pattern that is too much to try (vim's NFA engine gives up on it
// too, and its backtracking engine, which reads some patterns otherwise, takes over).
// what a pattern matches is what vim's NFA engine matches: see run.
// one row at a time: no match runs over a row's end. the search wraps, and case counts unless \c says not.
#include "vi.h"
#include <string.h>

enum { ODD = -2, MAG = 256 };                    // MAG: a sign that means more than itself (vim's Magic())
enum { PROG_MAX = 256, NODE_MAX = 2 * PAT_MAX }; // the longest program a pattern becomes, and the most parts it is read into
static const char meta[] = "%&()*+.123456789<=>?@ACDFHIKLMOPSUVWXZ[_acdfhiklmnopsuvwxz{|~"; // after a \ these change what they mean

static bool blank(int c) { return c == ' ' || c == '\t'; }
static bool digit(int c) { return c >= '0' && c <= '9'; }
static bool lower(int c) { return c >= 'a' && c <= 'z'; }
static bool upper(int c) { return c >= 'A' && c <= 'Z'; }
static bool kw(int c) { return digit(c) || lower(c) || upper(c) || c == '_'; } // 'iskeyword' as vim ships it

static void add(uint8_t *set, int c) {
  if (c > 0 && c < 128) set[c >> 3] |= (uint8_t)(1 << (c & 7));
}
static bool has(const uint8_t *set, int c) { return c > 0 && c < 128 && (set[c >> 3] >> (c & 7) & 1); }

// \s \d \w \a \l \u, and in capitals all but those. false: c names no class this engine knows
static bool class(uint8_t *set, int c) {
  int low = c | 32;
  if (!(lower(c) || upper(c)) || !strchr("sdwalu", low)) return false;
  for (int x = 1; x < 128; x++) {
    bool in = low == 's' ? blank(x) : low == 'd' ? digit(x) : low == 'w' ? kw(x) : low == 'l' ? lower(x) : low == 'u' ? upper(x) : lower(x) || upper(x);
    if (in == (c == low)) add(set, x);
  }
  return true;
}

// from just past a [ to its ], or to the end of the pattern when nothing closes it (vim: skip_anyof)
static int set_end(const char *p, int i) {
  if (p[i] == '^') i++;
  if (p[i] == ']' || p[i] == '-') i++;
  while (p[i] && p[i] != ']') {
    if (p[i] == '-') {
      if (p[++i] && p[i] != ']') i++;
    } else if (p[i] == '\\' && p[i + 1] && strchr("]^-\\nrtebdoxuU", p[i + 1])) {
      i += 2;
    } else {
      if (p[i] == '[' && p[i + 1] && strchr(":=.", p[i + 1])) return ODD; // [:alpha:] and its kin
      i++;
    }
  }
  return i;
}

// read the set that begins just past a [ (vim: regatom), leaving a ^ that turns it inside out to *not.
// returns where its ] is, ODD when it holds something not read here
static int set_read(const char *p, int i, uint8_t *set, bool *not) {
  int start = -1; // the last single character, for a range to begin at
  if ((*not = p[i] == '^')) i++;
  if (p[i] == ']' || p[i] == '-') add(set, start = p[i++]);
  while (p[i] && p[i] != ']') {
    if (p[i] == '-') {
      i++;
      if (p[i] == ']' || !p[i] || start < 0) { // no range to make: a plain -
        add(set, start = '-');
        continue;
      }
      int end = p[i++];
      if (end == '\\' || end == '[' || end < start) return ODD;
      while (start < end) add(set, ++start);
      start = -1;
    } else if (p[i] == '\\' && p[i + 1] && strchr("]^-\\", p[i + 1])) {
      add(set, start = p[i + 1]);
      i += 2;
    } else if ((p[i] == '\\' && p[i + 1] && strchr("nrtebdoxuU", p[i + 1])) || (p[i] == '[' && p[i + 1] && strchr(":=.", p[i + 1]))) {
      return ODD;
    } else {
      add(set, start = p[i++]);
    }
  }
  return i;
}

// a pattern is read into parts (vim: regexp.c, nfa_reg down to nfa_regatom), then the parts become a program
enum { N_SET, N_BOL, N_EOL, N_BOW, N_EOW, N_REF, N_CAT, N_ALT, N_GROUP, N_MULTI, N_ZS, N_ZE };
typedef struct {
  uint8_t kind, no;      // no: the group a \( opens (0: \%( keeps none), or the one \1 to \9 names
  bool fold, not, lazy;  // fold: letters match in either case under \c. not: [^ ]. lazy: \{-
  int16_t kid, next;     // the first part inside this one, and the part after it
  int16_t least, most;   // how many times a multi takes its part. most -1: no end to it
  uint8_t set[16];
} Node;

// the reader keeps what vim's lexer keeps (peekchr, skipchr): whether a ^ or a * means more than itself
// hangs on what came just before it
typedef struct {
  const char *p;
  int i, cur, prev, prevprev; // cur: the sign looked at, -1 when none is yet
  bool at_start, prev_at_start, slash;
  Node node[NODE_MAX];
  int n, groups;
  bool closed[GROUPS], fold, cased, refs, zend; // cased: \C
} Rx;

static int peek(Rx *x) {
  if (x->cur >= 0) return x->cur;
  const char *s = x->p + x->i;
  int c = x->cur = (unsigned char)s[0];
  if (c == '.' || c == '[' || c == '~') {
    x->cur = MAG | c;
  } else if (c == '*') { // a star that leads, or follows a leading ^, \( \| or \&, is a plain star
    if (!x->at_start && !(x->prev_at_start && x->prev == (MAG | '^')) && (x->slash || (x->prev != (MAG | '(') && x->prev != (MAG | '&') && x->prev != (MAG | '|')))) x->cur = MAG | c;
  } else if (c == '^') { // first, or after \( \%( \| \&
    if (x->at_start || x->prev == (MAG | '(') || x->prev == (MAG | '|') || x->prev == (MAG | '&') || x->prev == (MAG | 'n') || (x->prev == '(' && x->prevprev == (MAG | '%')))
      x->cur = MAG | c, x->at_start = true, x->prev_at_start = false;
  } else if (c == '$') { // last, or before \| \) \&
    const char *t = s + 1;
    while (t[0] == '\\' && t[1] && strchr("cCmMvVZ", t[1])) t += 2;
    if (!t[0] || (t[0] == '\\' && t[1] && strchr("|&)n", t[1]))) x->cur = MAG | c;
  } else if (c == '\\' && s[1]) {
    int n = (unsigned char)s[1];
    if (strchr(meta, n)) { // the sign after it, with what it means turned round
      x->prev_at_start = x->at_start;
      x->at_start = false;
      x->i++, x->slash = true, x->cur = -1;
      int t = peek(x);
      x->i--, x->slash = false;
      x->cur = t ^ MAG;
    } else {
      x->cur = n == 'r' ? '\r' : n == 't' ? '\t' : n == 'e' ? 27 : n == 'b' ? '\b' : n;
    }
  }
  return x->cur;
}

static void skip(Rx *x) {
  int len = x->p[x->i] == '\\';
  if (x->p[x->i + len]) len++;
  x->i += len;
  x->prev_at_start = x->at_start;
  x->at_start = false;
  x->prevprev = x->prev;
  x->prev = x->cur;
  x->cur = -1;
}

static int get(Rx *x) {
  int c = peek(x);
  skip(x);
  return c;
}

static int part(Rx *x, int kind) {
  if (x->n == NODE_MAX) return -1;
  Node *n = &x->node[x->n];
  memset(n, 0, sizeof *n);
  n->kind = (uint8_t)kind;
  n->kid = n->next = -1;
  return x->n++;
}

static bool multi(int c) { return c == (MAG | '*') || c == (MAG | '+') || c == (MAG | '=') || c == (MAG | '?') || c == (MAG | '{') || c == (MAG | '@'); }

// \{n,m} \{-n,m} \{n} \{n,} \{,m} \{}, and \} may close it (read_limits). false: vim's error
static bool limits(Rx *x, int *least, int *most, bool *lazy) {
  const char *s = x->p;
  int i = x->i, lo = 0, hi = 0;
  if ((*lazy = s[i] == '-')) i++;
  int first = i;
  while (digit(s[i]) && lo < 1000) lo = lo * 10 + s[i++] - '0';
  if (s[i] == ',') {
    hi = -1;
    if (digit(s[++i]))
      for (hi = 0; digit(s[i]) && hi < 1000;) hi = hi * 10 + s[i++] - '0';
  } else {
    hi = digit(s[first]) ? lo : -1;
  }
  if (digit(s[i])) return false; // a count too big to unroll
  if (s[i] == '\\') i++;
  if (s[i] != '}') return false;
  if (hi >= 0 && lo > hi) *least = hi, *most = lo;
  else *least = lo, *most = hi;
  x->i = i + 1;
  x->cur = -1, x->prevprev = x->prev, x->prev = '}', x->prev_at_start = x->at_start = false;
  return true;
}

static int reg(Rx *x, int paren);

static int atom(Rx *x) {
  int c = get(x), k = -1;
  if (c == (MAG | '^') || c == (MAG | '$') || c == (MAG | '<') || c == (MAG | '>'))
    return part(x, c == (MAG | '^') ? N_BOL : c == (MAG | '$') ? N_EOL : c == (MAG | '<') ? N_BOW : N_EOW);
  if (c == (MAG | '(')) return reg(x, 1);
  if (c == (MAG | '%')) return (get(x) & ~MAG) == '(' ? reg(x, 2) : -1; // \%( holds a group it keeps no note of
  if (c == (MAG | 'z')) { // \zs \ze: the match begins, or ends, here. no multi may follow (vim's E888)
    int z = get(x);
    if ((z != 's' && z != 'e') || multi(peek(x))) return -1;
    x->zend |= z == 'e';
    return part(x, z == 's' ? N_ZS : N_ZE);
  }
  if (c > (MAG | '0') && c <= (MAG | '9')) { // \1: what that group took, once it has closed
    if (!x->closed[c & 15] || (k = part(x, N_REF)) < 0) return -1;
    x->node[k].no = (uint8_t)(c & 15);
    x->refs = true;
    return k;
  }
  if (!c || (k = part(x, N_SET)) < 0) return -1;
  Node *n = &x->node[k];
  if (c == (MAG | '.')) {
    memset(n->set, 0xff, sizeof n->set);
  } else if (c == (MAG | '[')) {
    int e = set_end(x->p, x->i);
    if (e == ODD) return -1;
    if (!x->p[e]) {
      add(n->set, '['), n->fold = true; // nothing closes it: a plain [
    } else {
      if (set_read(x->p, x->i, n->set, &n->not) != e) return -1;
      n->fold = true;
      x->i = e + 1;
    }
  } else if (c & MAG) {
    if (!class(n->set, c & 0xff)) return -1; // \n \z \%x \~ \@ and the like: left out
  } else {
    add(n->set, c), n->fold = true;
  }
  return k;
}

static int piece(Rx *x) {
  int a = atom(x), op = a < 0 ? 0 : peek(x), least = 0, most = -1, k;
  bool lazy = false;
  if (a < 0 || !multi(op)) return a;
  skip(x);
  if (op == (MAG | '+')) least = 1;
  else if (op == (MAG | '=') || op == (MAG | '?')) most = 1;
  else if (op == (MAG | '@') || (op == (MAG | '{') && !limits(x, &least, &most, &lazy))) return -1;
  if (multi(peek(x))) return -1; // a multi after a multi: vim's error
  if ((k = part(x, N_MULTI)) < 0) return -1;
  x->node[k] = (Node){.kind = N_MULTI, .lazy = lazy, .kid = (int16_t)a, .next = -1, .least = (int16_t)least, .most = (int16_t)most};
  return k;
}

// parts one after another, to a \| \& \) or the end. \c \C \m between them
static int concat(Rx *x) {
  int cat = part(x, N_CAT), last = -1;
  for (int c = peek(x); cat >= 0 && c && c != (MAG | '|') && c != (MAG | '&') && c != (MAG | ')'); c = peek(x)) {
    if (c == (MAG | 'c') || c == (MAG | 'C') || c == (MAG | 'm')) {
      x->fold |= c == (MAG | 'c');
      x->cased |= c == (MAG | 'C');
      bool as = x->prev_at_start;
      int pr = x->prev, pp = x->prevprev;
      skip(x);
      x->at_start = as, x->prev = pr, x->prevprev = pp; // skipchr_keepstart
      continue;
    }
    int k = piece(x);
    if (k < 0) return -1;
    *(last < 0 ? &x->node[cat].kid : &x->node[last].next) = (int16_t)k;
    last = k;
  }
  return cat;
}

// branches split by \|, in \( \) (paren 1), \%( \) (paren 2), or the whole pattern (0)
static int reg(Rx *x, int paren) {
  int no = 0, alt = part(x, N_ALT), last = -1, k;
  if (paren == 1 && (no = ++x->groups) >= GROUPS) return -1;
  if (alt < 0) return -1;
  for (;;) {
    if ((k = concat(x)) < 0 || peek(x) == (MAG | '&')) return -1;
    *(last < 0 ? &x->node[alt].kid : &x->node[last].next) = (int16_t)k;
    last = k;
    if (peek(x) != (MAG | '|')) break;
    skip(x);
  }
  if (paren ? get(x) != (MAG | ')') : peek(x) != 0) return -1; // a \( left open, or a \) that closes nothing
  if (!paren || (k = part(x, N_GROUP)) < 0) return paren ? -1 : alt;
  x->closed[no] = true;
  x->node[k].no = (uint8_t)no;
  x->node[k].kid = (int16_t)alt;
  return k;
}

// the program is the graph vim's NFA engine builds from the same parts (post2nfa), run the way that engine runs it
// (nfa_regmatch, addstate, addstate_here), for vim takes it before its backtracking engine: threads in a list kept
// in the order of their priority, one state taken once per list, and a zero-width test such as ^ or \< passed in
// place, which may leave a thread of lower priority standing where one of higher would have been.
// SPLIT goes to x first, then y. OPEN and CLOSE set where a group begins and ends (OPEN 0: \%(, which keeps none).
// REF is \1 to \9, and SKIP walks over the rest of what it took. ZS and ZE are \zs and \ze: the match begins, or
// ends, here (an OPEN and a CLOSE of group 0). SPLIT JMP CLOSE ZE are passed through, never listed
enum { I_SET, I_BOL, I_EOL, I_BOW, I_EOW, I_REF, I_SKIP, I_OPEN, I_CLOSE, I_SPLIT, I_JMP, I_MATCH, I_ZS, I_ZE };
typedef struct { uint8_t op, no; int16_t x, y; uint8_t set[16]; } Ins;
typedef struct { Ins in[PROG_MAX]; int n; bool refs, fold, zend; } Prog; // fold: \c, so \1 takes its text in either case. zend: a \ze

static int emit(Prog *g, int op) {
  if (g->n == PROG_MAX) return -1;
  g->in[g->n] = (Ins){.op = (uint8_t)op};
  return g->n++;
}

// a part taken at most once (QUEST) or over and over (STAR), with the first try to take it, or lazily to not
static bool gen(const Rx *x, Prog *g, int k);
static bool maybe(const Rx *x, Prog *g, const Node *n, bool star) {
  int s = emit(g, I_SPLIT);
  if (s < 0 || !gen(x, g, n->kid)) return false;
  if (star) {
    int j = emit(g, I_JMP);
    if (j < 0) return false;
    g->in[j].x = (int16_t)(s - j);
  }
  int out = g->n - s;
  g->in[s].x = (int16_t)(n->lazy ? out : 1);
  g->in[s].y = (int16_t)(n->lazy ? 1 : out);
  return true;
}

static bool gen(const Rx *x, Prog *g, int k) {
  const Node *n = &x->node[k];
  int at;
  switch (n->kind) {
  case N_CAT:
    for (int c = n->kid; c >= 0; c = x->node[c].next)
      if (!gen(x, g, c)) return false;
    return true;
  case N_ALT: { // SPLIT to each but the last, and a JMP past the rest after it. the JMPs are chained through x till the end is known
    int chain = -1;
    for (int c = n->kid; c >= 0; c = x->node[c].next) {
      if (x->node[c].next < 0) {
        if (!gen(x, g, c)) return false;
        break;
      }
      int s = emit(g, I_SPLIT), j;
      if (s < 0 || !gen(x, g, c) || (j = emit(g, I_JMP)) < 0) return false;
      g->in[s].x = 1, g->in[s].y = (int16_t)(g->n - s);
      g->in[j].x = (int16_t)chain, chain = j;
    }
    for (int j = chain, up; j >= 0; j = up) up = g->in[j].x, g->in[j].x = (int16_t)(g->n - j);
    return true;
  }
  case N_GROUP:
    if ((at = emit(g, I_OPEN)) < 0) return false;
    g->in[at].no = n->no;
    if (!gen(x, g, n->kid)) return false;
    if (!n->no) return true; // \%( closes on nothing (NCLOSE is passed through)
    if ((at = emit(g, I_CLOSE)) < 0) return false;
    g->in[at].no = n->no;
    return true;
  case N_MULTI: // as vim's NFA engine unrolls it: the least times, then each more one a QUEST, or a STAR for no end
    for (int i = 0; n->most < 0 || i < n->most; i++) {
      if (i < n->least) {
        if (!gen(x, g, n->kid)) return false;
      } else if (!maybe(x, g, n, n->most < 0)) {
        return false;
      } else if (n->most < 0) {
        break;
      }
    }
    return true;
  case N_REF:
    if ((at = emit(g, I_REF)) < 0 || emit(g, I_SKIP) < 0) return false;
    g->in[at].no = n->no;
    return true;
  case N_ZS: case N_ZE:
    return emit(g, n->kind == N_ZS ? I_ZS : I_ZE) >= 0;
  default:
    if ((at = emit(g, n->kind == N_SET ? I_SET : I_BOL + n->kind - N_BOL)) < 0) return false;
    Ins *in = &g->in[at];
    if (n->kind != N_SET) return true;
    memcpy(in->set, n->set, sizeof in->set);
    for (int c = 'a'; c <= 'z' && n->fold && x->fold; c++) // \c: a letter in either case
      if (has(in->set, c) || has(in->set, c - 32)) add(in->set, c), add(in->set, c - 32);
    for (int b = 0; b < 16 && n->not; b++) in->set[b] ^= 0xff;
    return true;
  }
}

// read a pattern into a program. false: it holds something this engine does not read, or vim would call it an error
// ic: the i flag of :s, under which letters match in either case unless the pattern holds \C (a \c wins over both)
static bool compile(const char *p, Prog *g, bool ic) {
  static Rx x;
  memset(&x, 0, sizeof x);
  x.p = p, x.cur = x.prev = x.prevprev = -1, x.at_start = true;
  int root = reg(&x, 0);
  x.fold |= ic && !x.cased;
  g->n = 0, g->refs = x.refs, g->fold = x.fold, g->zend = x.zend;
  return root >= 0 && gen(&x, g, root) && emit(g, I_CLOSE) >= 0 && emit(g, I_MATCH) >= 0; // CLOSE 0: where the whole match ends
}

static bool holds(int op, const Line *l, int c) {
  int here = c < l->len ? l->c[c].ch : 0, behind = c > 0 ? l->c[c - 1].ch : 0;
  switch (op) {
  case I_BOL: return c == 0;
  case I_EOL: return c >= l->len;
  case I_BOW: return kw(here) && !kw(behind);
  default: return kw(behind) && !kw(here);
  }
}

static int fold(int c) { return upper(c) ? c + 32 : c; }

// what a thread knows of the groups (vim's regsub_T): use is how many are in use, m and e where each begins and ends, -1: not set
typedef struct { int8_t use, m[GROUPS], e[GROUPS]; } Subs;
typedef struct { int16_t pc, count; Subs s; } Thread;
enum { LIST_MAX = 2 * PROG_MAX, DEPTH_MAX = 1000, WORK_MAX = 1 << 23, HERE = 1 << 12 };
typedef struct { Thread t[LIST_MAX]; int n, id; } List;
static struct {
  const Prog *g;
  const Line *l;
  int at, work, id;     // at: the column the lists are at (vim's rex.input). work: what one row has cost so far
  int depth;
  int last[PROG_MAX];   // the list each state was last put on (lastlist)
  List list[2];
} vm;

static bool same(const Subs *a, const Subs *b) { // sub_equal: where each group in use begins, and ends as well when \1 looks back
  for (int i = 0, todo = a->use > b->use ? a->use : b->use; i < todo; i++) {
    if ((i < a->use ? a->m[i] : -1) != (i < b->use ? b->m[i] : -1)) return false;
    if (vm.g->refs && (i < a->use ? a->e[i] : -1) != (i < b->use ? b->e[i] : -1)) return false;
  }
  return true;
}

static bool listed(const List *l, int pc, const Subs *s) { // has_state_with_pos
  for (int i = 0; i < l->n; i++)
    if (l->t[i].pc == pc && same(&l->t[i].s, s)) return true;
  return false;
}

// put a state on a list, and what it leads to without a letter. off: how far past vm.at it stands, or for
// addstate_here, -HERE less the place in the list it goes. false: too much to try
static bool addstate(List *l, int pc, Subs *s, int off_arg) {
  const Ins *in = &vm.g->in[pc];
  int off = off_arg, listindex = 0, k;
  bool here = false, ok = true;
  if (++vm.work > WORK_MAX || ++vm.depth >= DEPTH_MAX) return false;
  if (off_arg <= -HERE) here = true, off = 0, listindex = -(off_arg + HERE);
  if (in->op != I_SPLIT && in->op != I_JMP && in->op != I_CLOSE && in->op != I_ZE) {
    if (in->op == I_BOL && vm.at > 0 && vm.at < vm.l->len) return vm.depth--, true; // ^ will not hold further on
    if (vm.last[pc] == l->id && in->op != I_SKIP) { // there already
      if (!vm.g->refs && in->op != I_MATCH) {
        bool found = false;
        for (k = 0; here && k < l->n && k < listindex && !found; k++) found = l->t[k].pc == pc; // put in place: only ahead of it counts
        if (!here || found) return vm.depth--, true;
      }
      if (listed(l, pc, s)) return vm.depth--, true;
    }
    if (l->n == LIST_MAX) return false;
    vm.last[pc] = l->id;
    l->t[l->n++] = (Thread){(int16_t)pc, 0, *s};
  }
  if (in->op == I_SPLIT) {
    ok = addstate(l, pc + in->x, s, off_arg) && addstate(l, pc + in->y, s, off_arg);
  } else if (in->op == I_JMP) {
    ok = addstate(l, pc + in->x, s, off_arg);
  } else if (in->op == I_OPEN && !in->no) {
    ok = addstate(l, pc + 1, s, off_arg);
  } else if (in->op == I_OPEN || in->op == I_ZS) { // the group begins here: what it had is put back after
    int no = in->no, use = -1, m = s->m[no], e = s->e[no]; // ZS is group 0's
    if (no >= s->use) {
      use = s->use;
      for (k = s->use; k < no; k++) s->m[k] = s->e[k] = -1;
      s->use = (int8_t)(no + 1);
    }
    s->m[no] = (int8_t)(vm.at + off), s->e[no] = -1;
    ok = addstate(l, pc + 1, s, off_arg);
    if (use < 0) s->m[no] = (int8_t)m, s->e[no] = (int8_t)e;
    else s->use = (int8_t)use;
  } else if (in->op == I_CLOSE && !in->no && vm.g->zend && s->e[0] >= 0) { // where \ze ended the match stands
    ok = addstate(l, pc + 1, s, off_arg);
  } else if (in->op == I_CLOSE || in->op == I_ZE) {
    int no = in->no, use = s->use, m = s->m[no], e = s->e[no];
    if (s->use <= no) s->use = (int8_t)(no + 1);
    s->e[no] = (int8_t)(vm.at + off);
    ok = addstate(l, pc + 1, s, off_arg);
    s->m[no] = (int8_t)m, s->e[no] = (int8_t)e, s->use = (int8_t)use;
  }
  vm.depth--;
  return ok;
}

// what a zero-width test leads to goes in the list where the test stood, so its order holds (addstate_here)
static bool addstate_here(List *l, int pc, Subs *s, int *ip) {
  int tlen = l->n, listidx = *ip;
  if (!addstate(l, pc, s, -listidx - HERE)) return false;
  int count = l->n - tlen;
  if (listidx + 1 == tlen || count == 0) return true;
  if (count == 1) {
    l->t[listidx] = l->t[l->n - 1];
  } else {
    if (l->n + count - 1 > LIST_MAX) return false;
    memmove(&l->t[listidx + count], &l->t[listidx + 1], sizeof(Thread) * (size_t)(l->n - listidx - 1));
    memmove(&l->t[listidx], &l->t[l->n - 1], sizeof(Thread) * (size_t)count);
  }
  l->n--;
  *ip = listidx - 1;
  return true;
}

// \1: the text the group took, here too. a group not set takes nothing (match_backref)
static bool ref(const Subs *s, int no, int *len) {
  const Line *l = vm.l;
  int m = no < s->use ? s->m[no] : -1, e = no < s->use ? s->e[no] : -1, k = 0;
  *len = 0;
  if (m < 0 || e < 0) return true;
  while (k < e - m && vm.at + k < l->len && (l->c[m + k].ch == l->c[vm.at + k].ch || (vm.g->fold && fold(l->c[m + k].ch) == fold(l->c[vm.at + k].ch)))) k++;
  return k == e - m && (*len = k, true);
}

// the first match from column c on, the one vim's NFA engine finds when it starts there (nfa_regmatch): where it
// ends, and what each group took into *got, with where the match begins as group 0. seed: a match may begin
// further on too, else only at c. -1: no match. ODD: too much to try. a \ze before a \zs ends it where it begins.
// a thread that begins further on comes after all that began before it, and takes no state that one of them holds
// unless that state leads nowhere, so the match found from c is the one found from where it begins
static int run(int c, Subs *got, bool seed) {
  List *now = &vm.list[0], *next = &vm.list[1];
  Subs m = {.use = 1};
  memset(m.m, -1, sizeof m.m), memset(m.e, -1, sizeof m.e);
  m.m[0] = (int8_t)c;
  vm.at = c, vm.depth = 0;
  now->n = 0, now->id = vm.id + 1;
  if (!addstate(now, 0, &m, 0)) return ODD;
  int end = -1;
  for (int flag = 0;;) {
    const Line *l = vm.l;
    int ch = vm.at < l->len ? (unsigned char)l->c[vm.at].ch : 0, len = ch != 0;
    now = &vm.list[flag], next = &vm.list[flag ^= 1];
    next->n = 0;
    now->id = ++vm.id, next->id = vm.id + 1;
    if (!now->n) break;
    for (int i = 0; i < now->n; i++) {
      Thread *t = &now->t[i];
      const Ins *in = &vm.g->in[t->pc];
      int to = -1, off = 0, count = 0, n;
      bool here = false;
      if (in->op == I_MATCH) { // a match: threads of lower priority are dropped, those of higher go on and may find a longer one
        *got = t->s, end = t->s.e[0];
        if (!next->n) len = 0;
        goto next_char;
      }
      if (in->op == I_SET) {
        if (ch && has(in->set, ch)) to = t->pc + 1, off = len;
      } else if (in->op >= I_BOL && in->op <= I_EOW) {
        if (holds(in->op, l, vm.at)) to = t->pc + 1, here = true;
      } else if (in->op == I_REF) {
        if (ref(&t->s, in->no, &n)) {
          if (n == 0) to = t->pc + 2, here = true;
          else if (n <= len) to = t->pc + 2, off = len;
          else to = t->pc + 1, off = n, count = n - len;
        }
      } else if (in->op == I_SKIP) {
        if (t->count - len <= 0) to = t->pc + 1, off = len;
        else to = t->pc, count = t->count - len;
      }
      if (to < 0) continue;
      if (here) {
        if (!addstate_here(now, to, &t->s, &i)) return ODD;
      } else {
        if (!addstate(next, to, &t->s, off)) return ODD;
        if (count > 0) next->t[next->n - 1].count = (int16_t)count;
      }
    }
    if (seed && end < 0 && len) { // a match may begin at the next column as well, after all the threads now going
      m.m[0] = (int8_t)(vm.at + len);
      if (!addstate(next, 0, &m, len)) return ODD;
    }
  next_char:
    if (!len) break;
    vm.at += len;
  }
  if (end >= 0 && end < got->m[0]) end = got->e[0] = got->m[0];
  return end;
}

static Prog prog; // one search at a time

// read a pattern to search with: one budget of work for the whole search, however many rows it looks at
static bool load(const char *pat, bool ic) {
  vm.work = 0;
  return compile(pat, &prog, ic);
}

static void vm_begin(const Prog *g, const Line *l) {
  vm.g = g, vm.l = l, vm.id = 0;
  memset(vm.last, 0, sizeof vm.last);
}

// the matches a search meets on a row, walking it as searchit does: the first from the row's start, then the
// first from where that one ended, one further when it took nothing, while that is short of the row's end.
// end[c] - 1 is where the one met at c ends, 0 when none is. -1: too much to try
static int row_map(const Prog *g, const Line *l, uint8_t end[BUF_COLS + 1]) {
  bool any = false;
  Subs s;
  vm_begin(g, l);
  memset(end, 0, (size_t)l->len + 1);
  for (int c = 0, e; c <= l->len;) {
    if ((e = run(c, &s, true)) == ODD) return -1;
    if (e < 0) break;
    end[s.m[0]] = (uint8_t)(e + 1), any = true;
    c = e == s.m[0] && e < l->len ? e + 1 : e;
    if (c >= l->len) break;
  }
  return any;
}

// the first column from `from` on where a match begins, -1 when none does. a match may be empty,
// and may sit on the row's end
static int first(const Hits *h, int r, int from, int len) {
  for (int c = from; c <= len; c++)
    if (h->end[r][c]) return c;
  return -1;
}

// the match after one the search may not take. the looking goes on where that match ended, one further
// when it was empty ('cpoptions' c, as vim ships), so a match that begins inside another is never seen
static int after(const Hits *h, int r, int m, int len) {
  int c = h->end[r][m] - 1;
  if (c == m && m < len) c++;
  return c < len ? first(h, r, c, len) : -1;
}

// one search from *p, as vim's searchit walks it: on the row it starts from a match must begin past the
// cursor (before it, going back). then row by row, round the end of the buffer, and the second time
// round anything on the starting row will do. *p may stand on the row before the first or after the last.
// tail: it lands on the match's last letter, and tells one past the cursor by that letter too (going forward,
// only on the first of a count: searchit's first_match). wrap: round the end at all ('wrapscan'). *start: where
// the match begins
static bool seek(const Buf *b, const Hits *h, Pos *p, bool back, bool tail, bool once, bool wrap, bool *wrapped, int *start) {
  Pos from = *p;
  int r = from.r;
  bool home = true;
  if (back && from.c == 0) r--, home = false;
  if (!back && r < 0) r = 0, home = false; // from before the first row: the first row whole, and that is no trip round the end
  for (int lap = 0; lap < 2; lap++) {
    for (; r >= 0 && r < b->n; r += back ? -1 : 1, home = false) {
      int len = b->row[r].len, m = h->any[r] ? first(h, r, 0, len) : -1, at = -1;
      if (!back) { // a match on the row's end counts as one column less, so /$ does not stick there
        while (home && m >= 0 && (tail && once ? h->end[r][m] - 2 : m - (m >= len)) < from.c + 1) m = after(h, r, m, len);
        at = m;
      } else { // the last one on the row, or the last before the cursor
        for (; m >= 0 && (lap || r < from.r || (tail ? h->end[r][m] - 2 : m) < from.c); m = after(h, r, m, len)) at = m;
      }
      if (at >= 0) {
        int e = h->end[r][at] - 1;
        *p = (Pos){r, tail && e > at ? e - 1 : at}; // an empty match: its end is its start
        if (start) *start = at;
        return true;
      }
      if (lap && r == from.r) break;
    }
    if (!wrap) break;
    r = back ? b->n - 1 : 0;
    home = false;
    if (!lap) *wrapped = true;
  }
  return false;
}

const char *find_pat(const Vi *v) { return (v->plast || !v->pat[0]) && v->spat[0] ? v->spat : v->pat; }
const char *find_used(const Vi *v) { return v->plast ? v->spat : v->pat; }

void find_last(Vi *v) {
  const char *p = find_pat(v);
  if (p != v->pat) memcpy(v->pat, p, strlen(p) + 1);
  v->plast = false;
}

bool find_read(const char *pat) {
  return compile(pat, &prog, false);
}

int find_row(const char *pat, const Line *l, uint8_t end[BUF_COLS + 1]) {
  return load(pat, false) ? row_map(&prog, l, end) : -1;
}

int find_next(const char *pat, bool ic, const Line *l, int c, Groups *at) {
  Subs s;
  if (!load(pat, ic)) return -1;
  vm_begin(&prog, l);
  int e = run(c, &s, true);
  if (e < 0) return e == ODD ? -1 : 0;
  for (int k = 0; k < GROUPS; k++) {
    bool set = k < s.use && s.m[k] >= 0 && s.e[k] >= s.m[k];
    at->m[k] = (int16_t)(set ? s.m[k] : -1);
    at->e[k] = (int16_t)(set ? s.e[k] : -1);
  }
  return 1;
}

// every row's matches of pat. -1: too much to try
static int map_rows(const Buf *b, const char *pat, Hits *h) {
  if (!load(pat, false)) return -1;
  for (int r = 0; r < b->n; r++) {
    int got = row_map(&prog, &b->row[r], h->end[r]);
    if (got < 0) return -1;
    h->any[r] = got;
  }
  return 1;
}

bool find_map(const Vi *v, Hits *h) {
  const char *pat = find_pat(v);
  return pat[0] && map_rows(&v->buf, pat, h) > 0;
}

static bool step(const Buf *b, const Hits *h, Pos *p, int n, bool back, bool past, bool tail, bool *wrapped) {
  Pos to = *p;
  for (int k = 0; k < n; k++)
    if (!seek(b, h, &to, back, tail, k == 0, true, wrapped, NULL)) return false;
  int last = b->row[to.r].len - 1; // a match on a row's end: normal mode rests on the last character
  if (!past && to.c > last) to.c = last < 0 ? 0 : last;
  *p = to;
  return true;
}

bool find_step(const Buf *b, const Hits *h, Pos *p, int n, bool back, bool past, bool tail) {
  bool wrapped = false;
  return step(b, h, p, n, back, past, tail, &wrapped);
}

static bool earlier(Pos a, Pos z) { return a.r < z.r || (a.r == z.r && a.c < z.c); }

// searchit for gn: n matches on from *p, landing on a match's start (with tail: its last letter), and *end
// on its far end (with tail: its start)
static bool gn_seek(const Buf *b, const Hits *h, Pos *p, Pos *end, bool back, bool tail, int n, bool wrap) {
  bool wrapped = false;
  for (int k = 0; k < n; k++) {
    int at;
    if (!seek(b, h, p, back, tail, k == 0, wrap, &wrapped, &at)) return false;
    int e = h->end[p->r][at] - 1;
    *end = tail && e > at ? (Pos){p->r, at} : (Pos){p->r, e};
  }
  return true;
}

int find_gn(const Vi *v, int n, bool fwd, Pos *cur, Pos *at) {
  const Buf *b = &v->buf;
  const char *pat = find_used(v);
  static Hits h;
  if (!pat[0]) return 0;
  if (map_rows(b, pat, &h) < 0) return -1;
  int zr = 0; // the first match in the text: whether it takes nothing says how to look (is_zero_width)
  while (zr < b->n && !h.any[zr]) zr++;
  if (zr == b->n) return 0;
  int zm = first(&h, zr, 0, b->row[zr].len);
  bool zw = h.end[zr][zm] - 1 == zm, vis = v->vis != 0, skip = fwd && vis && earlier(*cur, *at);
  Pos pos = *cur, end = pos;
  if (vis) fwd ? mot_incl(b, &pos) : mot_decl(b, &pos); // looking on from there makes the selection longer
  // back first, then on, so a match the cursor stands in is found: gN the other way round. the first look
  // does not go round the end, and when it finds nothing the second begins at the text's end
  for (int i = 0; i < 2; i++) {
    if (fwd && i == 0 && skip) continue; // from the selection's front, the look back would find the same one
    bool on = fwd ? i : !i;
    end = pos;
    if (gn_seek(b, &h, &pos, &end, !on, !on && !zw, i ? n : 1, i)) continue;
    if (i) return 0;
    pos = fwd ? (Pos){-1, 0} : (Pos){b->n - 1, b->row[b->n - 1].len};
  }
  Pos from = vis ? *at : pos, c = end;
  if (fwd && earlier(from, end)) {
    if (skip) c = pos;
    else if (c.c > 0) c.c--; // onto the match's last letter
    else if (c.r > 0) c.r--, c.c = b->row[c.r].len;
  } else if (fwd && vis && earlier(c, from)) {
    c = pos;
  }
  *cur = c;
  *at = from;
  return 1;
}

const char *find_off(Vi *v, const char *p, bool opt) {
  v->off_line = v->off_end = false, v->off = 0;
  if (*p == '+' || *p == '-' || digit(*p)) v->off_line = true;
  else if (opt && (*p == 'e' || *p == 's' || *p == 'b')) v->off_end = *p++ == 'e';
  if (digit(*p) || *p == '+' || *p == '-') {
    if (digit(*p) || digit(p[1])) { // a number, its sign first if it has one. past the buffer's size it is no further
      int sign = *p == '-' ? -1 : 1, x = 0;
      for (const char *d = p + !digit(*p); digit(*d); d++) x = x < 9999 ? x * 10 + *d - '0' : 9999;
      v->off = (int16_t)(sign * (x > 9999 ? 9999 : x));
    } else {
      v->off = *p == '-' ? -1 : 1; // a lone sign is one
    }
    p++;
    while (digit(*p)) p++;
  }
  return p;
}

// do_search: a letter offset first steps the start back by as much, so the search is not stuck where it landed
// (from before the first row or after the last when it runs out). then the match, and the offset from it
static bool go_once(const Vi *v, const Hits *h, Pos *p, int n, bool rev, bool *line, bool *wrapped) {
  const Buf *b = &v->buf;
  Pos at = *p;
  int k = v->off_line ? 0 : v->off;
  while (k > 0 && mot_decl(b, &at) != -1) k--;
  while (k < 0 && mot_incl(b, &at) != -1) k++;
  if (k) at = (Pos){k > 0 ? -1 : b->n, 0};
  if (!step(b, h, &at, n, (v->pat_dir == '?') != rev, true, v->off_end, wrapped)) return false;
  *line = v->off_line;
  if (v->off_line) {
    int r = at.r + v->off;
    at = (Pos){r < 0 ? 0 : r >= b->n ? b->n - 1 : r, 0};
  } else {
    for (k = v->off; k > 0 && mot_incl(b, &at) != -1;) k--;
    for (k = v->off; k < 0 && mot_decl(b, &at) != -1;) k++;
  }
  int last = b->row[at.r].len - 1; // on a row's end: normal mode rests on the last character
  if (!v->vis && at.c > last) at.c = last < 0 ? 0 : last;
  *p = at;
  return true;
}

// n and N that land where they began, by letters and with no wrap, go one further (nv_next): an offset could hold
// them there for ever. 2: that second search found something too, and vim made a second jump of it, from the same place
int find_go(const Vi *v, Pos *p, int n, bool rev, bool again, bool *line) {
  Hits h;
  if (!find_map(v, &h)) return -1;
  Pos from = *p;
  bool wrapped = false;
  *line = false;
  if (!go_once(v, &h, p, n, rev, line, &wrapped)) return 0;
  if (again && !*line && !wrapped && p->r == from.r && p->c == from.c) return 1 + go_once(v, &h, p, n + 1, rev, line, &wrapped);
  return 1;
}

int find_scan(const char *s, int dir, char *out) {
  int i = 0, o = 0;
  while (s[i] && s[i] != dir) {
    int from = i;
    if (s[i] == '[') {
      int e = set_end(s, i + 1);
      if (e == ODD) return -1; // a set this engine does not read: where it ends is not known
      i = s[e] ? e + 1 : e;
    } else if (s[i] == '\\' && s[i + 1]) {
      if (dir == '?' && s[i + 1] == '?') from++; // \? is a plain ? after ?
      i += 2;
    } else {
      i++;
    }
    if (o + i - from > PAT_MAX) return -1;
    if (out) memcpy(out + o, s + from, (size_t)(i - from));
    o += i - from;
  }
  if (out) out[o] = 0;
  return i;
}

bool find_set(Vi *v, int dir, const char *typed) {
  char pat[PAT_MAX + 1];
  int i = find_scan(typed, dir, pat);
  if (i < 0) return v->miss = MISS_ODD, false;
  v->pat_dir = dir;
  // a pattern or a closing sign: what follows is the offset, nothing being none. / alone keeps the last
  if (typed[0] && *find_off(v, typed + i + !!typed[i], true) == ';') return v->miss = MISS_ODD, false; // ;/ another search from there
  if (pat[0]) memcpy(v->pat, pat, strlen(pat) + 1), v->plast = false;
  else if (!find_pat(v)[0]) return v->miss = MISS_OLD, false; // nothing typed, nothing remembered
  else {
    if (typed[i] && !v->pat[0]) v->wart = true; // vim's slip, see wart
    find_last(v);
  }
  if (!find_read(v->pat)) return v->miss = MISS_ODD, false;
  return true;
}

bool find_ident(const Buf *b, Pos p, int *at, int *n) {
  const Line *l = &b->row[p.r];
  for (int pass = 0; pass < 2; pass++) { // a keyword first. then any run of signs
    int c = p.c, e;
    while (c < l->len && (pass ? blank(l->c[c].ch) : !kw(l->c[c].ch))) c++;
    if (c >= l->len) continue;
    while (c > 0 && !blank(l->c[c - 1].ch) && kw(l->c[c - 1].ch) == !pass) c--;
    for (e = c; e < l->len && (pass ? !blank(l->c[e].ch) : kw(l->c[e].ch));) e++;
    *at = c;
    *n = e - c;
    return true;
  }
  return false;
}

bool find_star(Vi *v, int cmd, bool whole) {
  char pat[PAT_MAX + 1];
  int at, n, o = 0;
  if (!find_ident(&v->buf, v->cur, &at, &n)) return v->miss = MISS_WORD, false;
  if (n * 2 + 4 > PAT_MAX) return v->miss = MISS_ODD, false;
  const Cell *w = &v->buf.row[v->cur.r].c[at];
  if (whole && kw(w[0].ch)) pat[o++] = '\\', pat[o++] = '<';
  for (int i = 0; i < n; i++) {
    if (strchr(cmd == '#' ? "/?.*~[^$\\" : "/.*~[^$\\", w[i].ch)) pat[o++] = '\\';
    pat[o++] = w[i].ch;
  }
  if (whole && kw(w[n - 1].ch)) pat[o++] = '\\', pat[o++] = '>';
  pat[o] = 0;
  return find_set(v, cmd == '*' ? '/' : '?', pat);
}
