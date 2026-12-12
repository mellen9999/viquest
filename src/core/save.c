// the hero as a few lines of text: what they hold, what they opened, where they wake.
// screens and items go by name, so a save outlives changes to the world's order.
// the last line is a checksum of everything before it; a save that fails it is not used.
#include "game.h"
#include "item.h"
#include <stdio.h>
#include <string.h>

static unsigned sum(const char *s, size_t n) {
  unsigned h = 2166136261u;
  for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)s[i]) * 16777619u;
  return h;
}

size_t game_save(const Game *g, char *out, size_t n) {
  if (g->scr < 0) return 0;
  static const char *const medal[] = {"none", "bronze", "silver", "gold", "star"};
  size_t o = 0;
#define PUT(...) \
  do { \
    int k = snprintf(out + o, n - o, __VA_ARGS__); \
    if (k < 0 || (size_t)k >= n - o) return 0; \
    o += (size_t)k; \
  } while (0)
  PUT("viquest save 1\n");
  PUT("hearts %d\ndeaths %d\n", g->max_hearts, g->deaths);
  for (int i = 0; i < IT_N; i++)
    if (g->items & (1u << i)) PUT("item %s\n", item_name[i]);
  PUT("at %s %d\n", g->w.scr[g->resp_scr].name, g->resp_door);
  if (g->ended) PUT("ended\n");
  for (int i = 0; i < g->w.n; i++)
    if (g->opened[i] || g->chest_taken[i] || g->heart_taken[i] || g->medal[i])
      PUT("room %s %s %d%s%s%s\n", g->w.scr[i].name, medal[g->medal[i]], g->best[i], g->opened[i] ? " open" : "",
          g->chest_taken[i] ? " chest" : "", g->heart_taken[i] ? " heart" : "");
  PUT("sum %08x\n", sum(out, o));
#undef PUT
  return o;
}

static bool apply(Game *g, const char *text) {
  const char *tail = strstr(text, "\nsum ");
  unsigned want = 0;
  if (strncmp(text, "viquest save 1\n", 15) || !tail || sscanf(tail + 5, "%8x", &want) != 1) return false;
  if (sum(text, (size_t)(tail + 1 - text)) != want) return false;

  bool placed = false;
  for (const char *s = text; s < tail;) {
    char line[80], a[20] = "", b[20] = "", flags[40] = "";
    size_t len = strcspn(s, "\n");
    snprintf(line, sizeof line, "%.*s", (int)(len < sizeof line - 1 ? len : sizeof line - 1), s);
    s += len + 1;
    int v = 0, i;
    if (sscanf(line, "hearts %d", &v) == 1) {
      if (v < START_HEARTS || v > 40) return false;
      g->max_hearts = v;
    } else if (sscanf(line, "deaths %d", &v) == 1) {
      g->deaths = v < 0 ? 0 : v;
    } else if (sscanf(line, "item %19s", a) == 1) {
      if ((i = item_find(a)) >= 0) g->items |= 1u << i;
    } else if (sscanf(line, "at %19s %d", a, &v) == 2) {
      if ((i = world_find(&g->w, a)) >= 0 && v >= 0 && v <= MAX_DOOR && (v == 0 || g->w.scr[i].door[v].used)) {
        g->resp_scr = i;
        g->resp_door = v;
        placed = true;
      }
    } else if (!strcmp(line, "ended")) {
      g->ended = true;
    } else if (sscanf(line, "room %19s %19s %d%39[^\n]", a, b, &v, flags) >= 3) {
      if ((i = world_find(&g->w, a)) < 0) continue; // a screen this version no longer has
      static const char *const medal[] = {"none", "bronze", "silver", "gold", "star"};
      for (int m = 0; m < 5; m++)
        if (!strcmp(b, medal[m])) g->medal[i] = (uint8_t)m;
      g->best[i] = v < 0 ? 0 : v;
      g->opened[i] = strstr(flags, " open") != NULL;
      g->chest_taken[i] = strstr(flags, " chest") != NULL;
      g->heart_taken[i] = strstr(flags, " heart") != NULL;
    }
  }
  if (!placed) { // the screen they slept on is gone: wake at the start, keeping what they hold
    g->resp_scr = 0;
    g->resp_door = 0;
  }
  g->hearts = g->max_hearts;
  g->resumed = true;
  return true;
}

bool game_load(Game *g, const char *text) {
  if (apply(g, text)) return true;
  game_init(g);
  return false;
}
