// the flow around the rooms: title, cards, the : line, and where each key goes.
#include "game.h"
#include "item.h"
#include <string.h>

bool game_init(Game *g) {
  memset(g, 0, sizeof *g);
  if (!world_parse(&g->w, world_src)) return false;
  g->state = ST_TITLE;
  g->scr = -1;
  g->last_kill = -1;
  g->hearts = g->max_hearts = START_HEARTS;
  g->items = 1u << IT_HANDS | 1u << IT_KNIFE;
  return true;
}

static void hint(Game *g) {
  const char *h = g->w.scr[g->scr].hint;
  game_say(g, "%s", *h ? h : "nothing more to say about this place.");
}

static void run_cmd(Game *g) {
  const char *c = g->cmdline;
  static const char *const quit[] = {"q", "q!", "wq", "x", "qa", "qa!"};
  for (unsigned i = 0; i < sizeof quit / sizeof *quit; i++)
    if (!strcmp(c, quit[i])) {
      g->state = ST_QUIT;
      return;
    }
  if (!strcmp(c, "e!")) {
    room_enter(g, g->scr, g->entry_door);
    game_say(g, "the room winds back to how you found it.");
  } else if (!strcmp(c, "h") || !strcmp(c, "help")) {
    hint(g);
  } else if (*c) {
    game_say(g, "E492: not an editor command: %s", c);
  }
}

static void cmd_key(Game *g, int k) {
  size_t n = strlen(g->cmdline);
  if (k == K_ENTER) {
    g->cmd = false;
    run_cmd(g);
  } else if (k == K_ESC || k == K_CTRL_C || (k == K_BS && n == 0)) {
    g->cmd = false;
  } else if (k == K_BS) {
    g->cmdline[n - 1] = 0;
  } else if (k >= 32 && k < 127 && n + 1 < sizeof g->cmdline) {
    g->cmdline[n] = (char)k;
    g->cmdline[n + 1] = 0;
  }
}

static void play_key(Game *g, int k) {
  if (g->cmd) {
    cmd_key(g, k);
    return;
  }
  if (vi_idle(&g->vi) && k == ':') {
    g->cmd = true;
    g->cmdline[0] = 0;
    return;
  }
  if (vi_idle(&g->vi) && k == 'K') {
    hint(g);
    return;
  }
  if (k >= K_OTHER) {
    game_say(g, "arrows are dead here. walk with h j k l.");
    return;
  }
  Pos before = g->vi.cur;
  const Cell *at = buf_at(&g->vi.buf, before);
  Cell under = at ? *at : (Cell){0};
  int ev = vi_key(&g->vi, k);
  if (ev & EV_LOCKED) {
    game_say(g, "you need the %s for that. (%s)", item_name[key_item[g->vi.locked]], key_keys[g->vi.locked]);
  } else if (ev & EV_NOKEY) {
    if (k > 32 && k < 127) game_say(g, "%c does nothing here yet.", k);
  } else {
    room_tick(g, before, under); // every key that vi took is one tick of the world
  }
}

void game_key(Game *g, int k) {
  switch (g->state) {
  case ST_TITLE:
    if (k == K_ENTER) {
      g->state = ST_PLAY;
      room_enter(g, 0, 0);
    } else if (k == 'q') {
      g->state = ST_QUIT;
    }
    break;
  case ST_CARD:
    if (k != K_ENTER) break;
    g->state = ST_PLAY;
    if (g->card == CARD_DEAD) { // back to the door of this place, three hearts
      g->hearts = START_HEARTS;
      g->flow = 0;
      room_enter(g, g->resp_scr, g->resp_door);
    }
    break;
  case ST_PLAY:
    play_key(g, k);
    break;
  }
}

bool game_selfcheck(Game *g) {
  if (!game_init(g)) return false;
  const char *s = g->w.replay;
  for (int k; (k = keys_next(&s));) game_key(g, k);
  return g->ended && g->state == ST_PLAY;
}
