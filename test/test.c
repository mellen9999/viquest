// tests for the core. no framework: every CHECK that fails prints a line and the run exits 1.
//   viquest-test test/golden.txt        run everything
//   viquest-test play SCREEN KEYS       show a screen after typing KEYS (for writing proofs)
//   viquest-test cases N                print N random engine cases for tools/golden.sh
//   viquest-test solve SCREEN [KEYS] [DEPTH]   search for the shortest unhurt way through (finds par)
//   viquest-test run KEYS|N [trace]     play from the title: KEYS, or the first N keys of the embedded replay
#include "game.h"
#include "item.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails, checks;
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
  v->keys = ~0u;
  buf_push(&v->buf, 0, (Cell){'a', 0, 0}); // as the answer key does it: every case starts with x as the last change
  vi_key(v, 'x');
  vi_fresh(v);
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
static void test_golden(const char *path) {
  FILE *f = fopen(path, "r");
  CHECK(f != NULL, "cannot open %s (run: make golden)", path);
  if (!f) return;
  char line[4096], got[BUF_ROWS * (BUF_COLS + 2)];
  int n = 0, full = 0;
  static Vi v;
  while (fgets(line, sizeof line, f)) {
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
    if (k != 4) continue;
    int r, c, er, ec;
    if (sscanf(fld[1], "%d,%d", &r, &c) != 2 || sscanf(fld[4], "%d,%d", &er, &ec) != 2) continue;
    load_text(&v, fld[0]);
    v.cur = (Pos){r, c};
    v.want = c;
    for (const char *s = fld[2]; *s;) { // commands are split by spaces. a real space key is <Space>
      if (*s == ' ') {
        s++;
      } else if (!strncmp(s, "<F5>", 4)) { // typed text follows: skip it when the command did not start insert mode
        s += 4;
        if (v.mode != MODE_INSERT) s += strcspn(s, " ");
      } else {
        vi_key(&v, keys_next(&s));
      }
    }
    if (v.full || v.wart) { // outgrew the engine's buffer, or met the one vim habit left out on purpose: proves nothing
      full++;
      continue;
    }
    dump_text(&v, got, sizeof got);
    CHECK(!strcmp(got, fld[3]) && v.cur.r == er && v.cur.c == ec,
          "golden: [%s] at %d,%d keys [%s]: vim [%s] %d,%d  ours [%s] %d,%d", fld[0], r, c, fld[2], fld[3], er, ec, got, v.cur.r, v.cur.c);
    n++;
  }
  fclose(f);
  CHECK(n >= 100, "golden: only %d cases in %s", n, path);
  CHECK(full * 50 <= n, "golden: %d cases were set aside", full);
  printf("golden: %d cases, %d more set aside\n", n, full);
}

static void feed(const char *keys) {
  for (int k; (k = keys_next(&keys));) game_key(&g, k);
}

// what the hero is sure to hold on a screen: the start kit plus what the data promises
static uint32_t kit_of(const ScrDef *d) { return 1u << IT_HANDS | 1u << IT_KNIFE | d->kit; }

// how many of the three message lines a text needs once wrapped by words
static int lines_needed(const char *t) {
  const size_t max = sizeof g.msg[0] - 1;
  int n = 0;
  while (*t) {
    size_t len = strlen(t), cut = len;
    if (len > max) {
      cut = max;
      while (cut > 0 && t[cut] != ' ') cut--;
      if (cut == 0) cut = max;
    }
    n++;
    t += cut;
    while (*t == ' ') t++;
  }
  return n;
}

static void test_world(void) {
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
    CHECK(lines_needed(d->say) <= 3, "%s: say does not fit the three message lines", d->name);
    CHECK(lines_needed(d->hint) <= 3, "%s: hint does not fit the three message lines", d->name);
    CHECK(strlen(d->title) <= 22, "%s: title is too long for the top bar", d->name);
    CHECK(d->rows <= RM_ROWS && d->cols <= RM_COLS, "%s: %dx%d does not fit the map pane", d->name, d->cols, d->rows);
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
  for (int i = 0; i < IT_N; i++) CHECK(strlen(item_name[i]) + strlen(item_blurb[i]) <= 34, "item card headline too long: %s", item_name[i]);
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
    room_enter(&g, i, d->enter);
    feed(d->solve);
    if (d->leave) {
      CHECK(g.scr == d->door[d->leave].to_scr, "%s: proof did not leave by door %d (in %s, %d keys)", d->name, d->leave, g.w.scr[g.scr].name, g.steps);
      CHECK(g.medal[i] == MEDAL_GOLD && g.best[i] == d->par, "%s: proof took %d keys, par says %d", d->name, g.best[i], d->par);
    } else {
      CHECK(g.state == ST_CARD && g.heart_taken[i] && g.steps == d->par, "%s: proof did not take the heart in %d keys (%d)", d->name, d->par, g.steps);
    }
    CHECK(g.hearts >= START_HEARTS && g.deaths == 0, "%s: proof got hurt", d->name);
    n++;
  }
  printf("proofs: %d screens\n", n);
}

// what can be reached on foot from door 1 (or the @), never stepping on the void.
// the real engine does the walking, so short rows and the column j and k remember count as they do in play
static void walkable(int scr, bool seen[RM_ROWS][RM_COLS]) {
  enum { W = RM_COLS + 1 };
  static bool done[RM_ROWS][RM_COLS][W + 1];
  static struct { Pos p; int want; } q[RM_ROWS * RM_COLS * (W + 1)];
  const ScrDef *d = &g.w.scr[scr];
  g.items = 1u << IT_HANDS;
  g.state = ST_PLAY;
  g.scr = -1;
  room_enter(&g, scr, d->door[1].used ? 1 : 0);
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
    for (const char *k = "hjkl"; *k; k++) {
      g.vi.cur = p;
      g.vi.want = want;
      vi_key(&g.vi, *k);
      Pos n = g.vi.cur;
      int nw = g.vi.want > W ? W : g.vi.want;
      const Cell *x = buf_at(&g.vi.buf, n);
      if ((x && (x->kind == KD_VOID || x->kind == KD_RING)) || done[n.r][n.c][nw]) continue;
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
    for (int r = 0; r < d->rows; r++)
      for (int c = 0; c < d->cols; c++) {
        char t = d->tag[r][c];
        int kind = tag_kind(t);
        if (kind == KD_DOOR) {
          bool far = d->far >> (t - '0') & 1;
          bool want_far = far || d->door[t - '0'].hook;
          CHECK(seen[r][c] != want_far, "%s: door %c %s on foot", d->name, t, want_far ? "can be reached" : "cannot be reached");
        } else if (kind == KD_HEART) {
          CHECK(seen[r][c] != d->far_heart, "%s: the heart %s on foot", d->name, d->far_heart ? "can be reached" : "cannot be reached");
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
  room_enter(&g, i, g.w.scr[i].door[1].used && strcmp(name, "hut") ? 1 : 0);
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
  in_room("hut", "2jyyP");
  CHECK(g.vi.buf.n == 6 && cells_of(KD_DOOR) == 1, "rules: a door was copied by yy and P (%d doors)", cells_of(KD_DOOR));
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

  in_room("hut", "2j5la");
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
  CHECK(room_locks(&g, true) == 0 && strstr(g.msg[2], "post"), "rules: cutting a lock's post went unsaid: %s", g.msg[2]);
  feed("u");
  CHECK(!g.warned && cells_of(KD_LOCK) == 2, "rules: u did not mend the cut post");
  in_room("page3", "4jjA<Space>open<Space><Space><Esc>jIit<Space><Esc>0i<Space><Space><Esc>");
  CHECK(room_locks(&g, true) == 1, "rules: blanks at the ends of a lock's rows were counted");
  in_room("page6", "3jdd");
  CHECK(g.hearts == START_HEARTS - 2, "rules: two blots left standing did not strike back (%d hearts)", g.hearts);

  in_room("hut", "wK");
  CHECK(strstr(g.msg[1], "hit point") || strstr(g.msg[2], "hit point"), "rules: K on a monster does not say what it is: %s", g.msg[2]);

  // u after a walker has moved on: it must not be there twice, and the stale copy is not a kill
  in_room("field", "x");
  int rats = room_foes(&g);
  feed("jjkku");
  int now = 0;
  for (int i = 1; i <= g.nth; i++) now += g.th[i].kind == KD_WALKER && g.th[i].hp > 0;
  CHECK(cells_of(KD_WALKER) == now && room_foes(&g) <= rats, "rules: u left a walker in two places (%d cells, %d alive)", cells_of(KD_WALKER), now);
}

// true when the text is on the screen as drawn, within one row
static bool drawn(const char *t) {
  static Screen s;
  game_draw(&g, &s);
  for (int r = 0; r < SCR_H; r++) {
    char row[SCR_W + 1] = {0};
    for (int c = 0; c < SCR_W; c++) row[c] = s.px[r][c].ch >= 32 && s.px[r][c].ch < 127 ? (char)s.px[r][c].ch : '?';
    if (strstr(row, t)) return true;
  }
  return false;
}

// page through the codex with these keys held: each key is shown once, its plain way on the same page
static void codex_walk(uint32_t keys) {
  in_room("hut", "");
  g.vi.keys = keys;
  feed(":keys<CR>");
  int held = 0, seen = 0, pages = 0;
  for (int i = 0; i < SK_N; i++) held += keys >> i & 1;
  for (; g.state == ST_CARD && pages < SK_N; pages++) {
    for (int i = 0; i < SK_N; i++) {
      if (!(keys >> i & 1) || !drawn(key_help[i])) continue;
      seen++;
      CHECK(!key_plain[i][0] || drawn(key_plain[i]), "plain: the codex cut %s off from its plain way", key_keys[i]);
    }
    static Screen s;
    game_draw(&g, &s);
    bool spill = false; // the row between the list and the enter line stays empty
    for (int c = 1; c < SCR_W - 1; c++) spill |= s.px[3 + CODEX_ROWS][c].ch != ' ';
    CHECK(!spill, "plain: page %d of the codex ran past its foot", pages + 1);
    feed("<CR>");
  }
  CHECK(seen == held && g.state == ST_PLAY, "plain: the codex showed %d of %d keys in %d pages", seen, held, pages);
}

// keys a small vi lacks carry a plain way. it has to fit, be shown, and work in the rooms that teach the key
static void test_plain(void) {
  for (int i = 0; i < SK_N; i++) CHECK(strlen(key_plain[i]) <= 44, "plain way too long for the codex: %s", key_plain[i]);
  for (int it = 0; it < IT_N; it++) {
    int lines = 1;
    for (int i = 0; i < SK_N; i++)
      if (key_item[i] == it) lines += 2 + (key_plain[i][0] != 0);
    CHECK(lines <= RM_ROWS - 3, "the %s card needs %d lines, the pane holds %d", item_name[it], lines, RM_ROWS - 3);
  }
  in_room("glass1", "w");
  CHECK(g.state == ST_CARD && drawn(key_plain[SK_OBJECT]), "plain: the lens card does not name the plain way");
  codex_walk(~0u >> (32 - SK_N));
  uint32_t drop = 0; // leave thirteen one-row keys ahead of the lens, which needs two rows
  for (int i = SK_OBJECT - 1, n = SK_OBJECT - (CODEX_ROWS - 1); n > 0; i--, n--) drop |= 1u << i;
  codex_walk((~0u >> (32 - SK_N)) & ~drop);

  in_room("glass1", "4j5lbcwopen<Esc>");
  CHECK(room_clear(&g), "plain: bcw did not do the work of ciw");
  in_room("glass4", "5j{d}");
  CHECK(room_clear(&g), "plain: {d} did not do the work of dap");
  in_room("jar4", "2j$b\"ayeGf[ldt]\"aP");
  CHECK(room_clear(&g), "plain: a named bottle did not do the work of \"0");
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
  game_init(&h);
  CHECK(game_save(&h, b, sizeof b) == 0, "save: a game not yet started was saved");
}

static void check_screen(const Screen *s) {
  for (int r = 0; r < SCR_H; r++)
    for (int c = 0; c < SCR_W; c++) {
      Px p = s->px[r][c];
      bool glyph = (p.ch >= 32 && p.ch < 127) || p.ch == G_H || p.ch == G_V || p.ch == G_TL || p.ch == G_TR || p.ch == G_BL ||
                   p.ch == G_BR || p.ch == G_LT || p.ch == G_RT || p.ch == G_HEART || p.ch == G_DOT;
      if (!glyph || p.fg > 7 || p.bg > 7 || p.attr > 15) {
        CHECK(false, "draw: bad cell %d,%d ch %x fg %d bg %d attr %d", r, c, p.ch, p.fg, p.bg, p.attr);
        return;
      }
    }
}

// random keys, forever-ish. the sanitizers catch memory errors, the checks catch broken promises
static void test_fuzz(int rounds) {
  static const char keys[] = "hjklhjklwbeWBExX0123456789:K\r\x1b\x7f qze!$%~[dddDfftT;,gG{}^0or>~"
                             "iaIAoOcCsSyYpPuu..JJr~\"\"abiw()[]{}<>'`\x12\x12\x1b\x1b\x1b\x1b";
  static Screen s;
  game_init(&g);
  for (int i = 0; i < rounds; i++) {
    if (g.state == ST_QUIT || rng() % 5000 == 0) {
      game_init(&g);
      if (rng() % 2) g.items = ~0u;
    }
    int k = rng() % 40 == 0 ? (int)(rng() % 300) : keys[rng() % (sizeof keys - 1)];
    if (g.state != ST_PLAY && rng() % 2) k = K_ENTER;
    if (g.state == ST_PLAY && rng() % 3000 == 0) room_enter(&g, (int)(rng() % (uint32_t)g.w.n), (int)(rng() % 3));
    game_key(&g, k);
    if (g.state == ST_PLAY) {
      const Buf *b = &g.vi.buf;
      Pos p = g.vi.cur;
      bool inside = p.r >= 0 && p.r < b->n && p.c >= 0 && p.c <= b->row[p.r].len;
      if (!inside || g.hearts > g.max_hearts || g.hearts < 1 || b->n < 1 || b->n > BUF_ROWS) {
        CHECK(false, "fuzz: round %d cursor %d,%d rows %d hearts %d/%d", i, p.r, p.c, b->n, g.hearts, g.max_hearts);
        return;
      }
    }
    if (i % 64 == 0) {
      game_draw(&g, &s);
      check_screen(&s);
    }
  }
  printf("fuzz: %d keys\n", rounds);
}

static void show(void) {
  const Buf *b = &g.vi.buf;
  printf("%s  hearts %d/%d  steps %d  flow %d  state %d  foes %d\n", g.w.scr[g.scr].name, g.hearts, g.max_hearts, g.steps, g.flow, g.state, room_foes(&g));
  for (int r = 0; r < b->n; r++) {
    printf("%2d |", r);
    for (int c = 0; c < b->row[r].len; c++) putchar(g.vi.cur.r == r && g.vi.cur.c == c ? '@' : b->row[r].c[c].ch);
    puts("|");
  }
  printf("   %s\n   %s\n   %s\n", g.msg[0], g.msg[1], g.msg[2]);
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
  if (argc < 4 || !game_init(&g)) return puts("usage: play SCREEN KEYS [trace|picture]"), 2;
  int i = world_find(&g.w, argv[2]);
  if (i < 0) return puts("no such screen"), 2;
  g.items = kit_of(&g.w.scr[i]);
  g.state = ST_PLAY;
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
  if (argc < 3 || !game_init(&g)) return puts("usage: run KEYS|N [trace]"), 2;
  const char *s = argv[2];
  int limit = atoi(s), n = 0;
  if (limit > 0) s = g.w.replay;
  for (int k; (k = keys_next(&s)) && (limit <= 0 || n < limit); n++) {
    game_key(&g, k);
    if (argc > 3 && g.scr >= 0) show();
  }
  if (g.scr >= 0) show();
  printf("%d keys played, deaths %d, card %d\n", n, g.deaths, g.state == ST_CARD ? g.card : -1);
  return 0;
}

// ---- the par finder: breadth-first over every key sequence, shortest unhurt way out wins ----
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
  MIX(g.opened[g.scr]); MIX(g.items);
  MIX(g.w.scr[g.scr].regrow > 1 ? g.tick % g.w.scr[g.scr].regrow : 0);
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
          printf("%s: par %d  ", d->name, depth);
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

// random buffers and key sequences inside the grammar the engine claims to know.
// commands are split by spaces, one command per token: vim drops what was typed ahead when a command fails
static const char gen_alpha[] = "ab_c1  .,(x  -  )[]{}ab  ";
static const char gen_quoted[] = "ab \"c\" 'x' <a> (b) \"  ' ";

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
  static const char typed[] = "abxy_ ( ).\"";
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

static void gen_cmd(bool old) {
  uint32_t kind = rng() % (old ? 20 : 64);
  if (kind < 9) {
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

// the first `old` cases use only the surface keys (moves and cuts), the rest the whole grammar
static int cases(int n) {
  int old = n < 6000 ? n / 2 : 6000;
  for (int i = 0; i < n; i++) {
    int rows = 1 + (int)(rng() % 5);
    char text[400] = "";
    size_t o = 0;
    int len[5];
    const char *alpha = i >= old && rng() % 4 == 0 ? gen_quoted : gen_alpha;
    size_t na = strlen(alpha);
    for (int r = 0; r < rows; r++) {
      if (r) text[o++] = '\\', text[o++] = 'n';
      uint32_t shape = rng() % 10;
      len[r] = shape == 0 ? 0 : (int)(rng() % 14);
      int indent = shape == 1 ? len[r] : shape < 4 ? (int)(rng() % 4) : 0; // empty rows, blank rows, indented rows
      for (int c = 0; c < len[r]; c++) text[o++] = c < indent ? ' ' : alpha[rng() % na];
    }
    text[o] = 0;
    int r = (int)(rng() % (uint32_t)rows), c = len[r] ? (int)(rng() % (uint32_t)len[r]) : 0;
    printf("%s\t%d,%d\t", text, r, c);
    for (int k = 1 + (int)(rng() % 4); k > 0; k--) {
      gen_cmd(i < old);
      if (k > 1) putchar(' ');
    }
    putchar('\n');
  }
  return 0;
}

int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "play")) return play(argc, argv);
  if (argc > 2 && !strcmp(argv[1], "cases")) return cases(atoi(argv[2]));
  if (argc > 1 && !strcmp(argv[1], "solve")) return solve(argc, argv);
  if (argc > 1 && !strcmp(argv[1], "run")) return run(argc, argv);
  if (argc > 2 && !strcmp(argv[1], "fuzz")) { // a longer soak: fuzz KEYS [SEED]
    if (argc > 3) rng_state = (uint32_t)strtoul(argv[3], NULL, 0) | 1;
    test_fuzz(atoi(argv[2]));
    return fails ? 1 : 0;
  }
  test_world();
  if (!fails) {
    test_golden(argc > 1 ? argv[1] : "test/golden.txt");
    test_proofs();
    test_gates();
    test_rules();
    test_plain();
    test_replay();
    test_save();
    test_fuzz(400000);
  }
  printf("%d checks, %d failed\n", checks, fails);
  return fails ? 1 : 0;
}
