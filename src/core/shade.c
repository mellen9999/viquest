// the shade: the one voice that says a walk or a kill had a shorter way. it speaks only when two keys
// or more were wasted, it names the keys, and it never guesses: what it names is found by search over
// the moves the hero holds, on the text as it stood, and then typed into the real engine to be sure.
#include "game.h"
#include "item.h"
#include <stdio.h>
#include <string.h>

enum { WASTE = 2, REACH = 4, CELLS = BUF_ROWS * BUF_COLS }; // keys saved before it speaks. the longest way it looks for

typedef struct { uint8_t cmd, n, ch; } Step; // one stroke. cmd g: gg. n 0: no count. ch: the letter after f t F T

static bool same(Pos a, Pos b) { return a.r == b.r && a.c == b.c; }
static bool plain(int kind) { return kind == KD_NONE || kind == KD_SCENE || kind == KD_LOCK; } // ground a walk may touch
static bool finds(int cmd) { return cmd == 'f' || cmd == 't' || cmd == 'F' || cmd == 'T'; }
static bool seeks(int cmd) { return cmd == 'n' || cmd == 'N' || cmd == '*' || cmd == '#'; }
static bool lands(Step s, int by); // the stroke is of the kind a thing asks for
static int cost(Step s) { return 1 + (s.cmd == 'g') + (s.ch != 0) + (s.n > 9 ? 2 : s.n > 0); }

static int spell(Step s, char *out) {
  int n = s.n ? sprintf(out, "%d", s.n) : 0;
  out[n++] = (char)s.cmd;
  if (s.cmd == 'g') out[n++] = 'g';
  if (s.ch) out[n++] = (char)s.ch;
  out[n] = 0;
  return n;
}

static bool lands(Step s, int by) {
  if (by < SHADE_BY) return by == 'f' ? finds(s.cmd) : seeks(s.cmd);
  char cmd[3] = {(char)s.cmd, s.cmd == 'g' ? 'g' : 0, 0};
  int sk = key_skill(cmd);
  return sk >= 0 && key_item[sk] == by - SHADE_BY;
}

// a stretch begins: after a stop, on coming in, after a fall. the text is kept as it stands
void shade_begin(Game *g) {
  Shade *s = &g->shade;
  s->buf = g->vi.buf;
  s->at = s->rest = g->vi.cur;
  s->want = g->vi.want;
  s->held = g->vi.keys;
  const char *pat = find_pat(&g->vi); // what n looks for, which may be the pattern :s used
  memcpy(s->pat, pat, strlen(pat) + 1);
  s->pat_dir = g->vi.pat_dir;
  s->off_line = g->vi.off_line, s->off_end = g->vi.off_end, s->off = g->vi.off;
  s->keys = s->rest_keys = 0;
  s->cut = s->cut_now = s->over = s->live = s->lined = false;
  s->dim = g->vi.vis != 0;
  for (int i = 1; i <= g->nth; i++) // what moves, spits or grows by itself makes every later tick a guess
    if (g->th[i].hp && (g->th[i].kind == KD_WALKER || g->th[i].kind == KD_SPIT || g->th[i].kind == KD_BOSS || g->th[i].kind == KD_GROW)) s->live = true;
  if (room_gutters(g)) s->live = true; // and so does a lamp about to go out: its letter changes, and a find or a search lands elsewhere
}

// working room, too big for a small stack. both are filled anew before every use, so nothing of one
// game or one key lives on in them: the same keys still give the same game
static Vi sv;

// an engine of the hero's own, standing where the stretch began
static void scratch(const Game *g, Vi *v) {
  vi_init(v);
  v->buf = g->shade.buf;
  v->cur = g->shade.at;
  v->want = g->shade.want;
  v->keys = g->shade.held;
  memcpy(v->pat, g->shade.pat, sizeof v->pat);
  v->pat_dir = g->shade.pat_dir;
  v->off_line = g->shade.off_line, v->off_end = g->shade.off_end, v->off = g->shade.off;
}

typedef struct {
  Vi *v;
  uint8_t dist[CELLS];
  uint16_t prev[CELLS];
  Step how[CELLS];
  bool goal[CELLS]; // any of these cells will do: a thing is reached by any of its letters
  int best, max;    // the goal cell reached in the fewest keys so far, -1 none
  int start, want;  // where the search began, and the column j and k aimed for there
  int by;           // f: the last stroke must be a find. /: a search. SHADE_BY + an item: a key of that item. 0: any will do
  Hits hits;        // where n and N go on this page, when seek says there is a pattern to go by
  bool seek;
  Pos word;         // the goal as a word, for * and #: only from a word like it can they land there
  int word_len;
} Search;

static void relax(Search *q, Pos from, int d, Step s) {
  Pos to = from;
  q->v->cur = from;
  q->v->want = from.r * BUF_COLS + from.c == q->start ? q->want : from.c;
  if (s.cmd == 'n' || s.cmd == 'N') { // the page's matches are worked out once, not once a cell
    if (!find_step(&q->v->buf, &q->hits, &to, s.n ? s.n : 1, (q->v->pat_dir == '?') != (s.cmd == 'N'), false, false) || same(to, from)) return;
  } else if (!vi_peek(q->v, s.cmd, s.n ? s.n : 1, s.n != 0, s.ch, &to)) {
    return;
  }
  if (s.n && to.r != from.r && strchr("wbeWBE", s.cmd)) return; // a counted hop is read off one row. across rows it is a guess
  int t = to.r * BUF_COLS + to.c, nd = d + cost(s);
  if (nd > q->max || nd >= q->dist[t] || (q->goal[t] && q->by && !lands(s, q->by))) return;
  q->dist[t] = (uint8_t)nd;
  q->prev[t] = (uint16_t)(from.r * BUF_COLS + from.c);
  q->how[t] = s;
  if (q->goal[t] && (q->best < 0 || nd < q->dist[q->best])) q->best = t;
}

// every stroke the hero could make from one cell
static void strokes(Search *q, Pos p, int d) {
  const Buf *b = &q->v->buf;
  const Line *l = &b->row[p.r];
  for (const char *k = "hjklwbeWBE0^${}%Gg"; *k; k++) relax(q, p, d, (Step){(uint8_t)*k, 0, 0});
  if (q->v->keys >> SK_COUNT & 1) {
    for (int n = 2; n <= p.c && n < 100; n++) relax(q, p, d, (Step){'h', (uint8_t)n, 0});
    for (int n = 2; n < l->len - p.c && n < 100; n++) relax(q, p, d, (Step){'l', (uint8_t)n, 0});
    for (int n = 2; n <= p.r; n++) relax(q, p, d, (Step){'k', (uint8_t)n, 0});
    for (int n = 2; n < b->n - p.r; n++) relax(q, p, d, (Step){'j', (uint8_t)n, 0});
    for (int n = 1; n <= b->n; n++) relax(q, p, d, (Step){'G', (uint8_t)n, 0});
    for (int n = 2; n <= 9; n++)
      for (const char *k = "wbeWBE"; *k; k++) relax(q, p, d, (Step){(uint8_t)*k, (uint8_t)n, 0});
    for (int n = 2; n <= 3; n++)
      for (const char *k = "{}"; *k; k++) relax(q, p, d, (Step){(uint8_t)*k, (uint8_t)n, 0});
  }
  if (q->seek)
    for (int n = 0; n <= (q->v->keys >> SK_COUNT & 1 ? 3 : 0); n += n ? 1 : 2)
      for (const char *k = "nN"; *k; k++) relax(q, p, d, (Step){(uint8_t)*k, (uint8_t)n, 0});
  int at, len;
  if (q->word_len && find_ident(b, p, &at, &len) && len == q->word_len) { // a twin of the goal: * or # may fly there
    bool twin = true;
    for (int i = 0; twin && i < len; i++) twin = l->c[at + i].ch == b->row[q->word.r].c[q->word.c + i].ch;
    for (const char *k = "*#"; twin && *k; k++) relax(q, p, d, (Step){(uint8_t)*k, 0, 0});
  }
  if (!(q->v->keys >> SK_FIND & 1)) return;
  bool tried[128] = {false};
  for (int c = 0; c < l->len; c++) {
    int ch = l->c[c].ch;
    if (ch <= ' ' || ch > 126 || tried[ch]) continue;
    tried[ch] = true;
    for (const char *k = "ftFT"; *k; k++)
      for (int n = 0; n <= (q->v->keys >> SK_COUNT & 1 ? 3 : 0); n += n ? 1 : 2) relax(q, p, d, (Step){(uint8_t)*k, (uint8_t)n, (uint8_t)ch});
  }
}

// the keys as typed, and as shown: strokes apart. false: the engine would not take them, or they
// touch something on the way, or they end somewhere else
static bool walks(const Game *g, Vi *v, const char *keys, Pos to, int by) {
  scratch(g, v);
  for (const char *k = keys; *k; k++) {
    if (vi_idle(v)) v->used = 0; // the keys of each stroke, and at the end those of the last
    int ev = vi_key(v, (unsigned char)*k);
    if (ev & (EV_BELL | EV_LOCKED | EV_NOKEY | EV_CHANGED)) return false;
    const Cell *x = buf_at(&v->buf, v->cur);
    if (k[1] && vi_idle(v) && !(ev & EV_PENDING) && !(x && plain(x->kind))) return false;
  }
  bool came = by == 'f' ? vi_hooked(v) : by == '/' ? vi_called(v) : by < SHADE_BY || (v->used & item_keys(1u << (by - SHADE_BY)));
  return vi_idle(v) && same(v->cur, to) && came;
}

// the fewest keys from one cell to a goal, at most max, landing between strokes only on plain ground.
// the keys are added to raw as typed and to show strokes apart. returns their count, 0: no such way
static int route(Search *q, Pos from, int max, char *raw, char *show, Pos *to) {
  Vi *v = q->v;
  if (max > REACH) max = REACH;
  if (max < 1) return 0;
  q->start = from.r * BUF_COLS + from.c;
  q->want = v->want;
  q->best = -1;
  q->max = max;
  q->seek = (v->keys >> SK_SEARCH & 1) && !v->off_line && !v->off_end && !v->off && find_map(v, &q->hits); // n with an offset: not reckoned
  memset(q->dist, 255, sizeof q->dist);
  q->dist[q->start] = 0;
  for (int d = 0; d < max && (q->best < 0 || q->dist[q->best] > d + 1); d++)
    for (int r = 0; r < v->buf.n; r++)
      for (int c = 0; c < v->buf.row[r].len; c++)
        if (q->dist[r * BUF_COLS + c] == d && (!d || plain(v->buf.row[r].c[c].kind))) strokes(q, (Pos){r, c}, d);
  if (q->best < 0) return 0;
  *to = (Pos){q->best / BUF_COLS, q->best % BUF_COLS};
  Step path[REACH];
  int n = 0, len = 0, shown = (int)strlen(show);
  for (int t = q->best; q->dist[t] && n < REACH; t = q->prev[t]) path[n++] = q->how[t];
  raw += strlen(raw);
  while (n--) {
    if (shown) show[shown++] = ' ';
    len += spell(path[n], raw + len);
    shown += spell(path[n], show + shown);
  }
  return len;
}

// the fewest keys that walk from where the stretch began to *to, at most max. whole: any letter of the
// thing at *to will do, and *to becomes the one reached. by: what the last stroke must be (see Search).
// one: a single key or nothing, for the world moves once a key and a room that is alive will not be the
// same room by the second. two ways are tried: with the pattern n had when the stretch began, and by
// typing first the search line the hero has typed since. returns the key count, 0 when there is no such way
static int walk(const Game *g, Pos *to, bool whole, int max, int by, bool one, char *raw, char *show) {
  static Search q;
  Vi *v = &sv;
  scratch(g, v);
  Pos from = v->cur, end = *to;
  const Cell *aim = buf_at(&v->buf, *to);
  if (max > 1 && one) max = 1;
  if (max < 1 || !aim) return 0;
  q.v = v;
  q.by = by;
  memset(q.goal, 0, sizeof q.goal);
  q.goal[to->r * BUF_COLS + to->c] = true;
  for (int r = 0; whole && r < v->buf.n; r++)
    for (int c = 0; c < v->buf.row[r].len; c++)
      if (v->buf.row[r].c[c].kind == aim->kind && v->buf.row[r].c[c].id == aim->id) q.goal[r * BUF_COLS + c] = true;
  if (q.goal[from.r * BUF_COLS + from.c]) return 0; // already there
  q.word = *to;
  q.word_len = 0;
  int at, wide;
  if ((v->keys >> SK_STAR & 1) && find_ident(&v->buf, *to, &at, &wide) && q.goal[to->r * BUF_COLS + at]) q.word.c = at, q.word_len = wide;
  raw[0] = show[0] = 0;
  int len = route(&q, from, max, raw, show, &end);

  const char *pat = g->vi.pat;
  int typed = (int)strlen(pat) + 2;
  if (!one && by != 'f' && by < SHADE_BY && (v->keys >> SK_SEARCH & 1) && pat[0] && !strchr(pat, '\\') && typed <= max && typed + REACH * 4 < SHADE_TIP && (!len || typed < len)) {
    char raw2[SHADE_TIP], show2[2 * SHADE_TIP];
    scratch(g, v);
    int ev = vi_key(v, g->vi.pat_dir);
    for (const char *k = pat; *k; k++) ev |= vi_key(v, (unsigned char)*k);
    ev |= vi_key(v, K_ENTER);
    Pos mid = v->cur, end2 = mid;
    const Cell *x = buf_at(&v->buf, mid);
    snprintf(raw2, sizeof raw2, "%c%.*s\r", g->vi.pat_dir, SHADE_TIP - 3, pat);
    snprintf(show2, sizeof show2, "%c%.*s<enter>", g->vi.pat_dir, SHADE_TIP - 3, pat);
    int len2 = 0;
    if (!(ev & (EV_BELL | EV_LOCKED | EV_NOKEY | EV_CHANGED)) && vi_called(v)) {
      if (q.goal[mid.r * BUF_COLS + mid.c]) len2 = typed;
      else if (x && plain(x->kind) && (len2 = route(&q, mid, max - typed, raw2, show2, &end2)) > 0) len2 += typed;
    }
    if (len2 && (!len || len2 < len)) {
      len = len2;
      end = end2;
      memcpy(raw, raw2, sizeof raw2);
      memcpy(show, show2, sizeof show2);
    }
  }
  if (!len) return 0;
  *to = end;
  return walks(g, v, raw, *to, by) ? len : 0;
}

static void tell(Game *g, int kind, const char *raw, const char *show, int len, int n, Pos at, int id) {
  Shade *s = &g->shade;
  game_whisper(g, "shade: %s %s that in %d key%s, not %d.", show, kind == TIP_KILL ? "kills" : "walks", len, len == 1 ? "" : "s", n);
  s->told++;
  s->tip_kind = kind;
  s->tip_at = at;
  s->tip_id = id;
  snprintf(s->tip, sizeof s->tip, "%s", raw);
}

static void walk_tip(Game *g, int kind, Pos to, int n, int by) {
  char raw[SHADE_TIP], show[2 * SHADE_TIP];
  const Cell *x = buf_at(&g->shade.buf, to);
  if (g->shade.dim || g->w.scr[g->scr].over) return; // where one item alone crosses the void, a shorter walk is not the shade's to reckon
  if (kind == TIP_CUT && !(x && plain(x->kind))) return; // where the cutting began was not ground to stand on then
  if (!by && g->shade.lined) by = '/';
  int len = n > WASTE ? walk(g, &to, kind == TIP_WALK, n - WASTE, by, g->shade.live, raw, show) : 0;
  if (len) tell(g, kind, raw, show, len, n, to, 0);
}

// the hero has come to rest on a thing that holds them. called before the thing has its say
void shade_landed(Game *g, int by) {
  Shade *s = &g->shade;
  const Cell *now = buf_at(&g->vi.buf, g->vi.cur), *was = buf_at(&s->buf, g->vi.cur);
  bool stood = now && was && now->kind == was->kind && now->id == was->id; // it was here all along
  if (!s->cut && !s->over && stood && !g->vi.vis) walk_tip(g, TIP_WALK, g->vi.cur, s->keys, by); // lighting is no walk
  s->over = true;
}

// what a cut may not take with it: every cell that is something, and every letter of plain text
typedef struct { uint16_t n[KD_PICK + 1][MAX_THING]; int text; } Tally;

static void tally(const Buf *b, Tally *t) {
  memset(t, 0, sizeof *t);
  for (int r = 0; r < b->n; r++)
    for (int c = 0; c < b->row[r].len; c++) {
      const Cell *x = &b->row[r].c[c];
      if (x->kind == KD_NONE) t->text += x->ch != ' ';
      else if (x->kind <= KD_PICK && x->id < MAX_THING) t->n[x->kind][x->id]++;
    }
}

static bool foe(int kind) { return kind == KD_FOE || kind == KD_WALKER || kind == KD_BOSS || kind == KD_SPIT || kind == KD_GROW; }

// a foe died. say so if the stretch that killed it could have been shorter
void shade_killed(Game *g, int id) {
  Shade *s = &g->shade;
  int n = s->keys, kind = g->th[id].kind;
  bool was_over = s->over;
  s->over = true;
  if (was_over || g->rewound || n <= WASTE || s->dim) return; // a kill made by turning time back is no kill to better
  if (room_cut(g) || g->w.scr[g->scr].once) return; // it gives to one kind of stroke here, and the room has said which
  static Tally had, has, now;
  tally(&s->buf, &had);
  tally(&g->vi.buf, &now);
  int hp = had.n[kind][id];
  if (!hp) return; // it was not here when the stretch began: u brought it back
  Pos first = {-1, 0};
  for (int r = 0; r < s->buf.n && first.r < 0; r++)
    for (int c = 0; c < s->buf.row[r].len && first.r < 0; c++)
      if (s->buf.row[r].c[c].kind == kind && s->buf.row[r].c[c].id == id) first = (Pos){r, c};

  // the ways to it: from where the hero stood, from its first letter, from where the hero began to cut
  char pre[3][SHADE_TIP] = {""}, pre_show[3][2 * SHADE_TIP] = {""};
  int pres = 1;
  if (!s->live) {
    Pos rest = s->rest;
    if (walk(g, &first, false, n - WASTE - 1, false, false, pre[pres], pre_show[pres])) pres++;
    if (!same(rest, first) && walk(g, &rest, false, n - WASTE - 1, false, false, pre[pres], pre_show[pres])) pres++;
  }
  // the strokes that might take it whole. the hero's own last one is tried too. where there is no light
  // but the hero's own, only a stroke over a selection cuts a foe: those are the ones tried
  bool night = g->w.scr[g->scr].night;
  char cmd[14][SHADE_TIP] = {"x", "", "dw", "de", "dW", "dE", "D", "dd", "diw", "daw", "diW", "daW", ""};
  static const char *const lit[13] = {"vd", "", "ved", "vEd", "v$d", "Vd", "viwd", "vawd", "viWd", "vaWd", "vipd", "vapd", ""};
  for (int i = 0; night && i < 13; i++) snprintf(cmd[i], SHADE_TIP, "%s", lit[i]);
  if (hp > 1) snprintf(cmd[1], SHADE_TIP, night ? "v%dld" : "%dx", night ? hp - 1 : hp);
  const Rec *dot = &g->vi.dot;
  bool typed = dot->n > 0 && dot->n < 8 && dot->reg == REG_NONE && !dot->vis; // a stroke over a selection is not its last key alone
  for (int i = 0; typed && i < dot->n; i++) typed = dot->key[i] > ' ' && dot->key[i] < 127;
  if (typed) {
    int o = dot->count ? snprintf(cmd[12], SHADE_TIP, "%d", dot->count) : 0;
    for (int i = 0; i < dot->n && o < SHADE_TIP - 1; i++) cmd[12][o++] = (char)dot->key[i];
  }
  char best[SHADE_TIP] = "", best_show[3 * SHADE_TIP] = "";
  int best_len = n - WASTE + 1;
  Vi *v = &sv;
  for (int p = 0; p < pres; p++)
    for (int c = 0; c < 13; c++) {
      int len = (int)(strlen(pre[p]) + strlen(cmd[c]));
      if (!cmd[c][0] || len >= best_len || len >= SHADE_TIP || (s->live && len > 1)) continue;
      char keys[2 * SHADE_TIP];
      snprintf(keys, sizeof keys, "%.*s%.*s", SHADE_TIP - 1, pre[p], SHADE_TIP - 1, cmd[c]);
      scratch(g, v);
      bool ok = true;
      for (const char *k = keys; *k && ok; k++) ok = !(vi_key(v, (unsigned char)*k) & (EV_BELL | EV_LOCKED | EV_NOKEY));
      if (!ok || !vi_idle(v) || v->mode != MODE_NORMAL || v->vis || (night && !v->lit)) continue;
      tally(&v->buf, &has);
      for (int k = 0; k <= KD_PICK && ok; k++) // every foe the hero's stroke felled must fall: a beast of three rows is not one row
        for (int i = 0; foe(k) && i < MAX_THING && ok; i++)
          if (had.n[k][i] && !now.n[k][i]) ok = !has.n[k][i], has.n[k][i] = had.n[k][i];
      if (!ok || memcmp(&had, &has, sizeof had)) continue; // some of it still stands, or it took something else with it
      best_len = len;
      snprintf(best, sizeof best, "%.*s", SHADE_TIP - 1, keys);
      snprintf(best_show, sizeof best_show, "%.*s%s%.*s", 2 * SHADE_TIP - 1, pre_show[p], p ? " " : "", SHADE_TIP - 1, cmd[c]);
    }
  if (best[0]) tell(g, TIP_KILL, best, best_show, best_len, n, first, id);
}

// vi took a key. called before the world moves
void shade_typed(Game *g, int ev) {
  Shade *s = &g->shade;
  s->keys++;
  if (g->vi.via == '/' || g->vi.via == '?') s->lined = true;
  bool deed = ev & (EV_CHANGED | EV_YANKED | EV_MARKED | EV_REEL); // a yank is a deed too, and a mark, and a reel: the keys that led to it were not a walk
  s->cut_now = deed && !s->cut;
  if (deed) s->cut = true;
}

static bool wounded(const Game *g) {
  for (int i = 1; i <= g->nth; i++) {
    const Thing *t = &g->th[i];
    if (foe(t->kind) && t->hp && t->hp < t->hp0) return true;
  }
  return false;
}

// and the world has moved. a stretch that ended on this key begins again from here
void shade_settle(Game *g) {
  Shade *s = &g->shade;
  bool rests = g->vi.mode == MODE_NORMAL && vi_idle(&g->vi);
  if (s->cut_now && !s->over) walk_tip(g, TIP_CUT, s->rest, s->rest_keys, false); // the walk to where the cutting began
  s->cut_now = false;
  if (s->over && !rests) return; // ended in the middle of writing: the next begins when the hand is free
  if (s->over || (s->cut && rests && !wounded(g))) { // a change that is done, and no half-made kill
    shade_begin(g);
  } else if (!s->cut && rests && !g->vi.vis) { // where a light was struck is where the walk ended
    s->rest = g->vi.cur;
    s->rest_keys = s->keys;
  }
}
