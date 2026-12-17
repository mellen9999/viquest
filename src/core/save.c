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
  size_t o = 0;
#define PUT(...) \
  do { \
    int k = snprintf(out + o, n - o, __VA_ARGS__); \
    if (k < 0 || (size_t)k >= n - o) return 0; \
    o += (size_t)k; \
  } while (0)
  PUT("viquest save 2\n");
  // hearts: all the hero can have. now: what a resume wakes them with. the hearts they have, and no fewer
  // than a death leaves, or dying would be the better way out of a fight
  PUT("hearts %d\nnow %d\ndeaths %d\n", g->max_hearts, g->hearts < START_HEARTS ? START_HEARTS : g->hearts, g->deaths);
  for (int i = 0; i < IT_N; i++)
    if (g->items & (1u << i)) PUT("item %s\n", item_name[i]);
  PUT("at %s %d\n", g->w.scr[g->resp_scr].name, g->resp_door);
  if (g->ended) PUT("ended\n");
  for (int i = 0; i < g->w.n; i++)
    if (g->seen[i] || g->opened[i] || g->chest_taken[i] || g->heart_taken[i] || g->picked[i] || g->unlocked[i])
      PUT("room %s doors %d%s%s%s%s%s\n", g->w.scr[i].name, g->unlocked[i], g->seen[i] ? " seen" : "", g->opened[i] ? " open" : "",
          g->chest_taken[i] ? " chest" : "", g->heart_taken[i] ? " heart" : "", g->picked[i] ? " pick" : "");
  for (int i = 0; i < g->w.nzone; i++)
    if (g->sigils[i] || g->chart[i]) PUT("zone %s sigils %d%s\n", g->w.zone[i], g->sigils[i], g->chart[i] ? " chart" : "");
  for (int i = 0; i < 26; i++)
    if (g->warp[i].scr >= 0) PUT("mark %c %s %d %d\n", 'A' + i, g->w.scr[g->warp[i].scr].name, g->warp[i].r, g->warp[i].c);
  PUT("sum %08x\n", sum(out, o));
#undef PUT
  return o;
}

// has the word, as a whole word
static bool flag(const char *flags, const char *word) {
  size_t n = strlen(word);
  for (const char *p = flags; (p = strstr(p, word)); p += n)
    if ((p == flags || p[-1] == ' ') && (p[n] == 0 || p[n] == ' ')) return true;
  return false;
}

static bool apply(Game *g, const char *text) {
  const char *tail = strstr(text, "\nsum ");
  unsigned want = 0;
  bool old = !strncmp(text, "viquest save 1\n", 15); // from before the grid: rooms had medals, the boots held the counts
  if ((!old && strncmp(text, "viquest save 2\n", 15)) || !tail || sscanf(tail + 5, "%8x", &want) != 1) return false;
  if (sum(text, (size_t)(tail + 1 - text)) != want) return false;

  bool placed = false;
  int now = -1; // the hearts the hero had. a save from before they were kept names none
  for (const char *s = text; s < tail;) {
    char line[120], a[20] = "", flags[80] = "";
    size_t len = strcspn(s, "\n");
    snprintf(line, sizeof line, "%.*s", (int)(len < sizeof line - 1 ? len : sizeof line - 1), s);
    s += len + 1;
    int v = 0, i, col = 0;
    char ch = 0;
    if (sscanf(line, "hearts %d", &v) == 1) {
      if (v < START_HEARTS || v > 40) return false;
      g->max_hearts = v;
    } else if (sscanf(line, "now %d", &v) == 1) {
      now = v < START_HEARTS ? START_HEARTS : v;
    } else if (sscanf(line, "deaths %d", &v) == 1) {
      g->deaths = v < 0 ? 0 : v;
    } else if (sscanf(line, "item %19s", a) == 1) {
      if ((i = item_find(a)) >= 0) g->items |= 1u << i;
      if (old && i == IT_BOOTS) g->items |= 1u << IT_TALLY;
    } else if (sscanf(line, "at %19s %d", a, &v) == 2) {
      if ((i = world_find(&g->w, a)) >= 0 && v >= 0 && v <= MAX_DOOR) {
        if (v && !g->w.scr[i].door[v].used) // the room was rebuilt since, and its doors renumbered: any way in will do
          for (v = 1; v <= MAX_DOOR && !g->w.scr[i].door[v].used; v++) {}
        if (v <= MAX_DOOR) {
          g->resp_scr = i;
          g->resp_door = v;
          placed = true;
        }
      }
    } else if (!strcmp(line, "ended")) {
      g->ended = true;
    } else if (sscanf(line, "room %19s %79[^\n]", a, flags) >= 1) {
      if ((i = world_find(&g->w, a)) < 0) continue; // a screen this version no longer has
      const char *doors = strstr(flags, "doors ");
      if (doors && sscanf(doors, "doors %d", &v) == 1) g->unlocked[i] = (uint8_t)(v & 0x7e);
      g->seen[i] = old || flag(flags, "seen");
      g->opened[i] = flag(flags, "open");
      g->chest_taken[i] = flag(flags, "chest");
      g->heart_taken[i] = flag(flags, "heart");
      g->picked[i] = flag(flags, "pick");
    } else if (sscanf(line, "mark %c %19s %d %d", &ch, a, &v, &col) == 4) {
      if (ch >= 'A' && ch <= 'Z' && (i = world_find(&g->w, a)) >= 0 && v >= 0 && v < BUF_ROWS && col >= 0 && col <= 30000)
        g->warp[ch - 'A'] = (Warp){(int16_t)i, (int16_t)v, (int16_t)col};
    } else if (sscanf(line, "zone %19s sigils %d%79[^\n]", a, &v, flags) >= 2) {
      for (i = 0; i < g->w.nzone; i++)
        if (!strcmp(g->w.zone[i], a)) {
          g->sigils[i] = (uint8_t)(v < 0 ? 0 : v > 9 ? 9 : v);
          g->chart[i] = flag(flags, "chart");
        }
    }
  }
  if (!placed) { // the screen they slept on is gone: wake at the start, keeping what they hold
    g->resp_scr = 0;
    g->resp_door = 0;
  }
  g->hearts = now < 0 || now > g->max_hearts ? g->max_hearts : now; // or :q and enter would heal for nothing
  g->resumed = true;
  return true;
}

bool game_load(Game *g, const char *text) {
  if (apply(g, text)) return true;
  game_init(g);
  return false;
}
