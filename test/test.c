// tests for the core. no framework: every CHECK that fails prints a line and the run exits 1.
//   viquest-test test/golden.txt        run everything
//   viquest-test play SCREEN KEYS       show a screen after typing KEYS (for writing proofs)
//   viquest-test cases N                print N random engine cases for tools/golden.sh
//   viquest-test solve SCREEN [KEYS] [DEPTH]   search for the shortest unhurt way through (finds par)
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
  memset(v, 0, sizeof *v);
  buf_clear(&v->buf);
  v->keys = ~0u;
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
  char line[1024], got[512];
  int n = 0;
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
    for (const char *s = fld[2]; *s; s++) vi_key(&v, (unsigned char)*s);
    dump_text(&v, got, sizeof got);
    CHECK(!strcmp(got, fld[3]) && v.cur.r == er && v.cur.c == ec,
          "golden: [%s] at %d,%d keys [%s]: vim [%s] %d,%d  ours [%s] %d,%d", fld[0], r, c, fld[2], fld[3], er, ec, got, v.cur.r, v.cur.c);
    n++;
  }
  fclose(f);
  CHECK(n >= 100, "golden: only %d cases in %s", n, path);
  printf("golden: %d cases\n", n);
}

static void feed(const char *keys) {
  for (int k; (k = keys_next(&keys));) game_key(&g, k);
}

// items the hero holds on reaching screen i: the start kit plus every chest on the way
static uint32_t items_at(const World *w, int i) {
  uint32_t it = 1u << IT_HANDS | 1u << IT_KNIFE;
  for (int k = 0; k < i; k++)
    if (w->scr[k].chest >= 0) it |= 1u << w->scr[k].chest;
  return it;
}

static void test_world(void) {
  CHECK(game_init(&g), "world: %s", g.w.err);
  for (int i = 0; i < g.w.n; i++) {
    const ScrDef *d = &g.w.scr[i];
    CHECK(d->title[0] && d->zone[0] && d->say[0] && d->hint[0], "%s: needs title, zone, say and hint", d->name);
    CHECK(d->rows <= RM_ROWS && d->cols <= RM_COLS, "%s: %dx%d does not fit the map pane", d->name, d->cols, d->rows);
    for (int k = 1; k <= MAX_DOOR; k++) {
      const DoorDef *o = &d->door[k];
      if (!o->used) continue;
      const DoorDef *back = &g.w.scr[o->to_scr].door[o->to_door];
      CHECK(back->used && back->to_scr == i && back->to_door == k, "%s: door %d is not answered by %s door %d", d->name, k, o->to_name, o->to_door);
    }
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
    g.items = items_at(&g.w, i);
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

// what can be reached on foot from door 1 (or the @), never stepping on the void
static void walkable(const ScrDef *d, bool seen[RM_ROWS][RM_COLS]) {
  Pos q[RM_ROWS * RM_COLS];
  int head = 0, tail = 0;
  memset(seen, 0, sizeof(bool) * RM_ROWS * RM_COLS);
  for (int r = 0; r < d->rows && !tail; r++)
    for (int c = 0; c < d->cols && !tail; c++)
      if (d->tag[r][c] == '1' || d->tag[r][c] == '@') {
        seen[r][c] = true;
        q[tail++] = (Pos){r, c};
      }
  while (head < tail) {
    Pos p = q[head++];
    static const int dr[] = {0, 0, 1, -1}, dc[] = {1, -1, 0, 0};
    for (int k = 0; k < 4; k++) {
      int r = p.r + dr[k], c = p.c + dc[k];
      if (r < 0 || r >= d->rows || c < 0 || c >= d->cols || seen[r][c] || d->tag[r][c] == 'V') continue;
      seen[r][c] = true;
      q[tail++] = (Pos){r, c};
    }
  }
}

// the void really gates what it claims to gate, and nothing else is cut off by accident
static void test_gates(void) {
  game_init(&g);
  bool seen[RM_ROWS][RM_COLS];
  for (int i = 0; i < g.w.n; i++) {
    const ScrDef *d = &g.w.scr[i];
    walkable(d, seen);
    for (int r = 0; r < d->rows; r++)
      for (int c = 0; c < d->cols; c++) {
        char t = d->tag[r][c];
        int kind = tag_kind(t);
        if (kind == KD_DOOR) {
          bool far = d->far == t - '0';
          CHECK(seen[r][c] != far, "%s: door %c %s on foot", d->name, t, far ? "can be reached" : "cannot be reached");
        } else if (kind == KD_HEART) {
          CHECK(seen[r][c] != d->far_heart, "%s: the heart %s on foot", d->name, d->far_heart ? "can be reached" : "cannot be reached");
        } else if (kind == KD_CHEST) {
          CHECK(seen[r][c], "%s: the chest cannot be reached on foot", d->name);
        }
      }
  }
}

static void test_replay(void) {
  CHECK(game_selfcheck(&g), "replay: stopped in %s, state %d", g.scr >= 0 ? g.w.scr[g.scr].name : "title", g.state);
  CHECK(g.deaths == 0, "replay: died %d times", g.deaths);
  CHECK(g.items & (1u << IT_BOOTS), "replay: never found the boots");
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
  static const char keys[] = "hjklhjklwbeWBExX0123456789:K\r\x1b\x7f qze!$%~[";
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

static int play(int argc, char **argv) {
  if (argc < 4 || !game_init(&g)) return puts("usage: play SCREEN KEYS [trace]"), 2;
  int i = world_find(&g.w, argv[2]);
  if (i < 0) return puts("no such screen"), 2;
  g.items = items_at(&g.w, i);
  g.state = ST_PLAY;
  room_enter(&g, i, g.w.scr[i].solve[0] ? g.w.scr[i].enter : 1);
  show();
  for (const char *s = argv[3]; *s;) {
    game_key(&g, keys_next(&s));
    if (argc > 4) show();
  }
  show();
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
  MIX(g.tick - g.last_kill > FLOW_GAP ? 99 : g.tick - g.last_kill);
  MIX(g.opened[g.scr]); MIX(g.items);
  for (int i = 1; i <= g.nth; i++) MIX(g.th[i].hp * 2 + g.th[i].wound);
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
  g.items = items_at(&g.w, scr);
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
      char path[64];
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
          char out[64];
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

// random buffers and key sequences inside the grammar the engine claims to know
static int cases(int n) {
  static const char alpha[] = "ab_c1  .,(x  -  ";
  static const char cmds[] = "hjklwbeWBExX";
  for (int i = 0; i < n; i++) {
    int rows = 1 + (int)(rng() % 4);
    char text[200] = "";
    size_t o = 0;
    int len[4];
    for (int r = 0; r < rows; r++) {
      if (r) text[o++] = '\\', text[o++] = 'n';
      len[r] = (int)(rng() % 14);
      for (int c = 0; c < len[r]; c++) text[o++] = alpha[rng() % (sizeof alpha - 1)];
    }
    text[o] = 0;
    int r = (int)(rng() % (uint32_t)rows), c = len[r] ? (int)(rng() % (uint32_t)len[r]) : 0;
    printf("%s\t%d,%d\t", text, r, c);
    for (int k = 1 + (int)(rng() % 5); k > 0; k--) {
      if (rng() % 3 == 0) printf("%d", 1 + (int)(rng() % 12));
      putchar(cmds[rng() % (sizeof cmds - 1)]);
    }
    putchar('\n');
  }
  return 0;
}

int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "play")) return play(argc, argv);
  if (argc > 2 && !strcmp(argv[1], "cases")) return cases(atoi(argv[2]));
  if (argc > 1 && !strcmp(argv[1], "solve")) return solve(argc, argv);
  test_world();
  if (!fails) {
    test_golden(argc > 1 ? argv[1] : "test/golden.txt");
    test_proofs();
    test_gates();
    test_replay();
    test_fuzz(400000);
  }
  printf("%d checks, %d failed\n", checks, fails);
  return fails ? 1 : 0;
}
