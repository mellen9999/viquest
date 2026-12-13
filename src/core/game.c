// the flow around the rooms: title, cards, the : line, and where each key goes.
#include "game.h"
#include "item.h"
#include <string.h>

bool game_init(Game *g) {
  memset(g, 0, sizeof *g);
  if (!world_parse(&g->w, world_src)) return false;
  vi_init(&g->vi);
  g->state = ST_TITLE;
  g->scr = -1;
  g->last_kill = g->last_hurt = -1;
  g->hearts = g->max_hearts = START_HEARTS;
  g->items = 1u << IT_HANDS | 1u << IT_KNIFE;
  return true;
}

static void hint(Game *g) {
  const char *h = g->w.scr[g->scr].hint;
  game_say(g, "%s", *h ? h : "nothing more to say about this place.");
}

// K looks at what is under the hero first, the way K looks up the word under the cursor
static void look(Game *g) {
  static const char *const what[] = {
    [KD_FOE] = "it stays where it is. every letter is a hit point: x cuts one, a bigger cut takes more.",
    [KD_WALKER] = "it steps toward you with every key. beside you it rears, then bites. standing on it pins it: x.",
    [KD_BOSS] = "it grows its letters back, and all of its kind here are one beast: cut one alone and the rest strike. take them in one stroke.",
    [KD_SPIT] = "it spits down its row at whoever stays in its sight for three keys. text in the way blinds it. here, on top of it, you are safe.",
    [KD_GROW] = "a thorn. it grows a letter back with every key. cut the whole word in one stroke.",
    [KD_FRIEND] = "no foe of yours. cutting it costs you a heart.",
    [KD_RING] = "a lamp on a ring. it holds only a hero who came by f t ; or ,",
    [KD_SCENE] = "only a thing to dash to. it does nothing.",
  };
  int id = room_lock_at(g, g->vi.cur);
  const Cell *x = buf_at(&g->vi.buf, g->vi.cur);
  if (id) room_tell(g, id);
  else if (x && x->kind < sizeof what / sizeof *what && what[x->kind]) game_say(g, "%s", what[x->kind]);
  else hint(g);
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
  } else if (!strcmp(c, "keys")) {
    g->state = ST_CARD;
    g->card = CARD_KEYS;
    g->card_arg = 0;
  } else if (!strcmp(c, "map")) {
    g->state = ST_CARD;
    g->card = CARD_MAP;
  } else if (!strcmp(c, "w")) {
    game_say(g, "the game saves itself as you go.");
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
    look(g);
    return;
  }
  if (k >= K_OTHER) {
    game_say(g, "arrows are dead here. walk with h j k l.");
    return;
  }
  if (g->vi.mode != MODE_INSERT) {
    const Cell *at = buf_at(&g->vi.buf, g->vi.cur);
    g->feet = g->vi.cur;
    g->ground = at ? *at : (Cell){0};
  }
  int ev = vi_key(&g->vi, k);
  if (g->vi.full) game_say(g, "the page is full. nothing more fits here.");
  switch (g->vi.miss) {
  case MISS_PAT: game_say(g, "nothing here is named %s.", g->vi.pat); break;
  case MISS_OLD: game_say(g, "no name to look for yet. type / and a name, then enter."); break;
  case MISS_WORD: game_say(g, "no word under you to look for."); break;
  case MISS_ODD: game_say(g, "the lodestone does not read that sign."); break;
  case MISS_MARK:
    if (g->vi.miss_mark == '\'' || g->vi.miss_mark == '`') game_say(g, "the place your last leap began is gone.");
    else game_say(g, "no spot here is marked %c. m%c marks the one you stand on.", g->vi.miss_mark, g->vi.miss_mark);
    break;
  case MISS_MARK_ODD: game_say(g, "the chalk writes letters only: a to z, and A to Z."); break;
  }
  g->rewound = g->vi.rewound;
  g->wrote = (ev & EV_CHANGED) != 0;
  g->vi.full = g->vi.wart = g->vi.rewound = false;
  g->vi.miss = 0;
  if (ev & EV_LOCKED) {
    game_say(g, "you need the %s for that. (%s)", item_name[key_item[g->vi.locked]], key_keys[g->vi.locked]);
  } else if (ev & EV_NOKEY) {
    if (k > 32 && k < 127) game_say(g, "%c does nothing here yet.", k);
  } else {
    shade_typed(g, ev);
    room_tick(g); // every key that vi took is one tick of the world
    shade_settle(g);
  }
}

// wake where the save says, or in the hut
static void start(Game *g) {
  g->state = ST_PLAY;
  if (g->resumed) room_enter(g, g->resp_scr, g->resp_door);
  else room_enter(g, 0, 0);
}

void game_key(Game *g, int k) {
  g->seq++;
  switch (g->state) {
  case ST_TITLE:
    if (k == K_ENTER) {
      start(g);
    } else if (k == 'n' && g->resumed) { // a new game throws the old hero away: ask first
      g->state = ST_CARD;
      g->card = CARD_NEW;
    } else if (k == 'q') {
      g->state = ST_QUIT;
    }
    break;
  case ST_CARD:
    if (g->card == CARD_NEW) {
      if (k == 'y') {
        game_init(g);
        start(g);
      } else if (k == K_ENTER || k == K_ESC || k == 'n') {
        g->state = ST_TITLE;
      }
      break;
    }
    if (k != K_ENTER && !((g->card == CARD_KEYS || g->card == CARD_MAP) && k == K_ESC)) break;
    if (g->card == CARD_KEYS && k == K_ENTER) { // the codex has a second page once the hero holds enough
      int held = 0;
      for (int i = 0; i < SK_N; i++) held += (g->vi.keys >> i) & 1;
      if (g->card_arg + CODEX_ROWS < held) {
        g->card_arg += CODEX_ROWS;
        break;
      }
    }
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
