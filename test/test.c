// tests for the core. no framework: every CHECK that fails prints a line and the run exits 1.
//   viquest-test test/golden.txt        run everything
//   viquest-test play [+]SCREEN KEYS [trace|picture]   show a screen after typing KEYS (for writing proofs). +: hold every item
//   viquest-test cases N [SEED]         print N random engine cases for tools/golden.sh
//   viquest-test golden FILE            hold the engine to vim's answers in FILE and nothing else, however few
//   viquest-test solve SCREEN [KEYS] [DEPTH]          the shortest unhurt way through, by full search
//   viquest-test beam SCREEN KEYS [DEPTH] [WIDTH]     an unhurt way through a room too alive for that
//   viquest-test run KEYS|N [trace|picture]           play from the title: KEYS, or the first N keys of the embedded replay
//   viquest-test fuzz KEYS [SEED]       a longer soak of random keys
#include "game.h"
#include "item.h"
#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int fails, checks;
static bool same_pos(Pos a, Pos b) { return a.r == b.r && a.c == b.c; }
#define CHECK(cond, ...) \
  do { \
    checks++; \
    if (!(cond)) { \
      fails++; \
      printf("FAIL %s:%d: ", __FILE__, __LINE__); \
      printf(__VA_ARGS__); \
      puts(""); \
    } \
  } while (0)

static Game g; // big, so not on the stack

// one of the messages from the last key holds this text
static bool game_said(const Game *gm, const char *part) {
  for (int i = 0; i < MSG_N; i++)
    if (gm->msg[i].seq == gm->seq && gm->msg[i].text[0] && strstr(gm->msg[i].text, part)) return true;
  return false;
}

// the registers share one pool and the undo records another, and each is kept packed as texts come and go. a slip
// there breaks nothing at once: a register would pour another's letters, a u put back the wrong rows. so the
// pools are read whole: every register and every record holds the rows it counts, none wider than a row, none
// sharing a letter with another, and no letter in a pool is nobody's. NULL: all is well
static const char *pools_wrong(const Vi *v) {
  int sum = 0, end = 0;
  for (int i = 0; i < REG_N; i++) {
    const Reg *x = &v->regs[i];
    if (!x->rows) continue;
    if (x->off + x->len > v->rused) return "a register runs past what the pool holds";
    int o = x->off;
    for (int r = 0; r < x->rows; r++) {
      if (o >= x->off + x->len) return "a register holds fewer rows than it counts";
      if (v->rpool[o] > BUF_COLS) return "a register's row is wider than a row can be";
      o += 1 + v->rpool[o] * (int)sizeof(Cell);
    }
    if (o != x->off + x->len) return "a register's rows do not fill it";
    for (int k = 0; k < i; k++)
      if (v->regs[k].rows && v->regs[k].off < x->off + x->len && x->off < v->regs[k].off + v->regs[k].len) return "two registers share letters";
    sum += x->len;
  }
  if (sum != v->rused) return "the register pool holds letters no register owns";
  if (v->un_at < 0 || v->un_at > v->un_n || v->un_n > UNDO_N) return "the undo records are miscounted";
  for (int i = 0; i < v->un_n; i++) {
    const Undo *e = &v->un[i];
    if (e->off != end) return "an undo record does not begin where the one before it ends";
    int o = e->off;
    for (int r = 0; r < e->nold; r++) {
      if (o >= e->off + e->len) return "an undo record holds fewer rows than it counts";
      if (v->upool[o] > BUF_COLS) return "an undo record's row is wider than a row can be";
      o += 1 + v->upool[o] * (int)sizeof(Cell);
    }
    if (o != e->off + e->len) return "an undo record's rows do not fill it";
    end = e->off + e->len;
  }
  if (end > UNDO_POOL) return "the undo records run past their pool";
  return NULL;
}

static uint32_t rng_state = 0x9e3779b9u;
static uint32_t rng(void) {
  rng_state ^= rng_state << 13;
  rng_state ^= rng_state >> 17;
  rng_state ^= rng_state << 5;
  return rng_state;
}

// "ab c\nde" with a literal backslash-n between rows
static void load_text(Vi *v, const char *t) {
  vi_init(v);
  v->keys = ~0ull;
  buf_push(&v->buf, 0, (Cell){'a', 0, 0}); // as the answer key does it: every case starts with x as the last change
  vi_key(v, 'x');
  vi_fresh(v);
  memcpy(v->spat, "ZXZ", 4); // and the :s the answer key made before, which found nothing, and the line it typed
  memcpy(v->sub_old, "XZX", 4);
  memcpy(v->sub_prev, "XZX", 4);
  v->sub_had = v->sub_err = true;
  memcpy(v->cmd_last, "\"", 2);
  v->li_has = 1, v->li_n = 0; // and i<Esc>: the last writing is there, and empty
  v->reg_last = REG_NONE;
  memset(v->regs, 0, sizeof v->regs);
  v->rused = 0;
  int r = 0;
  for (; *t; t++) {
    if (t[0] == '\\' && t[1] == 'n') {
      r++;
      t++;
      if (r < BUF_ROWS) v->buf.n = r + 1;
    } else {
      buf_push(&v->buf, r, (Cell){*t, 0, 0});
    }
  }
}

static void dump_text(const Vi *v, char *out, size_t n) {
  size_t o = 0;
  for (int r = 0; r < v->buf.n; r++) {
    if (r && o + 2 < n) out[o++] = '\\', out[o++] = 'n';
    for (int c = 0; c < v->buf.row[r].len && o + 1 < n; c++) out[o++] = v->buf.row[r].c[c].ch;
  }
  out[o] = 0;
}

// real vim's answers, made by tools/golden.sh: before \t r,c \t keys \t after \t r,c
static void test_golden(const char *path, bool few) {
  FILE *f = fopen(path, "r");
  CHECK(f != NULL, "cannot open %s (run: make golden)", path);
  if (!f) return;
  char *line = NULL, got[BUF_ROWS * (BUF_COLS + 2)];
  size_t cap = 0;
  int n = 0, full = 0;
  static Vi v;
  // a line may be any length: a text that vim let grow past all bounds (a :s that writes itself in again, played
  // over and over) is one line still, and a case like any other. the engine refused to grow, and it is set aside
  while (getline(&line, &cap, f) >= 0) {
    line[strcspn(line, "\n")] = 0;
    char *fld[5];
    int k = 0;
    for (char *p = line; k < 5; k++) {
      fld[k] = p;
      char *tab = strchr(p, '\t');
      if (!tab) break;
      *tab = 0;
      p = tab + 1;
    }
    int r, c, er, ec, ar = 0, ac = 0, got_n = 0;
    char mode = 0; // a selection left open: its kind and where it began
    bool whole = k == 4 && sscanf(fld[1], "%d,%d", &r, &c) == 2 && ((got_n = sscanf(fld[4], "%d,%d,%c,%d,%d", &er, &ec, &mode, &ar, &ac)) == 2 || got_n == 5);
    if (!whole) { // a file cut short or written over is no answer key
      CHECK(!*line, "golden: a line that is no case: %.60s", line);
      continue;
    }
    bool odd = false;
    load_text(&v, fld[0]);
    v.cur = (Pos){r, c};
    v.want = c;
    mark_reset(&v); // as the answer key does it: no marks, and '' leads to where the case begins
    v.sel_mode = 'v', v.sel_rows = v.sel_cols = 1, v.svcol = v.evcol = 0; // and the last selection one cell, by the letter
    for (const char *s = fld[2]; *s;) { // commands are split by spaces. a real space key is <Space>
      if (*s == ' ') { // a command vim is left waiting in gets an esc when the typed keys run out
        s++;
        v.svcol = v.evcol = 0; // each command is its own :normal, and vim's operator forgets the columns it measured
        if (v.mode != MODE_NORMAL || !vi_idle(&v)) vi_key(&v, K_ESC);
      } else if (!strncmp(s, "<F5>", 4)) { // typed text follows: skip it when the command did not start insert mode
        s += 4;
        // a command still half typed (a in a selection, waiting for the thing to take, or a c for a selection that
        // was no longer on, waiting for its move): vim takes <F5> for its next key, unmapped, and runs the text as
        // commands. on a line being typed after : / ? the text only joins the line, which the <Esc> then drops
        if (v.mode == MODE_NORMAL && (v.op || v.wait)) odd = true;
        if (v.mode != MODE_INSERT) s += strcspn(s, " ");
      } else {
        int key = keys_next(&s);
        if (key >= K_OTHER) odd = true; // an arrow: vim's, and no key of this engine's
        int ev = vi_key(&v, key);
        if (v.miss == MISS_ODD || v.miss == MISS_MARK_ODD) odd = true;
        if (ev & EV_HOST) odd = true; // a line the game reads (vim's :read, say, saves for u before it fails): vim's answer is no key to it
      }
    }
    if (v.mode != MODE_NORMAL || !vi_idle(&v)) vi_key(&v, K_ESC);
    CHECK(!pools_wrong(&v), "golden: [%s] at %s keys [%s]: %s", fld[0], fld[1], fld[2], pools_wrong(&v)); // set aside or not
    if (v.full || v.wart || v.gap || odd) { // outgrew the engine's buffer, or met a vim habit or a pattern left out on purpose: proves nothing
      if (getenv("ASIDE")) printf("ASIDE %c%c%c%c %s\n", v.full ? 'f' : '-', v.wart ? 'w' : '-', v.gap ? 'g' : '-', odd ? 'o' : '-', fld[2]);
      full++;
      continue;
    }
    dump_text(&v, got, sizeof got);
    if (mode == 'b') mode = K_CTRL_V;
    bool lit = v.vis == mode && (!mode || (v.vis_at.r == ar && v.vis_at.c == ac));
    CHECK(!strcmp(got, fld[3]) && v.cur.r == er && v.cur.c == ec && lit,
          "golden: [%s] at %d,%d keys [%s]: vim [%s] %s  ours [%s] %d,%d,%c,%d,%d", fld[0], r, c, fld[2], fld[3], fld[4], got, v.cur.r, v.cur.c, v.vis ? v.vis : '-',
          v.vis_at.r, v.vis_at.c);
    n++;
  }
  free(line);
  fclose(f);
  CHECK(few || n >= 100, "golden: only %d cases in %s", n, path);
  CHECK(n < 100 || full * 50 <= n, "golden: %d cases were set aside", full);
  printf("golden: %d cases, %d more set aside\n", n, full);
}

static void feed(const char *keys) {
  for (int k; (k = keys_next(&keys));) game_key(&g, k);
}

// what the hero is sure to hold on a screen: the start kit plus what the data promises
static uint32_t kit_of(const ScrDef *d) { return 1u << IT_HANDS | 1u << IT_KNIFE | d->kit; }

// how many lines a text needs once wrapped by words to a width
static int lines_needed(const char *t, size_t max) {
  int n = 0;
  while (*t) {
    size_t len = strlen(t), cut = len;
    if (len > max) {
      cut = max;
      while (cut > 0 && t[cut] != ' ') cut--;
      if (cut == 0) cut = max;
    }
    t += cut;
    while (*t == ' ') t++;
    n++;
  }
  return n;
}

// the longest run of one key in a key log: 4 for "jllllk"
static int longest_run(const char *keys) {
  int best = 0, run = 0, last = 0;
  for (int k; (k = keys_next(&keys));) {
    run = k == last ? run + 1 : 1;
    last = k;
    if (run > best) best = run;
  }
  return best;
}

static void test_world(void) {
  static World cut; // words too long to keep whole are refused when the world is read, never cut short
  static char src[TEXT_MAX + 32];
  int at = snprintf(src, sizeof src, "screen a\nsay ");
  memset(src + at, 'x', TEXT_MAX);
  src[at + TEXT_MAX] = '\n';
  CHECK(!world_parse(&cut, src) && strstr(cut.err, "too long"), "world: a say of %d letters was not refused: %s", TEXT_MAX, cut.err);
  src[at + TEXT_MAX - 1] = '\n';
  src[at + TEXT_MAX] = 0;
  CHECK(world_parse(&cut, src) || !strstr(cut.err, "too long"), "world: a say of %d letters, which fits, was refused", TEXT_MAX - 1);
  // u is never turned away, and takes a walker with the row it walked into: so none walks where foes give to one way only
  static const char *const gate[] = {"", "cut blade\n", "night\n", "once\n"};
  for (int i = 0; i < 4; i++) {
    snprintf(src, sizeof src, "screen a\nzone z\nkit blade echo\n%smap\n|@ r\ntag\n|@ W\n", gate[i]);
    bool ok = world_parse(&cut, src);
    CHECK(i ? !ok && strstr(cut.err, "a walker where") : ok || !strstr(cut.err, "a walker where"), "world: a walker and \"%.*s\": %s", (int)strcspn(gate[i], "\n"), gate[i], ok ? "taken" : cut.err);
  }
  CHECK(game_init(&g), "world: %s", g.w.err);
  bool reach[MAX_SCR] = {true};
  for (bool more = true; more;) { // every screen can be walked to from the first
    more = false;
    for (int i = 0; i < g.w.n; i++)
      for (int k = 1; k <= MAX_DOOR && reach[i]; k++)
        if (g.w.scr[i].door[k].used && !reach[g.w.scr[i].door[k].to_scr]) reach[g.w.scr[i].door[k].to_scr] = more = true;
  }
  for (int i = 0; i < g.w.n; i++) {
    const ScrDef *d = &g.w.scr[i];
    CHECK(reach[i], "%s: no door leads here", d->name);
    CHECK(d->title[0] && d->zone[0] && d->say[0] && d->hint[0], "%s: needs title, zone, say and hint", d->name);
    // the log is 3 rows of 56 under a tall page, and 8 rows of 38 beside the map under an arena
    size_t log_w = d->arena ? 38 : 56;
    int log_h = d->arena ? 5 : 3;
    CHECK(lines_needed(d->say, log_w) <= log_h, "%s: say does not fit the log", d->name);
    CHECK(lines_needed(d->hint, log_w) <= log_h, "%s: hint does not fit the log", d->name);
    CHECK(lines_needed(d->mono, log_w) <= log_h, "%s: what it says with no colour does not fit the log", d->name);
    CHECK(strlen(d->title) <= 22, "%s: title is too long for the top bar", d->name);
    CHECK(d->rows <= RM_ROWS && d->cols <= RM_COLS, "%s: %dx%d does not fit the map pane", d->name, d->cols, d->rows);
    if (d->nwave) { // only a sealed room remembers that it was beaten
      bool seals = false;
      for (int k = 1; k <= MAX_DOOR; k++) seals |= d->door[k].used && d->door[k].slay;
      CHECK(seals, "%s: waves, and no door that seals until they are beaten", d->name);
    }
    CHECK(longest_run(d->solve) < 4, "%s: its proof holds one key down %d times. no room may ask for that", d->name, longest_run(d->solve));
    if (d->arena) { // doors sit in the middle of their walls, and nowhere else
      static const int at_r[] = {0, 0, DOOR_ROW, ROOM_H - 1, DOOR_ROW}, at_c[] = {0, DOOR_COL, ROOM_W - 1, DOOR_COL, 0};
      for (int r = 0; r < d->rows; r++)
        for (int c = 0; c < d->cols; c++) {
          int k = d->tag[r][c] - '0';
          if (k >= DR_N && k <= DR_W) CHECK(r == at_r[k] && c == at_c[k], "%s: door %d is not in the middle of its wall (%d,%d)", d->name, k, r, c);
        }
      for (int k = DR_N; k <= DR_W; k++)
        if (d->door[k].used) CHECK(d->tag[at_r[k]][at_c[k]] == '0' + k, "%s: door %d has a line but no cell in its wall", d->name, k);
      for (int k = DR_N; k <= DR_W; k++) // the glyph the wall puts back when a row is mended
        if (d->door[k].used) CHECK(d->map[at_r[k]][at_c[k]] == (d->door[k].crack ? ':' : " ^>v<"[k]), "%s: door %d is not drawn as its wall draws it", d->name, k);
    }
    for (int r = 0; r < d->rows; r++)
      for (int c = 0; c < d->cols && d->map[r][c]; c++)
        if (tag_kind(d->tag[r][c]) == KD_LOCK)
          CHECK(strchr("[](){}<>\"'`", d->map[r][c]) != NULL, "%s: the lock post at %d,%d is not a bracket or a quote: %c", d->name, r, c, d->map[r][c]);
    for (int k = 0; k < d->nlock; k++) CHECK(strlen(d->want[k]) <= 30, "%s: lock %d wants more than fits in one message", d->name, k + 1);
    for (int k = 1; k <= MAX_DOOR; k++) {
      const DoorDef *o = &d->door[k];
      if (!o->used) continue;
      const DoorDef *back = &g.w.scr[o->to_scr].door[o->to_door];
      CHECK(back->used, "%s: door %d leads to %s door %d, which is not there", d->name, k, o->to_name, o->to_door);
      if (!o->out) CHECK(back->to_scr == i && back->to_door == k, "%s: door %d is not answered by %s door %d", d->name, k, o->to_name, o->to_door);
    }
  }
  for (int i = 0; i < SK_N; i++) {
    CHECK(strlen(key_help[i]) <= 44, "key help too long for the codex: %s", key_help[i]);
    CHECK(strlen(key_keys[i]) <= 9, "key name too long for the codex: %s", key_keys[i]);
  }
  // ^A is how a key held with ctrl is written, and no one is born knowing it: the first line to use it says so
  for (int i = 0; i < SK_N; i++) {
    const char *hat = strchr(key_keys[i], '^');
    if (!hat || !isupper((unsigned char)hat[1])) continue;
    CHECK(strstr(key_help[i], "ctrl"), "the first key written with ^ does not say that ^ is ctrl: %s", key_help[i]);
    break;
  }
  // "you found the NAME. BLURB." in a card fifty wide, a space clear of each edge
  for (int i = 0; i < IT_N; i++) CHECK(strlen(item_name[i]) + strlen(item_blurb[i]) <= 33, "item card headline too long: %s", item_name[i]);
  for (int z = 0; z < g.w.nzone; z++) { // a sigil for every sigil door, so no door can be left shut for want of one
    int sigils = 0, doors = 0;
    for (int i = 0; i < g.w.n; i++) {
      if (g.w.scr[i].zid != z) continue;
      sigils += g.w.scr[i].pick == PK_SIGIL;
      for (int k = 1; k <= MAX_DOOR; k++) doors += g.w.scr[i].door[k].used && g.w.scr[i].door[k].sigil;
    }
    CHECK(sigils * 2 >= doors, "zone %s: %d sigils for %d sides of sigil doors", g.w.zone[z], sigils, doors);
  }
}

// every proof: the given keys clear the screen in exactly par keys, unhurt, with only what the hero would hold
static void test_proofs(void) {
  int n = 0;
  for (int i = 0;; i++) {
    game_init(&g);
    if (i >= g.w.n) break;
    const ScrDef *d = &g.w.scr[i];
    if (!d->solve[0]) continue;
    g.items = kit_of(d);
    g.state = ST_PLAY;
    for (int z = 0; z < MAX_ZONE; z++) g.sigils[z] = 1; // a proof may walk through a sigil door
    g.unlocked[i] = (uint8_t)(1u << d->enter);          // and the way it came in was open, or it would not be here
    room_enter(&g, i, d->enter);
    int typed = 0;
    const char *s = d->solve;
    for (int k; (k = keys_next(&s)); typed++) game_key(&g, k);
    CHECK(typed == d->nkeys, "%s: proof is %d keys, its line says %d", d->name, typed, d->nkeys);
    if (d->leave) CHECK(g.scr == d->door[d->leave].to_scr && g.scr != i, "%s: proof did not leave by door %d (in %s)", d->name, d->leave, g.w.scr[g.scr].name);
    else CHECK(g.state == ST_CARD && g.heart_taken[i], "%s: proof did not take the heart", d->name);
    CHECK(d->chest < 0 || g.chest_taken[i], "%s: proof left the chest shut", d->name);
    CHECK(!d->pick || g.picked[i], "%s: proof left what lies here", d->name);
    CHECK(g.hearts >= START_HEARTS && g.deaths == 0, "%s: proof got hurt", d->name);
    CHECK(g.shade.told == 0, "%s: the shade knows shorter keys than the proof: %s", d->name, g.shade.tip);
    n++;
  }
  printf("proofs: %d screens\n", n);
}

// what can be reached from the way in, never stepping on the void, with the moves every hero holds there:
// h j k l in the old rooms, and the boots' dashes too in an arena (their line wraps cross a careless pit).
// the real engine does the moving, so short rows and the column j and k remember count as they do in play
static void walkable(int scr, bool seen[RM_ROWS][RM_COLS]) {
  enum { W = RM_COLS + 1 };
  static bool done[RM_ROWS][RM_COLS][W + 1];
  static struct { Pos p; int want; } q[RM_ROWS * RM_COLS * (W + 1)];
  const ScrDef *d = &g.w.scr[scr];
  g.items = 1u << IT_HANDS | (d->arena ? 1u << IT_BOOTS : 0);
  g.state = ST_PLAY;
  g.scr = -1;
  room_enter(&g, scr, d->solve[0] ? d->enter : d->door[1].used ? 1 : 0);
  memset(seen, 0, sizeof(bool) * RM_ROWS * RM_COLS);
  memset(done, 0, sizeof done);
  int head = 0, tail = 0;
  q[tail].p = g.vi.cur;
  q[tail++].want = g.vi.cur.c;
  done[g.vi.cur.r][g.vi.cur.c][g.vi.cur.c] = true;
  while (head < tail) {
    Pos p = q[head].p;
    int want = q[head++].want;
    seen[p.r][p.c] = true;
    for (const char *k = d->arena ? "hjklwbeWBE" : "hjkl"; *k; k++) {
      g.vi.cur = p;
      g.vi.want = want;
      vi_key(&g.vi, *k);
      Pos n = g.vi.cur;
      int nw = g.vi.want > W ? W : g.vi.want;
      const Cell *x = buf_at(&g.vi.buf, n);
      if (x && (x->kind == KD_VOID || x->kind == KD_RING)) continue;
      if (x && x->kind == KD_DOOR && same_pos(n, p) == false && (d->door[x->id].sigil || d->door[x->id].hook || d->door[x->id].call)) { // a shut door is a wall
        seen[n.r][n.c] = true;
        continue;
      }
      if (done[n.r][n.c][nw]) continue;
      done[n.r][n.c][nw] = true;
      q[tail].p = n;
      q[tail++].want = nw;
    }
  }
}

// the void really gates what it claims to gate, and nothing else is cut off by accident
static void test_gates(void) {
  game_init(&g);
  bool seen[RM_ROWS][RM_COLS];
  for (int i = 0; i < g.w.n; i++) {
    const ScrDef *d = &g.w.scr[i];
    walkable(i, seen);
    bool door[MAX_DOOR + 1] = {false}; // a door spelled as a word is reached when any letter of it is
    for (int r = 0; r < d->rows; r++)
      for (int c = 0; c < d->cols; c++)
        if (tag_kind(d->tag[r][c]) == KD_DOOR && seen[r][c]) door[d->tag[r][c] - '0'] = true;
    for (int k = 1; k <= MAX_DOOR; k++) {
      bool want_far = d->far >> k & 1 || (d->door[k].hook && !d->arena);
      if (d->door[k].used) CHECK(door[k] != want_far, "%s: door %d %s on foot", d->name, k, want_far ? "can be reached" : "cannot be reached");
    }
    for (int r = 0; r < d->rows; r++)
      for (int c = 0; c < d->cols; c++) {
        char t = d->tag[r][c];
        int kind = tag_kind(t);
        if (kind == KD_HEART) {
          CHECK(seen[r][c] != d->far_heart, "%s: the heart %s on foot", d->name, d->far_heart ? "can be reached" : "cannot be reached");
        } else if (kind == KD_PICK) {
          CHECK(seen[r][c] != d->far_pick, "%s: the pick %s on foot", d->name, d->far_pick ? "can be reached" : "cannot be reached");
        } else if (kind == KD_CHEST) {
          CHECK(seen[r][c], "%s: the chest cannot be reached on foot", d->name);
        }
      }
  }
}

// put the hero in a screen holding every item, then type
static void in_room(const char *name, const char *keys) {
  game_init(&g);
  g.items = ~0u;
  g.state = ST_PLAY;
  int i = world_find(&g.w, name);
  room_enter(&g, i, g.w.scr[i].solve[0] ? g.w.scr[i].enter : g.w.scr[i].door[1].used ? 1 : 0);
  feed(keys);
}

static int cells_of(int kind) {
  int n = 0;
  for (int r = 0; r < g.vi.buf.n; r++)
    for (int c = 0; c < g.vi.buf.row[r].len; c++) n += g.vi.buf.row[r].c[c].kind == kind;
  return n;
}

// the promises the new keys must not break: nothing can be copied into being, taken twice, or farmed
static void test_rules(void) {
  in_room("hut", "yyP");
  CHECK(g.vi.buf.n == ROOM_H && cells_of(KD_DOOR) == 1, "rules: a door was copied by yy and P (%d doors)", cells_of(KD_DOOR));
  in_room("hut", "wyiwP");
  CHECK(room_foes(&g) == 1 && g.th[1].hp == g.th[1].hp0, "rules: a monster grew from its own copy (%d of %d)", g.th[1].hp, g.th[1].hp0);

  in_room("under", "4j0jxl<CR>");
  int had = g.max_hearts;
  feed("ulll0lll");
  CHECK(had == START_HEARTS + 1 && g.max_hearts == had && cells_of(KD_HEART) == 0, "rules: u brought a taken heart back (%d hearts)", g.max_hearts);

  in_room("hut", "wdw");
  CHECK(room_foes(&g) == 0 && g.flow == 1, "rules: dw did not kill the straw");
  feed("u");
  CHECK(room_foes(&g) == 1 && g.th[1].hp == g.th[1].hp0, "rules: u did not bring the straw back to life");
  feed("dw");
  CHECK(room_foes(&g) == 0 && g.flow == 1, "rules: a kill made twice gave flow (x%d)", g.flow);

  in_room("hut", "ww26la");
  int hut = g.scr;
  feed("x<Esc>");
  CHECK(g.scr == hut && g.vi.mode == MODE_NORMAL, "rules: writing next to a door walked through it");
  feed("ll");
  CHECK(g.scr != hut, "rules: the door stopped working after writing beside it");

  in_room("page1", "Gwdw");
  CHECK(room_locks(&g, true) == 1 && room_clear(&g), "rules: a mended lock does not read true");
  feed("u");
  CHECK(room_locks(&g, true) == 0, "rules: u did not turn the lock back");
  in_room("page1", "Gx");
  CHECK(room_locks(&g, true) == 0 && game_said(&g, "post"), "rules: cutting a lock's post went unsaid");
  feed("u");
  CHECK(!g.warned && cells_of(KD_LOCK) == 2, "rules: u did not mend the cut post");
  in_room("page3", "4jjA<Space>open<Space><Space><Esc>jIit<Space><Esc>0i<Space><Space><Esc>");
  CHECK(room_locks(&g, true) == 1, "rules: blanks at the ends of a lock's rows were counted");
  in_room("page6", "3jdd");
  CHECK(g.hearts == START_HEARTS - 1 && cells_of(KD_BOSS) == 12 && game_said(&g, "lashes back"), "rules: one blot cut alone was not turned away at the cost of a heart (%d hearts, %d letters)", g.hearts, cells_of(KD_BOSS));

  in_room("hut", "wK");
  CHECK(game_said(&g, "hit point"), "rules: K on a monster does not say what it is");
  // a word of the game's own is said where it is first met: flow at its first rung, and on the keys page the
  // two commands of the bar that do not name what they do
  in_room("hut", "w");
  g.flow = 1, g.last_kill = g.tick;
  feed("dw");
  CHECK(g.flow == 2 && game_said(&g, "two quick kills") && game_said(&g, "heals"), "rules: the first flow (x%d) does not say what flow is", g.flow);
  in_room("hut", ":keys<CR>");
  static Screen page;
  game_draw(&g, &page);
  char foot[SCR_W + 1];
  for (int c = 0; c < SCR_W; c++) foot[c] = page.px[SCR_H - 2][c].ch < 128 ? (char)page.px[SCR_H - 2][c].ch : '?';
  foot[SCR_W] = 0;
  CHECK(g.state == ST_CARD && strstr(foot, ":e! winds the room back"), "rules: the keys page does not say what :e! does: %s", foot);
  // the first room says so in as many words
  in_room("hut", "whkjkjkjkjlhlh");
  CHECK(g.hearts == START_HEARTS && room_foes(&g) == 1, "rules: the hay hurt a hero who stood by it (%d hearts)", g.hearts);

  // u after a walker has moved on: it must not be there twice, and the stale copy is not a kill
  in_room("field", "lx");
  int rats = room_foes(&g);
  feed("jjkku");
  int now = 0;
  for (int i = 1; i <= g.nth; i++) now += g.th[i].kind == KD_WALKER && g.th[i].hp > 0;
  CHECK(cells_of(KD_WALKER) == now && room_foes(&g) <= rats, "rules: u left a walker in two places (%d cells, %d alive)", cells_of(KD_WALKER), now);
}

static void test_replay(void) {
  CHECK(game_selfcheck(&g), "replay: stopped in %s, state %d", g.scr >= 0 ? g.w.scr[g.scr].name : "title", g.state);
  CHECK(g.deaths == 0, "replay: died %d times", g.deaths);
  for (int i = 0; i < g.w.n; i++)
    if (g.w.scr[i].chest >= 0) CHECK(g.chest_taken[i], "replay: never opened the chest in %s", g.w.scr[i].name);
}

// a save read back gives the same hero. a damaged one is refused and leaves a fresh game
static void test_save(void) {
  static char a[SAVE_MAX], b[SAVE_MAX];
  static Game h;
  game_selfcheck(&g);
  size_t n = game_save(&g, a, sizeof a);
  CHECK(n > 0, "save: nothing written");
  game_init(&h);
  CHECK(game_load(&h, a), "save: a fresh save does not load");
  h.state = ST_PLAY;
  room_enter(&h, h.resp_scr, h.resp_door);
  CHECK(game_save(&h, b, sizeof b) == n && !strcmp(a, b), "save: loading and saving again changed it");
  CHECK(h.items == g.items && h.max_hearts == g.max_hearts && h.ended == g.ended, "save: the hero came back different");
  a[n / 2] ^= 1;
  CHECK(!game_load(&h, a), "save: a damaged save was accepted");
  CHECK(h.items == (1u << IT_HANDS | 1u << IT_KNIFE) && !h.resumed, "save: a refused save still changed the game");
  CHECK(!game_load(&h, "") && !game_load(&h, "viquest save 1\n"), "save: junk was accepted");
  // a resume wakes the hero with the hearts they had, not the full row: or :q and enter would heal for nothing
  // what a death takes. and with no fewer than a death leaves, or dying would be the better way out
  static const struct { int max, had, wakes; } left[] = {{17, 9, 9}, {17, 2, START_HEARTS}, {17, 0, START_HEARTS}, {3, 1, START_HEARTS}, {8, 8, 8}};
  for (unsigned i = 0; i < sizeof left / sizeof *left; i++) {
    g.max_hearts = left[i].max, g.hearts = left[i].had;
    n = game_save(&g, a, sizeof a);
    game_init(&h);
    CHECK(n > 0 && game_load(&h, a) && h.max_hearts == left[i].max && h.hearts == left[i].wakes, "save: slept at %d of %d hearts, woke at %d of %d", left[i].had, left[i].max, h.hearts, h.max_hearts);
    h.state = ST_PLAY;
    room_enter(&h, h.resp_scr, h.resp_door);
    CHECK(game_save(&h, b, sizeof b) == n && !strcmp(a, b), "save: slept at %d of %d hearts, and saving again on waking changed the save", left[i].had, left[i].max);
  }
  game_init(&h);
  CHECK(game_save(&h, b, sizeof b) == 0, "save: a game not yet started was saved");
  // the fullest save this world can write fits the file, and loads: every room seen and emptied, every door open,
  // every zone's sigils and chart, every item, every mark in the room with the longest name, the longest numbers.
  // one too long is not written at all, and the game would go on without a save and without a word
  int wide = 0;
  for (int i = 1; i < h.w.n; i++)
    if (strlen(h.w.scr[i].name) > strlen(h.w.scr[wide].name)) wide = i;
  h.scr = h.resp_scr = wide;
  for (int k = 1; k <= MAX_DOOR; k++)
    if (h.w.scr[wide].door[k].used) h.resp_door = k;
  h.max_hearts = h.hearts = 40;
  h.deaths = 2147483647;
  h.items = (1u << IT_N) - 1;
  h.ended = true;
  for (int i = 0; i < h.w.n; i++) h.seen[i] = h.opened[i] = h.chest_taken[i] = h.heart_taken[i] = h.picked[i] = true, h.unlocked[i] = 0x7e;
  for (int i = 0; i < h.w.nzone; i++) h.sigils[i] = 9, h.chart[i] = true;
  for (int i = 0; i < 26; i++) h.warp[i] = (Warp){(int16_t)wide, BUF_ROWS - 1, 30000};
  n = game_save(&h, a, sizeof a);
  CHECK(n > 0, "save: the fullest save this world can write does not fit in %d bytes", SAVE_MAX);
  static Game full;
  game_init(&full);
  CHECK(n > 0 && game_load(&full, a), "save: the fullest save does not load");
  full.state = ST_PLAY;
  room_enter(&full, full.resp_scr, full.resp_door);
  CHECK(game_save(&full, b, sizeof b) == n && !strcmp(a, b), "save: the fullest save changes on waking");
}

// a save from before the grid still loads: its rooms count as seen, and the boots it holds bring the tally
static void test_save_old(void) {
  static Game h;
  char t[400];
  int n = snprintf(t, sizeof t, "viquest save 1\nhearts 4\ndeaths 2\nitem hands\nitem knife\nitem boots\nat field 1\nroom hut gold 8\nroom stair4 open chest\n");
  unsigned sum = 2166136261u;
  for (int i = 0; i < n; i++) sum = (sum ^ (unsigned char)t[i]) * 16777619u;
  snprintf(t + n, sizeof t - (size_t)n, "sum %08x\n", sum);
  game_init(&h);
  CHECK(game_load(&h, t), "save: a save from the last version does not load");
  CHECK((h.items >> IT_BOOTS & 1) && (h.items >> IT_TALLY & 1), "save: old boots did not bring the tally");
  CHECK(h.max_hearts == 4 && h.deaths == 2, "save: an old save lost its hearts or deaths");
  CHECK(h.hearts == 4, "save: an old save, which kept no count of the hearts left, woke with %d of 4", h.hearts);
  CHECK(h.seen[world_find(&h.w, "hut")] && h.chest_taken[world_find(&h.w, "stair4")], "save: an old save lost its rooms");
  CHECK(h.resp_scr == world_find(&h.w, "field") && h.resp_door > 0 && h.w.scr[h.resp_scr].door[h.resp_door].used,
        "save: a save from before its room was rebuilt did not wake at a door that room has now (door %d)", h.resp_door);
  // a count of hearts left that no game could have written is held to what the hero can have
  static const struct { const char *now; int wakes; } odd[] = {{"now 99\n", 4}, {"now -7\n", START_HEARTS}, {"now x\n", 4}};
  for (unsigned i = 0; i < sizeof odd / sizeof *odd; i++) {
    n = snprintf(t, sizeof t, "viquest save 2\nhearts 4\n%sdeaths 2\nitem hands\nitem knife\nat hut 0\n", odd[i].now);
    sum = 2166136261u;
    for (int k = 0; k < n; k++) sum = (sum ^ (unsigned char)t[k]) * 16777619u;
    snprintf(t + n, sizeof t - (size_t)n, "sum %08x\n", sum);
    game_init(&h);
    CHECK(game_load(&h, t) && h.hearts == odd[i].wakes && h.max_hearts == 4, "save: %.6s woke at %d of %d hearts", odd[i].now, h.hearts, h.max_hearts);
  }
}

static void check_screen(const Screen *s);

// a save changed by hand, by a disk, or by a version to come, with its sum made right again so that every line
// of it is read. whatever is in it the game takes it or turns it down, and what it took is played and saved again
static void test_save_fuzz(int rounds) {
  static Game base, h;
  static Screen s;
  static char good[SAVE_MAX], t[SAVE_MAX + 512], out[SAVE_MAX];
  static const char *const odd[] = {"-1", "0", "7", "12", "41", "64", "255", "30001", "65536", "2147483647", "-2147483648", "99999999999999999999"};
  static const char keys[] = "hjklwbe0$^Gggxddpu.ia\x1b:/n*fo;%}vVy'`mAqa@a\"";
  game_init(&base);
  CHECK(game_selfcheck(&base), "save fuzz: the replay did not reach the end");
  size_t n = game_save(&base, good, sizeof good);
  CHECK(n, "save fuzz: the finished game would not save");
  int took = 0;
  for (int round = 0; n && round < rounds; round++) {
    size_t o = 0;
    for (const char *p = good; strncmp(p, "sum ", 4) && o < sizeof t - 300;) {
      size_t len = strcspn(p, "\n");
      uint32_t pick = rng() % 40; // most lines are left as they are
      for (int times = pick == 0 ? 0 : pick == 1 ? 2 : 1; times > 0; times--) { // a line gone, or there twice
        for (size_t i = 0; i < len; i++) {
          if (pick == 2 && i && p[i - 1] == ' ' && p[i] >= '0' && p[i] <= '9') { // its numbers odd. a digit in a name is no number
            o += (size_t)snprintf(t + o, 24, "%s", odd[rng() % (sizeof odd / sizeof *odd)]);
            while (i + 1 < len && p[i + 1] >= '0' && p[i + 1] <= '9') i++;
          } else {
            t[o++] = pick == 3 && rng() % len == 0 ? (char)(32 + rng() % 95) : p[i]; // a letter wrong
          }
        }
        t[o++] = '\n';
      }
      p += len + 1;
    }
    unsigned sum = 2166136261u;
    for (size_t i = 0; i < o; i++) sum = (sum ^ (unsigned char)t[i]) * 16777619u;
    snprintf(t + o, sizeof t - o, "sum %08x\n", sum);
    game_init(&h);
    if (!game_load(&h, t)) continue;
    took++;
    game_key(&h, K_ENTER);
    for (int k = 0; k < 40 && h.state != ST_QUIT; k++) {
      game_key(&h, keys[rng() % (sizeof keys - 1)]);
      game_draw(&h, &s);
      check_screen(&s);
    }
    CHECK(h.scr < 0 || game_save(&h, out, sizeof out), "save fuzz: a save that was taken could not be saved again");
  }
  CHECK(took > rounds / 2, "save fuzz: %d of %d changed saves were taken: the changes are too rough to reach the lines", took, rounds);
}

static bool whole_arena(void) {
  const Buf *b = &g.vi.buf;
  if (b->n != ROOM_H) return false;
  for (int r = 0; r < ROOM_H; r++)
    if (b->row[r].len != ROOM_W) return false;
  return true;
}

// the void holds still in an arena: the letters do what vi says, and each void is to them what the east wall is
static bool void_held(const Buf *was) {
  const Buf *b = &g.vi.buf;
  if (b->n != was->n) return false;
  for (int r = 0; r < b->n; r++)
    for (int c = 0; c < ROOM_W; c++)
      if ((b->row[r].c[c].kind == KD_VOID) != (was->row[r].c[c].kind == KD_VOID)) return false;
  return true;
}

static bool row_reads(int r, int c, const char *t) {
  for (int i = 0; t[i]; i++)
    if (c + i >= g.vi.buf.row[r].len || g.vi.buf.row[r].c[c + i].ch != t[i]) return false;
  return true;
}

static void test_void(void) {
  static Buf first, cut;
  in_room("stairhead", "2kw"); // on the cairn, the canyon five cells past it
  first = g.vi.buf;
  feed("x");
  CHECK(void_held(&first) && row_reads(1, 8, "airn") && row_reads(1, 12, "            ~~~~"), "void: x before the canyon slid it");
  cut = g.vi.buf;
  feed("u");
  CHECK(!memcmp(g.vi.buf.row, first.row, sizeof(Line) * (size_t)first.n), "void: u did not give the cairn back as it was");
  feed("<C-r>");
  CHECK(!memcmp(g.vi.buf.row, cut.row, sizeof(Line) * (size_t)cut.n), "void: ^R did not cut it again the same way");
  feed("xxxx");
  CHECK(void_held(&first) && row_reads(1, 0, "                        ~~~~"), "void: the whole cairn cut opened a way round the canyon");
  in_room("stairhead", "2kw");
  feed("izzzzzzzzzzzzzzzzzzzz<Esc>");
  CHECK(void_held(&first) && row_reads(1, 8, "zzzzzzzzzzzzzzzz~~~~ ") && g.vi.cur.r == 1 && g.vi.cur.c < 24, "void: what was written before the canyon did not fall in, or the hero went with it (at %d)", g.vi.cur.c);
  in_room("stairhead", "13l20x"); // the heart row, through the canyon
  CHECK(void_held(&first) && row_reads(3, 24, "~~~~heart") && g.vi.cur.c == 13, "void: a cut through the canyon brought the heart across"); // it closes up on its own side
  in_room("stairhead", "2kwo<Esc>");
  CHECK(void_held(&first), "void: a new row moved the void");
  feed("dd");
  CHECK(void_held(&first), "void: a row cut moved the void");
  in_room("stairhead", "2kwy$0P");
  CHECK(void_held(&first), "void: void copied and poured made more of it");
  feed("kjd3j");
  CHECK(void_held(&first) && whole_arena(), "void: cutting rows of it took it away");
  // a light ends when a line after : is begun under it: the landing comes when that line is run, or dropped
  in_room("stairhead", "3w<CR>vb:<Esc>");
  CHECK(game_said(&g, "you fall into the void"), "void: a light ended by a line that was dropped left the hero standing in the void");
  in_room("hut", "0vlB:<Esc>");
  CHECK(g.state == ST_CARD, "void: a light ended by a line that was dropped left the hero on a chest not taken");
  in_room("hut", "0vlB:s/x/y/<CR>");
  CHECK(g.state == ST_CARD, "void: a light ended by a line that was run left the hero on a chest not taken");
  in_room("hut", "0vlB:map<CR>");
  CHECK(g.state == ST_CARD && g.card == CARD_ITEM, "void: a word of the game's own, typed under a light, hid the card of the chest the light ended on (card %d)", g.card);
  // fallen with the door cut away and nothing left to stand on but a bare row: the hero climbs out onto that, not into the void
  in_room("seam", "}}jd}:$d<CR>:1,2d<CR>");
  const Cell *under = buf_at(&g.vi.buf, g.vi.cur);
  CHECK(game_said(&g, "you fall into the void") && !(under && under->kind == KD_VOID), "void: a hero who fell with no door left climbed out into the void at %d,%d", g.vi.cur.r, g.vi.cur.c);
  // flown by a mark onto a heart that answers only to the ladder: turned back, and where they landed is no place to be set back to
  in_room("shelves", "h6j07lmA3k$'A");
  under = buf_at(&g.vi.buf, g.vi.cur);
  CHECK(game_said(&g, "it stays where it is") && !g.heart_taken[g.scr] && !(under && under->kind == KD_HEART), "void: a hero turned back from a heart they flew to was set down on it, at %d,%d", g.vi.cur.r, g.vi.cur.c);
  // a reel that writes past the east wall and ends with a light on: the wall takes what was written, the light stays
  // lit, and the end it began at stands inside the wall. o goes there
  in_room("hut", "qgLIabcdefgh<Esc>V0q<Esc>gg@g");
  CHECK(g.vi.vis == 'V' && g.vi.vis_at.c < g.vi.buf.row[g.vi.vis_at.r].len, "void: a light begun past a wall was left beginning there, at %d,%d in a row of %d", g.vi.vis_at.r, g.vi.vis_at.c, g.vi.buf.row[g.vi.vis_at.r].len);
  feed("o");
  CHECK(g.vi.cur.c < ROOM_W, "void: o under that light set the hero past the wall, at %d,%d", g.vi.cur.r, g.vi.cur.c);
}

// the grid's promises: walls that hold, doors that stay, sigils that open one door for good
// a stroke that does not fit says what is full, in the room's own words: a kid told "the page is full" when one row
// is, or a reel, stops writing in a room with room
static void test_full(void) {
  char keys[1300] = "\"ayy";
  in_room("pass1", "999ix<Esc>");
  CHECK(game_said(&g, "this row is full"), "full: a row with no room is not called a row");
  in_room("pass1", "99o<Esc>");
  CHECK(game_said(&g, "the page is full"), "full: a page with no room is not called the page");
  in_room("pass1", "qalhq9999@a");
  CHECK(game_said(&g, "too many strokes to play"), "full: a play of more keys than can wait is not called that");
  for (int i = 0; i < 300; i++) strcat(keys, "\"Ayy");
  in_room("pass1", keys);
  CHECK(game_said(&g, "that bottle is full"), "full: a bottle with no room is not called a bottle");
  strcpy(keys, "qa");
  for (int i = 0; i <= TAPE_MAX / 2; i++) strcat(keys, "lh");
  strcat(keys, "q");
  in_room("pass1", keys);
  CHECK(game_said(&g, "the reel is full"), "full: a reel with no room is not called a reel");
  strcpy(keys, ":s/a/");
  memset(keys + 5, 'x', EXL_MAX);
  strcpy(keys + 5 + EXL_MAX, "/<CR>");
  in_room("pass1", keys);
  CHECK(game_said(&g, "that line is too long"), "full: a line with no room is not called a line");
  // the bottles share one shelf. full, it makes room: the cuts kept by number go first, then what was cut or copied
  // with no name, and a bottle the kid named goes last of all. when one does go, the game says which
  in_room("pass1", "ggyG\"ayG\"byG\"cyG");
  int whole = g.vi.regs[REG_A].len, turns = 0;
  for (; g.vi.rused + whole <= REG_POOL && turns < 99; turns++) feed("\"AyG");
  CHECK(turns < 99 && g.vi.regs[0].rows && g.vi.regs[REG_A + 2].rows, "full: the shelf of bottles was not filled (%d of %d)", g.vi.rused, REG_POOL);
  feed("\"dyG");
  CHECK(g.vi.regs[REG_A + 3].rows && g.vi.regs[REG_A + 2].rows && !g.vi.regs[0].rows, "full: a named bottle went before the copy that had no name");
  CHECK(!game_said(&g, "poured out"), "full: a copy with no name gave way, and the game spoke of a bottle");
  feed("\"eyG");
  CHECK(g.vi.regs[REG_A + 4].rows && !g.vi.regs[REG_A + 3].rows && g.vi.regs[REG_A + 2].rows, "full: the shelf did not give up bottle d, and d alone, for e");
  CHECK(game_said(&g, "bottle d was poured out"), "full: a named bottle emptied to make room went unsaid");
  feed("l");
  CHECK(!game_said(&g, "poured out"), "full: a bottle emptied a key ago is still spoken of");
  in_room("pass1", "3G\"byy\"cyy\"dyygg\"ayG");
  int row = g.vi.regs[REG_A + 1].len;
  for (turns = 0; g.vi.rused + whole <= REG_POOL && turns < 99; turns++) feed("\"AyG");
  feed("3G");
  for (; g.vi.rused + row <= REG_POOL && turns < 99; turns++) feed("\"Ayy"); // less than a row of room is left
  feed("gg\"eyG"); // the whole room: more than the room left and any two of b, c and d together
  CHECK(turns < 99 && 3 * row <= whole && g.vi.regs[REG_A + 4].rows && !g.vi.regs[REG_A + 1].rows && !g.vi.regs[REG_A + 2].rows && !g.vi.regs[REG_A + 3].rows, "full: the shelf did not give up b, c and d for e");
  CHECK(game_said(&g, "the bottles are full: bottles ") && game_said(&g, " b c d were poured out"), "full: several bottles emptied at once are not each named");
  // a cut the kid named is kept by number too, as vim keeps it. that second keeping never costs a bottle with a name,
  // least of all the one just filled: with no room for it the cut is in its bottle alone, and p pours it from there
  in_room("pass1", "gg\"ayG");
  for (turns = 0; g.vi.rused + 2 * whole <= REG_POOL && turns < 99; turns++) feed("\"AyG");
  feed("3G");
  for (; g.vi.rused + 2 * row <= REG_POOL && turns < 99; turns++) feed("\"Ayy"); // room for the row once, not twice
  int rows = g.vi.buf.n;
  feed("\"bdd");
  CHECK(turns < 99 && g.vi.regs[REG_A + 1].len == row && g.vi.regs[REG_A].rows && !g.vi.regs[1].rows, "full: a named cut's copy by number cost a named bottle its text");
  CHECK(!game_said(&g, "poured out"), "full: a named cut that fits its bottle spoke of a bottle poured out");
  feed("P");
  CHECK(g.vi.buf.n == rows, "full: a named cut kept in its bottle alone is not what p pours");
}

// a taking back that finds nothing says so. the key still costs its tick, and a kid who presses u after a wave has
// wiped what could be taken back sees the world move and nothing else: told, they stop pressing it. as vim, a count
// that took some back says nothing
static void test_spent(void) {
  in_room("pass1", "u");
  CHECK(game_said(&g, "nothing left to take back"), "spent: u with nothing to take back went unsaid");
  in_room("pass1", "U");
  CHECK(game_said(&g, "nothing left to take back"), "spent: U with no row kept went unsaid");
  in_room("pass1", "<C-r>");
  CHECK(game_said(&g, "nothing left to redo"), "spent: ^R with nothing to redo went unsaid");
  in_room("pass1", "kxuu"); // k: off the door the hero comes in by, which a u that puts it back leads through
  CHECK(game_said(&g, "nothing left to take back"), "spent: a second u, past the oldest change, went unsaid");
  in_room("pass1", "kxu<C-r><C-r>");
  CHECK(game_said(&g, "nothing left to redo"), "spent: a second ^R, past the newest change, went unsaid");
  in_room("pass1", ":u<CR>");
  CHECK(game_said(&g, "nothing left to take back"), "spent: :u with nothing to take back went unsaid");
  in_room("pass1", ":red<CR>");
  CHECK(game_said(&g, "nothing left to redo"), "spent: :redo with nothing to redo went unsaid");
  static const char *const some[] = {"kxu", "kx3u", "kxu<C-r>", "kxu3<C-r>", "kxU", "kxUU", "kx:u<CR>", "kx:u<CR>:red<CR>"};
  for (size_t i = 0; i < sizeof some / sizeof *some; i++) {
    in_room("pass1", some[i]);
    CHECK(!game_said(&g, "nothing left"), "spent: %s took a change back and said there was none", some[i]);
  }
}

// a row put back holds a walker where it stood then. one that has walked out of that row since is not there twice:
// the living keep their place, by u and by U alike
static void test_twice(void) {
  in_room("field", "lkkxjjjjllllllll");
  CHECK(cells_of(KD_WALKER) == 2 && room_foes(&g) == 2, "twice: the field has not two rats to begin with (%d)", cells_of(KD_WALKER));
  int rats = 0;
  for (int c = 0; c < g.vi.buf.row[1].len; c++) rats += g.vi.buf.row[1].c[c].kind == KD_WALKER;
  CHECK(!rats, "twice: the rat of the row that was changed has not walked out of it");
  feed("u");
  CHECK(cells_of(KD_WALKER) == 2 && room_foes(&g) == 2, "twice: u put a rat back in the row it had walked out of (%d rats)", cells_of(KD_WALKER));
  in_room("field", "lkkxjjjjllllllllU");
  CHECK(cells_of(KD_WALKER) == 2 && room_foes(&g) == 2, "twice: U put a rat back in the row it had walked out of (%d rats)", cells_of(KD_WALKER));
  for (int i = 1; i <= g.nth; i++) CHECK(g.th[i].kind != KD_WALKER || g.th[i].hp == 1, "twice: a rat of one letter has %d after U", g.th[i].hp);
  // a count takes back more than one change: every row put back is looked through, not the last ones alone
  in_room("field", "ljjjxkkkkkxjjjjllllllll2u");
  CHECK(cells_of(KD_WALKER) == 2 && room_foes(&g) == 2, "twice: 2u put a rat back where it had been (%d rats)", cells_of(KD_WALKER));
  feed("\x12");
  CHECK(cells_of(KD_WALKER) == room_foes(&g), "twice: ^R after 2u left %d rats, and %d counted", cells_of(KD_WALKER), room_foes(&g));
  // U knows its row by number. rows joined above carry the rat king up, and U writes the old row under it
  in_room("stair6", "kkk$xkkJ");
  CHECK(cells_of(KD_BOSS) == 7, "twice: the rat king has not seven letters before U (%d)", cells_of(KD_BOSS));
  feed("U");
  CHECK(cells_of(KD_BOSS) == 7, "twice: U stood a second rat king under the first (%d letters)", cells_of(KD_BOSS));
  for (int i = 1; i <= g.nth; i++) CHECK(g.th[i].hp <= g.th[i].hp0, "twice: thing %d has %d letters of %d after U", i, g.th[i].hp, g.th[i].hp0);
  // a lock the same way: whole, and with a post cut
  in_room("glass1", "jjjj0xkkJU");
  CHECK(cells_of(KD_LOCK) == 2, "twice: U stood a second lock under the first (%d posts)", cells_of(KD_LOCK));
  in_room("glass1", "jjjj$xkkJU");
  CHECK(cells_of(KD_LOCK) == 1, "twice: U gave a lock short of a post two more (%d posts)", cells_of(KD_LOCK));
  // but a post cut from a lock that spans rows is its own, and U gives it back
  in_room("glass5", "jjf{x");
  CHECK(cells_of(KD_LOCK) == 1, "twice: x did not cut the post (%d)", cells_of(KD_LOCK));
  feed("U");
  CHECK(cells_of(KD_LOCK) == 2, "twice: U did not give back a post cut from a lock of many rows (%d)", cells_of(KD_LOCK));
}

// cracked walls and what rises out of an emptied floor
static void test_waves(void) {
  in_room("briar3", "");
  int hedge = g.scr, bed = world_find(&g.w, "briar8");
  const Cell *wall = &g.vi.buf.row[DOOR_ROW].c[ROOM_W - 1];
  g.items &= ~(1u << IT_BLADE);
  feed("$");
  CHECK(g.scr == hedge && wall->ch == ':' && game_said(&g, "cracked"), "crack: a cracked wall let a hero through");
  feed("x");
  CHECK(wall->kind == KD_DOOR && wall->ch == ':' && !g.unlocked[hedge] && game_said(&g, "wants a blade"), "crack: a knife cut through a wall");
  g.items |= 1u << IT_BLADE;
  g.vi.keys = item_keys(g.items);
  feed("8BD");
  CHECK(whole_arena() && wall->ch == '>' && (g.unlocked[hedge] >> DR_E & 1) && (g.unlocked[bed] >> DR_W & 1) && room_foes(&g) == 0,
        "crack: D did not take the hedge and the wall it grew into");
  CHECK(game_said(&g, "8 fall to one stroke") && !game_said(&g, "the thorn dies"), "a stroke that felled eight did not say so in one line");
  feed("u");
  CHECK(wall->ch == '>' && room_foes(&g) == 8, "crack: u put the wall back up (%d foes)", room_foes(&g));
  feed("$");
  CHECK(g.scr == bed, "crack: the way through a fallen wall is shut");
  CHECK(g.vi.buf.row[DOOR_ROW].c[0].ch == '<', "crack: the far side of a fallen wall still reads as a crack");

  // a trap waits for the hand that takes, and holds the door until it is beaten
  feed("lh");
  CHECK(g.scr == bed && room_foes(&g) == 0 && game_said(&g, "not done with you"), "wave: a trap let its hero walk back out");
  feed("w");
  CHECK(g.picked[bed] && room_foes(&g) == 4 && g.wave == 1, "wave: taking the sigil did not wake the bed (%d foes)", room_foes(&g));
  feed("kkxjxjbxwx");
  CHECK(room_foes(&g) == 0 && g.opened[bed] && g.hearts == START_HEARTS, "wave: the bed was not beaten clean");
  feed("0");
  CHECK(g.scr == hedge, "wave: a beaten trap still holds its door");
  feed("h$");
  CHECK(g.scr == bed && g.wave == 0, "wave: back in the bed");
  feed("lll");
  CHECK(room_foes(&g) == 0, "wave: a beaten trap sprang again");

  // a beast in three parts: each comes when the one before is cut, and there is no undoing back across one
  in_room("briar6", "2kd2k");
  int root = g.scr;
  CHECK(g.wave == 1 && room_foes(&g) == 3 && whole_arena(), "wave: the root did not come back (%d foes)", room_foes(&g));
  feed("u");
  CHECK(g.wave == 1 && room_foes(&g) == 3 && cells_of(KD_BOSS) == 13, "wave: u reached back across a wave");
  feed("wx");
  CHECK(g.hearts == START_HEARTS && room_foes(&g) == 3, "wave: one letter of a boss did more than be cut");
  feed("D");
  CHECK(g.wave == 2 && room_foes(&g) == 2 && cells_of(KD_VOID) == 3 * ROOM_W - 1, "wave: the floor did not go, or went from under the hero (%d void)", cells_of(KD_VOID));
  feed("3kf^");
  CHECK(g.scr == root && game_said(&g, "something here still lives"), "wave: the door opened before the last of it");
  feed("jdG");
  CHECK(room_foes(&g) == 0 && g.opened[root] && cells_of(KD_VOID) == 3 * ROOM_W - 1 && whole_arena(), "wave: dG did not end it, or took the void with it (%d void)", cells_of(KD_VOID)); // the void holds, as anywhere
  // the top bar when it is full: past eight hearts they are counted, and nothing runs into anything
  in_room("briar6", "2kd2k");
  static Screen top;
  char bar[SCR_W + 1];
  g.hearts = 14, g.max_hearts = 15, g.flow = 27;
  game_draw(&g, &top);
  for (int c = 0; c < SCR_W; c++) bar[c] = top.px[0][c].ch < 127 ? (char)top.px[0][c].ch : '#';
  bar[SCR_W] = 0;
  CHECK(strstr(bar, " the root ") && strstr(bar, " root +2  13/13 ") && strstr(bar, " #14/15 flow x27 "), "hud: a full top bar ran its parts together: %s", bar);
  g.flow = 2, g.max_hearts = 8, g.hearts = 8;
  game_draw(&g, &top);
  for (int c = 0; c < SCR_W; c++) bar[c] = top.px[0][c].ch < 127 ? (char)top.px[0][c].ch : '#';
  CHECK(strstr(bar, " root +2  13/13 ") && strstr(bar, " ######## flow x2 "), "hud: eight hearts and a flow did not fit: %s", bar);

  in_room("briar6", "");
  g.opened[g.scr] = true;
  feed("2kd2k");
  CHECK(g.wave == 0 && room_foes(&g) == 0, "wave: a root once beaten came back in parts again");
}

// a boss is one stroke's work. cut a letter at a time and it is whole again as fast: no key held down wears one away
static int worn(const char *room, const char *walk, const char *stroke, int times) {
  in_room(room, walk);
  g.hearts = g.max_hearts = 40; // whatever else bites meanwhile is not what is asked here
  int whole = cells_of(KD_BOSS);
  for (int k = 0; k < times; k++) feed(stroke);
  return whole - cells_of(KD_BOSS);
}

static void test_bosses(void) {
  CHECK(worn("stair6", "bxb", "x", 12) == 0 && !game_said(&g, "the ratking dies"), "the rat king: twelve x cut him down to %d", cells_of(KD_BOSS));
  feed("2x2x2x2x2x2x");
  CHECK(cells_of(KD_BOSS) >= 5 && !game_said(&g, "the ratking dies"), "the rat king: 2x after 2x cut him down to %d", cells_of(KD_BOSS));
  feed("hl7x"); // whole again in two steps, and then the stroke the room asks for
  CHECK(cells_of(KD_BOSS) == 0 && game_said(&g, "the ratking dies"), "the rat king: 7x left %d of him", cells_of(KD_BOSS));
  CHECK(worn("mill6", "4k$", "x", 12) == 0, "mill: x after x wore a king down by %d", worn("mill6", "4k$", "x", 12));
  CHECK(worn("tower5", "4k$", "x", 18) == 0, "tower: x after x wore a warden down by %d", worn("tower5", "4k$", "x", 18));
  CHECK(worn("gloam2", "4k", "vx", 60) == 0, "gloam: vx after vx wore the shadow down by %d", worn("gloam2", "4k", "vx", 60));  // and in every room that has one, whatever stands hard by its tail: the letter goes in and the row moves over
  game_init(&g);
  static char name[MAX_SCR][16];
  int n = g.w.n, rooms = 0;
  for (int i = 0; i < n; i++) snprintf(name[i], sizeof name[i], "%s", g.w.scr[i].name);
  for (int i = 0; i < n; i++) {
    in_room(name[i], "");
    g.hearts = g.max_hearts = 40;
    const Buf *b = &g.vi.buf;
    int id = 0;
    for (int r = 0; r < b->n && !id; r++)
      for (int c = 0; c < b->row[r].len && !id; c++)
        if (b->row[r].c[c].kind == KD_BOSS && g.th[b->row[r].c[c].id].hp0 > 1) id = b->row[r].c[c].id, g.vi.cur = (Pos){r, c};
    if (!id) continue;
    rooms++;
    static Buf was;
    was = *b;
    int whole = g.th[id].hp0, least = whole;
    const char *stroke = g.w.scr[g.scr].night ? "vx" : "x"; // at night a cut wants a light: the smallest one
    for (int k = 0; k < 6 * whole && g.state == ST_PLAY; k++) {
      feed(stroke);
      if (g.th[id].hp < least) least = g.th[id].hp;
    }
    CHECK(least == whole, "%s: %s after %s wore the %s down to %d of %d", name[i], stroke, stroke, g.th[id].name, least, whole);
    bool same = was.n == b->n;
    for (int r = 0; same && r < b->n; r++) same = was.row[r].len == b->row[r].len && !memcmp(was.row[r].c, b->row[r].c, (size_t)b->row[r].len * sizeof(Cell));
    bool walks = false; // what walks has walked on meanwhile
    for (int k = 1; k <= g.nth; k++) walks |= g.th[k].kind == KD_WALKER;
    CHECK(same || walks, "%s: the %s grew back, and the room is not as it was", name[i], g.th[id].name);
  }
  CHECK(rooms == 19, "bosses: %d rooms had one to cut at", rooms);
  // the rat king in two halves: the rat grew into the gap, stood hard against the king, and then grew no more
  in_room("stair6", "bxb7xbbx2w7x2jwxbb");
  g.hearts = g.max_hearts = 40;
  feed("xxxxxxxxxxxx");
  char row[ROOM_W + 1] = "";
  for (int c = 0; c < g.vi.buf.row[g.vi.cur.r].len && c < ROOM_W; c++) row[c] = (char)g.vi.buf.row[g.vi.cur.r].c[c].ch, row[c + 1] = 0;
  CHECK(g.wave == 2 && cells_of(KD_BOSS) == 7 && strstr(row, " rat king "), "the rat king in halves: x after x left %d letters in: %s", cells_of(KD_BOSS), row);
}

// what a room will not have of a stroke, it turns away whole. a boss in parts is one beast: no part of it dies
// alone, at any count of hearts. no friend loses a letter. and what the walls and the void take counts as a cut
static void test_turned(void) {
  // every part of every boss in parts, cut by itself: turned away, and all of it stands
  game_init(&g);
  static char name[MAX_SCR][16];
  int n = g.w.n, rooms = 0;
  for (int i = 0; i < n; i++) snprintf(name[i], sizeof name[i], "%s", g.w.scr[i].name);
  for (int i = 0; i < n; i++) {
    in_room(name[i], "");
    g.hearts = g.max_hearts = 40;
    Pos head[MAX_THING];
    int parts = 0, letters = cells_of(KD_BOSS), friends = cells_of(KD_FRIEND);
    bool met[MAX_THING] = {false};
    for (int r = 0; r < g.vi.buf.n; r++)
      for (int c = 0; c < g.vi.buf.row[r].len; c++) {
        const Cell *x = &g.vi.buf.row[r].c[c];
        if (x->kind == KD_BOSS && !met[x->id]) met[x->id] = true, head[parts++] = (Pos){r, c};
      }
    if (parts < 2) continue;
    rooms++;
    for (int k = 0; k < parts && g.state == ST_PLAY; k++) {
      g.vi.cur = head[k];
      int hearts = g.hearts;
      feed(g.w.scr[g.scr].night ? "ved" : "dw");
      bool free = game_said(&g, "slides off"), paid = game_said(&g, "lashes back") || game_said(&g, "no foe of yours");
      CHECK(cells_of(KD_BOSS) == letters && cells_of(KD_FRIEND) == friends && g.vi.mode == MODE_NORMAL && (free ? g.hearts == hearts : paid && g.hearts < hearts),
            "%s: part %d cut by itself: %d letters of %d stand, %d hearts gone", name[i], k, cells_of(KD_BOSS), letters, hearts - g.hearts);
      if (g.vi.vis) feed("<Esc>"); // a light stays lit when its stroke is turned away: move it on and cut again
    }
  }
  CHECK(rooms == 18, "turned: %d rooms had a boss in parts", rooms);
  // the toll that hearts outgrew: with eight of them the mill kings fell one at a time, and no reel was played
  in_room("mill6", "");
  g.hearts = g.max_hearts = 8;
  feed("4k$diwj$diwj$diw");
  CHECK(cells_of(KD_BOSS) == 12 && g.hearts == 5 && game_said(&g, "lashes back"), "mill: cut a king at a time, %d letters of 12 stand and %d hearts of 8 are left", cells_of(KD_BOSS), g.hearts);
  // a part is all of a part: letters of one may be cut, and grow back
  in_room("mill6", "4k$x");
  CHECK(g.hearts == START_HEARTS && cells_of(KD_BOSS) == 12 && game_said(&g, "the king is cut to 3, and grows one back"), "mill: one letter of a king was not just cut, or the room did not say it grows back (%d hearts)", g.hearts);
  // friends: the stroke that would cut one never happened
  in_room("glass5", "2jx");
  CHECK(g.hearts == START_HEARTS - 1 && cells_of(KD_FRIEND) == 12 && game_said(&g, "no foe of yours"), "lens: x on a scribe took a letter of it (%d left, %d hearts)", cells_of(KD_FRIEND), g.hearts);
  feed("u");
  CHECK(cells_of(KD_FRIEND) == 12 && cells_of(KD_BOSS) == 21 && g.hearts == START_HEARTS - 1, "lens: u after a stroke turned away took something back");
  in_room("lode7", "/vein<CR>d/ned<CR>");
  CHECK(g.hearts == START_HEARTS - 1 && cells_of(KD_FRIEND) == 14 && cells_of(KD_BOSS) == 44 && g.vi.mode == MODE_NORMAL, "lode: a cut that ran on into old ned stood (%d hearts, %d veins)", g.hearts, cells_of(KD_BOSS));
  feed("d/old<CR>");
  CHECK(room_foes(&g) == 0, "lode: the stroke the room asks for did not take it after one turned away (%d left)", room_foes(&g));
  // written into the east wall a letter at a time, a trunk of the hedge dies alone. that is turned away as a cut is
  in_room("hedge", "");
  g.hearts = g.max_hearts = 20;
  g.vi.cur = (Pos){1, 0};
  feed("i");
  for (int i = 0; i < 40; i++) feed("a");
  CHECK(room_foes(&g) == 5 && g.hearts < 20 && g.state == ST_PLAY && game_said(&g, "lashes back"), "hedge: a trunk was written through the wall (%d trunks stand, %d hearts)", room_foes(&g), g.hearts);
  in_room("tower6", "");
  g.hearts = g.max_hearts = 20;
  g.vi.cur = (Pos){1, 0};
  feed("i");
  for (int i = 0; i < 16; i++) feed("a");
  CHECK(cells_of(KD_FRIEND) == 12 && g.hearts < 20 && game_said(&g, "no foe of yours"), "tower: a page was written through the wall (%d of 12 letters)", cells_of(KD_FRIEND));
  // and whatever is typed in a room with a boss in parts, by a hero who holds everything: no part falls alone, no
  // friend loses a letter
  static const char keys[] = "hjklwbe0$^GggxXdddDcCsSiaoOJr~pPyYu.\x12" "vVv\x16" "{}()%fty;,/?nN*#:&gq@am'`\r\r\x1b\x1b\x1b" "123459 |<>=!-+_";
  for (int i = 0; i < n; i++) {
    in_room(name[i], "");
    int scr = g.scr, parts = 0;
    for (int t = 1; t <= g.nth; t++) parts += g.th[t].kind == KD_BOSS;
    for (int k = 0; parts > 1 && k < 6000; k++) {
      if (g.state != ST_PLAY || g.scr != scr || g.opened[scr]) in_room(name[i], "");
      g.hearts = g.max_hearts = 40;
      int friends = cells_of(KD_FRIEND), wave = g.wave, key = keys[rng() % (sizeof keys - 1)], had[MAX_THING];
      for (int t = 0; t < MAX_THING; t++) had[t] = g.th[t].hp;
      game_key(&g, key);
      if (g.state != ST_PLAY || g.scr != scr || g.wave != wave || g.rewound || g.opened[scr]) continue;
      int fell = 0, stand = 0;
      for (int t = 1; t <= g.nth; t++) fell += g.th[t].kind == KD_BOSS && had[t] && !g.th[t].hp, stand += g.th[t].kind == KD_BOSS && g.th[t].hp;
      if ((fell && stand) || cells_of(KD_FRIEND) < friends) {
        CHECK(false, "%s: key %d of %d random ones: %d parts of the boss fell and %d stand, friends %d of %d letters", name[i], key, k, fell, stand, cells_of(KD_FRIEND), friends);
        break;
      }
    }
  }
}

// the hero on the first letter of the first boss in the room, as if walked there
static void on_boss(void) {
  for (int r = 0; r < g.vi.buf.n; r++)
    for (int c = 0; c < g.vi.buf.row[r].len; c++)
      if (g.vi.buf.row[r].c[c].kind == KD_BOSS) {
        g.vi.cur = (Pos){r, c};
        g.vi.want = c;
        return;
      }
}

// the items that only carry the hero are asked for where they are found: a stair, a heart, a door that answers
// only to one the item's own move set down on it, or a void that only the item crosses. a count of older steps
// that ends in the same place is turned back
static void test_by(void) {
  in_room("stairhead", "12l");
  CHECK(g.scr == world_find(&g.w, "stairhead") && game_said(&g, "came by the boots"), "stairhead: twelve steps onto the stair were let down it");
  feed("w");
  CHECK(g.scr == world_find(&g.w, "stair1"), "stairhead: w onto the stair did not go down it");
  in_room("nook", "j28hjj56l");
  CHECK(g.state == ST_PLAY && !g.heart_taken[g.scr] && game_said(&g, "came by the rail"), "nook: the heart came to a counted l");
  feed("$");
  CHECK(g.heart_taken[g.scr], "nook: $ did not take the heart");
  in_room("shelves", "4GxG<CR>w");
  CHECK(g.scr == world_find(&g.w, "shelves") && game_said(&g, "came by the ladder"), "shelves: the door below opened to a hero who walked to it");
  feed("G");
  CHECK(g.scr == world_find(&g.w, "briar1"), "shelves: G onto the door did not go through it");
  // a count carries any move over the void, as the tally taught: but not onto what the room keeps for its own item
  static const struct { const char *room, *keys, *said; } not[] = {
    {"hall", "w<CR>99l", "came by the rail"},       // a counted step runs to the row's end as $ does
    {"shelves", "4Gx3jh", "came by the ladder"},    // the heart, three rows down and a step
    {"cairns", "w<CR>L", "came by the stride"},     // the ladder knows the last row too
    {"cairns", "w<CR>11j", "came by the stride"},
    {"ring8", "3k2w", "came by the hook"},          // two dashes land on the chart where the hook would
    {"stones", "8e", "crossed only by the twin"},   // and the stones: a counted dash to the far door
    {"stones", "7e", "crossed only by the twin"},   // or to the last stone
  };
  for (size_t i = 0; i < sizeof not / sizeof *not; i++) {
    in_room(not[i].room, not[i].keys);
    int at = world_find(&g.w, not[i].room);
    CHECK(g.scr == at && g.state == ST_PLAY && !g.heart_taken[at] && !g.picked[at] && game_said(&g, not[i].said) && g.hearts == START_HEARTS, "%s: %s was let through (%d hearts)", not[i].room, not[i].keys, g.hearts);
  }
  for (int k = 0; k < 2; k++) { // come in by a door that asks, the hero goes back out by it: no one is shut in
    const char *room = k ? "shelves" : "hall";
    int n = k ? 3 : 2, at = world_find(&g.w, room);
    in_room(room, "");
    g.opened[at] = true; // its rat long dead
    room_enter(&g, at, n);
    feed(k ? "j" : "l");
    CHECK(g.scr == g.w.scr[at].door[n].to_scr, "%s: the door a hero came in by did not let them back out", room);
  }
  // the shade knows what such a thing answers to: the shorter way it names ends in a key of the item, or it
  // names none. it said l for the stair and G for the cairns' door, which are turned back
  in_room("stairhead", "11l");
  shade_begin(&g); // a stretch that begins one step from the stair
  feed("hhhw");
  CHECK(g.scr == world_find(&g.w, "stair1") && game_said(&g, "shade: w walks that in 1 key, not 4.") && !game_said(&g, "shade: l "), "stairhead: the shade did not name the boots' way onto the stair, or named a step");
  in_room("cairns", "w<CR>");
  shade_begin(&g);
  feed("hhll5}");
  CHECK(g.scr != world_find(&g.w, "cairns") && !game_said(&g, "shade: G "), "cairns: the shade named the ladder's way to a door that answers to the stride");
  in_room("stones", "lllhw"); // and where one item alone crosses the void it names no walk at all
  CHECK(g.state == ST_CARD && g.shade.told == 0, "stones: the shade named a shorter walk in a room whose void one item crosses");
  in_room("cairns", "w<CR>jL");
  CHECK(g.vi.cur.r == 1 && game_said(&g, "came by the stride"), "cairns: turned back from the door, the hero was not set down on the bare row they left (row %d)", g.vi.cur.r);
  in_room("stones", "w<CR>%l%l7e");
  CHECK(g.hearts == START_HEARTS - 1 && game_said(&g, "you fall into the void"), "stones: a dash off the last stone into the void did not fall");
  in_room("stones", "w<CR>%l%lh%");
  CHECK(g.vi.cur.r == 1 && g.hearts == START_HEARTS && !game_said(&g, "crossed only by"), "stones: the twin's leap back was turned away");
  // and no keys a hero without the twin can type cross them
  in_room("stones", "");
  int scr = g.scr, far = g.w.scr[scr].door[3].to_scr;
  uint32_t held = kit_of(&g.w.scr[scr]) & ~(1u << IT_TWIN);
  static const char keys[] = "hjklwbe0$^Ggg{}()fty;,123459|x\r\x1b";
  bool through = false;
  for (int k = 0; k < 8000 && !through; k++) {
    if (g.state != ST_PLAY || g.scr != scr) in_room("stones", "");
    g.items = held, g.vi.keys = item_keys(held), g.hearts = g.max_hearts = 40;
    game_key(&g, keys[rng() % (sizeof keys - 1)]);
    through = g.scr == far;
  }
  CHECK(!through, "stones: crossed by a hero who does not hold the twin");
  // and so every item past the hands, the knife and the quill is asked for by some room: by a line that names it,
  // or by what the room is (a hook door, a call door, a beacon, the dark, a void one item crosses). the tally by
  // the rat king, who falls to no hero without it (test_new_item)
  uint32_t asked = 1u << IT_HANDS | 1u << IT_KNIFE | 1u << IT_QUILL | 1u << IT_TALLY;
  for (int i = 0; i < g.w.n; i++) {
    const ScrDef *d = &g.w.scr[i];
    int how[2 + 8] = {d->cut, d->fill}, n = 2;
    for (int k = 0; k < d->nwave && n < 10; k++) how[n++] = g.w.wave[d->wave + k].cut;
    for (int k = 0; k < n; k++)
      if (how[k]) asked |= 1u << (how[k] == CUT_BLOCK ? IT_LANTERN : how[k] - CUT_ITEM);
    if (d->once) asked |= 1u << IT_ECHO;
    if (d->night) asked |= 1u << IT_LANTERN;
    if (d->over) asked |= 1u << (d->over - 1);
    if (d->by_heart) asked |= 1u << (d->by_heart - 1);
    if (d->by_pick) asked |= 1u << (d->by_pick - 1);
    for (int k = 1; k <= MAX_DOOR; k++) {
      if (d->by_door[k]) asked |= 1u << (d->by_door[k] - 1);
      if (d->door[k].hook) asked |= 1u << IT_HOOK;
      if (d->door[k].call) asked |= 1u << IT_STONE;
    }
    for (int r = 0; r < d->rows; r++)
      if (strchr(d->tag[r], 'Y')) asked |= 1u << IT_CHALK;
  }
  for (int it = 0; it < IT_N; it++) CHECK(asked >> it & 1, "no room asks for the %s", item_name[it]);
}

// a cracked wall comes down to a stroke of the blade, and to no other, whatever the hand holds
static void test_crack(void) {
  in_room("briar3", "$x");
  CHECK(game_said(&g, "only scratches the crack") && !(g.unlocked[g.scr] & 0x7e), "briar: the knife's x brought the cracked wall down");
  feed("l");
  CHECK(g.scr == world_find(&g.w, "briar3"), "briar: the hero walked through a crack no blade had cut");
  feed("$D");
  CHECK(game_said(&g, "the cracked wall comes down") && (g.unlocked[g.scr] >> 2 & 1), "briar: D on the crack did not bring the wall down");
}

// the first cell of a kind, or the cell after a lock's first post: where a stroke that tries the long way begins
static void on_kind(int kind) {
  for (int r = 0; r < g.vi.buf.n; r++)
    for (int c = 0; c < g.vi.buf.row[r].len; c++)
      if (g.vi.buf.row[r].c[c].kind == kind) {
        bool in = kind == KD_LOCK;
        g.vi.cur = in && c + 1 >= g.vi.buf.row[r].len ? (Pos){r + 1, 0} : (Pos){r, c + in};
        g.vi.want = g.vi.cur.c;
        return;
      }
}

// a room that teaches a thing is not passed without it. the long way round each one, typed out: an older key
// that reaches as far, the same work done again by hand, the words written out where a bottle, a reel, a
// command or a block should write them. each is turned away at no cost and told what the room wants
static void test_practice(void) {
  enum { HERE, FOE, THORN, LOCK };
  static const struct { const char *room; int at; const char *keys, *said; } by[] = {
    {"briar2", THORN, "5x", "gives only to the blade"},
    {"briar2", THORN, "r<Space>", "gives only to the blade"}, // a blank written over a letter is a cut too, and no cut of the blade's
    {"briar3", THORN, "5x", "gives only to the blade"},
    {"briar4", THORN, "5x", "gives only to the blade"},
    {"briar5", THORN, "5x", "gives only to the blade"},
    {"briar9", THORN, "6x", "gives only to the blade"},
    {"glass1", HERE, "w<CR>4jcw", "comes out only by the lens"},
    {"glass2", HERE, "2jf\"lc2e", "comes out only by the lens"},
    {"glass3", THORN, "dw", "gives only to the lens"},
    {"glass4", HERE, "j}d}", "comes out only by the lens"},
    {"glass7", LOCK, "x", "comes out only by the lens"},
    {"glass8", LOCK, "x", "comes out only by the lens"},
    {"jar1", HERE, "w<CR>Gaz", "takes only what the bottle"},
    {"jar2", LOCK, "rx", "takes only what the bottle"},
    {"jar3", LOCK, "ix", "takes only what the bottle"},
    {"jar4", LOCK, "ix", "takes only what the bottle"},
    {"jar7", LOCK, "ix", "takes only what the bottle"},
    {"jar8", LOCK, "ix", "takes only what the bottle"},
    {"hollow1", HERE, "w<CR>2jci[open<Esc>jci[", "does its work once"},
    {"hollow2", HERE, "2jfbdw;dw", "does its work once"},
    {"hollow5", HERE, "2jA<Space>held<Esc>jAx", "does its work once"},
    {"hollow6", HERE, "3joecho<Esc>o", "does its work once"},
    {"hollow6", HERE, "3joecho<CR>", "does its work once"}, // no second row in the same writing
    {"hollow6", HERE, "3jY3p", "does its work once"},       // nor three rows poured in one stroke
    {"lode4", HERE, "2jf-dw", "comes out only by the lodestone"},
    {"lode5", HERE, "4j^dw", "comes out only by the lodestone"},
    {"lode6", HERE, "/shut<CR>cwopen<Esc>ncw", "does its work once"},
    {"mill1", FOE, "diw", "gives only to the reel"},
    {"mill3", FOE, "dw", "gives only to the reel"},
    {"mill3", HERE, "2jA<Space>", "takes only what a reel writes"},
    {"mill4", FOE, "dw", "gives only to the reel"},
    {"mill1", HERE, "w<CR>5kqa$diwj$diw", "works one row"}, // a reel left running takes down one row, not the room
    {"mill4", HERE, "2jqa^dw$diwj^dw", "works one row"},
    {"mill4", HERE, "2jqa^dw$diwjqqb^dw", "works one row"},   // nor does a second reel start a second row
    {"mill4", HERE, "2jqa^d3j", "works one row"},             // nor one stroke that reaches down the rows
    {"mill4", HERE, "2jJJJqa^dw/mite<CR>dw/mite<CR>dw", "works one row"}, // nor rows joined into one: a mite is of the row it was born on
    {"court1", FOE, "dw", "gives only to the crown"},
    {"court3", FOE, "dw", "gives only to the crown"},
    {"court4", FOE, "dw", "gives only to the crown"},
    {"court6", LOCK, "A<Space>", "takes only what a command writes"},
    {"tower4", HERE, "2jwI#", "takes only what a block writes"},
    {"tower4", HERE, "2jw<C-v>I#", "takes only what a block writes"}, // one cell lit is no block: it is the hand's way with a ^V before it
    {"tower5", HERE, "4k$<C-v>bd", "gives only to a block"},
  };
  for (unsigned i = 0; i < sizeof by / sizeof *by; i++) {
    in_room(by[i].room, "");
    if (by[i].at) on_kind(by[i].at == FOE ? KD_FOE : by[i].at == THORN ? KD_GROW : KD_LOCK);
    feed(by[i].keys);
    CHECK(game_said(&g, by[i].said) && !g.opened[g.scr] && g.hearts == START_HEARTS, "%s: %s was not turned away with '%s' (%d hearts)", by[i].room, by[i].keys, by[i].said, g.hearts);
  }
  // those that went all the way through, start to door
  static const struct { const char *room, *keys; } through[] = {
    {"jar1", "w<CR>Gazq7Xk2vW9<Esc>$"},
    {"glass2", "2jf\"lc2ecome<Space>in<Esc>f(lcwonce<Esc>G"},
    {"mill4", "2j^dw$diwj^dw$diwj^dw$diwj^dw$diwGgg"},
    {"court6", "5kA<Space>rung<Esc>j.j.gg$"},
    {"tower4", "2jwI#<Space><Esc>j.j.Ggg"},
    {"tower4", "2jw<C-v>I#<Space><Esc>j.j.Ggg"},
    {"mill4", "2jqa^dw$diwj^dw$diwj^dw$diwj^dw$diwqGgg"},
    {"mill1", "w<CR>5kqa$diwj$diwj$diwj$diwqgg"},
    {"mill4", "2jJJJqa^dw/mite<CR>dw/mite<CR>dw/mite<CR>dw/mite<CR>dw/mite<CR>dw/mite<CR>dw/mite<CR>dwqGgg"},
  };
  for (unsigned i = 0; i < sizeof through / sizeof *through; i++) {
    in_room(through[i].room, "");
    int scr = g.scr;
    feed(through[i].keys);
    CHECK(g.scr == scr && !g.opened[scr] && !(g.unlocked[scr] & 0x7e), "%s: %s still gets through", through[i].room, through[i].keys);
  }
  // the hand's one piece of work can be taken back, by u or by cutting it out, and done again
  in_room("hollow1", "w<CR>2jci[opne<Esc>jci[");
  CHECK(game_said(&g, "does its work once"), "hollow: a second lock was worked by hand");
  feed("kuci[open<Esc>j.j.");
  CHECK(room_locks(&g, true) == 3 && g.opened[g.scr], "hollow: u did not free the hand to write the first lock again (%d true)", room_locks(&g, true));
  in_room("hollow5", "2jA<Space>hled<Esc>F<Space>D");
  CHECK(game_said(&g, "does its work once"), "hollow: the hand mended by hand what it wrote, a second piece of work");
  feed("uA<Space>held<Esc>j.j.");
  CHECK(room_locks(&g, true) == 1, "hollow: u did not free the hand to write the row again");
  in_room("hollow1", "w<CR>2jci[open<Esc>jci[");
  CHECK(game_said(&g, "does its work once") && g.vi.mode == MODE_NORMAL, "hollow: the second lock was emptied by hand before the room spoke");
  feed(".j.");
  CHECK(room_locks(&g, true) == 3, "hollow: the dot was not still the hand's work after the room turned a stroke away (%d true)", room_locks(&g, true));
  in_room("hollow6", "3jYp..");
  CHECK(room_locks(&g, true) == 1 && !game_said(&g, "does its work once"), "hollow: a row poured once and echoed twice did not fill the lock");
  // U takes back as u does, in the room of the echo that holds both: never turned away, and it frees the hand
  in_room("hollow5", "2jA<Space>held<Esc>U");
  CHECK(!game_said(&g, "does its work once") && g.vi.buf.row[g.vi.cur.r].len == 8, "hollow: U was turned away from the hand's own work (row of %d)", g.vi.buf.row[g.vi.cur.r].len);
  feed("A<Space>held<Esc>j.j.");
  CHECK(room_locks(&g, true) == 1 && !game_said(&g, "does its work once"), "hollow: U did not free the hand to write the row again");
  // a rat that walks into the jar is no part of what the jar holds
  in_room("jar5", "");
  g.hearts = g.max_hearts = 40;
  feed("2j3ddjp0lhlhlh");
  Pos rat = {-1, -1};
  for (int r = 0; r < g.vi.buf.n; r++)
    for (int c = 0; c < g.vi.buf.row[r].len; c++)
      if (g.vi.buf.row[r].c[c].kind == KD_WALKER) rat = (Pos){r, c};
  CHECK(rat.r >= 0 && room_lock_at(&g, rat) && room_locks(&g, true) == 1, "jar: the rat stands in the jar at %d,%d, and the jar no longer reads true", rat.r, rat.c);
  // a reel that came out wrong strands no one: u takes the hand's row back, and the hand may take another
  in_room("mill4", "2j^qaxqjqb^dw");
  CHECK(game_said(&g, "works one row") && room_foes(&g) == 8, "mill: a second row was cut by hand (%d mites)", room_foes(&g));
  feed("qujqb^dw");
  CHECK(room_foes(&g) == 7 && !game_said(&g, "works one row"), "mill: u did not free the hand for another row (%d mites)", room_foes(&g));
  feed("$diwjq2@b3G@b");
  CHECK(room_foes(&g) == 0, "mill: the second reel did not take the rest (%d mites)", room_foes(&g));
  // a slip of the quill while writing is the quill's to take back, and nothing of the lock's goes with it
  in_room("glass1", "w<CR>4jciwopx<BS>en<Esc>");
  CHECK(room_locks(&g, true) == 1, "lens: a backspace over what was just written was turned away");
  in_room("glass1", "w<CR>4jea<BS>");
  CHECK(game_said(&g, "comes out only by the lens") && room_locks(&g, true) == 0, "lens: a backspace took a letter the lock held");
  // the room says it to whoever looks
  in_room("glass2", "");
  on_kind(KD_LOCK);
  feed("K");
  CHECK(game_said(&g, "comes out only by the lens"), "lens: K on the lock does not say how it is emptied");
  in_room("hollow1", "");
  on_kind(KD_LOCK);
  feed("K");
  CHECK(game_said(&g, "your hand writes once"), "hollow: K on the lock does not say the hand writes once");
  in_room("mill4", "");
  on_kind(KD_FOE);
  feed("K");
  CHECK(game_said(&g, "gives only to the reel"), "mill: K on a mite does not say what it gives to");
}

// a boss room may ask for the one way its boss is cut: the stroke the room teaches. an older move that
// reaches as far is turned away, at no cost, and told what the room wants
static void test_cut(void) {
  static const struct { const char *room, *keys, *wants; int letters; } by[] = {
    {"lode7", "2j2wd11w", "the lodestone", 44},  // a counted w runs as far as a name does
    {"lode7", "/vein<CR>d11w", "the lodestone", 44},
    {"pass9", "3Gd13w", "the chalk", 52},        // and as far as a mark
    {"tower5", "4kd2j", "a block", 18},          // rows cut whole, where a column is asked for
    {"tower5", "4kV2jd", "a block", 18},         // lit, but as rows
    {"glass5", "2j2wc]}", "the lens", 21},       // the twin's way out of the braces
    {"court5", "4k^diw", "the crown", 12},
    {"court5", "4k^3x", "the crown", 12},        // not a letter of one, any other way
    {"pass9", "3Gvmaed", "the chalk", 52},       // chalking a mark steers no cut: only flying to one does
  };
  for (unsigned i = 0; i < sizeof by / sizeof *by; i++) {
    in_room(by[i].room, by[i].keys);
    CHECK(cells_of(KD_BOSS) == by[i].letters && g.hearts == START_HEARTS && g.vi.mode == MODE_NORMAL && game_said(&g, "slides off") && game_said(&g, by[i].wants),
          "%s: %s was not turned away for want of %s (%d letters of %d, %d hearts)", by[i].room, by[i].keys, by[i].wants, cells_of(KD_BOSS), by[i].letters, g.hearts);
  }
  // the item's own keys, any of them, in the stroke: an operator and its move, a light the move ran through, a
  // stroke done again by . or played from a reel
  static const char *const made[][2] = {
    {"lode7", "/vein<CR>d/old<CR>"}, {"lode7", "/vein<CR>v/old<CR>hd"}, {"lode7", "/vein<CR>qad/old<CR>q"},
    {"pass9", "2k2wma3Gd`a"}, {"pass9", "2k2wma3Gv`ahd"}, {"tower5", "4k$<C-v>2jbd"},
    {"glass5", "2jdi{"}, {"glass5", "2jvi{d"}, {"court5", ":%s/lord//g<CR>"}, {"court5", ":g/lord/s/lord//g<CR>"},
  };
  for (unsigned i = 0; i < sizeof made / sizeof *made; i++) {
    in_room(made[i][0], made[i][1]);
    CHECK(room_foes(&g) == 0 && g.hearts == START_HEARTS, "%s: %s is the room's own kind of stroke, and %d foes stand (%d hearts)", made[i][0], made[i][1], room_foes(&g), g.hearts);
  }
  // K on the boss says which
  in_room("lode7", "/vein<CR>K");
  CHECK(game_said(&g, "one beast") && game_said(&g, "gives only to the lodestone"), "lode: K on a vein did not say what it gives to");
  in_room("briar6", "");
  on_boss();
  feed("K");
  CHECK(game_said(&g, "one beast") && !game_said(&g, "gives only"), "briar: K on the root named a way it does not ask for");
  // the far hollow: V takes both halves and both pilgrims with them
  in_room("gloam5", "jVjd");
  CHECK(cells_of(KD_BOSS) == 12 && cells_of(KD_FRIEND) == 14 && g.hearts == START_HEARTS - 1 && game_said(&g, "no foe of yours"), "gloam: rows cut whole took the far hollow (%d letters, %d hearts)", cells_of(KD_BOSS), g.hearts);
  // the top of the tower: each wave its own way. the first wave's line, played again, is no way through the next two
  in_room("tower6", ":%s/blot//g<CR>");
  feed("g&");
  CHECK(g.wave == 1 && cells_of(KD_BOSS) == 16 && game_said(&g, "gives only to a block"), "tower: g& took the column (%d letters of 16)", cells_of(KD_BOSS));
  on_boss();
  feed("d3j");
  CHECK(g.wave == 1 && cells_of(KD_BOSS) == 16 && game_said(&g, "gives only to a block"), "tower: rows cut whole took the column (%d letters of 16)", cells_of(KD_BOSS));
  feed("<C-v>3jed");
  CHECK(g.wave == 2 && cells_of(KD_BOSS) == 14, "tower: the third wave is not three names of fourteen letters (%d)", cells_of(KD_BOSS));
  feed("g&");
  CHECK(g.wave == 2 && cells_of(KD_BOSS) == 14 && room_foes(&g) == 3, "tower: the first wave's line took what hides under other names (%d letters of 14)", cells_of(KD_BOSS));
  feed("u:g/blot/norm<Space>f(di(<CR>");
  CHECK(room_foes(&g) == 0 && g.hearts == START_HEARTS, "tower: :g/blot/norm did not take the last of it (%d left)", room_foes(&g));
  in_room("tower6", ":%s/blot//g<CR>n<C-v>3jed");
  on_boss();
  feed("di(");
  CHECK(cells_of(KD_BOSS) == 14 && g.hearts == START_HEARTS && game_said(&g, "gives only to the crown"), "tower: a cut with no command in it took a name (%d letters of 14)", cells_of(KD_BOSS));
}

// every boss asks for the new thing of its place: no way through that leaves it out. the seam was cut from below
// by a hero who came down the ladder and never leapt, and the jar read true with the beast's name written by hand
static void test_new_item(void) {
  in_room("seam", "");
  g.items = kit_of(&g.w.scr[g.scr]), g.vi.keys = item_keys(g.items);
  feed("G2kd4k");
  CHECK(cells_of(KD_BOSS) == 20 && g.hearts == START_HEARTS && game_said(&g, "gives only to the stride"), "seam: cut from below with no leap in the stroke (%d letters of 20)", cells_of(KD_BOSS));
  feed("4kd}");
  CHECK(room_foes(&g) == 0, "seam: d} from its first stitch did not take the seam (%d left)", room_foes(&g));
  in_room("jar5", "");
  g.items = kit_of(&g.w.scr[g.scr]), g.vi.keys = item_keys(g.items);
  g.hearts = g.max_hearts = 40; // the rat bites meanwhile, and that is not what is asked here
  feed("2j3ddjo");
  CHECK(g.vi.buf.n == 7 && g.vi.mode == MODE_NORMAL && game_said(&g, "takes only what the bottle"), "jar: a row was opened in it by hand (%d rows)", g.vi.buf.n);
  feed("Agraumok");
  CHECK(room_locks(&g, true) == 0 && game_said(&g, "takes only what the bottle"), "jar: the beast's name went in by hand");
  feed("<Esc>p");
  CHECK(room_locks(&g, true) == 1 && game_said(&g, "the lock reads true"), "jar: the beast poured from the bottle did not fill it");
  in_room("jar5", "");
  g.hearts = g.max_hearts = 40;
  feed("2j3ddjp\"aylx");
  CHECK(room_locks(&g, true) == 0 && !game_said(&g, "takes only"), "jar: a letter poured in could not be cut out again");
  feed("ig");
  CHECK(room_locks(&g, true) == 0 && game_said(&g, "takes only what the bottle"), "jar: a letter went in by hand where one was cut out");
  feed("<Esc>l\"aP");
  char row[BUF_COLS + 1] = "";
  for (int c = 0; c < g.vi.buf.row[g.vi.cur.r].len; c++) row[c] = g.vi.buf.row[g.vi.cur.r].c[c].ch, row[c + 1] = 0;
  CHECK(strstr(row, "graumok") && !game_said(&g, "takes only"), "jar: a letter poured back from a named bottle was turned away: %s", row); // the rat may stand in the jar by now
  in_room("jar5", "");
  g.hearts = g.max_hearts = 40;
  feed("2j3ddjpjddki<C-r>\"");
  CHECK(!game_said(&g, "takes only"), "jar: ^R poured the bottle while writing, and was turned away");
  feed("z");
  CHECK(game_said(&g, "takes only what the bottle"), "jar: a letter written after ^R went in on its back");
  // whoever holds all but the new thing gets nowhere, whatever they type
  static const struct { const char *room; int item; } need[] = {
    {"stair6", IT_TALLY}, {"briar1", IT_BLADE}, {"briar6", IT_BLADE}, {"hedge", IT_BLADE}, {"seam", IT_STRIDE}, {"page6", IT_QUILL}, {"glass5", IT_LENS},
    {"jar5", IT_BOTTLE}, {"hollow3", IT_ECHO}, {"lode7", IT_STONE}, {"pass9", IT_CHALK}, {"gloam2", IT_LANTERN}, {"gloam5", IT_LANTERN}, {"gloam7", IT_LANTERN},
    {"mill5", IT_REEL}, {"mill6", IT_REEL}, {"court5", IT_CROWN}, {"tower5", IT_LANTERN}, {"tower6", IT_CROWN},
    // and the rooms on the way to each
    {"briar2", IT_BLADE}, {"briar3", IT_BLADE}, {"briar4", IT_BLADE}, {"briar5", IT_BLADE}, {"briar9", IT_BLADE}, {"glass3", IT_LENS}, {"hollow2", IT_ECHO},
    {"mill1", IT_REEL}, {"mill3", IT_REEL}, {"mill4", IT_REEL}, {"court1", IT_CROWN}, {"court3", IT_CROWN}, {"court4", IT_CROWN},
  };
  static const char keys[] = "hjklwbe0$^GggxXdddDcCsSiaoOJr~pPyYu.\x12" "vVv\x16" "{}()%fty;,/?nN*#:&gq@am'`\r\r\x1b\x1b\x1b" "123459 |<>=!-+_" "graumok theendshut";
  for (unsigned i = 0; i < sizeof need / sizeof *need; i++) {
    in_room(need[i].room, "");
    int scr = g.scr;
    uint32_t held = kit_of(&g.w.scr[scr]) & ~(1u << need[i].item);
    bool through = false;
    for (int k = 0; k < 8000 && !through; k++) {
      if (g.state != ST_PLAY || g.scr != scr) in_room(need[i].room, "");
      g.items = held, g.vi.keys = item_keys(held), g.hearts = g.max_hearts = 40;
      game_key(&g, keys[rng() % (sizeof keys - 1)]);
      through = g.opened[scr];
    }
    CHECK(!through, "%s: beaten by a hero who does not hold the %s", need[i].room, item_name[need[i].item]);
  }
}

// :e! winds a room back to how it was found, and a door it found sealed is sealed again. it did not: the door
// stayed open, and the coil that takes its own door with it never asked for u
static void test_rewind(void) {
  in_room("hollow3", "2jdG");
  CHECK(room_foes(&g) == 0 && g.opened[g.scr], "hollow: dG did not take the coil");
  feed(":e!<CR>");
  CHECK(room_foes(&g) == 5 && !g.opened[g.scr] && room_sealed(&g, 2), "hollow: :e! left the door open that it found sealed (%d coils)", room_foes(&g));
  feed("4j$");
  CHECK(g.scr == world_find(&g.w, "hollow3"), "hollow: :e! was a way through the coil");
  feed("gg2jdGu3$");
  CHECK(g.scr == world_find(&g.w, "hollow4"), "hollow: u after the stroke is no longer the way through");
  // a room found open stays open: what was beaten before this visit is not fought again
  in_room("hollow3", "2jdGu3$");
  int next = g.scr, coil = world_find(&g.w, "hollow3");
  room_enter(&g, coil, 2);
  feed(":e!<CR>");
  CHECK(next != coil && g.opened[coil] && !room_sealed(&g, 2), "hollow: :e! sealed a door it found open");
  // and death keeps what was opened, as the card says
  in_room("hollow3", "2jdG");
  g.hearts = 0;
  feed("l<CR>");
  CHECK(g.opened[world_find(&g.w, "hollow3")], "hollow: dying shut a door that was open");
}

// what takes back is never turned away, and it is a taking back only when the text it leaves is the one a u, a ^R
// or a U alone would have left. a row traded back that a foe was joined into since, a reel or a line that takes
// back and then does more: each is a stroke like any other, and weighed as one
static void test_back(void) {
  in_room("mill1", "w<CR>6kix<Esc>JU");
  CHECK(room_foes(&g) == 4 && game_said(&g, "slides off"), "back: a row joined and traded back took a rat by hand (%d rats)", room_foes(&g));
  in_room("court1", "w<CR>3kix<Esc>JU");
  CHECK(room_foes(&g) == 4 && g.hearts == g.max_hearts && cells_of(KD_FRIEND) == 9, "back: U took the court's row, cats and all (%d rats, %d hearts)", room_foes(&g), g.hearts);
  in_room("pass9", "ggix<Esc>JU");
  CHECK(cells_of(KD_FRIEND) == 24 && g.hearts == g.max_hearts - 1 && game_said(&g, "the old pilgrim is no foe of yours"), "back: U cut a pilgrim (%d letters, %d hearts)", cells_of(KD_FRIEND), g.hearts);
  in_room("court1", "w<CR>qaudwq2k0wix<Esc>@a");
  CHECK(room_foes(&g) == 4 && game_said(&g, "slides off"), "back: a reel that takes back and then cuts took a rat the crown's room keeps (%d rats)", room_foes(&g));
  in_room("mill1", "w<CR>3kix<Esc>:u|d<CR>");
  CHECK(room_foes(&g) == 4 && game_said(&g, "slides off"), "back: a line that takes back and then cuts took a rat the reel's room keeps (%d rats)", room_foes(&g));
  in_room("stairhead", "ix<Esc>:u|s/^/xxxx/<CR>");
  CHECK(g.vi.buf.row[3].c[24].kind == KD_VOID && g.vi.buf.row[3].c[28].kind != KD_VOID, "back: a line that takes back and then writes moved the void");
  // a taking back by another spelling is one still: a line, and a reel that holds nothing else
  in_room("hollow5", "2jA<Space>hled<Esc>:u<CR>A<Space>held<Esc>j.j.");
  CHECK(room_locks(&g, true) == 1 && !game_said(&g, "does its work once"), "back: :u did not free the hand to write the row again");
  in_room("hollow5", "2jA<Space>hled<Esc>qauqA<Space>held<Esc>j.j.");
  CHECK(room_locks(&g, true) == 1 && !game_said(&g, "does its work once"), "back: u taken down by a reel did not free the hand");
  in_room("hollow5", "qbuq2jA<Space>hled<Esc>@bA<Space>held<Esc>j.j.");
  CHECK(room_locks(&g, true) == 1 && !game_said(&g, "does its work once"), "back: a reel of u alone did not free the hand");
}

// the map card: how many of a glyph the map itself holds, and whether the card says some words anywhere
static int on_map(const Screen *s, int ch) {
  int n = 0;
  for (int r = 4; r < SCR_H - 4; r++)
    for (int c = 2; c < SCR_W - 2; c++) n += s->px[r][c].ch == ch;
  return n;
}

static bool card_says(const Screen *s, const char *t) {
  for (int r = 0; r < SCR_H; r++) {
    char row[SCR_W + 1];
    for (int c = 0; c < SCR_W; c++) row[c] = s->px[r][c].ch >= 32 && s->px[r][c].ch < 127 ? (char)s->px[r][c].ch : '#';
    row[SCR_W] = 0;
    if (strstr(row, t)) return true;
  }
  return false;
}

// a blank written over a foe's letter takes that letter, as a cut does: r and a space left a rat no one could
// see, that walked and bit all the same
static void test_blanked(void) {
  static const char *const ways[] = {"kkfrr<Space>", "kkfrR<Space><Esc>", "kkfrvr<Space>", "kkfr:norm r<Space><CR>"};
  for (unsigned i = 0; i < sizeof ways / sizeof *ways; i++) {
    in_room("field", "");
    int rats = cells_of(KD_WALKER);
    feed(ways[i]);
    int blanks = 0;
    for (int r = 0; r < g.vi.buf.n; r++)
      for (int c = 0; c < g.vi.buf.row[r].len; c++) blanks += g.vi.buf.row[r].c[c].kind != KD_NONE && g.vi.buf.row[r].c[c].kind != KD_FRIEND && g.vi.buf.row[r].c[c].ch == ' ';
    CHECK(rats == 2 && cells_of(KD_WALKER) == 1 && !blanks, "field: %s left %d rats of %d, %d of them a blank no one can see", ways[i], cells_of(KD_WALKER), rats, blanks);
  }
  in_room("field", "kkfrr<Space>u");
  CHECK(cells_of(KD_WALKER) == 2, "field: u did not bring back a rat that a blank took");
}

// a card that asks is the only thing on the screen naming a key, and no line of any card touches its edge
static void test_cards(void) {
  static Screen s;
  game_init(&g);
  g.resumed = true; // a saved hero waits
  game_draw(&g, &s);
  CHECK(card_says(&s, "go on") && card_says(&s, "new game"), "title: a saved hero is not offered to go on, or to start over");
  game_key(&g, 'n');
  game_draw(&g, &s);
  CHECK(card_says(&s, "start over?") && card_says(&s, "y yes   enter no"), "title: n did not ask before throwing the hero away");
  CHECK(!card_says(&s, "go on") && !card_says(&s, "quit") && !card_says(&s, "|_|"), "title: under the card that asks, the title still names its own keys, or its name pokes out from under it");
  game_key(&g, K_ENTER);
  game_draw(&g, &s);
  CHECK(g.state == ST_TITLE && g.resumed && card_says(&s, "go on") && card_says(&s, "|_|"), "title: enter on the card did not go back to the title as it was");
  for (int it = 0; it < IT_N; it++) {
    in_room("hut", "");
    g.state = ST_CARD, g.card = CARD_ITEM, g.card_arg = it;
    game_draw(&g, &s);
    int rows = 0;
    for (int r = 0; r < SCR_H; r++) {
      if (s.px[r][3].ch != G_V || s.px[r][SCR_W - 4].ch != G_V) continue; // a row of the card, between its edges
      rows++;
      CHECK(s.px[r][4].ch == ' ' && s.px[r][SCR_W - 5].ch == ' ', "card: the %s's card has text against its edge in row %d", item_name[it], r);
    }
    CHECK(rows >= 3, "card: the %s's card was not found on the screen", item_name[it]);
    // every row of keys the item brings is told, on this page or the next: none is dropped without a word
    int told = 0, has = 0, pages = 0;
    for (; g.state == ST_CARD && pages < 8; pages++) {
      game_draw(&g, &s);
      int more = 0;
      for (int i = 0; i < SK_N; i++)
        if (key_item[i] == it && key_help[i][0] && card_says(&s, key_help[i])) told++, more++;
      CHECK(card_says(&s, "you found the") && (more || !pages), "card: page %d of the %s's card says nothing new", pages + 1, item_name[it]);
      game_key(&g, K_ENTER);
      CHECK(card_says(&s, "enter more") == (g.state == ST_CARD), "card: page %d of the %s's card promises more and has none, or has more and does not say", pages + 1, item_name[it]);
    }
    for (int i = 0; i < SK_N; i++) has += key_item[i] == it && key_help[i][0];
    CHECK(g.state == ST_PLAY && told == has, "card: the %s's card told %d of its %d rows of keys", item_name[it], told, has);
  }
  // in its own room, no page of a chest's card ends on the rule under the room: an edge drawn over an edge
  game_init(&g);
  int rooms = g.w.n;
  for (int i = 0; i < rooms; i++) {
    if (g.w.scr[i].chest < 0) continue;
    in_room(g.w.scr[i].name, "");
    g.state = ST_CARD, g.card = CARD_ITEM, g.card_arg = g.w.scr[i].chest, g.card_at = 0;
    for (int page = 1; g.state == ST_CARD && page < 8; page++) {
      game_draw(&g, &s);
      int foot = -1;
      for (int r = 0; r < SCR_H; r++)
        if (s.px[r][3].ch == G_BL) foot = r;
      CHECK(foot > 0 && s.px[foot][0].ch == G_V, "card: page %d of the %s's card in %s ends on a rule (row %d)", page, item_name[g.card_arg], g.w.scr[i].name, foot);
      game_key(&g, K_ENTER);
    }
  }
}

// what a line after : could not do is said in the game's words, with vim's number for it last: a hero who has
// never seen vim is not handed E492 as an answer
static void test_whys(void) {
  for (int e = EXE_RANGE; e <= EXE_NODELIM; e++) {
    const char *w = ex_why(e);
    size_t n = strlen(w);
    bool raw = w[0] == 'E' && w[1] >= '0' && w[1] <= '9';
    const char *num = strstr(w, "(vim: E");
    CHECK(n > 20 && n < 110 && !raw && num && w[n - 1] == ')' && !strchr(num + 1, '('), "why: error %d is not said in plain words with vim's number last: %s", e, w);
  }
  in_room("hut", ":nosuch<CR>");
  CHECK(game_said(&g, "no such command: nosuch") && game_said(&g, "(vim: E492)") && !game_said(&g, "E492:"), "why: a word the game does not know after : is answered in vim's words alone");
  feed("p");
  CHECK(game_said(&g, "that bottle is empty") && !game_said(&g, "E353:"), "why: p with nothing cut or copied is answered in vim's words alone");
  // a key vi has not: an arrow is told it is one, and any other key is not called an arrow
  in_room("hut", "<Left>");
  CHECK(game_said(&g, "arrows are dead here") && !game_said(&g, "that key"), "why: an arrow was not told it is one");
  in_room("hut", "<F1>");
  CHECK(game_said(&g, "that key is dead here") && !game_said(&g, "arrows"), "why: a key that is no arrow was called one");
  // and a key the land has no use for, now or later, is not promised for later: one line, vim's own key or not
  in_room("hut", "\\");
  CHECK(game_said(&g, "\\ does nothing in this land") && !game_said(&g, "yet"), "why: a key no item ever holds was said to do nothing yet");
  in_room("hut", "Q");
  CHECK(game_said(&g, "this land has not learned it.") && !game_said(&g, "does nothing") && !game_said(&g, "yet"), "why: a key of vim's left out was promised for later, or told twice");
}

static void test_grid(void) {
  static Buf first;
  static Screen s;
  in_room("stair1", "kk");
  first = g.vi.buf;
  feed("dd");
  const Buf *b = &g.vi.buf;
  CHECK(whole_arena(), "grid: dd took a row out of an arena");
  CHECK(b->row[DOOR_ROW].c[0].kind == KD_DOOR && b->row[DOOR_ROW].c[ROOM_W - 1].kind == KD_DOOR && cells_of(KD_DOOR) == 4, "grid: dd took the wall doors with it (%d doors)", cells_of(KD_DOOR));
  feed("u");
  CHECK(b->n == first.n && !memcmp(b->row, first.row, sizeof(Line) * (size_t)first.n), "grid: u after dd did not give the room back as it was");
  feed("<C-r>u");
  CHECK(b->n == first.n && !memcmp(b->row, first.row, sizeof(Line) * (size_t)first.n), "grid: redo and undo of dd did not give the room back");
  feed("x");
  CHECK(whole_arena() && b->row[DOOR_ROW].c[ROOM_W - 1].kind == KD_DOOR, "grid: a cut in the door row moved the east door");
  feed("Azzzz<Esc>");
  CHECK(whole_arena() && b->row[DOOR_ROW].c[ROOM_W - 1].kind == KD_DOOR && g.scr == world_find(&g.w, "stair1"), "grid: writing at the east wall broke it");
  feed("yy3p");
  CHECK(whole_arena() && cells_of(KD_DOOR) == 3, "grid: pasted rows grew the arena or copied a door (%d doors)", cells_of(KD_DOOR)); // the stair went south, out of the world

  in_room("stair1", "kkbkkk"); // the pillar, the plinth, the north door
  int stair1 = g.scr, z = g.w.scr[stair1].zid;
  CHECK(g.scr == stair1 && game_said(&g, "wants a sigil"), "grid: a sigil door let a hero with no sigil through");
  // the map says which way a sigil still shuts by its glyph. by colour alone, a screen with none is told nothing
  feed(":map<CR>");
  game_draw(&g, &s);
  CHECK(on_map(&s, 'x') == 1 && card_says(&s, "x sealed"), "grid: the map marks %d ways out of stair1 as shut by a sigil, not 1, or its legend does not name the mark", on_map(&s, 'x'));
  feed("<Esc>");
  g.sigils[z] = 1;
  feed("jk");
  int past = g.scr;
  CHECK(past != stair1 && g.sigils[z] == 0 && game_said(&g, "the sigil fits"), "grid: a sigil did not open its door");
  feed("kj");
  CHECK(g.scr == stair1, "grid: the sigil door did not open from the far side");
  feed(":map<CR>");
  game_draw(&g, &s);
  CHECK(on_map(&s, 'x') == 0, "grid: the map still marks a way as shut after its sigil was spent");
  feed("<Esc>");
  feed("jk");
  CHECK(g.scr == past && g.sigils[z] == 0, "grid: an opened sigil door asked for a sigil again");
  feed("j");
  CHECK(g.scr == stair1, "grid: the key out through the door just come in by did not go back through it");
  feed("k");
  CHECK(g.scr == past, "grid: the key out through a door stood in did not take it");
  feed("l");
  CHECK(g.scr == past, "grid: a key along the wall took the door");

  in_room("stair3", "jb"); // b from the row below would wrap onto the chart, were the east pit not the last thing in its row
  CHECK(!g.picked[g.scr] && game_said(&g, "you fall"), "grid: the ledge's chart can be had by a wrap");
  in_room("stair3", "wkkwjjw");
  int stair3 = g.scr;
  CHECK(g.chart[z] && g.picked[stair3] && cells_of(KD_PICK) == 0, "grid: the chart was not picked up");
  room_enter(&g, stair3, 4);
  CHECK(cells_of(KD_PICK) == 0, "grid: a pick came back on coming in again");

  feed(":map<CR>");
  CHECK(g.state == ST_CARD && g.card == CARD_MAP, "grid: :map did not open the map");
  game_draw(&g, &s);
  check_screen(&s);
  int dots = on_map(&s, G_DOT), rooms = dots + on_map(&s, G_ROOM) + on_map(&s, '@') + on_map(&s, 'c') + on_map(&s, G_HEART) + on_map(&s, '>');
  CHECK(rooms >= 7, "grid: with the chart the map shows every room (%d drawn)", rooms);
  // a room on the chart that no one has walked is a dot, and a walked one a square: said by the glyph, not by blue
  CHECK(dots > 0 && on_map(&s, G_ROOM) == 0 && card_says(&s, "not walked"), "grid: of the rooms only the chart knows, %d are dots and %d squares, or the legend does not name the dot", dots, on_map(&s, G_ROOM));
  for (int i = 0; i < g.w.n; i++)
    if (g.w.scr[i].zid == z) g.seen[i] = 1;
  game_draw(&g, &s);
  CHECK(on_map(&s, G_DOT) == 0 && on_map(&s, G_ROOM) == dots, "grid: walked, %d rooms are still dots and %d are squares, of %d", on_map(&s, G_DOT), on_map(&s, G_ROOM), dots);
  feed("<Esc>");
  CHECK(g.state == ST_PLAY, "grid: esc did not close the map");
}

static void check_screen(const Screen *s) {
  int you = 0;
  for (int r = 0; r < SCR_H; r++)
    for (int c = 0; c < SCR_W; c++) {
      Px p = s->px[r][c];
      bool glyph = (p.ch >= 32 && p.ch < 127) || p.ch == G_H || p.ch == G_V || p.ch == G_TL || p.ch == G_TR || p.ch == G_BL ||
                   p.ch == G_BR || p.ch == G_LT || p.ch == G_RT || p.ch == G_TT || p.ch == G_BT || p.ch == G_HEART || p.ch == G_DOT ||
                   p.ch == G_ROOM;
      you += (p.attr & A_YOU) != 0;
      // a cell cannot both hurt and be there for the taking: a screen with no colour would draw it both ways
      if (!glyph || p.fg > 7 || p.bg > 7 || ((p.attr & A_HOT) && (p.attr & A_ON))) {
        CHECK(false, "draw: bad cell %d,%d ch %x fg %d bg %d attr %d", r, c, p.ch, p.fg, p.bg, p.attr);
        return;
      }
    }
  CHECK(you <= 1, "draw: %d cells say the hero stands there", you);
}

// random keys, forever-ish. the sanitizers catch memory errors, the checks catch broken promises
static void show(void);

// the shade never lies: the keys it just named, typed from where the stretch began, do what the hero did
static bool tip_true(const Game *begun) {
  static Game t;
  t = *begun;
  if (t.state == ST_CARD) game_key(&t, K_ENTER);
  for (const char *k = g.shade.tip; *k; k++) game_key(&t, (unsigned char)*k);
  const Cell *a = buf_at(&t.vi.buf, t.vi.cur), *b = buf_at(&g.vi.buf, g.vi.cur);
  bool ok = false;
  switch (g.shade.tip_kind) {
  case TIP_WALK: { // the same landing: the same door gone through, the same thing taken, the same thing underfoot.
    int at = begun->scr; // hearts are not compared: a longer walk and a shorter one meet different bites
    bool took = g.chest_taken[at] != begun->chest_taken[at] || g.heart_taken[at] != begun->heart_taken[at] || g.picked[at] != begun->picked[at];
    ok = t.scr == g.scr && t.chest_taken[at] == g.chest_taken[at] && t.heart_taken[at] == g.heart_taken[at] && t.picked[at] == g.picked[at] &&
         (took || same_pos(t.vi.cur, g.vi.cur) || (a && b && a->kind != KD_NONE && a->kind == b->kind && a->id == b->id));
    break;
  }
  case TIP_CUT:
    ok = t.scr == begun->scr && same_pos(t.vi.cur, g.shade.tip_at);
    break;
  case TIP_KILL:
    ok = t.scr == begun->scr && t.th[g.shade.tip_id].hp == 0;
    break;
  }
  CHECK(ok, "shade: in %s it said %s (kind %d), and those keys do not do it: from %d,%d for %d,%d it comes to %d,%d", g.w.scr[begun->scr].name,
        g.shade.tip, g.shade.tip_kind, begun->vi.cur.r, begun->vi.cur.c, g.shade.tip_at.r, g.shade.tip_at.c, t.vi.cur.r, t.vi.cur.c);
  if (!ok) {
    printf("begun: state %d card %d mode %d count %d op %d wait %d reg %d keys %llx now keys %llx items %x/%x shade keys %d\n", begun->state, begun->card,
           begun->vi.mode, begun->vi.count, begun->vi.op, begun->vi.wait, begun->vi.reg, (unsigned long long)begun->vi.keys, (unsigned long long)g.vi.keys, begun->items, g.items, begun->shade.keys);
    Game now = g;
    g = *begun;
    show();
    g = t;
    show();
    g = now;
  }
  return ok;
}

// what it says, and when it holds its tongue
static void test_shade(void) {
  in_room("hall", "lll");
  CHECK(game_said(&g, "shade: w walks that in 1 key, not 3."), "shade: three steps to a thing a dash away went unremarked");
  in_room("hall", "w");
  CHECK(g.shade.told == 0, "shade: it spoke of a walk that could not be shorter");
  in_room("hall", "lw");
  CHECK(g.shade.told == 0, "shade: it spoke up over a single key");
  in_room("stairhead", "llllllllllll");
  CHECK(g.shade.told == 0 && game_said(&g, "came by the boots"), "shade: it spoke of steps the stair turned back");
  in_room("hut", "w");
  feed("xlhxx");
  CHECK(game_said(&g, "shade: 3x kills that in 2 keys, not 5."), "shade: a kill made the long way went unremarked");
  in_room("hut", "w3x");
  CHECK(g.shade.told == 0 && room_foes(&g) == 0, "shade: it spoke of a kill that could not be shorter");
  in_room("stair7", "hhhhhhhhhhhhhhhhhhhhhhhhhhh"); // any letter of the heart is the heart
  CHECK(game_said(&g, "shade: b walks that in 1 key, not 27."), "shade: the walk to the heart went unremarked");
  game_init(&g); // with hands and a knife alone there is no shorter way than walking
  feed("<CR>kklll<CR>jjlllllllll");
  CHECK(g.shade.told == 0, "shade: it named keys the hero does not hold (%s)", g.shade.tip);
  // a lamp the dark is about to put out: f* finds it lit where the stretch began, and one key later it is an o again
  in_room("ring6", "3kfo;F*f*F*fqfqfqfo");
  CHECK(g.shade.told == 0 && room_lamps(&g, true) == 1, "shade: it named keys that find a lamp the dark had put out (%s)", g.shade.tip);
  // a light ended by a line that was a word of the game's own: the hero lands, and the line's letters were no walk
  in_room("hut", "/a<CR>gg");
  int told = g.shade.told;
  feed("gn:e!<CR>");
  CHECK(g.shade.told == told && game_said(&g, "winds back"), "shade: it reckoned the letters of :e! as a walk");
}

// search where vim's answers do not reach: why a search fails, the cap on the line, the worst pattern
// on the fullest page, and what the game shows and says
static void test_search(void) {
  static Vi v;
  static Screen scr;
  load_text(&v, "one two\\n\\nthree two");
  v.spat[0] = 0; // no pattern at all, not even the answer key's :s
#define TYPE(keys) for (const char *s_ = keys; *s_;) vi_key(&v, keys_next(&s_))
  TYPE("n");
  CHECK(v.miss == MISS_OLD && v.cur.r == 0 && v.cur.c == 0, "search: n with no pattern yet (miss %d)", v.miss);
  v.miss = 0;
  TYPE("d/zz<CR>");
  CHECK(v.miss == MISS_PAT && vi_idle(&v) && v.buf.row[0].len == 7, "search: a pattern that is nowhere (miss %d)", v.miss);
  TYPE("/t\\(wo<CR>");
  CHECK(v.miss == MISS_ODD && v.cur.c == 0, "search: a group was not refused (miss %d)", v.miss);
  TYPE("/two/;/one<CR>");
  CHECK(v.miss == MISS_ODD && v.cur.c == 0, "search: a ; after the offset was not refused (miss %d)", v.miss);
  TYPE("/two/e<CR>");
  CHECK(v.cur.r == 0 && v.cur.c == 6 && v.off_end, "search: /two/e landed at %d,%d", v.cur.r, v.cur.c);
  TYPE("0");
  TYPE("j*");
  CHECK(v.miss == MISS_WORD && v.cur.r == 1, "search: * on an empty row (miss %d)", v.miss);
  v.miss = 0;
  TYPE("/");
  for (int i = 0; i < 3 * PAT_MAX; i++) vi_key(&v, 'o');
  CHECK(v.mode == MODE_SEARCH && strlen(v.line) == EXL_MAX, "search: the line grew past its cap (%zu)", strlen(v.line));
  TYPE("<Esc>");
  CHECK(v.mode == MODE_NORMAL && vi_idle(&v) && !v.miss, "search: esc did not drop the line");
  TYPE("/two<CR>dn");
  CHECK(v.cur.r == 0 && v.cur.c == 4 && v.buf.n == 1 && v.buf.row[0].len == 7, "search: dn did not cut to the next match (%d rows)", v.buf.n);

  vi_init(&v);
  v.keys = ~0ull;
  v.buf.n = BUF_ROWS;
  for (int r = 0; r < BUF_ROWS; r++)
    for (int c = 0; c < BUF_COLS; c++) buf_push(&v.buf, r, (Cell){r == BUF_ROWS - 1 && c == BUF_COLS - 1 ? 'x' : 'a', 0, 0});
  clock_t t0 = clock();
  TYPE("/.*a*.*a*.*a*.*a*.*a*.*a*.*a*.*a*.*a*.*a*.*a*x$<CR>9999n9999N");
  CHECK(v.cur.r == BUF_ROWS - 1 && v.cur.c == 0 && !v.miss, "search: the worst pattern landed at %d,%d", v.cur.r, v.cur.c);
  CHECK((clock() - t0) / CLOCKS_PER_SEC < 5, "search: the worst pattern on a full page took too long");
  load_text(&v, "aaa ab\\nab");
  v.miss = 0;
  TYPE("/\\(a\\|\\<lt>\\)\\+<CR>"); // vim's NFA engine gives up on this one, and its other engine takes over
  CHECK(v.miss == MISS_ODD && v.cur.r == 0 && v.cur.c == 0, "search: a pattern too much to try was not refused (miss %d)", v.miss);
  v.gap = false;
  TYPE(":%s/b\\|\\(a\\|\\<lt>\\)\\+/x/g<CR>");
  CHECK(v.gap && v.buf.row[0].len == 6 && v.buf.row[1].c[1].ch == 'b', "search: :s changed rows with a pattern too much to try");
  TYPE("/\\(\\a\\)\\1\\|b\\(\\l\\)\\@<CR>");
  CHECK(v.miss == MISS_ODD, "search: \\@ was not refused (miss %d)", v.miss);

  load_text(&v, "f(a, (b))\\n{\\nx");
  v.keys &= ~(1ull << SK_OUTER);
  v.cur = (Pos){0, 6};
  vi_key(&v, '[');
  CHECK((vi_key(&v, '(') & EV_LOCKED) && v.locked == SK_OUTER && v.cur.c == 6, "brackets: [( ran without the twin");
  v.keys = ~0ull;
  TYPE("[(");
  CHECK(v.cur.c == 5 && vi_idle(&v), "brackets: [( landed at %d", v.cur.c);
  v.gap = false;
  vi_key(&v, '[');
  CHECK((vi_key(&v, 'x') & EV_BELL) && !v.gap && v.cur.c == 5, "brackets: [x was not a plain bell");
  vi_key(&v, ']');
  CHECK((vi_key(&v, 'q') & EV_BELL) && v.gap, "brackets: ]q, nvim's own, was not set aside");
  TYPE("]]");
  CHECK(v.cur.r == 1 && v.cur.c == 0, "brackets: ]] landed at %d,%d", v.cur.r, v.cur.c);
  // a count before a mark's jump: nvim rolls its window, and what H M L say after is set aside. the room is still the window here
  load_text(&v, "a\\nb\\nc\\nd\\ne");
  v.wart = false;
  TYPE("jma'aM");
  CHECK(!v.wart && v.cur.r == 2, "marks: M after a plain jump was set aside, or landed on row %d", v.cur.r);
  TYPE("2'aM");
  CHECK(v.wart && v.cur.r == 2, "marks: M after a counted jump was not set aside, or landed on row %d", v.cur.r);
  v.wart = false;
  // a block joined from past its top row's end, and the text's last row gone with it: vim's column goes stale there, and
  // what follows is set aside. a row higher, where a row is left below, it is not
  load_text(&v, "ab\\ncd\\nef");
  TYPE("$<C-v>lJ");
  CHECK(!v.wart && v.cur.r == 0 && v.cur.c == 2 && v.buf.n == 2, "join: a block join above the last row was set aside, or left the cursor at %d,%d", v.cur.r, v.cur.c);
  load_text(&v, "ab\\ncd\\nef");
  TYPE("j$<C-v>lJ");
  CHECK(v.wart && v.cur.r == 1 && v.cur.c == 2 && v.buf.n == 2, "join: a block join of the last row from past the end was not set aside, or left the cursor at %d,%d", v.cur.r, v.cur.c);
  v.wart = false;
  // and after a guu that changes no letter, typed on the row's first thing while j and k aim for another column of
  // it (a :g left them so): vim's column goes stale there too. where a letter does change, it does not
  load_text(&v, "a(b\\ncd");
  TYPE(":g/./norm<Space>f(x<CR>gUU");
  CHECK(!v.wart && v.cur.r == 1 && v.cur.c == 0, "case: a gUU that changed letters was set aside, or left the cursor at %d,%d", v.cur.r, v.cur.c);
  load_text(&v, "a(b\\ncd");
  TYPE(":g/./norm<Space>f(x<CR>guu");
  CHECK(v.wart && v.cur.r == 1 && v.cur.c == 0, "case: a guu that changed nothing, with another column aimed for, was not set aside, or left the cursor at %d,%d", v.cur.r, v.cur.c);
  v.wart = false;
  // and a count before v in a :normal, typed on a row's first column: vim goes to the far end by the column and
  // keeps that measure, and a :normal that begins on that row next reads it stale. typed by hand, or from any
  // other column, nothing is stale
  load_text(&v, "abcd\\nabcd");
  TYPE("vly2v");
  CHECK(!v.wart && v.vis == 'v' && v.cur.c == 3, "count v: typed by hand it was set aside, or stopped in column %d", v.cur.c);
  TYPE("<Esc>:2norm<Space>l2v<CR>");
  CHECK(!v.wart && v.cur.r == 1 && v.cur.c == 4, "count v: in a :normal from a row's second column it was set aside, or stopped in column %d", v.cur.c);
  TYPE("<Esc>:2norm<Space>2v<CR>");
  CHECK(v.wart && v.cur.r == 1 && v.cur.c == 3, "count v: in a :normal from a row's first column it was not set aside, or stopped in column %d", v.cur.c);
  v.wart = false;
  TYPE("<Esc>");
  // and a . that types ~ or p again as the last stroke of a :normal's row, with another row to come: nvim ends that
  // . in a stray stroke, which reads the column there and not at the next row's start. on a last row nothing follows
  load_text(&v, "ab\\nab\\nab");
  TYPE("~:1norm<Space>.<CR>");
  CHECK(!v.wart, "repeat: a . of ~ ending a :normal of one row was set aside");
  TYPE(":1,2norm<Space>.<CR>");
  CHECK(v.wart, "repeat: a . of ~ ending a row of a :normal with a row to come was not set aside");
  v.wart = false;
  // a count before v V ^V in a game where no operator has worked on a selection yet, which is every new game. the
  // answer key cannot hold these: its vim always has such a selection. a vim with none was asked once, and said:
  // V goes so many rows down to the column j and k aim for, v so many cells right, and each beeps with nowhere to go
  const char *fresh = "abcdefghij\\nab\\nabcdefgh\\n\\nabcdef\\nabcdefghijklmn";
  load_text(&v, fresh);
  TYPE("$9V");
  CHECK(v.vis == 'V' && v.cur.r == 5 && v.cur.c == 14 && v.vis_at.r == 0 && v.vis_at.c == 9, "count v: 9V after $ in a new game stopped at %d,%d", v.cur.r, v.cur.c);
  load_text(&v, fresh);
  TYPE("$1V");
  CHECK(v.vis == 'V' && v.cur.r == 0 && v.cur.c == 9, "count v: 1V after $ in a new game stopped at %d,%d", v.cur.r, v.cur.c);
  load_text(&v, fresh);
  TYPE("llj2V");
  CHECK(v.vis == 'V' && v.cur.r == 2 && v.cur.c == 2, "count v: 2V under a longer row in a new game stopped at %d,%d", v.cur.r, v.cur.c);
  load_text(&v, fresh);
  TYPE("llj1vj");
  CHECK(v.vis == 'v' && v.cur.r == 2 && v.cur.c == 2, "count v: j after 1v in a new game stopped at %d,%d", v.cur.r, v.cur.c);
  load_text(&v, fresh);
  TYPE("3j$2");
  CHECK((vi_key(&v, 'v') & EV_BELL) && v.vis == 'v' && v.cur.r == 3 && v.cur.c == 0, "count v: 2v on an empty row in a new game did not beep, or left the selection shut");
  TYPE("j");
  CHECK(v.cur.r == 4 && v.cur.c == 6, "count v: j after 2v on an empty row in a new game stopped at %d,%d", v.cur.r, v.cur.c);
  load_text(&v, fresh);
  TYPE("G3");
  CHECK((vi_key(&v, 'V') & EV_BELL) && v.vis == 'V' && v.cur.r == 5 && v.cur.c == 0, "count v: 3V on the last row in a new game did not beep, or left the selection shut");
  TYPE("<Esc>");
  // a reel that plays itself and never fails: vim would spin until ctrl-c, so the answer key holds no such case.
  // here it stops after a bound, with a beep when typed, and inside a :normal the rest of the line is dropped
  load_text(&v, "ab cd\\nef");
  TYPE("lqa0@aq@");
  CHECK((vi_key(&v, 'a') & EV_BELL) && vi_idle(&v) && v.cur.c == 0, "reel: one that plays itself did not stop with a beep");
  TYPE("l:norm<Space>@al<CR>");
  CHECK(vi_idle(&v) && !v.ahead_n && v.cur.c == 0, "reel: one that plays itself inside a :normal did not stop, or the rest of the line ran");
  // ^T and ^D while writing shift the row: without the quill they are refused like >> and <<, and nothing moves
  load_text(&v, "ab");
  v.keys &= ~(1ull << SK_SHIFT);
  TYPE("i");
  CHECK((vi_key(&v, K_CTRL_T) & EV_LOCKED) && v.locked == SK_SHIFT && v.buf.row[0].len == 2, "shift: ^T while writing ran without the quill");
  CHECK((vi_key(&v, K_CTRL_D) & EV_LOCKED) && v.locked == SK_SHIFT && v.buf.row[0].len == 2, "shift: ^D while writing ran without the quill");
  TYPE("<Esc>");
  // the registers share one pool, and a room yanked whole five times fills it. vim has no such bound, so the answer
  // key holds no such case. the oldest cuts go first, then the named from z down, and the rest stay whole
  char big[8 * 102 + 1], *o = big;
  for (int r = 0; r < 8; r++) {
    if (r) *o++ = '\\', *o++ = 'n';
    memset(o, 'x', 100);
    o += 100;
  }
  *o = 0;
  load_text(&v, big);
  TYPE("dGudGudGugg\"ayGggrb\"byG");
  CHECK(v.regs[1].rows == 8 && v.regs[2].rows == 8 && v.regs[3].rows == 8 && v.regs[REG_A].rows == 8 && v.regs[REG_A + 1].rows == 8, "registers: five rooms did not fit the pool");
  TYPE("ggrc\"cyG");
  CHECK(!v.regs[3].rows && v.regs[2].rows == 8 && v.regs[1].rows == 8 && v.regs[REG_A].rows == 8 && v.regs[REG_A + 2].rows == 8, "registers: a sixth room did not push out the oldest cut alone");
  TYPE("ggrd\"dyGggre\"eyG");
  CHECK(!v.regs[2].rows && !v.regs[1].rows && v.regs[REG_A].rows == 8 && v.regs[REG_A + 3].rows == 8 && v.regs[REG_A + 4].rows == 8, "registers: two rooms more did not push out the two cuts left");
  TYPE("ggrf\"fyG");
  CHECK(!v.regs[REG_A + 4].rows && v.regs[REG_A + 5].rows == 8 && v.regs[REG_A + 3].rows == 8 && v.regs[REG_A].rows == 8, "registers: with no cut left, the last named before the new one was not the one pushed out");
  TYPE("G\"bp");
  CHECK(v.buf.n == 16 && v.buf.row[8].c[0].ch == 'b' && v.buf.row[8].len == 100 && v.buf.row[15].len == 100, "registers: b did not come through the squeeze whole");
  TYPE("uG\"dp");
  CHECK(v.buf.n == 16 && v.buf.row[8].c[0].ch == 'd' && v.buf.row[15].c[99].ch == 'x', "registers: d did not come through the squeeze whole");
  TYPE("u\"e");
  CHECK((vi_key(&v, 'p') & EV_BELL) && v.buf.n == 8, "registers: e, pushed out, still put something");
  // a register named in capitals takes more only while it fits: a last row no wider than a row of the page, no more
  // than the pool holds, no more rows than it can count. vim's have no end. so what does not fit is said, never
  // dropped in silence, and the register keeps what it had
  v.full = false;
  TYPE("gg\"ay70l\"Ay50l");
  CHECK(!v.full && v.regs[REG_A].rows == 1 && v.rpool[v.regs[REG_A].off] == 120, "registers: a row made up to the page's width did not fit");
  TYPE("\"Ayl");
  CHECK(v.full == FULL_REG && v.regs[REG_A].rows == 1 && v.rpool[v.regs[REG_A].off] == 120, "registers: a letter more than a row holds was not refused aloud, or the register lost what it had");
  v.full = false;
  TYPE("gg\"ayG\"AyG\"AyG\"AyG\"AyG");
  CHECK(!v.full && v.regs[REG_A].rows == 40, "registers: five rooms added up in one register did not fit the pool");
  TYPE("\"AyG");
  CHECK(v.full == FULL_REG && v.regs[REG_A].rows == 40, "registers: a sixth room added to one register was not refused aloud, or the register lost what it had");
  load_text(&v, "");
  v.full = false;
  TYPE("\"ayy");
  for (int i = 0; i < 254; i++) TYPE("\"Ayy");
  CHECK(!v.full && v.regs[REG_A].rows == 255, "registers: 255 rows added up in one register did not fit");
  TYPE("\"Ayy");
  CHECK(v.full == FULL_REG && v.regs[REG_A].rows == 255, "registers: a row past the 255 a register counts was not refused aloud, or the register lost what it had");
  // a stroke refused for lack of room names what had none, so the game can say which: a row is not the page, and a
  // reel or a play of keys is neither
  load_text(&v, "ab");
  v.full = 0;
  TYPE("118ix<Esc>");
  CHECK(!v.full && v.buf.row[0].len == 120, "full: a row made up to its width did not fit");
  TYPE("ix<Esc>");
  CHECK(v.full == FULL_ROW && v.buf.row[0].len == 120, "full: a letter more than a row holds was not laid to the row (%d)", v.full);
  load_text(&v, "ab");
  v.full = 0;
  TYPE("23ox<Esc>");
  CHECK(!v.full && v.buf.n == 24, "full: a page made up to its height did not fit");
  TYPE("o<Esc>");
  CHECK(v.full == FULL_PAGE && v.buf.n == 24, "full: a row more than the page holds was not laid to the page (%d)", v.full);
  v.full = 0;
  TYPE("ggvjy");
  CHECK((vi_key(&v, 'p') & EV_BELL) && v.full == FULL_PAGE && v.buf.n == 24, "full: two rows put by the letter into a full page were not laid to the page (%d)", v.full);
  load_text(&v, "ab\\ncd\\nef");
  v.full = 0;
  TYPE("118Ax<Esc>jvjygg$");
  CHECK((vi_key(&v, 'p') & EV_BELL) && v.full == FULL_ROW && v.buf.n == 3, "full: two rows put by the letter into a row with no room were not laid to the row (%d)", v.full);
  load_text(&v, "ab");
  v.full = 0;
  char reel[2 * TAPE_MAX + 8] = "qa";
  for (int i = 0; i < TAPE_MAX / 2 - 1; i++) strcat(reel, "lh");
  strcat(reel, "l"); // one key short of a row: the q that ends it takes the last place while it is kept
  TYPE(reel);
  TYPE("q");
  CHECK(!v.full && v.rpool[v.regs[REG_A].off] == TAPE_MAX - 1, "full: a reel a key short of what a row holds did not fit");
  TYPE(reel);
  TYPE("h");
  CHECK((vi_key(&v, 'q') & EV_BELL) && v.full == FULL_REEL && v.rpool[v.regs[REG_A].off] == TAPE_MAX - 1, "full: a reel of a key too many was not laid to the reel, or the reel before it was lost (%d)", v.full);
  v.full = 0;
  TYPE("qblhq9999@");
  CHECK((vi_key(&v, 'b') & EV_BELL) && v.full == FULL_PLAY && vi_idle(&v), "full: more keys than can wait to be played were not laid to the play (%d)", v.full);
  // a line after : / or ? that lost keys for lack of room runs none of what is left: it is not what was typed, and
  // cut back by hand it is still not what vim holds. ^U empties it here and there alike, and what is typed then runs
  char line[EXL_MAX + 16] = ":s/a/";
  memset(line + 5, 'x', EXL_MAX);
  line[5 + EXL_MAX] = 0;
  load_text(&v, "ab");
  v.full = 0;
  TYPE(line);
  CHECK((vi_key(&v, K_ENTER) & EV_BELL) && v.full == FULL_LINE && v.buf.row[0].len == 2 && v.mode == MODE_NORMAL && vi_idle(&v), "full: a line cut short for lack of room ran (%d)", v.full);
  v.full = 0;
  TYPE(line);
  TYPE("<BS>/");
  CHECK((vi_key(&v, K_ENTER) & EV_BELL) && v.full == FULL_LINE && v.buf.row[0].len == 2, "full: a line cut short, then cut back by hand, ran (%d)", v.full);
  v.full = 0;
  TYPE(line);
  TYPE("<C-u>s/a/x/<CR>");
  CHECK(!v.full && v.buf.row[0].c[0].ch == 'x' && v.buf.row[0].len == 2, "full: a line emptied by ^U and typed anew did not run");
  line[0] = '/';
  TYPE(line);
  CHECK((vi_key(&v, K_ENTER) & EV_BELL) && v.full == FULL_LINE && vi_idle(&v), "full: a name cut short for lack of room was looked for (%d)", v.full);
  v.full = 0;
  TYPE(":s/x/y/<CR>");
  CHECK(!v.full && v.buf.row[0].c[0].ch == 'y', "full: the line after one cut short did not run");
  v.full = 0;
  vi_key(&v, 'd');
  CHECK((vi_key(&v, 'Z') & EV_BELL) && vi_idle(&v), "ZZ: dZ did not drop the d");
  // a writing of more keys than the engine keeps is not typed again by a count, nor by . , as vim's is: said, never
  // passed off as vim's answer. typed once it is whole, and a change that fits after it is repeated as ever
  char longer[400] = "2A";
  for (int i = 0; i < 65; i++) strcat(longer, "x<BS>");
  strcat(longer, "y<Esc>");
  load_text(&v, "ab");
  v.gap = false;
  TYPE(longer);
  CHECK(v.gap, "long writing: a count on a writing too long to keep was not set aside");
  v.gap = false;
  TYPE(longer + 1);
  CHECK(!v.gap && v.buf.row[0].len == 4, "long writing: one too long to keep, typed once, was set aside or lost");
  TYPE(".");
  CHECK(v.gap, "long writing: . after a change too long to keep was not set aside");
  v.gap = false;
  TYPE("x.");
  CHECK(!v.gap && v.buf.row[0].len == 2, "long writing: . after a change that fits was set aside");
  vi_key(&v, 'Z');
  CHECK(vi_key(&v, 'Q') == EV_HOST && !strcmp(v.line, "q!") && vi_idle(&v), "ZZ: ZQ is not :q! for the host");

  // :sort over a full page of digits, signs and letters, numbers far too big for 64 bits among them: every way of
  // it keeps the rows it had (u aside), and plain :sort leaves them in order
  static const char *const sorts[] = {":sort n<CR>", ":sort! x<CR>", ":sort o /a/<CR>", ":sort b r /[01]\\+/<CR>", ":sort i<CR>", ":sort<CR>"};
  for (int k = 0; k < 6; k++) {
    vi_init(&v);
    v.keys = ~0ull;
    v.buf.n = BUF_ROWS;
    uint32_t seed = 7;
    for (int r = 0; r < BUF_ROWS; r++)
      for (int c = 0; c < BUF_COLS; c++) seed = seed * 1103515245u + 12345u, buf_push(&v.buf, r, (Cell){"0123456789-xaAbB "[(seed >> 16) % 17], 0, 0});
    static Line before[BUF_ROWS];
    memcpy(before, v.buf.row, sizeof before);
    TYPE(sorts[k]);
    int same = 0;
    for (int r = 0; r < BUF_ROWS; r++)
      for (int q = 0; q < BUF_ROWS; q++)
        if (v.buf.row[r].len == before[q].len && !memcmp(v.buf.row[r].c, before[q].c, sizeof(Cell) * BUF_COLS)) {
          same++;
          break;
        }
    CHECK(v.buf.n == BUF_ROWS && same == BUF_ROWS && !v.ex_err && !v.gap, "sort: %s lost rows (%d of %d kept)", sorts[k], same, v.buf.n);
  }
  for (int r = 1; r < BUF_ROWS; r++) {
    char a[BUF_COLS + 1], z[BUF_COLS + 1];
    for (int c = 0; c < BUF_COLS; c++) a[c] = v.buf.row[r - 1].c[c].ch, z[c] = v.buf.row[r].c[c].ch;
    a[BUF_COLS] = z[BUF_COLS] = 0;
    CHECK(strcmp(a, z) <= 0, "sort: rows %d and %d out of order", r - 1, r);
  }
  TYPE(":sort u<CR>:sort nx<CR>");
  CHECK(v.ex_err == EXE_INVARG && v.buf.n == BUF_ROWS, "sort: n and x together were not refused (%d)", v.ex_err);
#undef TYPE

  in_room("page4", "d2/th");
  char bar[SCR_W + 1];
  game_draw(&g, &scr);
  for (int c = 0; c < SCR_W; c++) bar[c] = scr.px[SCR_H - 1][c].ch < 127 ? (char)scr.px[SCR_H - 1][c].ch : '#';
  bar[SCR_W] = 0;
  CHECK(strstr(bar, " d2/th_ ") && strstr(bar, " enter: go  esc: drop "), "search: the bottom bar while typing: %s", bar);
  CHECK(g.steps == 2, "search: the world did not wait while a line was typed (%d ticks)", g.steps);
  feed("<Esc>/zzz<CR>");
  CHECK(game_said(&g, "nothing here is named zzz"), "search: a miss was not said");
  feed("/the<CR>");
  Pos at = g.vi.cur;
  room_enter(&g, world_find(&g.w, "hut"), 0);
  feed("n");
  CHECK(!game_said(&g, "no name"), "search: the pattern did not come along to the next place");
  in_room("page4", "n");
  CHECK(game_said(&g, "no name to look for yet"), "search: a new game kept the old pattern");
  g.vi.keys &= ~(1ull << SK_SEARCH);
  feed("/");
  CHECK(game_said(&g, "you need the lodestone") && g.vi.mode == MODE_NORMAL, "search: / worked without the lodestone");
  g.vi.keys = ~0ull;
  feed("/the<CR>");
  CHECK(g.vi.cur.r == at.r && g.vi.cur.c == at.c && buf_ch(&g.vi.buf, at) == 't', "search: /the did not land on the");
  g.vi.keys = 0; // ZZ needs nothing held, as :q does
  feed("ZZ");
  CHECK(g.state == ST_QUIT, "ZZ: the game did not quit");
}

// R's stack keeps what r wrote over until insert mode is left, so a hero who never writes can fill it: the oldest
// goes, and a backspace in R still puts back the newest
static void test_over(void) {
  static Vi v;
  load_text(&v, "");
  for (int c = 0; c < 100; c++) buf_push(&v.buf, 0, (Cell){'a', 0, 0});
  char keys[16];
  for (int i = 0; i < 40; i++) {
    snprintf(keys, sizeof keys, "0100r%c", 'b' + i % 24);
    for (const char *s_ = keys; *s_;) vi_key(&v, keys_next(&s_));
  }
  CHECK(v.rsp <= (int)sizeof v.rstack && v.buf.row[0].c[50].ch == 'b' + 39 % 24, "over: forty strokes of r over a row (%d on the stack)", v.rsp);
  for (const char *s_ = "$R<BS><BS><Esc>"; *s_;) vi_key(&v, keys_next(&s_));
  CHECK(v.buf.row[0].c[97].ch == 'b' + 38 % 24 && v.buf.row[0].c[98].ch == 'b' + 38 % 24 && v.buf.row[0].c[99].ch == 'b' + 39 % 24 && !v.rsp,
        "over: R's backspace did not put back what the last r wrote over (%c%c%c, %d left)", v.buf.row[0].c[97].ch, v.buf.row[0].c[98].ch, v.buf.row[0].c[99].ch, v.rsp);
  static Screen scr;
  in_room("page4", "R");
  game_draw(&g, &scr);
  char bar[SCR_W + 1];
  for (int c = 0; c < SCR_W; c++) bar[c] = scr.px[SCR_H - 1][c].ch < 127 ? (char)scr.px[SCR_H - 1][c].ch : '#';
  bar[SCR_W] = 0;
  CHECK(strstr(bar, " REPLACE "), "over: the bottom bar in R: %s", bar);
}

// the log fades with age: the last key's words bold, the key before's plain, older dim
static void test_log(void) {
  static Screen scr;
  in_room("hut", "");
  const char *said[] = {"old words", "words before", "new words"};
  for (int i = 0; i < 3; i++) g.seq = 100 + i, game_say(&g, "%s", said[i]);
  game_draw(&g, &scr);
  int want[] = {A_DIM, 0, A_BOLD}, found = 0;
  for (int r = 0; r < SCR_H; r++)
    for (int i = 0; i < 3; i++) {
      bool hit = true;
      for (int c = 0; said[i][c]; c++) hit = hit && scr.px[r][2 + c].ch == (uint16_t)said[i][c];
      if (!hit) continue;
      found++;
      CHECK((scr.px[r][2].attr & (A_DIM | A_BOLD)) == want[i], "log: \"%s\" drawn with %d, not %d", said[i], scr.px[r][2].attr, want[i]);
    }
  CHECK(found == 3, "log: %d of the 3 messages drawn", found);
}

// the reel: q keeps strokes, @ plays them as one stroke of the world. a key not yet held stops it, and what it
// did stands. an arena keeps its shape however much one key did
static void test_reel(void) {
  static Screen scr;
  char bar[SCR_W + 1];
  in_room("hut", "");
  g.items &= ~(1u << IT_REEL);
  g.vi.keys = item_keys(g.items);
  feed("q");
  CHECK(g.vi.taping < 0 && vi_idle(&g.vi) && game_said(&g, "you need the reel"), "reel: q without the reel");
  in_room("hut", "qa");
  game_draw(&g, &scr);
  for (int c = 0; c < SCR_W; c++) bar[c] = scr.px[SCR_H - 1][c].ch < 127 ? (char)scr.px[SCR_H - 1][c].ch : '#';
  bar[SCR_W] = 0;
  CHECK(strstr(bar, "recording @a") && strstr(bar, "q: stop"), "reel: the bottom bar while recording: %s", bar);
  feed("lxlq");
  Pos was = g.vi.cur;
  feed("@a");
  CHECK(g.vi.cur.r == was.r && g.vi.cur.c == was.c + 2 && g.vi.buf.n == ROOM_H && g.vi.buf.row[was.r].len == ROOM_W, "reel: @a did not walk and cut as kept (%d,%d from %d,%d)", g.vi.cur.r, g.vi.cur.c, was.r, was.c);
  g.items &= ~(1u << IT_KNIFE);
  g.vi.keys = item_keys(g.items);
  was = g.vi.cur;
  feed("@a");
  CHECK(g.vi.cur.c == was.c + 1 && game_said(&g, "you need the knife"), "reel: a key not held did not stop the reel where it stood (%d from %d)", g.vi.cur.c, was.c);
  in_room("hut", "qaddq3@a");
  bool whole = g.vi.buf.n == ROOM_H;
  for (int r = 0; whole && r < ROOM_H; r++) whole = g.vi.buf.row[r].len == ROOM_W;
  CHECK(whole, "reel: the hut lost its shape to a reel of dd");
  in_room("hut", ":%d|w<CR>");
  CHECK(whole_arena() && g.steps == 1 && game_said(&g, "saves itself"), "rules: a line that cut rows before a word of the game's own left the hut unmended (%d steps)", g.steps);
  in_room("hut", ":w<CR>");
  CHECK(g.steps == 0 && game_said(&g, "saves itself"), "rules: a word of the game's own alone cost a tick");
  in_room("hut", "idd:<Esc>hh\"ay3l@a");
  CHECK(whole_arena() && g.vi.mode == MODE_SEARCH, "rules: a reel that cut a row and left a line open left the hut unmended");
  in_room("hut", "A<C-v>42");
  game_key(&g, 179); // a key that is no key, ending the number
  CHECK(whole_arena(), "rules: a letter written by ^V and a number, then a key that is none, left the hut unmended");
}

// the mill: spokes that lash back when cut one by one, and a reel that cuts them all in one stroke of the world
static void test_mill(void) {
  in_room("mill5", "4k$diw");
  CHECK(g.hearts == START_HEARTS - 1 && cells_of(KD_BOSS) == 15 && game_said(&g, "lashes back"), "mill: one spoke cut by hand was not turned away at the cost of a heart (%d hearts, %d letters)", g.hearts, cells_of(KD_BOSS));
  in_room("mill5", "5kqa$diwjq3@a");
  CHECK(room_foes(&g) == 0 && g.hearts == START_HEARTS && game_said(&g, "3 fall to one stroke"), "mill: the reel did not cut the spokes at once (%d left)", room_foes(&g));
  in_room("mill5", "5kqa$diwjqu");
  CHECK(room_foes(&g) == 4, "mill: u did not bring the straw back (%d)", room_foes(&g));
  in_room("mill6", "2j3@a");
  CHECK(room_foes(&g) == 3 && g.hearts == START_HEARTS, "mill: an empty register played something");
}

// the court: the line after : wants the crown, but the game's own words do not. a line is one stroke of the world
// however many rows it reaches, and it cuts only what it names
static void test_court(void) {
  in_room("court5", "");
  g.items &= ~(1u << IT_CROWN);
  g.vi.keys = item_keys(g.items);
  feed(":%s/lord//g<CR>");
  CHECK(room_foes(&g) == 3 && g.vi.mode == MODE_NORMAL && game_said(&g, "you need the crown"), "court: a line ran without the crown (%d left)", room_foes(&g));
  feed(":map<CR>");
  CHECK(g.state == ST_CARD && g.card == CARD_MAP, "court: :map wanted the crown");
  in_room("court5", "4k^diw");
  CHECK(g.hearts == START_HEARTS && cells_of(KD_BOSS) == 12 && game_said(&g, "gives only to the crown"), "court: a lord cut by hand was not turned away for want of the crown (%d hearts, %d letters)", g.hearts, cells_of(KD_BOSS));
  in_room("court5", ":%s/lord//g<CR>");
  CHECK(room_foes(&g) == 0 && g.hearts == START_HEARTS && game_said(&g, "3 fall to one stroke") && cells_of(KD_FRIEND) == 10, "court: :%%s did not cut every lord at once and only lords (%d left)", room_foes(&g));
  feed("u");
  CHECK(room_foes(&g) == 3, "court: u did not bring the lords back (%d)", room_foes(&g));
  in_room("court3", ":g/rat/d<CR>");
  CHECK(room_foes(&g) == 0 && cells_of(KD_FRIEND) == 10 && g.hearts == START_HEARTS, "court: :g/rat/d did not leave the guards be (%d rats)", room_foes(&g));
  in_room("court1", "w<CR>2k:s/rat//g");
  int steps = g.steps;
  feed("<CR>");
  CHECK(room_foes(&g) == 0 && cells_of(KD_FRIEND) == 9 && g.steps == steps + 1, "court: :s/rat//g was not one stroke that cut the rats and left the cats (%d left)", room_foes(&g));
  in_room("court2", ":3<CR>");
  CHECK(g.scr == world_find(&g.w, "court3"), "court: :3 did not go through the door at the start of the third row");
}

// the tower: every floor wants keys from more than one item, and the blot comes back in three shapes
static void test_tower(void) {
  in_room("tower1", "3{");
  CHECK(g.scr == world_find(&g.w, "tower1"), "tower: a walk onto the word opened the door");
  feed("*");
  CHECK(g.scr == world_find(&g.w, "tower2"), "tower: * on the word did not open the door");
  in_room("tower3", "2jF(di(");
  CHECK(room_foes(&g) == 4, "tower: a cut with no light found the moths in the library (%d left)", room_foes(&g));
  feed("vi(d");
  CHECK(room_foes(&g) == 2 && cells_of(KD_FRIEND) == 20, "tower: vi(d did not cut both moths in the bracket and only them (%d left)", room_foes(&g));
  in_room("tower4", ":g/fire/norm<Space>I#<Space><CR>");
  CHECK(room_locks(&g, true) == 0 && game_said(&g, "takes only what a block writes"), "tower: the braziers took a # that no block wrote");
  feed("2jw<C-v>2jI#<Space><Esc>Ggg");
  CHECK(g.scr == world_find(&g.w, "tower2"), "tower: the braziers did not open to a block of #");
  in_room("tower5", "4k$diw");
  CHECK(g.hearts == START_HEARTS && cells_of(KD_BOSS) == 18 && game_said(&g, "gives only to a block"), "tower: a warden cut by hand was not turned away for want of a block (%d hearts, %d letters)", g.hearts, cells_of(KD_BOSS));
  in_room("tower6", ":%s/blot//g<CR>");
  CHECK(room_foes(&g) == 4 && cells_of(KD_FRIEND) == 12 && game_said(&g, "a column"), "tower: the blot did not come back as a column (%d)", room_foes(&g));
  feed("n<C-v>3jed");
  CHECK(room_foes(&g) == 3 && game_said(&g, "in what it ate"), "tower: the blot did not come back in brackets (%d)", room_foes(&g));
  feed(":g/blot/norm<Space>f(di(<CR>4G$");
  CHECK(g.scr == world_find(&g.w, "tower7") && g.hearts == START_HEARTS, "tower: the last of the blot did not open the way to the sky");
  feed("$");
  CHECK(g.ended && g.state == ST_CARD && g.card == CARD_END, "tower: the last heart did not end the game");
}

// the lode: a door spelled as a word answers only to a hero who came by its name
static void test_lode(void) {
  static Screen scr;
  int lode1 = world_find(&g.w, "lode1"), lode2 = world_find(&g.w, "lode2");
  in_room("lode1", "w<CR>");
  Pos was = g.vi.cur;
  feed("G");
  CHECK(g.scr == lode1 && g.vi.cur.r == was.r && g.vi.cur.c == was.c && game_said(&g, "answers only to its name"), "lode: a walk onto a called door was not turned back");
  CHECK(g.hearts == START_HEARTS && g.shade.told == 0, "lode: being turned back cost something");
  game_draw(&g, &scr);
  int under = 0;
  for (int r = 0; r < SCR_H; r++)
    for (int c = 0; c + 3 < SCR_W; c++)
      if (scr.px[r][c].ch == 's' && scr.px[r][c + 1].ch == 'e' && scr.px[r][c + 2].ch == 'a' && scr.px[r][c + 3].ch == 'm')
        for (int k = 0; k < 4; k++) under += scr.px[r][c + k].fg == C_GREEN && (scr.px[r][c + k].attr & A_UNDER);
  CHECK(under == 4, "lode: a called door is not drawn green and underlined (%d of 4 letters)", under);
  feed("/seam<CR>");
  CHECK(g.scr == lode2 && g.shade.told == 0, "lode: the door did not open to its name");
  static const char *const again[] = {"/seam<CR>", "?seam<CR>", "n", "N", "*", "#"};
  for (size_t i = 0; i < sizeof again / sizeof *again; i++) { // back up the stair the hero stands on the word itself
    feed("jk");
    CHECK(g.scr == lode1 && buf_at(&g.vi.buf, g.vi.cur)->kind == KD_DOOR, "lode: the way back up did not end on the door");
    feed("l");
    CHECK(g.scr == lode1, "lode: a step along a called door opened it");
    feed(again[i]);
    CHECK(g.scr == lode2, "lode: %s from the door's own step did not open it", again[i]);
  }
  feed("*");
  CHECK(g.scr == lode2, "lode: a plain door was called from its own step");
  feed("4j");
  CHECK(g.scr == lode2 && g.vi.cur.r == 0 && game_said(&g, "answers only to its name"), "lode: a jump onto a called door was not turned back");
  in_room("lode2", "/drift<CR>/drift<CR>/drift<CR>");
  CHECK(game_said(&g, "shade: /drift<enter> 2n walks that in 9 keys, not 21."), "lode: a name typed three times went unremarked");
  in_room("lode6", "/shut<CR>cwopen<Esc>");
  CHECK(g.shade.told == 0, "lode: the shade would rather walk than hear a name that serves n after (%s)", g.shade.tip);
  in_room("lode6", "3j5wcwopen<Esc>");
  CHECK(g.shade.told == 0, "lode: the shade spoke of the shortest walk (%s)", g.shade.tip);
  in_room("lode6", "3jwwwwwcw");
  CHECK(game_said(&g, "shade: 3j 5w walks that in 4 keys, not 7."), "lode: a slow walk to the first lock went unremarked");
  in_room("lode3", "/shaft<CR>n");
  CHECK(game_said(&g, "shade: 4G * walks that in 3 keys, not 8."), "lode: the shade does not know * from a twin");
  in_room("lode3", "3jfu*");
  CHECK(g.scr == world_find(&g.w, "lode3"), "lode: * from the middle sump found the door, not the last sump");
  feed("2#");
  CHECK(g.scr == world_find(&g.w, "lode5"), "lode: 2# from the last sump did not reach the door");
  in_room("lode7", "/vein<CR>dw");
  CHECK(g.hearts == START_HEARTS && cells_of(KD_BOSS) == 44 && game_said(&g, "gives only to the lodestone"), "lode: a vein cut by hand was not turned away for want of the lodestone (%d hearts, %d letters)", g.hearts, cells_of(KD_BOSS));
  // turned back to the step the hero came from: but not when the stroke took that step out of the text
  in_room("lode3", "jjoabc<Esc>jjjddoqqqqqqqqqqqqqqqqqq<Esc>:%sort!<CR>");
  CHECK(game_said(&g, "answers only to its name") && g.vi.cur.c <= g.vi.buf.row[g.vi.cur.r].len, "lode: a hero turned back from a called door stands past the end of row %d, at %d of %d", g.vi.cur.r, g.vi.cur.c, g.vi.buf.row[g.vi.cur.r].len);
}

// how a letter of the room is drawn: the first cell that shows it, from the map pane down
static const Px *drawn(const Screen *s, int ch) {
  for (int r = 3; r < SCR_H - 1; r++)
    for (int c = 1; c < SCR_W - 1; c++)
      if (s->px[r][c].ch == ch) return &s->px[r][c];
  return NULL;
}

static bool on_bar(const Screen *s, const char *t) {
  char row[SCR_W + 1];
  for (int c = 0; c < SCR_W; c++) row[c] = s->px[SCR_H - 1][c].ch < 128 ? (char)s->px[SCR_H - 1][c].ch : '?';
  row[SCR_W] = 0;
  return strstr(row, t) != NULL;
}

// the gloam: night rooms, where only a stroke made over a selection cuts a foe
static void test_gloam(void) {
  static Screen scr;
  int gloam1 = world_find(&g.w, "gloam1");
  static const char *const dark[] = {"3Gx", "3GD", "3Gdw", "3Gdd", "3G3x", "3Gde", "3Gdiw"};
  for (unsigned i = 0; i < sizeof dark / sizeof *dark; i++) { // every unlit cut is turned away whole
    in_room("gloam1", dark[i]);
    CHECK(room_foes(&g) == 1 && g.th[1].hp == 4 && game_said(&g, "finds no murk") && vi_idle(&g.vi) && g.vi.dot.n == 0 && g.vi.buf.row[2].len == 40,
          "gloam: %s cut the murk in the dark (%d left)", dark[i], g.th[1].hp);
  }
  in_room("gloam1", "3Gved");
  CHECK(room_foes(&g) == 0 && game_said(&g, "a door grinds open") && g.hearts == START_HEARTS, "gloam: ved did not cut the murk");
  feed("u");
  CHECK(room_foes(&g) == 1, "gloam: u did not bring the murk back");
  feed("<C-r>");
  CHECK(room_foes(&g) == 0, "gloam: ^R did not cut it again");
  in_room("gloam1", "3GVd");
  CHECK(room_foes(&g) == 0, "gloam: Vd did not cut the murk");
  in_room("gloam6", "4k^vedj.");
  CHECK(room_foes(&g) == 1, "gloam: a dot after a lit stroke is lit too (%d moths left)", room_foes(&g));
  in_room("gloam6", "4k^vedjx");
  CHECK(room_foes(&g) == 2 && game_said(&g, "finds no moth"), "gloam: x after a lit stroke is not lit");

  // nothing is landed on while the light is out: the chest waits until it closes
  in_room("gloam1", "vw");
  CHECK(g.vi.vis == 'v' && !g.chest_taken[gloam1] && g.state == ST_PLAY, "gloam: a light walked onto the chest and took it");
  feed("<Esc>");
  CHECK(g.chest_taken[gloam1] && g.state == ST_CARD, "gloam: esc on the chest did not take it");

  // the picture: a foe in the dark is a blue shape, lit it is reversed. the bar says the mode
  in_room("gloam1", "3G");
  game_draw(&g, &scr);
  const Px *m = drawn(&scr, 'u');
  CHECK(m && m->fg == C_BLUE && !(m->attr & A_REV) && on_bar(&scr, " NORMAL "), "gloam: the murk in the dark is not drawn dark");
  feed("ve");
  game_draw(&g, &scr);
  m = drawn(&scr, 'u');
  CHECK(m && (m->attr & A_REV) && on_bar(&scr, " VISUAL "), "gloam: the lit murk is not drawn lit");
  feed("<Esc>V");
  game_draw(&g, &scr);
  CHECK(on_bar(&scr, " VISUAL LINE "), "gloam: V does not say so on the bar");
  // the light on bare ground is a white bar. the void is a blue block, and the light must never be taken for it
  int bar = 0, blue = 0;
  for (int r = 3; r < 10; r++)
    for (int c = 1; c < SCR_W - 1; c++)
      if (scr.px[r][c].ch == G_DOT && (scr.px[r][c].attr & A_REV)) bar++, blue += scr.px[r][c].fg != C_WHITE;
  CHECK(bar && !blue, "gloam: of %d cells of lit ground %d are not white, and a blue one is the void's look", bar, blue);
  feed("<Esc><C-v>");
  game_draw(&g, &scr);
  CHECK(on_bar(&scr, " VISUAL BLOCK ") && g.vi.vis == K_CTRL_V, "gloam: ^V does not say so on the bar");
  feed(".");
  CHECK(!game_said(&g, "has not learned it") && g.vi.vis == K_CTRL_V, "gloam: . with a selection open did not just beep, as vim's does");
  feed("<Esc>vr<CR>");
  CHECK(game_said(&g, "has not learned it") && g.vi.vis == 'v', "gloam: r and enter over v did not say it is not here");
  feed("<Esc>");
  in_room("gloam1", "3Gx");
  feed("K");
  CHECK(game_said(&g, "v lights from where you stand"), "gloam: K on a foe in the dark does not say how to light it");
  // a beast laid as one word over and over is called by the word, and grows back spelling it
  in_room("gloam2", "4kx");
  CHECK(game_said(&g, "finds no gloom in the dark"), "gloam: the shadow is not called gloom");
  in_room("gloam7", "3kvd");
  char coil[BUF_COLS + 1] = "";
  for (int c = 0; c < g.vi.buf.row[2].len; c++) coil[c] = (char)g.vi.buf.row[2].c[c].ch, coil[c + 1] = 0;
  CHECK(game_said(&g, "the dusk is cut to 23") && !strcmp(coil, "  duskduskduskduskduskdusk"), "gloam: the long coil cut by a letter did not grow back as it was: %s", coil);
}

// names a colour, as a whole word
static bool names_colour(const char *t) {
  static const char *const words[] = {"red", "green", "yellow", "purple", "blue", "cyan", "magenta", "orange", "white", "colour", "color"};
  for (unsigned i = 0; i < sizeof words / sizeof *words; i++) {
    size_t n = strlen(words[i]);
    for (const char *p = t; (p = strstr(p, words[i])); p += n)
      if ((p == t || !isalpha((unsigned char)p[-1])) && !isalpha((unsigned char)p[n])) return true;
  }
  return false;
}

// the door, the chest: the first cell of the room's rows drawn as ch, the walls' columns too
static const Px *in_pane(const Screen *s, int ch) {
  for (int r = 3; r < 10; r++)
    for (int c = 0; c < SCR_W; c++)
      if (s->px[r][c].ch == ch) return &s->px[r][c];
  return NULL;
}

// the one cell that says the hero stands there
static const Px *hero(const Screen *s) {
  for (int r = 0; r < SCR_H; r++)
    for (int c = 0; c < SCR_W; c++)
      if (s->px[r][c].attr & A_YOU) return &s->px[r][c];
  return NULL;
}

// a screen with no colour (a vt320, NO_COLOR) is told everything a second time, in marks: what hurts is hot,
// what is open, lit or there to take is on, and one cell says the hero stands there. and no room may tell
// such a screen about a colour
static void test_marks(void) {
  static Screen scr;
  in_room("field", "");
  game_draw(&g, &scr);
  const Px *m = in_pane(&scr, 'r');
  CHECK(m && (m->attr & A_HOT), "marks: a rat is not marked as a thing that hurts");
  m = in_pane(&scr, '>');
  CHECK(m && m->fg == C_YELLOW && !(m->attr & A_ON), "marks: a sealed door is marked open");
  int you = 0;
  for (int r = 0; r < SCR_H; r++)
    for (int c = 0; c < SCR_W; c++) you += (scr.px[r][c].attr & A_YOU) != 0;
  CHECK(you == 1, "marks: %d cells say the hero stands there, not 1", you);
  CHECK(game_said(&g, "red things bite"), "marks: the field does not say its own words where there is colour");
  game_mono(true);
  in_room("field", "");
  CHECK(game_said(&g, "highlighted things bite") && !game_said(&g, "red"), "marks: the field names a colour to a screen that has none");
  // the first marked thing a player meets is the hay, and it is harmless: the room says what the mark is
  in_room("hut", "");
  CHECK(game_said(&g, "highlighted is a foe") && game_said(&g, "the hay cannot hurt you") && !game_said(&g, "red"), "marks: the hut does not say what its one mark means");
  // and where the lantern is found, what the light does to a foe: both marks at once is not a thing to guess
  in_room("gloam1", "");
  CHECK(game_said(&g, "a foe your light falls on is underlined"), "marks: the first dark room does not say how a lit foe is marked");
  game_mono(false);
  in_room("gloam1", "");
  CHECK(!game_said(&g, "underlined"), "marks: the first dark room speaks of marks to a screen that has colour");
  in_room("hut", "");
  CHECK(game_said(&g, "red is a foe") && game_said(&g, "the hay cannot hurt you"), "marks: the hut does not say what its one colour means");

  in_room("hut", "");
  game_draw(&g, &scr);
  m = in_pane(&scr, '>');
  CHECK(m && m->fg == C_GREEN && (m->attr & A_ON), "marks: an open door is not marked open");
  m = in_pane(&scr, '[');
  CHECK(m && (m->attr & A_ON) && !(m->attr & A_HOT), "marks: the chest is not marked as a thing to take");
  m = in_pane(&scr, 'y');
  CHECK(m && (m->attr & A_HOT), "marks: the hay is not marked as a thing to cut");
  // what the hero stands on is handed over too: a screen whose cursor is the hero draws it beneath the cursor
  CHECK(scr.under.ch == G_DOT && !(scr.under.attr & (A_HOT | A_ON | A_REV | A_YOU)), "marks: bare ground under the hero is handed over as '%c' with marks %d", scr.under.ch, scr.under.attr);
  feed("w");
  game_draw(&g, &scr);
  CHECK(scr.under.ch == 'h' && (scr.under.attr & A_HOT) && !(scr.under.attr & A_YOU), "marks: the hero is on the hay, and what is under it is handed over as '%c' with marks %d", scr.under.ch, scr.under.attr);

  // the gloam: a foe in the dark keeps its mark, and the light adds reverse to it. a frontend with no colour
  // reads the two together as a foe in the light: still in reverse, and underlined
  in_room("gloam1", "3G");
  game_draw(&g, &scr);
  m = drawn(&scr, 'u');
  CHECK(m && (m->attr & A_HOT) && !(m->attr & A_REV), "marks: a foe in the dark lost its mark");
  feed("ve");
  game_draw(&g, &scr);
  m = drawn(&scr, 'u');
  CHECK(m && (m->attr & A_HOT) && (m->attr & A_REV), "marks: a lit foe is not hot and lit both");
  CHECK(scr.under.attr & A_REV, "marks: the hero stands in the light, and what is under it is handed over unlit");

  // in the light the hero is the one cell that is not lit: bold and underlined, never in reverse. all the light
  // falls on is a block of its own colour, and a white block among them cannot be told from lit text or ground
  const Px *me = hero(&scr);
  CHECK(me && !(me->attr & A_REV) && (me->attr & A_UNDER), "marks: on the lit murk the hero is in reverse, as all that is lit is");
  feed("<Esc>");
  game_draw(&g, &scr);
  me = hero(&scr);
  CHECK(me && (me->attr & A_REV), "marks: out of the light the hero is not a block again");
  feed("wV"); // onto the words beside the murk: plain text, white as the hero is
  game_draw(&g, &scr);
  me = hero(&scr);
  m = drawn(&scr, 's'); // the s of sun, in the same lit row
  CHECK(me && me->ch == 't' && m && (m->attr & A_REV) && m->fg == me->fg && !(me->attr & A_REV), "marks: under V the hero on a lit word is a white block among white blocks");
  feed("<Esc>0v"); // bare ground, and a light of one cell
  game_draw(&g, &scr);
  me = hero(&scr);
  CHECK(me && me->ch == '@' && !(me->attr & A_REV) && (scr.under.attr & A_REV), "marks: on lit bare ground the hero is a white block, as the light there is");
  feed("<Esc>");

  // a key poured out as text is drawn as vim draws it, ^[ as a [ in reverse. the hero on it is that glyph too.
  // a reel kept and then poured ends on the esc that closed its writing
  in_room("hut", "qaix<Esc>q\"ap");
  game_draw(&g, &scr);
  me = hero(&scr);
  CHECK(scr.under.ch == '[' && (scr.under.attr & A_REV) && me && me->ch == '[', "marks: on a poured ^[ the hero is drawn as '%c' (%d), over a '%c'", me ? me->ch : '?', me ? me->ch : 0, scr.under.ch);
  check_screen(&scr);

  for (int i = 0; i < g.w.n; i++) {
    const ScrDef *d = &g.w.scr[i];
    CHECK(!names_colour(d->say) || d->mono[0], "marks: %s says a colour and has no mono line for a screen with none", d->name);
    CHECK(!names_colour(d->mono), "marks: the mono line of %s names a colour", d->name);
    CHECK(!names_colour(d->hint), "marks: the hint of %s names a colour, and a hint has no mono line: say what the thing does", d->name);
  }
  for (int i = 0; i < g.w.nwaves; i++) CHECK(!names_colour(g.w.wave[i].say), "marks: a wave says a colour: \"%s\"", g.w.wave[i].say);
}

static void test_pass(void) {
  static Screen scr;
  static Game woke;
  static char save[SAVE_MAX];
  int pass1 = world_find(&g.w, "pass1"), pass2 = world_find(&g.w, "pass2"), pass5 = world_find(&g.w, "pass5"), pass6 = world_find(&g.w, "pass6");
  int pass7 = world_find(&g.w, "pass7"), pass8 = world_find(&g.w, "pass8"), lode8 = world_find(&g.w, "lode8");
  in_room("pass1", "");
  g.items &= ~(1u << IT_CHALK);
  g.vi.keys = item_keys(g.items);
  feed("m");
  CHECK(game_said(&g, "you need the chalk"), "pass: m without the chalk");
  feed("<Esc>`");
  CHECK(game_said(&g, "you need the chalk"), "pass: ` without the chalk");

  // a beacon is cold to every way of coming but a mark
  static const char *const cold[] = {"2k$", "2k$3G", "/Y<CR>", "/Y<CR>n", "2kfY", "2kjk$", "2k$gg3G", "2k$3G*"};
  for (size_t i = 0; i < sizeof cold / sizeof *cold; i++) {
    in_room("pass2", cold[i]);
    CHECK(g.scr == pass2 && buf_at(&g.vi.buf, g.vi.cur)->kind == KD_BEACON, "pass: %s does not end on a beacon", cold[i]);
    CHECK(room_lamps(&g, true) == 0 && room_lamps(&g, false) == 2, "pass: %s lit a beacon", cold[i]);
  }
  in_room("pass1", "2k$<CR>b");
  CHECK(game_said(&g, "a cold beacon") && room_lamps(&g, false) == 1, "pass: a beacon walked onto says nothing");
  feed("gg");
  CHECK(g.scr == pass1 && game_said(&g, "a beacon here is still dark"), "pass: the way up was open before the beacon burned");
  feed("7Gma");
  CHECK(game_said(&g, "a is chalked here") && room_lamps(&g, true) == 0, "pass: chalking a beacon");
  feed("k");
  game_draw(&g, &scr);
  int dim = 0, lit = 0;
  for (int r = 0; r < SCR_H; r++)
    for (int c = 0; c < SCR_W; c++) dim += scr.px[r][c].ch == 'Y' && scr.px[r][c].fg == C_YELLOW && !(scr.px[r][c].attr & A_BOLD);
  CHECK(dim == 1, "pass: a cold beacon is not drawn as a plain yellow Y");
  feed("'a");
  CHECK(room_lamps(&g, true) == 1 && game_said(&g, "every beacon here burns") && game_said(&g, "a door grinds open"), "pass: 'a to the head of the beacon's row did not light it");
  feed("k");
  game_draw(&g, &scr);
  for (int r = 0; r < SCR_H; r++)
    for (int c = 0; c < SCR_W; c++) lit += scr.px[r][c].ch == '*' && scr.px[r][c].fg == C_YELLOW && (scr.px[r][c].attr & A_BOLD);
  CHECK(lit == 1, "pass: a lit beacon is not drawn as a bold yellow *");
  feed("gg");
  CHECK(g.scr == pass2 && g.shade.told == 0, "pass: the way up did not open");
  feed("kj");
  CHECK(g.scr == pass1 && room_lamps(&g, true) == 1 && room_lamps(&g, false) == 0, "pass: a beacon lit for good is cold on the way back");
  in_room("pass1", "2k$<CR>bma`a");
  CHECK(room_lamps(&g, true) == 1, "pass: `a from the beacon's own step did not light it");
  in_room("pass5", "2jG''");
  CHECK(room_lamps(&g, true) == 1 && g.vi.cur.r == 2, "pass: '' back to the near beacon did not light it");
  feed("``");
  CHECK(room_lamps(&g, true) == 2 && g.vi.cur.r == 7 && game_said(&g, "every beacon here burns"), "pass: `` out again did not light the far one");

  // it burns only so long, until all burn at once. then they stay lit
  in_room("pass2", "2k$mb3Gma`bhh");
  CHECK(room_lamps(&g, true) == 0 && game_said(&g, "a beacon dies down"), "pass: a beacon outlasted its two keys");
  feed("`a`b");
  CHECK(room_lamps(&g, true) == 2 && g.opened[pass2], "pass: two beacons lit two keys apart do not both burn");
  feed("hlhl");
  CHECK(room_lamps(&g, true) == 2, "pass: beacons that all burn went out");
  // a beacon cut away is a dark one, and u brings it and its letter back
  in_room("pass2", "2k$mb3Gmadd");
  CHECK(game_said(&g, "you cut a beacon out of the world"), "pass: a beacon was cut away without a word");
  feed("`b");
  CHECK(room_lamps(&g, true) == 1 && room_lamps(&g, false) == 1 && !g.opened[pass2], "pass: cutting a beacon away lit the room");
  feed("gg");
  CHECK(g.scr == pass2, "pass: the door opened to a room with a beacon cut away");
  feed("u`b`a");
  CHECK(room_lamps(&g, true) == 2 && g.opened[pass2], "pass: u did not bring the beacon and its letter back");
  // what lies in a beacon room is held until they burn
  in_room("pass5", "5jw");
  CHECK(!g.picked[pass5] && game_said(&g, "held fast"), "pass: the sigil came free in the dark");
  in_room("pass5", "2jG''``2kw");
  CHECK(g.picked[pass5] && g.sigils[g.w.scr[pass5].zid] == 1, "pass: the sigil stayed held with both beacons lit");

  // small letters are rubbed out by leaving a room. big ones last, and fly from room to room
  in_room("pass7", "GmAmz");
  CHECK(game_said(&g, "z is chalked here") && g.warp[0].scr == pass7 && g.warp[0].r == 4 && g.warp[0].c == 12, "pass: mA is not kept (room %d)", g.warp[0].scr);
  CHECK(game_save(&g, save, sizeof save) && strstr(save, "mark A pass7 4 12\n"), "pass: a save forgets the big letters");
  game_init(&woke);
  CHECK(game_load(&woke, save) && woke.warp[0].scr == pass7 && woke.warp[0].r == 4 && woke.warp[0].c == 12 && woke.warp[1].scr < 0, "pass: a save does not bring the big letters back");
  int home = g.resp_scr;
  feed("2k$");
  CHECK(g.scr == pass6, "pass: the west horn's door");
  feed("'B");
  CHECK(g.scr == pass6 && game_said(&g, "no spot is marked B yet"), "pass: a big letter never chalked");
  feed("d`A");
  CHECK(g.scr == pass6 && game_said(&g, "a cut cannot reach into another room") && vi_idle(&g.vi), "pass: d`A across rooms");
  feed(":marks<CR>");
  CHECK(game_said(&g, "A the west horn"), "pass: :marks does not list the big letters");
  long tick = g.tick;
  feed("`A");
  CHECK(g.scr == pass7 && g.vi.cur.r == 4 && g.vi.cur.c == 12 && g.tick == tick + 2, "pass: `A did not fly to the west horn in two keys");
  CHECK(room_lamps(&g, true) == 1 && game_said(&g, "its twin in the east horn is dark") && g.resp_scr == home, "pass: flying in on a big letter did not light the beacon there");
  feed("'z");
  CHECK(game_said(&g, "no spot here is marked z") && game_said(&g, "a beacon dies down") && room_lamps(&g, true) == 0, "pass: a small letter outlived leaving its room, or a lone twin its two keys");
  feed(":e!<CR>");
  CHECK(g.scr == pass7 && buf_at(&g.vi.buf, g.vi.cur)->kind == KD_DOOR, "pass: :e! after flying in does not stand the hero at a door");
  feed("2j$$GmB`Bh`A");
  CHECK(g.scr == pass7 && room_lamps(&g, true) == 1 && !g.opened[pass7] && game_said(&g, "its twin in the east horn is dark"), "pass: three keys between the twins was fast enough");
  feed("gg");
  CHECK(g.scr == pass7 && game_said(&g, "sealed"), "pass: the way north opened to one beacon");
  feed("'B'A");
  CHECK(g.scr == pass7 && g.opened[pass7] && g.opened[pass8] && game_said(&g, "the two fires answer each other") && game_said(&g, "a door grinds open"), "pass: the twins lit two keys apart did not answer each other");
  in_room("pass7", "GmA2k$$GmB`A`B");
  CHECK(g.scr == pass8 && g.opened[pass7] && game_said(&g, "far off, in the west horn, a door grinds open"), "pass: the twins lit the other way round");
  feed("`A");
  CHECK(g.scr == pass7 && room_lamps(&g, true) == 1 && room_lamps(&g, false) == 0, "pass: a twin lit for good is cold on the way back");
  // out of the dungeon and back in by a letter: death then wakes the hero at a door of the room flown to
  in_room("lode8", "mQG<CR>$");
  CHECK(g.scr == pass1, "pass: the stair up from the lode");
  feed("`Q");
  CHECK(g.scr == lode8 && g.vi.cur.r == 0 && g.vi.cur.c == 0 && g.resp_scr == lode8 && g.w.scr[lode8].door[g.resp_door].used, "pass: `Q back down into the lode (room %d, door %d)", g.scr, g.resp_door);

  // the beast: d`a from its head to the letter chalked by its tail
  in_room("pass9", "2k2wma3Gd`a");
  CHECK(room_foes(&g) == 0 && g.hearts == START_HEARTS && game_said(&g, "a door grinds open") && g.shade.told == 0, "pass: d`a did not fell the beast whole (%d left, %d hearts)", room_foes(&g), g.hearts);
  in_room("pass9", "2k2wma3Gd'a");
  CHECK(g.hearts == START_HEARTS - 1 && game_said(&g, "no foe of yours"), "pass: d'a took whole rows and the pilgrim on one went unharmed");

  // flown from a room that is watched into one whose things have fewer letters: the room flown to is the one that stands
  in_room("gloam4", "mA");
  int ring = g.scr, hollow = world_find(&g.w, "gloam5");
  room_enter(&g, hollow, 4);
  feed("`A");
  char row[ROOM_W + 1] = "";
  for (int c = 0; c < g.vi.buf.row[1].len && c < ROOM_W; c++) row[c] = (char)g.vi.buf.row[1].c[c].ch;
  CHECK(g.scr == ring && strstr(row, "(wisp wisp wisp wisp)") && cells_of(KD_FRIEND) == 0 && g.hearts == START_HEARTS && !game_said(&g, "in the dark"),
        "pass: `A out of the far hollow left its rows standing in the ring of stones (%s)", row);
}

static void test_fuzz(int rounds) {
  static const char keys[] = "hjklhjklwbeWBExX0123456789:K\r\x1b\x7f qze!$%~[dddDfftT;,gG{}^0or>~"
                             "iaIAoOcCsSyYpPuu..JJr~\"\"abiw()[]{}<>'`\x12\x12\x1b\x1b\x1b\x1b"
                             "//??nnNN**##\\+=\r\r" "mmmm''``" "vvVVoggv" "\x16\x16OOIA" "HML|_-" "RRr\x7f\x7f" "qqa@@a\n" "\x01\x01\x18\x18g?g?" "\\\\()|1{}" "[(])[[]][]";
  // whole strokes, as a hand types them: single keys thrown at random almost never spell a line after :, a reel
  // and its playing, a mark and the flight to it, or a thing taken whole. each is fed a key at a time, like the rest
  static const char *const words[] = {
    ":s/a/b/g\r", ":%s/e//g\r", ":g/a/d\r", ":g/r/norm x\r", ":%norm Ax\r", ":g/a/norm dw\r", ":1,3m$\r", ":2t.\r", ":sort\r", ":%sort!\r",
    ":d\r", ":2,4d\r", ":>\r", ":e!\r", ":g/a/s/a/b/\r", ":'a,'bd\r", ":3\r", ":$\r", ":g/e/norm `A\r", ":norm @a\r", ":g/a/norm @a\r", "&", "g&", "@:",
    "qaxjq", "@a", "@@", "qbdwq3@b", "qa`Aq", "qc:s/a/b/\rq@c", "ma", "`a", "'a", "mA", "`A", "'A", "mB", "`B", "d`a", "y'a", "d`A", "``", "''",
    "\"ayy", "\"ap", "\"Ayw", "\"aP", "yyp", "yiwP", "\"_dd", "vi(d", "va(d", "viwd", "vipd", "Vjd", "\x16jld", "\x16jIab\x1b", "\x16j$Ax\x1b", "vjy", "gv",
    "vo", "v/a\rd", "v`Ad", "ciwab\x1b", "cwx\x1b", "dap", "dip", "di\"", "da[", "yi{", "ci(x\x1b", "/a\r", "?e\r", "/\r", "d/a\r", "dn", "gn", "dgn",
    "cgnx\x1b", "3w", "5j", "2dd", "d2w", "10l", "dG", "dgg", "d}", "d{", "d%", "y$", "d0", "d^", "ixyz\x1b", "ohello\x1b", "Ox\x1b", "A!\x1b", "I#\x1b",
    "Rabc\x1b", "r ", "rx", "g~w", "gUiw", "guu", ">>", "<<", "3J", "gJ", "U", "3.", "5\x01", "fa;", "tb,", "dfa", "ct x\x1b", "[(", "])", "[[", "]]",
    "i\x12" "a\x1b", "i\x16" "065\x1b", "\x0f", "\x09", "gi", "g;", "2k$", "3k^", "G$", "gg0",
    // a row changed, then time for what lives in it to walk out of it, then the row or the change taken back
    "xjjjjU", "xkkkkU", "r jjjlllU", "xjjjju", "xkkkllu", "xjjjUU", "xkkkUu", "ix\x1bjjjjU", "xjjj\x12",
    // more than one change taken back by one key, and a row changed, then rows above it joined or cut, then U
    "xjjjxkkk2u", "xjxjx3u", "2u", "3\x12", "xjj2u\x12", "$xkkJU", "xkJU", "xkkJjU", "$xk:d\rU", "xjjxkkJ2u", "quuq@a", ":norm uu\r"};
  static Screen s;
  static Game begun;
  static Buf held;
  int tips = 0;
  const char *word = NULL;
  game_init(&g);
  for (int i = 0; i < rounds; i++) {
    if (g.state == ST_QUIT || rng() % 5000 == 0) {
      game_init(&g);
      if (rng() % 2) g.items = ~0u;
    }
    if (!(word && *word) && g.state == ST_PLAY && rng() % 12 == 0) word = words[rng() % (sizeof words / sizeof *words)];
    int k = word && *word ? (unsigned char)*word++ : rng() % 40 == 0 ? (int)(rng() % 300) : keys[rng() % (sizeof keys - 1)];
    if (g.state != ST_PLAY && rng() % 2) k = K_ENTER, word = NULL;
    if (g.state == ST_PLAY && rng() % 3000 == 0) {
      int to = (int)(rng() % (uint32_t)g.w.n); // drawn one at a time: which of two arguments is worked out first is the compiler's choice
      int door = (int)(rng() % 3);
      for (int d = 1; !g.w.scr[to].door[door].used && d <= MAX_DOOR; d++) // by a door the room has: one it has not sets the hero down in a corner, on whatever lies there
        if (g.w.scr[to].door[d].used) door = d;
      room_enter(&g, to, door);
    }
    if (g.scr >= 0 && g.shade.keys == 0) begun = g; // a stretch begins here
    int told = g.shade.told, burned = 0, burns = 0, scr = g.scr, steps = g.steps, wave = g.wave;
    for (int t = 1; t <= g.nth; t++) burned += g.th[t].kind == KD_BEACON && g.th[t].wound;
    bool arena = g.state == ST_PLAY && g.scr >= 0 && g.w.scr[g.scr].arena && g.vi.buf.n == ROOM_H;
    if (arena) held = g.vi.buf;
    int friends = g.state == ST_PLAY ? cells_of(KD_FRIEND) : 0, had[MAX_THING];
    for (int t = 0; t < MAX_THING; t++) had[t] = g.th[t].hp;
    game_key(&g, k);
    if (g.state == ST_PLAY && g.scr == scr && g.wave == wave && g.steps > 0 && !g.rewound) { // what no key may do, whatever the key
      int fell = 0, stand = 0;
      for (int t = 1; t <= g.nth; t++) fell += g.th[t].kind == KD_BOSS && had[t] && !g.th[t].hp, stand += g.th[t].kind == KD_BOSS && g.th[t].hp;
      if ((fell && stand) || cells_of(KD_FRIEND) < friends) {
        CHECK(false, "fuzz: round %d key %d in %s: %d parts of a boss fell and %d stand, friends %d of %d letters", i, k, g.w.scr[g.scr].name, fell, stand, cells_of(KD_FRIEND), friends);
        return;
      }
    }
    if (arena && g.state == ST_PLAY && g.scr == scr && g.steps == steps + 1 && g.wave == wave && !g.rewound && !void_held(&held)) {
      CHECK(false, "fuzz: round %d key %d moved the void in %s", i, k, g.w.scr[g.scr].name);
      return;
    }
    for (int t = 1; t <= g.nth; t++) burns += g.th[t].kind == KD_BEACON && g.th[t].wound;
    if (g.state == ST_PLAY && g.steps > 0 && burns > burned && !vi_marked(&g.vi)) { // steps 0: just come in, to beacons lit for good
      CHECK(false, "fuzz: round %d a beacon in %s lit for a hero who came by no mark", i, g.w.scr[g.scr].name);
      return;
    }
    if (g.shade.told != told) {
      tips++;
      if (!tip_true(&begun)) return;
    }
    if (g.state == ST_PLAY) {
      const Buf *b = &g.vi.buf;
      Pos p = g.vi.cur;
      bool inside = p.r >= 0 && p.r < b->n && p.c >= 0 && p.c <= b->row[p.r].len;
      Pos a = g.vi.vis_at; // and where a light began, while it is lit
      if (g.vi.vis && !(a.r >= 0 && a.r < b->n && a.c >= 0 && a.c <= b->row[a.r].len)) inside = false;
      if (!inside || g.hearts > g.max_hearts || g.hearts < 1 || b->n < 1 || b->n > BUF_ROWS) {
        CHECK(false, "fuzz: round %d cursor %d,%d rows %d hearts %d/%d", i, p.r, p.c, b->n, g.hearts, g.max_hearts);
        return;
      }
      // with nothing lit and nothing being written or typed, the hero has landed: never left in the void, nor on a chest or
      // a heart, which are taken by landing on them (a sigil may be held fast, and stood on)
      const Cell *on = buf_at(b, p);
      bool ground = false; // a hero who has cut away all but the void has nowhere else to be
      for (int r = 0; r < b->n && !ground; r++) {
        ground = !b->row[r].len;
        for (int c = 0; c < b->row[r].len && !ground; c++) {
          int kind = b->row[r].c[c].kind;
          ground = kind != KD_VOID && kind != KD_RING && kind != KD_HEART && kind != KD_PICK && kind != KD_CHEST;
        }
      }
      if (g.vi.mode == MODE_NORMAL && !g.vi.vis && g.steps > 0 && on && ground && (on->kind == KD_VOID || on->kind == KD_CHEST || on->kind == KD_HEART)) {
        CHECK(false, "fuzz: round %d key %d in %s the hero rests at %d,%d on a thing of kind %d and has not landed", i, k, g.w.scr[g.scr].name, p.r, p.c, on->kind);
        show();
        return;
      }
      for (int r = 0; r < b->n; r++) // every letter of a thing is a thing of this room's: no text of another room stands here
        for (int c = 0; c < b->row[r].len; c++) {
          const Cell *x = &b->row[r].c[c];
          bool thing = x->kind == KD_FOE || x->kind == KD_WALKER || x->kind == KD_BOSS || x->kind == KD_FRIEND || x->kind == KD_LOCK || x->kind == KD_BEACON || x->kind == KD_RING;
          if (thing && (x->id < 1 || x->id > g.nth || g.th[x->id].kind != x->kind)) {
            CHECK(false, "fuzz: round %d key %d in %s: the letter at %d,%d is of a thing the room does not hold (kind %d, thing %d of %d)", i, k, g.w.scr[g.scr].name, r, c, x->kind, x->id, g.nth);
            return;
          }
        }
      bool whole = !g.w.scr[g.scr].arena || b->n == ROOM_H; // an arena keeps its shape whatever is typed
      for (int r = 0; whole && r < b->n && g.w.scr[g.scr].arena; r++) whole = b->row[r].len == ROOM_W;
      if (!whole) {
        CHECK(false, "fuzz: round %d the arena %s lost its shape", i, g.w.scr[g.scr].name);
        return;
      }
    }
    if (pools_wrong(&g.vi)) {
      CHECK(false, "fuzz: round %d key %d in %s: %s", i, k, g.scr >= 0 ? g.w.scr[g.scr].name : "no room", pools_wrong(&g.vi));
      return;
    }
    // letters are lives, and nothing has more of them than it began with, whatever was typed: u and U bring back what
    // was there, a bottle pours plain text, and no stroke copies a thing into being
    for (int t = 1; g.state == ST_PLAY && g.scr >= 0 && t <= g.nth; t++)
      if (g.th[t].hp > g.th[t].hp0) {
        CHECK(false, "fuzz: round %d key %d in %s: thing %d (%s, kind %d) has %d letters and began with %d", i, k, g.w.scr[g.scr].name, t, g.th[t].name, g.th[t].kind, g.th[t].hp, g.th[t].hp0);
        return;
      }
    // and the count the header shows is the letters on the page, thing by thing
    int drawn[MAX_THING] = {0};
    for (int r = 0; g.state == ST_PLAY && g.scr >= 0 && r < g.vi.buf.n; r++)
      for (int c = 0; c < g.vi.buf.row[r].len; c++) {
        const Cell *x = &g.vi.buf.row[r].c[c];
        if (x->id && x->id <= g.nth && x->kind == g.th[x->id].kind) drawn[x->id]++;
      }
    for (int t = 1; g.state == ST_PLAY && g.scr >= 0 && t <= g.nth; t++)
      if (drawn[t] != g.th[t].hp) {
        CHECK(false, "fuzz: round %d key %d in %s: thing %d (%s, kind %d) counts %d letters and %d are on the page", i, k, g.w.scr[g.scr].name, t, g.th[t].name, g.th[t].kind, g.th[t].hp, drawn[t]);
        return;
      }
    if (i % 64 == 0) {
      game_draw(&g, &s);
      check_screen(&s);
    }
    // wherever the game stands, what it saves loads, and the hero who wakes saves the same thing again: nothing is
    // written that is not read back, and nothing is read that the next save would write otherwise
    if (i % 512 == 0 && g.state == ST_PLAY && g.scr >= 0) {
      static char sv[SAVE_MAX], sv2[SAVE_MAX];
      static Game woke;
      size_t n = game_save(&g, sv, sizeof sv);
      game_init(&woke);
      if (!n || !game_load(&woke, sv)) {
        CHECK(false, "fuzz: round %d in %s: the game's own save did not load", i, g.w.scr[g.scr].name);
        return;
      }
      woke.state = ST_PLAY;
      room_enter(&woke, woke.resp_scr, woke.resp_door);
      if (game_save(&woke, sv2, sizeof sv2) != n || strcmp(sv, sv2)) {
        CHECK(false, "fuzz: round %d in %s: the hero who woke from a save saved another:\n%s---\n%s", i, g.w.scr[g.scr].name, sv, sv2);
        return;
      }
    }
  }
  printf("fuzz: %d keys, the shade spoke %d times\n", rounds, tips);
}

static void show(void) {
  const Buf *b = &g.vi.buf;
  printf("%s  hearts %d/%d  steps %d  flow %d  state %d  foes %d\n", g.w.scr[g.scr].name, g.hearts, g.max_hearts, g.steps, g.flow, g.state, room_foes(&g));
  for (int r = 0; r < b->n; r++) {
    printf("%2d |", r);
    for (int c = 0; c < b->row[r].len; c++) putchar(g.vi.cur.r == r && g.vi.cur.c == c ? '@' : b->row[r].c[c].ch);
    puts("|");
  }
  for (int i = MSG_N - 3; i < MSG_N; i++) printf("   %s\n", g.msg[i].text);
}

// the picture a frontend would get, as plain text
static void picture(void) {
  static Screen s;
  game_draw(&g, &s);
  for (int r = 0; r < SCR_H; r++) {
    for (int c = 0; c < SCR_W; c++) {
      unsigned ch = s.px[r][c].ch;
      if (ch < 128) putchar((int)ch);
      else if (ch < 0x800) printf("%c%c", (int)(0xc0 | ch >> 6), (int)(0x80 | (ch & 63)));
      else printf("%c%c%c", (int)(0xe0 | ch >> 12), (int)(0x80 | (ch >> 6 & 63)), (int)(0x80 | (ch & 63)));
    }
    putchar('\n');
  }
}

static int play(int argc, char **argv) {
  if (argc < 4 || !game_init(&g)) return puts("usage: play [+]SCREEN KEYS [trace|picture]   + holds every item"), 2;
  bool all = argv[2][0] == '+';
  int i = world_find(&g.w, argv[2] + all);
  if (i < 0) return puts("no such screen"), 2;
  g.items = all ? ~0u : kit_of(&g.w.scr[i]);
  g.state = ST_PLAY;
  g.unlocked[i] = (uint8_t)(1u << (g.w.scr[i].solve[0] ? g.w.scr[i].enter : 1));
  room_enter(&g, i, g.w.scr[i].solve[0] ? g.w.scr[i].enter : 1);
  show();
  for (const char *s = argv[3]; *s;) {
    game_key(&g, keys_next(&s));
    if (argc > 4 && !strcmp(argv[4], "trace")) show();
  }
  if (argc > 4 && !strcmp(argv[4], "picture")) picture();
  else show();
  return 0;
}


// play from the title: KEYS, or the embedded replay cut after N keys when KEYS is a number
static int run(int argc, char **argv) {
  if (argc < 3 || !game_init(&g)) return puts("usage: run KEYS|N [trace|picture]"), 2;
  const char *s = argv[2];
  int limit = atoi(s), n = 0;
  if (limit > 0) s = g.w.replay;
  for (int k; (k = keys_next(&s)) && (limit <= 0 || n < limit); n++) {
    game_key(&g, k);
    if (argc > 3 && !strcmp(argv[3], "trace") && g.scr >= 0) show();
  }
  if (argc > 3 && !strcmp(argv[3], "picture")) picture();
  else if (g.scr >= 0) show();
  printf("%d keys played, deaths %d, card %d\n", n, g.deaths, g.state == ST_CARD ? g.card : -1);
  return 0;
}

// ---- the way finder: breadth-first over every key sequence, shortest unhurt way out wins ----
enum { MAX_NODE = 6000000, SEEN = 1 << 22 };
static int *node_parent;
static char *node_key;
static uint64_t *seen;
static const size_t dyn = offsetof(Game, state); // everything after the world is the changing part

static uint64_t state_hash(void) {
  uint64_t h = 1469598103934665603ull;
#define MIX(v) h = (h ^ (uint64_t)(v)) * 1099511628211ull
  const Buf *b = &g.vi.buf;
  for (int r = 0; r < b->n; r++) {
    MIX(b->row[r].len + 1000);
    for (int c = 0; c < b->row[r].len; c++) {
      MIX(b->row[r].c[c].ch);
      MIX(b->row[r].c[c].kind * 256 + b->row[r].c[c].id);
    }
  }
  MIX(g.vi.cur.r); MIX(g.vi.cur.c); MIX(g.vi.want); MIX(g.vi.count); MIX(g.hearts); MIX(g.flow);
  MIX(g.vi.opcount); MIX(g.vi.op); MIX(g.vi.wait); MIX(g.vi.find * 256 + g.vi.find_ch);
  MIX(g.tick - g.last_kill > FLOW_GAP ? 99 : g.tick - g.last_kill);
  MIX(g.opened[g.scr]); MIX(g.items); MIX(g.picked[g.scr]); MIX(g.unlocked[g.scr]); MIX(g.chest_taken[g.scr]);
  for (int i = 1; i <= g.nth; i++) {
    MIX(g.th[i].hp * 2 + g.th[i].wound);
    MIX(g.th[i].charge);
    if (g.th[i].kind == KD_RING && g.th[i].wound && g.w.scr[g.scr].dark) MIX(g.tick - g.th[i].t0);
    MIX(g.th[i].slain);
  }
  // what the hero carries in their head: the mode, the bottles, the last change, how far back u can go
  const Vi *v = &g.vi;
  MIX(v->mode); MIX(v->reg + 9); MIX(v->reg_up); MIX(v->reg_last + 9); MIX(v->ins_cmd); MIX(v->ins_n); MIX(v->rec.n);
  for (int i = 0; i < REG_N; i++)
    if (v->regs[i].rows) {
      MIX(i * 2 + v->regs[i].line);
      for (int k = 0; k < v->regs[i].len; k++) MIX(v->rpool[v->regs[i].off + k]);
    }
  MIX(v->dot.n); MIX(v->dot.count); MIX(v->dot.reg + 9);
  for (int k = 0; k < v->dot.n; k++) MIX(v->dot.key[k]);
  MIX(v->un_at); MIX(v->un_n);
  for (int k = 0; k < v->uused; k++) MIX(v->upool[k]);
#undef MIX
  return h ? h : 1;
}

static bool seen_add(uint64_t h) {
  for (size_t i = h & (SEEN - 1);; i = (i + 1) & (SEEN - 1)) {
    if (seen[i] == h) return false;
    if (!seen[i]) return seen[i] = h, true;
  }
}

static int solve(int argc, char **argv) {
  if (argc < 3 || !game_init(&g)) return puts("usage: solve SCREEN [KEYS] [DEPTH]"), 2;
  int scr = world_find(&g.w, argv[2]);
  if (scr < 0) return puts("no such screen"), 2;
  const ScrDef *d = &g.w.scr[scr];
  const char *alpha = argc > 3 ? argv[3] : "hjklx";
  int depth_max = argc > 4 ? atoi(argv[4]) : 24;
  int enter = d->solve[0] ? d->enter : 1, leave = d->solve[0] ? d->leave : 2;
  g.items = kit_of(d);
  g.state = ST_PLAY;
  for (int z = 0; z < MAX_ZONE; z++) g.sigils[z] = 1;
  g.unlocked[scr] = (uint8_t)(1u << enter);
  room_enter(&g, scr, enter);
  static Game base, parent;
  base = g;
  node_parent = malloc(sizeof *node_parent * MAX_NODE);
  node_key = malloc(MAX_NODE);
  seen = calloc(SEEN, sizeof *seen);
  if (!node_parent || !node_key || !seen) return puts("out of memory"), 2;
  int n = 1, lo = 0, hi = 1;
  node_parent[0] = -1;
  for (int depth = 1; depth <= depth_max; depth++) {
    memset(seen, 0, sizeof *seen * SEEN);
    int level = 0;
    for (int p = lo; p < hi; p++) {
      char path[96];
      int len = 0;
      for (int q = p; node_parent[q] >= 0; q = node_parent[q]) path[len++] = node_key[q];
      memcpy((char *)&g + dyn, (char *)&base + dyn, sizeof g - dyn);
      while (len--) {
        game_key(&g, (unsigned char)path[len]);
        if (g.state == ST_CARD) game_key(&g, K_ENTER);
      }
      memcpy((char *)&parent + dyn, (char *)&g + dyn, sizeof g - dyn);
      for (const char *k = alpha; *k; k++) {
        memcpy((char *)&g + dyn, (char *)&parent + dyn, sizeof g - dyn);
        game_key(&g, (unsigned char)*k);
        bool card = g.state == ST_CARD && g.card != CARD_DEAD;
        bool won = leave ? g.scr == d->door[leave].to_scr && g.scr != scr : card && g.heart_taken[scr];
        won = won && (d->chest < 0 || g.chest_taken[scr]) && (!d->pick || g.picked[scr]);
        if (leave && g.scr != scr && !won) continue; // out by a door, but not done here
        if (card) game_key(&g, K_ENTER);
        if (g.hearts < START_HEARTS || g.state != ST_PLAY || (g.scr != scr && !won)) continue;
        if (!won && (level >= SEEN / 2 || !seen_add(state_hash()))) continue;
        if (n >= MAX_NODE) return printf("gave up at depth %d: too many states\n", depth), 1;
        node_parent[n] = p;
        node_key[n] = *k;
        if (won) {
          char out[96];
          int o = 0;
          for (int q = n; node_parent[q] >= 0; q = node_parent[q]) out[o++] = node_key[q];
          printf("%s: %d keys  ", d->name, depth);
          while (o--) putchar(out[o]);
          putchar('\n');
          return 0;
        }
        n++;
        level++;
      }
    }
    lo = hi;
    hi = n;
    fprintf(stderr, "depth %d: %d states\n", depth, level);
    if (lo == hi) break;
  }
  return printf("%s: no unhurt way out within %d keys\n", d->name, depth_max), 1;
}

// ---- the beam: for rooms too alive for the full search. keeps the WIDTH most promising lines at each
// depth, so what it finds is a way, not the shortest way. it never holds one key four times running ----
typedef struct {
  int score;
  char path[96];
} Lead;

static int lead_cmp(const void *a, const void *b) { return ((const Lead *)a)->score - ((const Lead *)b)->score; }

// how far this state is from done: what is still owed, then the walk to the nearest of it
static int promise(const ScrDef *d, int scr, int leave) {
  const Buf *b = &g.vi.buf;
  Pos me = g.vi.cur;
  bool chest = d->chest >= 0 && !g.chest_taken[scr], pick = d->pick && !g.picked[scr];
  bool fight = room_foes(&g) && (!leave || room_sealed(&g, leave));
  int near = 200;
  for (int r = 0; r < b->n; r++)
    for (int c = 0; c < b->row[r].len; c++) {
      const Cell *x = &b->row[r].c[c];
      bool foe = x->kind == KD_FOE || x->kind == KD_WALKER || x->kind == KD_BOSS || x->kind == KD_SPIT || x->kind == KD_GROW;
      bool goal = fight ? foe
                : chest ? x->kind == KD_CHEST
                : pick ? x->kind == KD_PICK
                : leave ? x->kind == KD_DOOR && x->id == leave : x->kind == KD_HEART;
      if (!goal) continue;
      int far = abs(r - me.r) * 3 + abs(c - me.c);
      if (far < near) near = far;
    }
  return (fight ? room_foes(&g) * 1000 : 0) + chest * 600 + pick * 600 + near;
}

static int beam(int argc, char **argv) {
  if (argc < 4 || !game_init(&g)) return puts("usage: beam SCREEN KEYS [DEPTH] [WIDTH]"), 2;
  int scr = world_find(&g.w, argv[2]);
  if (scr < 0) return puts("no such screen"), 2;
  const ScrDef *d = &g.w.scr[scr];
  const char *alpha = argv[3];
  int depth_max = argc > 4 ? atoi(argv[4]) : 60, width = argc > 5 ? atoi(argv[5]) : 400;
  int enter = d->solve[0] ? d->enter : 1, leave = d->solve[0] ? d->leave : 2;
  int fan = (int)strlen(alpha);
  if (depth_max > 95) depth_max = 95;
  g.items = kit_of(d);
  g.state = ST_PLAY;
  for (int z = 0; z < MAX_ZONE; z++) g.sigils[z] = 1;
  g.unlocked[scr] = (uint8_t)(1u << enter);
  room_enter(&g, scr, enter);
  static Game base, parent;
  base = g;
  Lead *now = calloc((size_t)width, sizeof *now), *next = calloc((size_t)width * (size_t)fan, sizeof *next);
  seen = calloc(SEEN, sizeof *seen);
  if (!now || !next || !seen) return puts("out of memory"), 2;
  int n_now = 1;
  for (int depth = 1; depth <= depth_max; depth++) {
    int n_next = 0;
    memset(seen, 0, sizeof *seen * SEEN);
    for (int p = 0; p < n_now; p++) {
      memcpy((char *)&g + dyn, (char *)&base + dyn, sizeof g - dyn);
      for (int i = 0; i < depth - 1; i++) {
        game_key(&g, (unsigned char)now[p].path[i]);
        if (g.state == ST_CARD) game_key(&g, K_ENTER);
      }
      memcpy((char *)&parent + dyn, (char *)&g + dyn, sizeof g - dyn);
      for (const char *k = alpha; *k; k++) {
        const char *was = now[p].path;
        if (depth > 3 && was[depth - 2] == *k && was[depth - 3] == *k && was[depth - 4] == *k) continue;
        memcpy((char *)&g + dyn, (char *)&parent + dyn, sizeof g - dyn);
        game_key(&g, (unsigned char)*k);
        bool card = g.state == ST_CARD && g.card != CARD_DEAD;
        bool won = leave ? g.scr == d->door[leave].to_scr && g.scr != scr : card && g.heart_taken[scr];
        won = won && (d->chest < 0 || g.chest_taken[scr]) && (!d->pick || g.picked[scr]);
        if (won) {
          printf("%s: %d keys  %.*s%c\n", d->name, depth, depth - 1, was, *k);
          return 0;
        }
        if (g.scr != scr) continue;
        if (card) game_key(&g, K_ENTER);
        if (g.hearts < START_HEARTS || g.state != ST_PLAY || !seen_add(state_hash())) continue;
        Lead *l = &next[n_next++];
        memcpy(l->path, was, (size_t)depth - 1);
        l->path[depth - 1] = *k;
        l->score = promise(d, scr, leave);
      }
    }
    if (!n_next) break;
    qsort(next, (size_t)n_next, sizeof *next, lead_cmp);
    n_now = n_next < width ? n_next : width;
    memcpy(now, next, (size_t)n_now * sizeof *now);
    fprintf(stderr, "depth %d: best %d  %.*s\n", depth, now[0].score, depth, now[0].path);
  }
  return printf("%s: the beam found no unhurt way out within %d keys\n", d->name, depth_max), 1;
}

// random buffers and key sequences inside the grammar the engine claims to know.
// commands are split by spaces, one command per token: vim drops what was typed ahead when a command fails
static const char gen_alpha[] = "ab_c1  .,(x  -  )[]{}ab  ";
static const char gen_quoted[] = "ab \"c\" 'x' <a> (b) \"  ' ";
static const char gen_nested[] = "(a (b) c) ((  )) {x} [(y)] \"a\" <(>) ";
static const char gen_prose[] = "ab c. d! e? (f.) 'g.' \"h.\" x]  ";
static const char gen_numbers[] = "12 0x1f -3 0b10 9 aB- 007 Zx  ";
static const char gen_rxtext[] = "aab ba Ab b_1 a  ";
static const char gen_brtext[] = "a(b) {c} ((x)) \"(\" ')' \\( ;  ";
static const char gen_sorttext[] = "b2 A10 a -3 0x1f B b10 a2 0b1  ";

static void gen_count(int max) {
  if (rng() % 3 == 0) printf("%d", 1 + (int)(rng() % (uint32_t)max));
}

static void gen_char(int ch) {
  if (ch == ' ') printf("<Space>");
  else if (ch == '<') printf("<lt>");
  else putchar(ch);
}

static void gen_move(void) {
  static const char *const moves[] = {"h", "j", "k", "l", "w", "b", "e", "W", "B", "E", "^", "$", "gg", "G", "{", "}", "%", ";", ",",
                                      "w", "e", "b", "$", "j", "k", "}", "{", "G"};
  uint32_t pick = rng() % 40;
  if (pick < 8) { // a find, with its letter
    gen_count(3);
    int ch = gen_alpha[rng() % (sizeof gen_alpha - 1)];
    putchar("ftFT"[rng() % 4]);
    gen_char(ch);
  } else if (pick == 8) {
    putchar('0');
  } else {
    gen_count(pick % 4 == 0 ? 12 : 4);
    fputs(moves[rng() % (sizeof moves / sizeof *moves)], stdout);
  }
}

static void gen_object(void) {
  static const char kinds[] = "wwwWW()b[]{}B<>\"\"''`pp";
  gen_count(3);
  putchar("ia"[rng() % 2]);
  gen_char(kinds[rng() % (sizeof kinds - 1)]);
}

// typed text, closed by <Esc>. <F5> before it: the answer key and the test both drop the text
// when the command before it failed to start insert mode, rather than run it as commands
static void gen_text(void) {
  static const char typed[] = "abxy_ ( ),\""; // no dot: when the command fails on a repeat, vim runs the text as commands, and a dot there repeats itself for ever
  printf("<F5>");
  for (int n = (int)(rng() % 5); n > 0; n--) {
    uint32_t pick = rng() % 14;
    if (pick == 0) printf("<CR>");
    else if (pick < 3) printf("<BS>");
    else gen_char(typed[rng() % (sizeof typed - 1)]);
  }
  printf("<Esc>");
}

static void gen_reg(void) {
  static const char *const regs[] = {"\"a", "\"a", "\"b", "\"A", "\"0", "\"1", "\"2", "\"-", "\"_", "\"\""};
  if (rng() % 5 == 0) fputs(regs[rng() % (sizeof regs / sizeof *regs)], stdout);
}

// a pattern: one or two pieces, out of the signs the rows are made of and the forms the engine reads.
// two pieces now and then make one vim refuses (a** and the like): those cases are set aside by the test
static bool gen_plain_sets; // no [x: a set left open, which the engine leaves out after : (where it ends is not known)

static void gen_pat(void) {
  static const char *const piece[] = {
    "a", "b", "ab", "x", "c1", "_", "1", "a", "b", "ab", ",", "(", ")", "]", "{", "}", "-", "<Space>", "<Space><Space>", "\"", "'", "<lt>a>",
    "\\.", ".", "a*", "b\\+", "x\\=", "_\\?", "*", "^", "$", "^a", "b$", "^<Space>*", "\\<lt>", "\\>", "\\<lt>a", "b\\>",
    "[ab]", "[^ab<Space>]", "[a-c]", "[]x]", "[x", "[_-]", "\\[", "\\s", "\\S", "\\w", "\\W", "\\d", "\\a", "\\l", "\\U", "\\s\\+", "\\w*", "\\/", "\\\\"};
  for (int n = 1 + (int)(rng() % 3 == 0); n > 0; n--) {
    const char *p = piece[rng() % (sizeof piece / sizeof *piece)];
    fputs(gen_plain_sets && !strcmp(p, "[x") ? "[x]" : p, stdout);
  }
}

static bool gen_offs; // and offsets after the closing sign

static void gen_off(bool rows) {
  static const char *const off[] = {"+1", "-1", "2", "+", "-", "0", "+9", "e", "e+1", "e-1", "e2", "e-", "s", "s+1", "s-1", "s-3", "b+2", "b-1", "", "x"};
  fputs(off[rng() % (rows ? 6 : sizeof off / sizeof *off)], stdout);
}

static void gen_search(void) {
  uint32_t pick = rng() % 10;
  gen_count(3);
  if (pick < 4) {
    int dir = "/?"[rng() % 2];
    putchar(dir);
    if (rng() % (gen_offs ? 16 : 8)) gen_pat(); // an empty line: the last pattern again
    if (gen_offs ? rng() % 3 != 0 : rng() % 10 == 0) {
      putchar(dir);
      if (gen_offs) gen_off(false);
    }
    printf("<CR>");
  } else {
    putchar((pick < 7 ? "nN" : "*#")[rng() % 2]);
  }
}

// level 0: the surface keys (moves and cuts). 1: the whole grammar. 2: and search
static void gen_cmd(int level) {
  uint32_t kind = rng() % (level == 0 ? 20 : level == 1 ? 64 : 88);
  if (kind >= 64) {
    int op = kind < 76 ? 0 : "dcy"[rng() % 3];
    if (op) {
      gen_reg();
      gen_count(3);
      putchar(op);
    }
    gen_search();
    if (op == 'c') gen_text();
  } else if (kind < 9) {
    gen_move();
  } else if (kind < 16) {
    gen_count(3);
    putchar('d');
    gen_move();
  } else if (kind < 18) {
    gen_count(4);
    fputs(kind == 16 ? "dd" : "D", stdout);
  } else if (kind < 20) {
    gen_count(6);
    putchar(kind == 18 ? 'x' : 'X');
  } else if (kind < 32) { // an operator with a move, an object, or itself
    int op = "dcy"[rng() % 3];
    uint32_t over = rng() % 8;
    gen_reg();
    gen_count(3);
    putchar(op);
    if (over < 3) gen_move();
    else if (over < 7) gen_object();
    else gen_count(3), putchar(op);
    if (op == 'c') gen_text();
  } else if (kind < 38) {
    gen_reg();
    gen_count(3);
    int c = "CsSY"[rng() % 4];
    putchar(c);
    if (c != 'Y') gen_text();
  } else if (kind < 46) {
    gen_count(3);
    putchar("iaIAoO"[rng() % 6]);
    gen_text();
  } else if (kind < 52) {
    gen_reg();
    gen_count(2);
    putchar("pP"[rng() % 2]);
  } else if (kind < 56) {
    gen_count(2);
    fputs(rng() % 3 ? "u" : "<C-r>", stdout);
  } else if (kind < 59) {
    gen_count(3);
    putchar('.');
  } else if (kind < 61) {
    gen_count(4);
    putchar('J');
  } else if (kind < 63) {
    gen_count(4);
    putchar('~');
  } else {
    gen_count(3);
    putchar('r');
    if (rng() % 8 == 0) printf("<CR>");
    else gen_char(gen_alpha[rng() % (sizeof gen_alpha - 1)]);
  }
}

// a mark set, a jump to one, an operator over the way to one, or anything else: marks show what they are
// worth only when the text has been changed between the setting and the jump
static void gen_mark(void) {
  static const char names[] = "aabbAc'`";
  uint32_t kind = rng() % 20;
  if (kind < 5) {
    printf("m%c", names[rng() % (sizeof names - 1)]);
  } else if (kind < 10) {
    printf("%c%c", "'`"[rng() % 2], names[rng() % (sizeof names - 1)]);
  } else if (kind < 12) {
    int op = "dcy"[rng() % 3];
    gen_reg();
    printf("%c%c%c", op, "'`"[rng() % 2], names[rng() % (sizeof names - 1)]);
    if (op == 'c') gen_text();
  } else {
    gen_cmd(2);
  }
}

// visual mode: a selection opened, stretched, turned round, closed, opened again, worked on, with anything else
// between. lit: the kind of selection open, as far as the keys tell (0 none, ? one of a kind not known: an object
// may have changed it). was: one has been closed before, so gv has something to open. sure: one is open for
// certain. after gv it is not: the rows gv wants may be gone. while unsure, nothing is typed that would mean
// much else with no selection open
static void gen_visual(int *lit, bool *was, bool *sure) {
  uint32_t kind = rng() % 32;
  if (*lit && kind >= 28) { // an object: it stretches the selection, or takes its place. the same one again grows it
    static const char *const family[] = {"w", "W", "(", "b", "{", "[", "<lt>", "\"", "'", "p", ")", "B"};
    if (rng() % 2) {
      gen_object();
    } else {
      const char *f = family[rng() % (sizeof family / sizeof *family)];
      for (int n = 2 + (int)(rng() % 3); n > 0; n--) {
        if (rng() % 6 == 0) fputs("o ", stdout);
        gen_count(2);
        printf("%c%s%s", "ia"[rng() % 2], f, n > 1 ? " " : "");
      }
    }
    *lit = '?';
    return;
  }
  if (!*lit) {
    if (kind < 9) *lit = "vV"[rng() % 2], *sure = true, putchar(*lit);
    else if (kind < 12 && *was) *lit = '?', *sure = false, fputs("gv", stdout);
    else if (kind < 15) gen_mark();
    else gen_cmd(2);
  } else if (kind < 8) {
    gen_move();
  } else if (kind < 10) {
    gen_search();
  } else if (kind < 11) {
    printf("%c%c", "'`"[rng() % 2], "ab'`A"[rng() % 5]);
  } else if (kind < 12) {
    printf("m%c", "abA"[rng() % 3]);
  } else if (kind < 14) {
    putchar("oO"[rng() % 2]);
  } else if (kind < 15 && *lit != '?') { // the same letter closes it, the other changes its kind
    int c = "vV"[rng() % 2];
    putchar(c);
    if (*lit == c) *lit = 0, *was = true;
    else *lit = c;
  } else if (kind < 16) {
    fputs("<Esc>", stdout);
    *lit = 0, *was = true;
  } else if (kind < 17) {
    fputs("gv", stdout);
    *lit = '?';
  } else { // an operator closes it
    static const char *const ops[] = {"d", "d", "x", "X", "D", "y", "y", "Y", "c", "c", "s", "C", "S", "r", "r", "~", "u", "U", "J", "J", "p", "p", "p", "P", "P"};
    const char *op = ops[rng() % (sizeof ops / sizeof *ops)];
    if (strchr("pP", *op)) gen_count(3);
    if (!*sure && *op == 'c') op = "s";
    if (!*sure && *op == 'U') op = "~";
    gen_reg();
    fputs(op, stdout);
    if (strchr("csCS", *op)) gen_text();
    if (*op == 'r') gen_char(gen_alpha[rng() % (sizeof gen_alpha - 1)]);
    *lit = 0, *was = true;
  }
}

// block mode, and the rest that came with it: a count before v V ^V, I and A over any selection, O.
// lit, was and sure as for gen_visual. lit 'b': a block. more: and what came after (r and enter over a block,
// . and ^R typed with a selection open)
static void gen_block(int *lit, bool *was, bool *sure, bool more) {
  static const char *const open[] = {"<C-v>", "<C-v>", "<C-v>", "v", "V"};
  uint32_t kind = rng() % 32;
  if (!*lit) {
    if (kind < 12) {
      const char *o = open[rng() % 5];
      if (rng() % 4 == 0) printf("%d", 1 + (int)(rng() % 3)), *lit = '?'; // a count: of the last kind, whatever was typed
      else *lit = *o == '<' ? 'b' : *o;
      fputs(o, stdout);
      *sure = true;
    } else if (kind < 14 && *was) {
      *lit = '?', *sure = false, fputs("gv", stdout);
    } else if (kind < 17) {
      gen_mark();
    } else {
      gen_cmd(2);
    }
  } else if (more && kind < 2) {
    gen_count(2);
    fputs(rng() % 2 ? "." : "<C-r>", stdout);
  } else if (kind < 9) {
    gen_move();
  } else if (kind < 10) {
    gen_search();
  } else if (kind < 11 && rng() % 2) {
    gen_object();
    *lit = '?';
  } else if (kind < 13) {
    putchar("oOO"[rng() % 3]);
  } else if (kind < 15 && *lit != '?') { // the same kind closes it, another changes it
    const char *o = open[rng() % 5];
    int c = *o == '<' ? 'b' : *o;
    fputs(o, stdout);
    if (*lit == c) *lit = 0, *was = true;
    else *lit = c;
  } else if (kind < 16) {
    fputs("<Esc>", stdout);
    *lit = 0, *was = true;
  } else if (kind < 17) {
    fputs("gv", stdout);
    *lit = '?';
  } else { // an operator closes it
    static const char *const ops[] = {"d", "x", "X", "D", "y", "Y", "c", "s", "C", "S", "r", "~", "u", "U", "J", "p", "P", "I", "I", "A", "A", "A"};
    const char *op = ops[rng() % (sizeof ops / sizeof *ops)];
    if (strchr("pPIA", *op)) gen_count(3);
    if (!*sure && strchr("cU", *op)) op = "~";
    gen_reg();
    fputs(op, stdout);
    if (strchr("csCSIA", *op)) gen_text();
    if (*op == 'r' && more && *lit == 'b' && rng() % 3 == 0) printf("<CR>");
    else if (*op == 'r') gen_char(gen_alpha[rng() % (sizeof gen_alpha - 1)]);
    *lit = 0, *was = true;
  }
}

// an operator made to take its move by the letter, by rows, or as a block: dv dV d^V, a count before or after
static void gen_force(void) {
  static const char *const force[] = {"v", "v", "V", "<C-v>", "<C-v>", "<C-v>"};
  int op = "dddccyy"[rng() % 7];
  gen_reg();
  gen_count(3);
  putchar(op);
  gen_count(2);
  fputs(force[rng() % 6], stdout);
  if (rng() % 8 == 0) gen_count(2), fputs(force[rng() % 6], stdout); // the last one typed wins
  uint32_t over = rng() % 12;
  if (over < 6) gen_move();
  else if (over < 8) gen_object();
  else if (over < 9) gen_search();
  else if (over < 10) printf("%c%c", "'`"[rng() % 2], "ab'"[rng() % 3]);
  else gen_count(3), putchar(op);
  if (op == 'c') gen_text();
}

// the marks the engine keeps for itself: '[ '] where the last change or copy began and ended, '< '> the ends of
// the last selection, '^ where writing last stopped, and gi, back to it. set by hand now and then, flown to, read by
// an operator, among selections, blocks and every change that moves them
static void gen_auto(int *lit, bool *was, bool *sure) {
  static const char *const names[] = {"[", "]", "[", "]", "<lt>", ">", "^", "^"};
  uint32_t kind = rng() % 32;
  if (*lit && kind < 3) { // a flight with a selection open: it stretches the selection
    printf("%c%s", "'`"[rng() % 2], names[rng() % 8]);
  } else if (*lit || kind >= 14) {
    if (!*lit && kind < 17) gen_force();
    else gen_block(lit, was, sure, true);
  } else if (kind < 5) {
    printf("%c%s", "'`"[rng() % 2], names[rng() % 8]);
  } else if (kind < 8) {
    int op = "dcy"[rng() % 3];
    gen_reg();
    gen_count(2);
    printf("%c%c%s", op, "'`"[rng() % 2], names[rng() % 8]);
    if (op == 'c') gen_text();
  } else if (kind < 11) {
    gen_count(2);
    fputs("gi", stdout);
    gen_text();
  } else if (kind < 12) {
    printf("m%s", names[rng() % 6]);
  } else {
    gen_cmd(2);
  }
}

// the moves by rows and columns: + - _ enter, |, the room's top middle and bottom (H M L), and back to a word's
// end (ge gE). alone, after an operator, taken another way, with a selection open, among everything before
static void gen_newmove(void) {
  static const char *const moves[] = {"+", "-", "_", "<CR>", "|", "|", "H", "M", "L", "ge", "gE", "ge"};
  const char *m = moves[rng() % (sizeof moves / sizeof *moves)];
  if (*m == '|') printf("%d", rng() % 4 ? 1 + (int)(rng() % 14) : 0);
  else gen_count(*m == 'g' ? 3 : 4);
  if (*m == '|' && !strcmp(m, "|")) putchar('|');
  else fputs(m, stdout);
}

static void gen_rows(int *lit, bool *was, bool *sure) {
  uint32_t kind = rng() % 16;
  if (*lit) {
    if (kind < 6) gen_newmove();
    else if (kind < 7 && *sure) fputs("R", stdout), gen_text(), *lit = 0, *was = true; // over a selection, R is S
    else gen_block(lit, was, sure, true);
  } else if (kind < 5) {
    gen_newmove();
  } else if (kind < 10) {
    int op = "dcy"[rng() % 3];
    gen_reg();
    gen_count(3);
    putchar(op);
    if (rng() % 5 == 0) fputs(rng() % 2 ? "v" : rng() % 2 ? "V" : "<C-v>", stdout);
    gen_newmove();
    if (op == 'c') gen_text();
  } else {
    gen_auto(lit, was, sure);
  }
}

// the operators that change case (g~ gu gU, twice for rows), gJ, and gp gP, alone, over a selection, among the rest
static void gen_gops(int *lit, bool *was, bool *sure) {
  static const char *const ops[] = {"g~", "gu", "gU"};
  static const char *const twice[] = {"g~~", "g~g~", "guu", "gugu", "gUU", "gUgU"};
  uint32_t kind = rng() % 16;
  if (*lit) {
    if (kind < 3) fputs(ops[rng() % 3], stdout), *lit = 0, *was = true;
    else if (kind < 4) gen_reg(), gen_count(2), fputs(rng() % 2 ? "gp" : "gP", stdout), *lit = 0, *was = true;
    else if (kind < 5) fputs("gJ", stdout), *lit = 0, *was = true;
    else gen_rows(lit, was, sure);
  } else if (kind < 6) {
    uint32_t over = rng() % 10;
    gen_count(3);
    if (over < 2) {
      fputs(twice[rng() % 6], stdout);
    } else {
      fputs(ops[rng() % 3], stdout);
      if (rng() % 6 == 0) fputs(rng() % 2 ? "v" : rng() % 2 ? "V" : "<C-v>", stdout);
      if (over < 5) gen_move();
      else if (over < 7) gen_newmove();
      else if (over < 9) gen_object();
      else gen_search();
    }
  } else if (kind < 8) {
    gen_count(4);
    fputs("gJ", stdout);
  } else if (kind < 10) {
    gen_reg();
    gen_count(2);
    fputs(rng() % 2 ? "gp" : "gP", stdout);
  } else {
    gen_rows(lit, was, sure);
  }
}

// R, writing over the letters: a count, typed text heavy with <BS> (it gives back what was written over) and
// <CR>, then a look at what it left: . again, gi, u, a flight to '[ '] '^, among everything before
static void gen_over(int *lit, bool *was, bool *sure) {
  static const char typed[] = "abxy_ ( ),\"";
  uint32_t kind = rng() % 16;
  if (*lit || kind >= 7) {
    gen_gops(lit, was, sure);
  } else if (kind < 4) {
    gen_count(3);
    printf("R<F5>");
    for (int n = (int)(rng() % 8); n > 0; n--) {
      uint32_t pick = rng() % 10;
      if (pick == 0) printf("<CR>");
      else if (pick < 4) printf("<BS>");
      else gen_char(typed[rng() % (sizeof typed - 1)]);
    }
    printf("<Esc>");
  } else if (kind < 5) {
    gen_count(2);
    putchar(rng() % 2 ? '.' : 'u');
  } else if (kind < 6) {
    printf("%c%c", "'`"[rng() % 2], "[]^"[rng() % 3]);
  } else if (rng() % 2) { // r leaves what it wrote over for R's backspace to find
    gen_count(2);
    putchar('r');
    gen_char(gen_alpha[rng() % (sizeof gen_alpha - 1)]);
  } else {
    gen_count(2);
    fputs("gi", stdout), gen_text();
  }
}

// q and @: recordings made of keys that never need <F5> (vim writes <F5> down too, and plays it back), played
// back with a count, @@, a register's yanked text played as keys, a register that plays itself until it fails.
// the keys typed while recording: moves (space and backspace too), cuts, writing, puts, searches, selections, . and u
static int gen_taping; // the register being recorded into, 0 none

static void gen_plain_text(bool rows) {
  static const char typed[] = "abxy_ ( ),\"";
  for (int n = (int)(rng() % 5); n > 0; n--) {
    uint32_t pick = rng() % 14;
    if (pick == 0 && rows) printf("<CR>");
    else if (pick < 3) printf("<BS>");
    else gen_char(typed[rng() % (sizeof typed - 1)]);
  }
  printf("<Esc>");
}

static void gen_taped(void) {
  uint32_t kind = rng() % 24;
  if (kind < 6) {
    gen_move();
  } else if (kind < 8) {
    gen_count(4);
    fputs(rng() % 2 ? "<Space>" : "<BS>", stdout);
  } else if (kind < 11) {
    gen_count(3);
    static const char *const cut[] = {"x", "X", "~", "J", "dd", "D", "d<Space>", "d<BS>"};
    fputs(cut[rng() % 8], stdout);
  } else if (kind < 13) {
    gen_count(2);
    putchar('d');
    gen_move();
  } else if (kind < 16) {
    gen_count(2);
    putchar("iaIAoOR"[rng() % 7]);
    gen_plain_text(true);
  } else if (kind < 17) {
    gen_count(2);
    putchar('r');
    gen_char(gen_alpha[rng() % (sizeof gen_alpha - 1)]);
  } else if (kind < 18) {
    gen_reg();
    gen_count(2);
    putchar("pP"[rng() % 2]);
  } else if (kind < 19) {
    gen_search();
  } else if (kind < 20) {
    gen_count(2);
    putchar(rng() % 4 ? '.' : 'u');
  } else if (kind < 22) { // a selection, worked on at once
    putchar("vV"[rng() % 2]);
    putchar(' ');
    gen_move();
    static const char *const ops[] = {" d", " y", " ~", " U", " J", " x", " c"};
    const char *op = ops[rng() % 7];
    fputs(op, stdout);
    if (op[1] == 'c') gen_plain_text(false);
  } else {
    gen_count(2);
    printf("@%c", "ab"[rng() % 2]); // yanked text played as keys
  }
}

static void gen_macro(int *lit, bool *was, bool *sure) {
  uint32_t kind = rng() % 32;
  if (gen_taping) {
    if (kind < 4) fputs("q", stdout), gen_taping = 0;
    else gen_taped();
  } else if (*lit || kind >= 16) {
    gen_over(lit, was, sure);
  } else if (kind < 5) {
    gen_taping = "qwe"[rng() % 3];
    printf("q%c", rng() % 6 ? gen_taping : gen_taping - 32);
  } else if (kind < 11) {
    gen_count(3);
    printf("@%c", "qwe@@a"[rng() % 6]);
  } else if (kind < 12) { // one that plays itself, row after row, until a row runs out
    static const char *const body[] = {"x", "~", "rx", "$", "0", "^", "A", "I"};
    printf("qqq qq");
    for (int n = 1 + (int)(rng() % 3); n > 0; n--) {
      const char *b = body[rng() % 8];
      printf(" %s", b);
      if (*b == 'A' || *b == 'I') gen_plain_text(false);
    }
    printf(" j@q q");
  } else {
    gen_taped();
  }
}

// the line after :, as a hero types it: a range, a command, and what it takes, closed by enter. ranges never run
// backwards (vim would ask whether to swap them), and a mark or a search is an address alone
static bool gen_counted; // a count before : made the range already

static void gen_line_range(bool lit) {
  uint32_t pick = rng() % 24;
  if (gen_counted) return;
  if (lit && pick < 8) fputs("'<lt>,'>", stdout);
  else if (pick < 6) return;
  else if (pick < 8) putchar('%');
  else if (pick < 10) printf("%d", (int)(rng() % 6));
  else if (pick < 12) { int a = 1 + (int)(rng() % 4); printf("%d,%d", a, a + (int)(rng() % 3)); }
  else if (pick < 14) printf(".,+%d", (int)(rng() % 3));
  else if (pick < 15) fputs(".,$", stdout);
  else if (pick < 16) printf("%d;+%d", 1 + (int)(rng() % 3), (int)(rng() % 3));
  else if (pick < 17) printf("%c%d", "+-"[rng() % 2], 1 + (int)(rng() % 2));
  else if (pick < 18) printf("'%c", "ab"[rng() % 2]);
  else if (pick < 20) putchar('/'), gen_pat(), putchar('/');
  else if (pick < 21) putchar('?'), gen_pat(), putchar('?');
  else if (pick < 22) fputs(rng() % 2 ? "\\/" : "\\&", stdout);
  else if (pick < 23) putchar('$');
  else putchar('.');
}

// what :s writes: letters, what matched, case turned, the last one written, breaks
static void gen_sub_text(void) {
  static const char *const piece[] = {"Q", "x", "&", "&", "\\0", "\\u", "\\U", "\\l", "\\L", "\\e", "~", "\\r", "\\\\", "\\&", "\\/", "<Space>", "-", "\\1", "ab"};
  for (int n = (int)(rng() % 4); n > 0; n--) fputs(piece[rng() % (sizeof piece / sizeof *piece)], stdout);
}

static void gen_sub(bool lit) {
  uint32_t pick = rng() % 16;
  gen_line_range(lit);
  if (pick < 10) {
    putchar('s');
    putchar('/');
    if (rng() % 6) gen_pat();
    putchar('/');
    gen_sub_text();
    if (rng() % 4) putchar('/');
  } else if (pick < 12) { // flags right after s make another name (:sn is :snext): only g r I, and no &
    putchar('s');
    if (rng() % 2) putchar("grI"[rng() % 3]);
    return;
  } else if (pick < 14) {
    putchar('&');
  } else {
    putchar('~');
  }
  if (rng() % 4 == 0) putchar('&');
  for (int n = (int)(rng() % 3); n > 0; n--) putchar("gneeg"[rng() % 5]);
  if (rng() % 8 == 0) printf("<Space>%d", (int)(rng() % 3));
}

static void gen_reg_ex(bool put) {
  static const char regs[] = "aAb01-\"_";
  if (rng() % 3 == 0) {
    int r = regs[rng() % (sizeof regs - (put ? 2 : 1))];
    printf("<Space>%c", r);
  }
}

static void gen_dest(void) {
  static const char *const dest[] = {"0", "$", ".", "1", "2", "3", "-1", "+1", "'a", "-2"};
  fputs(dest[rng() % (sizeof dest / sizeof *dest)], stdout);
}

// the keys of a :normal: whole commands, the last one left open now and then (vim gives it an esc)
static void gen_norm_keys(void) {
  static const char *const keys[] = {"x", "dw", "Ax", "I-<C-v><Esc>j", "~", "J", "dd", "3x", "f(x", "j", "p", "yyp", "0D", "$x", "A<C-v><Esc>", "ix", "@a", "u", ".", "n", "v", "&", ":s/a/Q/<C-v><CR>", "ct<Space>x"};
  if (rng() % 16 == 0) { // one left half typed
    putchar('d');
    return;
  }
  for (int n = 1 + (int)(rng() % 2 == 0); n > 0; n--) fputs(keys[rng() % (sizeof keys / sizeof *keys)], stdout);
}

static void gen_global_cmd(void) {
  uint32_t pick = rng() % 14;
  if (pick < 3) putchar('d');
  else if (pick < 6) fputs("s/", stdout), gen_pat(), putchar('/'), gen_sub_text(), putchar('/'), rng() % 2 ? putchar('g') : 0;
  else if (pick < 7) putchar('j');
  else if (pick < 8) fputs(rng() % 2 ? "m0" : "m$", stdout);
  else if (pick < 9) fputs("t.", stdout);
  else if (pick < 11) fputs("norm<Space>", stdout), gen_norm_keys();
  else if (pick < 12) fputs("s//X/", stdout);
  else if (pick < 13) putchar('p');
}

static void gen_ex_line(bool lit) {
  uint32_t pick = rng() % 40;
  putchar(':');
  if (pick < 12) {
    gen_sub(lit);
  } else if (pick < 18) {
    gen_line_range(lit);
    putchar("gvg"[rng() % 3]);
    if (rng() % 6 == 0) putchar('!');
    putchar('/');
    gen_pat();
    putchar('/');
    gen_global_cmd();
  } else if (pick < 22) {
    gen_line_range(lit);
    putchar("dy"[rng() % 2]);
    gen_reg_ex(false);
    if (rng() % 4 == 0) printf("<Space>%d", 1 + (int)(rng() % 3));
  } else if (pick < 25) {
    gen_line_range(lit);
    fputs((const char *const[]){"m", "t", "co", "m"}[rng() % 4], stdout);
    gen_dest();
  } else if (pick < 27) {
    gen_line_range(lit);
    putchar('j');
    if (rng() % 3 == 0) putchar('!');
    if (rng() % 4 == 0) printf("<Space>%d", 1 + (int)(rng() % 3));
  } else if (pick < 29) {
    if (rng() % 2) printf("%d", (int)(rng() % 5));
    fputs("pu", stdout);
    if (rng() % 3 == 0) putchar('!');
    gen_reg_ex(true);
  } else if (pick < 31) {
    gen_line_range(lit);
    fputs("norm", stdout);
    if (rng() % 4 == 0) putchar('!');
    fputs("<Space>", stdout);
    gen_norm_keys();
  } else if (pick < 33) {
    gen_line_range(lit);
    printf("k%c", "abA"[rng() % 3]);
  } else if (pick < 35) {
    gen_line_range(lit);
    if (rng() % 3 == 0) putchar('p');
    if (rng() % 3 == 0) putchar('|');
  } else if (pick < 37) {
    fputs(gen_counted ? "p" : rng() % 2 ? "u" : "red", stdout);
  } else if (pick < 38) {
    gen_line_range(lit);
    fputs("d|", stdout), gen_line_range(false), fputs(rng() % 2 ? "d" : "s//-/", stdout);
  } else {
    gen_sub(lit);
    fputs("|", stdout);
    gen_counted = false;
    gen_sub(false);
  }
  if (rng() % 24 == 0) fputs("<BS>", stdout);
  fputs(rng() % 32 ? "<CR>" : "<Esc>", stdout);
}

// searches with offsets after them: rows, or letters from the end or the start, kept for n and N, after an
// operator, over selections, and in a range after :
static void gen_offset(int *lit, bool *was, bool *sure) {
  uint32_t kind = rng() % 24;
  if (kind < 10) {
    int op = *lit || rng() % 2 ? 0 : "dcy"[rng() % 3];
    if (op) {
      gen_reg();
      gen_count(3);
      putchar(op);
    }
    gen_search();
    if (op == 'c') gen_text();
  } else if (kind < 12 && !*lit) {
    int dir = "/?"[rng() % 2];
    printf(":%c", dir);
    gen_pat();
    putchar(dir);
    if (rng() % 2) gen_off(true);
    fputs((const char *const[]){"d", "y", "", "s/a/X/", "norm<Space>x"}[rng() % 5], stdout);
    printf("<CR>");
  } else if (kind < 14) {
    gen_move();
  } else if (kind < 16 && !*lit) {
    gen_count(2);
    putchar("u.p"[rng() % 3]);
  } else {
    gen_visual(lit, was, sure);
  }
}

// ex among everything else: :s and the rest, & g& @: and the selection's range, n after :s, u and . after
static void gen_ex(int *lit, bool *was, bool *sure) {
  uint32_t kind = rng() % 32;
  gen_plain_sets = true;
  if (kind < 12 || (*lit && kind < 16)) {
    if (*lit) gen_ex_line(true), *lit = 0;
    else if (rng() % 6) gen_ex_line(false);
    else printf("%d", 1 + (int)(rng() % 3)), gen_counted = true, gen_ex_line(false), gen_counted = false;
  } else if (kind < 15) {
    gen_count(2);
    fputs((const char *const[]){"&", "&", "g&", "@:", "@@"}[rng() % (gen_taping ? 4 : 5)], stdout); // @@ kept in a recording would play it for ever
  } else if (kind < 17) {
    gen_count(2);
    putchar("nNu."[rng() % 4]);
  } else if (kind < 18) {
    printf("m%c", "ab"[rng() % 2]);
  } else {
    gen_macro(lit, was, sure);
  }
}

// sentences: ( ) and is as, moved over, cut, kept, written over and stretched over with a selection open, with
// the jumps they make looked back at, and whatever a selection does besides
static void gen_sent(int *lit, bool *was, bool *sure) {
  uint32_t kind = rng() % 24;
  if (kind < 7) {
    if (!*lit && rng() % 2) {
      int op = "dcy"[rng() % 3];
      gen_reg();
      gen_count(3);
      putchar(op);
      gen_count(3);
      putchar("()"[rng() % 2]);
      if (op == 'c') gen_text();
    } else {
      gen_count(4);
      putchar("()"[rng() % 2]);
    }
  } else if (kind < 12) {
    if (*lit) {
      gen_count(2);
      printf("%cs", "ia"[rng() % 2]);
      *lit = '?';
    } else {
      int op = "dcy"[rng() % 3];
      gen_reg();
      putchar(op);
      gen_count(3);
      printf("%cs", "ia"[rng() % 2]);
      if (op == 'c') gen_text();
    }
  } else if (kind < 14) {
    printf("%c%c", "'`"[rng() % 2], "'`"[rng() % 2]);
  } else if (kind < 16 && !*lit) {
    gen_count(2);
    putchar("u.p"[rng() % 3]);
  } else {
    gen_visual(lit, was, sure);
  }
}

// :sort over rows of words and numbers: by text or number, i u !, after or on a pattern, over a range, a
// selection's rows or all, and the marks, u and searches about it
static void gen_sort(int *lit, bool *was, bool *sure) {
  uint32_t kind = rng() % 16;
  if (kind < 8 || (*lit && kind < 12)) {
    putchar(':');
    if (rng() % 8 == 0) fputs("g/", stdout), gen_pat(), putchar('/');
    gen_line_range(*lit);
    fputs(rng() % 4 ? "sort" : "sor", stdout);
    bool bang = rng() % 4 == 0;
    if (bang) putchar('!');
    for (int n = (int)(rng() % 4), first = 1; n > 0; n--, first = 0) { // a letter just after the name: another name
      if ((first && !bang) || rng() % 3 == 0) fputs("<Space>", stdout);
      putchar("iunnxobrl"[rng() % 9]);
    }
    if (rng() % 3 == 0) {
      fputs(rng() % 2 ? "<Space>/" : "/", stdout);
      if (rng() % 8) gen_pat();
      putchar('/');
      if (rng() % 3 == 0) putchar("rn"[rng() % 2]);
    }
    fputs("<CR>", stdout);
    *lit = 0;
  } else if (kind < 10) {
    printf("%c%c", "m'"[rng() % 2], "ab"[rng() % 2]);
  } else if (kind < 12) {
    fputs(rng() % 3 ? "u" : "<C-r>", stdout);
  } else if (kind < 13) {
    putchar("/?"[rng() % 2]), gen_pat(), fputs("<CR>", stdout);
  } else {
    gen_visual(lit, was, sure);
  }
}

// the g keys that lean on others: g_ to the row's last thing, gI at its first cell, g* g# without word edges, and
// gn gN that light a match, alone, over a selection and after an operator, with . to do it again on the next
static void gen_gk(int *lit, bool *was, bool *sure) {
  uint32_t kind = rng() % 20;
  if (kind < 3) {
    putchar("/?"[rng() % 2]), gen_pat(), fputs("<CR>", stdout);
  } else if (kind < 5) {
    gen_count(3);
    fputs((const char *const[]){"*", "#", "g*", "g#", "n", "N"}[rng() % 6], stdout);
  } else if (kind < 10) {
    if (*lit) {
      gen_count(2);
      fputs(rng() % 2 ? "gn" : "gN", stdout);
      return;
    }
    gen_reg();
    gen_count(2);
    int op = rng() % 2 ? "dcyUT"[rng() % 5] : 0;
    if (op) fputs(op == 'U' ? "gU" : op == 'T' ? "g~" : (char[]){(char)op, 0}, stdout);
    gen_count(2);
    fputs(rng() % 3 ? "gn" : "gN", stdout);
    if (op) gen_text();
    else *lit = '?', *sure = false; // lit, unless there was no match
  } else if (kind < 13) {
    if (*lit) {
      fputs("g_", stdout);
      return;
    }
    gen_reg();
    if (rng() % 2) putchar("dcy"[rng() % 3]);
    gen_count(3);
    fputs("g_", stdout);
    gen_text();
  } else if (kind < 15 && !*lit) {
    gen_count(2);
    fputs("gI", stdout);
    gen_text();
  } else if (kind < 17 && !*lit) {
    gen_count(2);
    putchar("u.p"[rng() % 3]);
  } else {
    gen_visual(lit, was, sure);
  }
}

// > and <: doubled, counted, after a move or an object, over a selection or a block with a count (that many times),
// . u and the marks they set after. :> and :< with ranges, more > < and a count. ^T ^D 0^D ^^D while writing and in R
static void gen_shift(int *lit, bool *was, bool *sure) {
  static const char *const way[] = {">", "<lt>"};
  uint32_t kind = rng() % 24;
  if (*lit) {
    if (kind < 9) gen_count(3), fputs(way[rng() % 2], stdout), *lit = 0, *was = true;
    else gen_block(lit, was, sure, true);
  } else if (kind < 6) {
    gen_count(4);
    const char *w = way[rng() % 2];
    printf("%s%s", w, w);
  } else if (kind < 9) {
    gen_count(2);
    fputs(way[rng() % 2], stdout);
    if (rng() % 8 == 0) putchar("vV"[rng() % 2]);
    uint32_t m = rng() % 4;
    if (m == 0) gen_object();
    else if (m == 1) gen_search();
    else gen_move();
  } else if (kind < 12) {
    putchar(':');
    if (rng() % 4) gen_line_range(false);
    const char *w = way[rng() % 2];
    for (int n = 1 + (int)(rng() % 3); n > 0; n--) fputs(w, stdout);
    if (rng() % 6 == 0) fputs("<Space>", stdout), fputs(w, stdout);
    if (rng() % 4 == 0) printf("<Space>%d", 1 + (int)(rng() % 3));
    if (rng() % 8 == 0) fputs("|d", stdout);
    fputs("<CR>", stdout);
  } else if (kind < 16) {
    static const char *const bits[] = {"x", "ab", "<Space>", "<C-t>", "<C-t>", "<C-d>", "<C-d>", "0<C-d>", "^<C-d>", "<BS>", "<C-w>", "<CR>"};
    static const char *const cmd[] = {"i", "a", "A", "I", "o", "O", "R", "cw", "S", "C", "s", "gI"};
    gen_count(2);
    fputs(cmd[rng() % (sizeof cmd / sizeof *cmd)], stdout);
    printf("<F5>");
    for (int n = 1 + (int)(rng() % 4); n > 0; n--) fputs(bits[rng() % (sizeof bits / sizeof *bits)], stdout);
    printf("<Esc>");
  } else if (kind < 19) {
    gen_count(2);
    fputs((const char *const[]){"u", ".", ".", "`[", "`]", "j", "k"}[rng() % 7], stdout);
  } else {
    gen_block(lit, was, sure, true);
  }
}

// the jump list: jumps of every kind, rows cut, opened, moved and joined under them, ^O and ^I (and tab) with counts
// back and on along it, with a selection open too (it beeps and stays). and tabs typed while writing and in R
static void gen_jumps(int *lit, bool *was, bool *sure) {
  static const char *const jump[] = {"G", "gg", "2G", "/a<CR>", "?b<CR>", "n", "N", "%", "''", "``", "{", "}", "(", ")", "H", "L", "M", "*", "#", ":2<CR>", ":$<CR>", "'a", "`a", "u", "<C-r>"};
  static const char *const edit[] = {"dd", "x", "J", "3J", "p", "P", "dG", ":2,3d<CR>", ":m0<CR>", "ma", "2>>", "das", "yis"};
  uint32_t kind = rng() % 24;
  if (kind < 8) {
    gen_count(rng() % 3 ? 1 : 3);
    fputs((const char *const[]){"<C-o>", "<C-o>", "<C-i>", "<Tab>"}[rng() % 4], stdout);
  } else if (*lit) {
    gen_block(lit, was, sure, true);
  } else if (kind < 14) {
    fputs(jump[rng() % (sizeof jump / sizeof *jump)], stdout);
  } else if (kind < 18) {
    fputs(edit[rng() % (sizeof edit / sizeof *edit)], stdout);
  } else if (kind < 20) {
    static const char *const bits[] = {"x", "ab", "<Tab>", "<Tab>", "<BS>", "<Space>", "<C-w>"};
    gen_count(2);
    fputs((const char *const[]){"i", "a", "A", "I", "o", "R", "cw"}[rng() % 7], stdout);
    printf("<F5>");
    for (int n = 1 + (int)(rng() % 4); n > 0; n--) fputs(bits[rng() % (sizeof bits / sizeof *bits)], stdout);
    printf("<Esc>");
  } else {
    gen_block(lit, was, sure, true);
  }
}

// the last writing: typed with ^V and a number in any base, ^A and ^R . to type it again, a 0 or ^ at its end and
// ^D after, then ". p P gp gP count times, @. and @@ mostly after keys typed to mean something as commands too (an
// esc after, for a ^V among them opens a block), u . and the marks they leave
static void gen_last(int *lit, bool *was, bool *sure) {
  static const char *const bits[] = {"x", "ab", "w", "0", "^", "<Space>", "<CR>", "<BS>", "<C-d>", "<C-t>", "<C-a>", "<C-a>", "<C-r>.", "<C-v>065", "<C-v>x5a", "<C-v>u0031", "<C-v>o060", "<C-v>48<C-d>", "<C-v>048", "<C-v>j", "<C-v>65"};
  static const char *const cmd[] = {"i", "a", "A", "I", "o", "O", "R", "cw", "S", "s", "gI"};
  uint32_t kind = rng() % 24;
  if (*lit) {
    gen_block(lit, was, sure, true);
  } else if (kind < 9) {
    gen_count(rng() % 4 ? 1 : 3);
    fputs(cmd[rng() % (sizeof cmd / sizeof *cmd)], stdout);
    printf("<F5>");
    for (int n = 1 + (int)(rng() % 4); n > 0; n--) fputs(bits[rng() % (sizeof bits / sizeof *bits)], stdout);
    printf("<Esc>");
  } else if (kind < 15) {
    gen_count(rng() % 3 ? 1 : 3);
    fputs((const char *const[]){"\".p", "\".P", "\".gp", "\".gP"}[rng() % 4], stdout);
  } else if (kind < 18) { // keys that mean something as commands too, typed and then played
    static const char *const play[] = {"x", "w", "b", "e", "0", "^", "$", "j", "k", "J", "~", "dw", "D", "2", "<Space>", "<BS>", "<CR>", "<C-v>065", "<C-v>x5a"};
    if (rng() % 8) {
      fputs(cmd[rng() % (sizeof cmd / sizeof *cmd)], stdout);
      printf("<F5>");
      for (int n = 1 + (int)(rng() % 3); n > 0; n--) fputs(play[rng() % (sizeof play / sizeof *play)], stdout);
      printf("<Esc> ");
    }
    gen_count(rng() % 3 ? 1 : 3);
    fputs(rng() % 4 ? "@." : "@@", stdout);
    fputs(" <Esc>", stdout);
  } else {
    gen_count(2);
    fputs((const char *const[]){"u", "u", ".", "<C-r>", "`[", "`]", "j", "k", "$", "0", "x", "dd"}[rng() % 12], stdout);
  }
}

// U: changes to one row and to many, rows opened, cut, joined, moved and copied under the row it keeps, then U, U
// again, u ^R and . around it, a count before it, and U lighting letters up over a selection
static void gen_uline(int *lit, bool *was, bool *sure) {
  static const char *const edit[] = {"x", "X", "~", "rz", "r<CR>", "dw", "D", "C<F5>q<Esc>", "s<F5>q<Esc>", "cw<F5>yy<Esc>", "A<F5>!<Esc>", "i<F5>ab<Esc>", "i<F5>a<CR>b<Esc>", "R<F5>zz<Esc>", ">>", "<lt><lt>", "<C-a>", "guu", "g~w", "J", "gJ", "dd", "2dd", "cc<F5>n<Esc>", "2cc<F5>n<Esc>", "S<F5>n<Esc>", "o<F5>n<Esc>", "O<F5>n<Esc>", "p", "P", "yyp", "yyP", ":s/a/Q/<CR>", ":s/b/Q/g<CR>", ":m+1<CR>", ":m0<CR>", ":t.<CR>", ":d<CR>", ":2,3d<CR>", "dj", "d}", "x:<CR>"};
  static const char *const move[] = {"j", "k", "0", "$", "w", "b", "gg", "G", "2l"};
  uint32_t kind = rng() % 24;
  if (*lit) {
    gen_block(lit, was, sure, true);
  } else if (kind < 9) {
    gen_count(rng() % 4 ? 1 : 2);
    fputs(edit[rng() % (sizeof edit / sizeof *edit)], stdout);
  } else if (kind < 15) {
    gen_count(rng() % 6 ? 1 : 3);
    putchar('U');
  } else if (kind < 19) {
    fputs(move[rng() % (sizeof move / sizeof *move)], stdout);
  } else if (kind < 22) {
    gen_count(2);
    fputs((const char *const[]){"u", "u", "<C-r>", ".", "`[", "`]", "\".p", "a<F5><C-a><Esc>"}[rng() % 8], stdout);
  } else {
    gen_block(lit, was, sure, true);
  }
}

// typed text that cuts back as it goes, ^W a word, ^U to where the writing began, and pours registers with ^R
static void gen_wipe_text(void) {
  static const char *const bits[] = {"x", "ab", "<Space>", ".", "<C-w>", "<C-w>", "<C-u>", "<BS>", "<CR>", "1", "<C-r>\"", "<C-r>0", "<C-r>a", "<C-r><C-r>0"};
  printf("<F5>");
  for (int n = 1 + (int)(rng() % 5); n > 0; n--) fputs(bits[rng() % (sizeof bits / sizeof *bits)], stdout);
  printf("<Esc>");
}

// numbers counted up and down, by hand and over selections, letters turned by rot13, and text cut back while typed,
// in insert mode and on the line after : and /
static void gen_num(int *lit, bool *was, bool *sure) {
  uint32_t kind = rng() % 28;
  if (kind >= 24 && !*lit) {
    if (kind < 27) {
      putchar("iaAIoOR"[rng() % 7]);
      gen_wipe_text();
    } else {
      bool sub = rng() % 2;
      fputs(sub ? ":s/" : "/", stdout);
      gen_pat();
      fputs(rng() % 2 ? "<Space>x<C-w>" : "y.<C-w><C-w>", stdout);
      if (sub && rng() % 2) fputs("/Q/", stdout); // after a search, that would be an offset
      fputs("<CR>", stdout);
    }
    return;
  }
  if (kind < 8) {
    gen_count(rng() % 4 ? 3 : 200);
    if (*lit) {
      if (rng() % 2) putchar('g');
      *lit = 0, *was = true;
    } else if (rng() % 16 == 0) {
      putchar("dg"[rng() % 2]); // dropped after an operator, and g^A wants a selection
    }
    fputs(rng() % 2 ? "<C-a>" : "<C-x>", stdout);
  } else if (kind < 11) {
    if (*lit) {
      fputs("g?", stdout);
      *lit = 0, *was = true;
    } else {
      gen_count(3);
      fputs("g?", stdout);
      uint32_t how = rng() % 4;
      if (how == 0) putchar('?');
      else if (how == 1) fputs("g?", stdout);
      else if (how == 2) gen_move();
      else gen_object();
    }
  } else if (kind < 13) {
    printf("%c%c", "'`"[rng() % 2], "[]"[rng() % 2]);
  } else if (kind < 15 && !*lit) {
    gen_count(2);
    putchar("u.u"[rng() % 3]);
  } else {
    gen_visual(lit, was, sure);
  }
}

// patterns with groups, branches and counts, written to a buffer first so one too long for the engine is made again
static char gen_rx_buf[128];
static size_t gen_rx_len;
static int gen_rx_groups, gen_rx_closed; // groups opened so far, and a bit for each one closed

static void gen_rx_put(const char *s) {
  size_t n = strlen(s);
  if (gen_rx_len + n < sizeof gen_rx_buf) memcpy(gen_rx_buf + gen_rx_len, s, n + 1);
  gen_rx_len += n;
}

static bool gen_rx_alt(int depth);

// one atom. returns whether it may take nothing
static bool gen_rx_atom(int depth) {
  static const char *const one[] = {"a", "a", "b", "B", "<Space>", "_", "1", ".", "[ab]", "[^a<Space>]", "\\a", "\\w", "\\s", "\\l", "\\u"};
  uint32_t k = rng() % 16;
  if (k < 10 || (k < 13 && depth >= 2) || (k == 13 && !gen_rx_closed)) {
    gen_rx_put(one[rng() % (sizeof one / sizeof *one)]);
    return false;
  }
  if (k < 13) {
    bool keep = gen_rx_groups < 9 && rng() % 4;
    int no = keep ? ++gen_rx_groups : 0;
    gen_rx_put(keep ? "\\(" : "\\%(");
    bool none = gen_rx_alt(depth + 1);
    gen_rx_put("\\)");
    if (keep) gen_rx_closed |= 1 << no;
    return none;
  }
  if (k == 13) {
    int no;
    do no = 1 + (int)(rng() % 9);
    while (!(gen_rx_closed >> no & 1));
    char ref[4] = {'\\', (char)('0' + no), 0, 0};
    gen_rx_put(ref);
  } else {
    gen_rx_put(k == 14 ? "\\<lt>" : "\\>");
  }
  return true;
}

// an atom and maybe a count. a count with no end is put only on what must take a letter
static bool gen_rx_z; // and \zs \ze among the pieces

static bool gen_rx_piece(int depth) {
  static const char *const bound[] = {"\\=", "\\{,2}", "\\{0}", "\\{2}", "\\{1,2}", "\\{-1,2}", "\\{3,1}"};
  static const char *const open[] = {"*", "\\{-}", "\\+", "\\{1,}", "\\{-1,}", "\\{2,}"};
  bool none = gen_rx_atom(depth);
  uint32_t m = rng() % 12;
  if (m < 6) return none;
  if (none || m < 9) {
    uint32_t b = rng() % 7;
    gen_rx_put(bound[b]);
    return none || b < 3;
  }
  uint32_t o = rng() % 6;
  gen_rx_put(open[o]);
  return o < 2;
}

// branches split by \|, each a few pieces, maybe pinned to a row's start or end
static bool gen_rx_alt(int depth) {
  bool none = false;
  for (int b = rng() % 4 ? 1 : 2; b > 0; b--) {
    bool all = true;
    if (rng() % 8 == 0) gen_rx_put("^");
    for (int n = 1 + (int)(rng() % (depth ? 2 : 3)); n > 0; n--) {
      if (gen_rx_z && rng() % 4 == 0) gen_rx_put(rng() % 2 ? "\\zs" : "\\ze");
      all &= gen_rx_piece(depth);
    }
    if (rng() % 8 == 0) gen_rx_put("$");
    if (b > 1) gen_rx_put("\\|");
    none |= all;
  }
  return none;
}

static void gen_rx_pat(void) {
  do {
    gen_rx_len = 0, gen_rx_buf[0] = 0, gen_rx_groups = gen_rx_closed = 0;
    if (rng() % 8 == 0) gen_rx_put("\\c");
    gen_rx_alt(0);
  } while (gen_rx_len > 36);
  fputs(gen_rx_buf, stdout);
}

// what :s writes: the groups, the whole match, and letters turned
static void gen_rx_sub(void) {
  static const char *const bits[] = {"\\1", "\\1", "\\2", "\\3", "\\0", "&", "x", "[\\1]", "\\u\\1", "-", "\\U\\2", "\\r"};
  for (int n = (int)(rng() % 4); n > 0; n--) fputs(bits[rng() % (sizeof bits / sizeof *bits)], stdout);
}

// searches with groups, branches and counts, and :s and :g with them, \1 to \9 in what :s writes
static void gen_rx(int *lit, bool *was, bool *sure) {
  uint32_t kind = rng() % 24;
  if (kind < 8) {
    if (!*lit && rng() % 3 == 0) {
      int op = "dcy"[rng() % 3];
      gen_reg();
      putchar(op);
      putchar("/?"[rng() % 4 == 0]);
      gen_rx_pat();
      fputs("<CR>", stdout);
      if (op == 'c') gen_text();
    } else {
      gen_count(3);
      putchar("/?"[rng() % 4 == 0]);
      gen_rx_pat();
      fputs("<CR>", stdout);
    }
  } else if (kind < 11) {
    gen_count(3);
    putchar("nN"[rng() % 2]);
  } else if (kind < 16 && !*lit) {
    fputs((const char *const[]){":s/", ":%s/", ":.,$s/", ":2s/"}[rng() % 4], stdout);
    gen_rx_pat();
    putchar('/');
    gen_rx_sub();
    fputs((const char *const[]){"/", "/g", "/g", ""}[rng() % 4], stdout);
    fputs("<CR>", stdout);
  } else if (kind < 17 && !*lit) {
    fputs(rng() % 3 ? ":g/" : ":v/", stdout);
    gen_rx_pat();
    fputs((const char *const[]){"/d", "/s//-/", "/norm<Space>x"}[rng() % 3], stdout);
    fputs("<CR>", stdout);
  } else if (kind < 19 && !*lit) {
    gen_count(2);
    putchar("u.&"[rng() % 3]);
  } else {
    gen_visual(lit, was, sure);
  }
}

// the moves out to a bracket left open and on to a section: [( [{ ]) ]} and [[ ]] [] ][
static void gen_br_move(void) {
  static const char *const moves[] = {"[(", "[{", "])", "]}", "[(", "])", "[[", "]]", "[]", "]["};
  gen_count(rng() % 4 ? 3 : 12);
  fputs(moves[rng() % (sizeof moves / sizeof *moves)], stdout);
}

// brackets left open and rows that open with { or }: the moves alone, after an operator, and over selections
static void gen_br(int *lit, bool *was, bool *sure) {
  uint32_t kind = rng() % 24;
  if (kind < 10) {
    if (!*lit && rng() % 2) {
      int op = "dcy"[rng() % 3];
      gen_reg();
      gen_count(3);
      putchar(op);
      if (rng() % 6 == 0) putchar("vV"[rng() % 2]);
      gen_br_move();
      if (op == 'c') gen_text();
    } else {
      gen_br_move();
    }
  } else if (kind < 12) {
    printf("%c%c", "'`"[rng() % 2], "'`"[rng() % 2]);
  } else if (kind < 14 && !*lit) {
    gen_count(2);
    putchar("u.p"[rng() % 3]);
  } else {
    gen_visual(lit, was, sure);
  }
}

// the first `old` cases use only the surface keys, the next ones up to `mid` the whole grammar, then up to
// `top` search too, then up to `far` longer ones full of marks, then up to `vis` longer still and full of selections,
// then up to `blk` full of blocks, then up to `aut` full of moves taken another way (dv dV d^V) among the blocks,
// then up to `mov` full of the marks the engine keeps for itself, then up to `gop` full of moves by rows and columns,
// then up to `gp` full of g~ gu gU gJ gp gP, then up to `gm` full of R, then up to `mac` full of q and @, then up to `ex`
// full of the line after :, then up to `sen` full of sentences, over prose with a row of nroff now and then, then up
// to `num` full of numbers for ^A ^X and letters for g?, then up to `rx` full of patterns with groups and counts,
// then up to `zs` full of brackets left open and rows that open with { or }, then up to `off` full of patterns with
// \zs \ze, then up to `srt` full of searches with offsets, then up to `gk` full of :sort, then up to `sh` full of g_ gI g* g#
// gn gN, then up to `jl` full of > < :> :< and ^T ^D while writing, then up to `ld` full of ^O ^I and tabs, then up to
// `ul` full of the last writing again: ^V numbers, ^A, ^R ., ". and @., and the rest full of U
// a case's place decides what it is made of, so asking for more cases leaves the earlier ones as they were
static int cases(int n) {
  int old = n < 6000 ? n / 2 : 6000, mid = n < 14000 ? n : 14000, top = n < 22000 ? n : 22000, far = n < 30000 ? n : 30000, vis = n < 40000 ? n : 40000, blk = n < 50000 ? n : 50000, aut = n < 60000 ? n : 60000, mov = n < 70000 ? n : 70000, gop = n < 80000 ? n : 80000, gp = n < 90000 ? n : 90000, gm = n < 100000 ? n : 100000, mac = n < 110000 ? n : 110000, ex = n < 130000 ? n : 130000, sen = n < 140000 ? n : 140000, num = n < 150000 ? n : 150000, rx = n < 160000 ? n : 160000, zs = n < 170000 ? n : 170000, off = n < 180000 ? n : 180000, srt = n < 190000 ? n : 190000, gk = n < 200000 ? n : 200000, sh = n < 210000 ? n : 210000, jl = n < 220000 ? n : 220000, ld = n < 230000 ? n : 230000, ul = n < 240000 ? n : 240000;
  for (int i = 0; i < n; i++) {
    int rows = 1 + (int)(rng() % 5);
    char text[400] = "";
    size_t o = 0;
    int len[5];
    const char *alpha = i >= old && rng() % 4 == 0 ? gen_quoted : gen_alpha;
    if (i >= far && rng() % 3 == 0) alpha = gen_nested;
    if (i >= ex) alpha = i >= gk ? gen_rxtext : i >= srt ? gen_sorttext : i >= zs ? gen_rxtext : i >= rx ? gen_brtext : i >= num ? gen_rxtext : i >= sen ? gen_numbers : gen_prose;
    gen_rx_z = i >= zs && i < off;
    gen_offs = i >= off && i < srt;
    size_t na = strlen(alpha);
    for (int r = 0; r < rows; r++) {
      if (r) text[o++] = '\\', text[o++] = 'n';
      if (((i >= ex && i < sen) || (i >= rx && i < zs)) && rng() % 12 == 0) { // a paragraph begins: .PP or .SH
        const char *m = rng() % 2 ? ".PP" : ".SH a";
        len[r] = (int)strlen(m);
        memcpy(text + o, m, (size_t)len[r]);
        o += (size_t)len[r];
        continue;
      }
      uint32_t shape = rng() % 10;
      len[r] = shape == 0 ? 0 : (int)(rng() % 14);
      int indent = shape == 1 ? len[r] : shape < 4 ? (int)(rng() % 4) : 0; // empty rows, blank rows, indented rows
      for (int c = 0; c < len[r]; c++) text[o++] = c < indent ? ' ' : alpha[rng() % na];
      if (i >= rx && i < zs && len[r] && rng() % 3 == 0) text[o - (size_t)len[r]] = "{}"[rng() % 2]; // a section begins, or ends
    }
    text[o] = 0;
    int r = (int)(rng() % (uint32_t)rows), c = len[r] ? (int)(rng() % (uint32_t)len[r]) : 0;
    printf("%s\t%d,%d\t", text, r, c);
    int lit = 0;
    bool was = false, sure = true;
    gen_taping = 0;
    for (int k = i < top ? 1 + (int)(rng() % 4) : i < far ? 3 + (int)(rng() % 6) : 4 + (int)(rng() % 8); k > 0; k--) {
      if (i < top) gen_cmd(i < old ? 0 : i < mid ? 1 : 2);
      else if (i < far) gen_mark();
      else if (i < vis) gen_visual(&lit, &was, &sure);
      else if (i >= ul) gen_uline(&lit, &was, &sure);
      else if (i >= ld) gen_last(&lit, &was, &sure);
      else if (i >= jl) gen_jumps(&lit, &was, &sure);
      else if (i >= sh) gen_shift(&lit, &was, &sure);
      else if (i >= gk) gen_gk(&lit, &was, &sure);
      else if (i >= srt) gen_sort(&lit, &was, &sure);
      else if (i >= off) gen_offset(&lit, &was, &sure);
      else if (i >= zs) gen_rx(&lit, &was, &sure);
      else if (i >= rx) gen_br(&lit, &was, &sure);
      else if (i >= num) gen_rx(&lit, &was, &sure);
      else if (i >= sen) gen_num(&lit, &was, &sure);
      else if (i >= ex) gen_sent(&lit, &was, &sure);
      else if (i >= mac) gen_ex(&lit, &was, &sure);
      else if (i >= gm) gen_macro(&lit, &was, &sure);
      else if (i >= gp) gen_over(&lit, &was, &sure);
      else if (i >= gop) gen_gops(&lit, &was, &sure);
      else if (i >= mov) gen_rows(&lit, &was, &sure);
      else if (i >= aut) gen_auto(&lit, &was, &sure);
      else if (i < blk || lit || rng() % 3) gen_block(&lit, &was, &sure, i >= blk);
      else gen_force();
      if (k > 1) putchar(' ');
    }
    putchar('\n');
  }
  return 0;
}

int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "play")) return play(argc, argv);
  if (argc > 2 && !strcmp(argv[1], "cases")) { // cases N [SEED]: with a seed, cases vim has not been asked before
    if (argc > 3) rng_state = (uint32_t)strtoul(argv[3], NULL, 0) | 1;
    return cases(atoi(argv[2]));
  }
  if (argc > 1 && !strcmp(argv[1], "solve")) return solve(argc, argv);
  if (argc > 1 && !strcmp(argv[1], "beam")) return beam(argc, argv);
  if (argc > 1 && !strcmp(argv[1], "run")) return run(argc, argv);
  if (argc > 2 && !strcmp(argv[1], "fuzz")) { // a longer soak: fuzz KEYS [SEED]. keys, then a damaged save for every 400 of them
    if (argc > 3) rng_state = (uint32_t)strtoul(argv[3], NULL, 0) | 1;
    test_fuzz(atoi(argv[2]));
    if (!fails) test_save_fuzz(atoi(argv[2]) / 400);
    return fails ? 1 : 0;
  }
  if (argc > 2 && !strcmp(argv[1], "golden")) {
    test_golden(argv[2], true);
    return fails ? 1 : 0;
  }
  test_world();
  if (!fails) {
    test_golden(argc > 1 ? argv[1] : "test/golden.txt", false);
    test_proofs();
    test_gates();
    test_rules();
    test_shade();
    test_grid();
    test_waves();
    test_full();
    test_spent();
    test_twice();
    test_bosses();
    test_turned();
    test_cut();
    test_new_item();
    test_crack();
    test_by();
    test_practice();
    test_rewind();
    test_void();
    test_search();
    test_over();
    test_reel();
    test_log();
    test_mill();
    test_court();
    test_tower();
    test_lode();
    test_pass();
    test_gloam();
    test_marks();
    test_replay();
    test_save();
    test_save_old();
    test_cards();
    test_whys();
    test_back();
    test_blanked();
    test_fuzz(400000);
    test_save_fuzz(400);
  }
  printf("%d checks, %d failed\n", checks, fails);
  return fails ? 1 : 0;
}
