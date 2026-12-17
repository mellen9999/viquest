// the flow around the rooms: title, cards, the : commands that are the game's own, and where each key goes.
#include "game.h"
#include "item.h"
#include <stdio.h>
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
  for (int i = 0; i < 26; i++) g->warp[i].scr = -1;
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
    [KD_BOSS] = "it grows its letters back, and all of its kind here are one beast: cut one alone, the rest strike and it is whole again. take them in one stroke.",
    [KD_SPIT] = "it spits down its row at whoever stays in its sight for three keys. text in the way blinds it. here, on top of it, you are safe.",
    [KD_GROW] = "a thorn. it grows a letter back with every key. cut the whole word in one stroke.",
    [KD_FRIEND] = "no foe of yours. a stroke that would cut it is turned away, and costs you a heart.",
    [KD_RING] = "a lamp on a ring. it holds only a hero who came by f t ; or ,",
    [KD_BEACON] = "a beacon. it lights only for one who flies to it by a mark: ma here, then `a from anywhere.",
    [KD_SCENE] = "only a thing to dash to. it does nothing.",
  };
  int id = room_lock_at(g, g->vi.cur);
  const Cell *x = buf_at(&g->vi.buf, g->vi.cur);
  int dark = g->w.scr[g->scr].dark;
  char how[80];
  bool foe = x && (x->kind == KD_FOE || x->kind == KD_WALKER || x->kind == KD_BOSS || x->kind == KD_SPIT || x->kind == KD_GROW);
  if (id) room_tell(g, id);
  else if (foe && g->w.scr[g->scr].night) game_say(g, "it hides in the dark, and no stroke cuts what it cannot see. v lights from where you stand, a move spreads the light, then d.");
  else if (x && x->kind == KD_BEACON && dark) game_say(g, "%s here it burns %d keys, until all burn at once.", what[KD_BEACON], dark);
  else if (foe && room_cut_how(g, how, sizeof how)) game_say(g, "%s", what[x->kind]), game_say(g, "and here it gives only to %s.", how);
  else if (foe && g->w.scr[g->scr].once) game_say(g, "%s", what[x->kind]), game_say(g, "and here your hand cuts once: the echo's dot does the rest.");
  else if (x && x->kind < sizeof what / sizeof *what && what[x->kind]) game_say(g, "%s", what[x->kind]);
  else hint(g);
}

// :marks, as vim has it: the letters chalked in this room, those that chalk themselves, and the capitals with
// the room each one stands in
static void marks(Game *g) {
  char line[TEXT_MAX];
  int n = 0;
  Spot at;
  for (int i = 0; i < MARK_LOW; i++)
    if (g->vi.mark[i].r >= 0 && g->vi.mark[i].r < g->vi.buf.n) n += snprintf(line + n, sizeof line - (size_t)n, " %c", 'a' + i);
  for (const char *s = "[]<>^"; *s; s++)
    if (mark_get(&g->vi, *s, &at)) n += snprintf(line + n, sizeof line - (size_t)n, " %c", *s);
  bool small = n > 0;
  if (small) game_say(g, "chalked in this room:%s", line);
  int big = 0;
  n = 0;
  for (int i = 0; i < 26; i++) {
    if (g->warp[i].scr < 0) continue;
    big++;
    if (n + 40 < (int)sizeof line) n += snprintf(line + n, sizeof line - (size_t)n, "%s%c %s", n ? ", " : "", 'A' + i, g->w.scr[g->warp[i].scr].title);
    else if (line[n - 1] != '.') n += snprintf(line + n, sizeof line - (size_t)n, " ...");
  }
  if (big) game_say(g, "%s", line);
  else if (!small) game_say(g, "nothing is chalked yet. ma marks the spot you stand on.");
}

// working room for one key, too big for the stack. filled anew before every use, so nothing of one
// game or one key lives on in it
static Vi kept;

static bool same_text(const Buf *a, const Buf *b) {
  if (a->n != b->n || a->bare != b->bare) return false;
  for (int r = 0; r < a->n; r++)
    if (a->row[r].len != b->row[r].len || memcmp(a->row[r].c, b->row[r].c, (size_t)a->row[r].len * sizeof(Cell))) return false;
  return true;
}

// what a key took back. it is a taking back only when the text it left is the very one that u or ^R, some number
// of times, or U would have left alone: however it was typed, by hand, in a line or from a reel. a key that
// takes back and then does more is a stroke like any other
static int took_back(const Vi *was, const Vi *now) {
  static Vi t;
  if (now->unrow) {
    t = *was;
    undo_line(&t);
    if (same_text(&t.buf, &now->buf)) return BACK_ROW;
  }
  for (int redo = 0; now->rewound && redo < 2; redo++) {
    t = *was;
    while (vi_undo(&t, 1, redo) & EV_CHANGED)
      if (same_text(&t.buf, &now->buf)) return BACK_TIME;
  }
  return BACK_NONE;
}

// vi takes the key, and the room has its say in what the key did: a stroke it will not have is turned away whole
// (room_turned). the text, the cursor and the bottles are as they were, and a stroke half typed is dropped.
// u and ^R give back a whole earlier text: they are never turned away. U gives back one row, and whatever came
// into that row since goes with it: the hand's own work it may take back, the living it may not (turns)
static int stroke(Game *g, int k) {
  Vi *v = &g->vi;
  // a new stroke: what makes it is counted from here. while writing, every key is one, but for ^R and the bottle it names
  if (v->mode == MODE_INSERT ? !v->ins_reg && !v->ins_lit.on : v->mode == MODE_NORMAL && !v->vis && vi_idle(v)) v->used = 0;
  if (v->mode == MODE_NORMAL && !v->vis && vi_idle(v)) g->hand_live = false;
  g->hand_new = false;
  g->taped = v->taping >= 0;
  kept = *v;
  g->before = room_watched(g) ? &kept : NULL;
  int ev = vi_key(v, k);
  int back = v->rewound || v->unrow ? took_back(&kept, v) : BACK_NONE;
  g->rewound = back == BACK_TIME;
  g->unrow = back == BACK_ROW;
  if (g->rewound) g->before = NULL;
  return room_turned(g) ? EV_BELL : ev;
}

// a line after : that vi does not know: the game's own words, or none at all
static void run_cmd(Game *g, const char *c) {
  while (*c == ' ' || *c == ':') c++;
  static const char *const quit[] = {"q", "q!", "wq", "x", "qa", "qa!"};
  for (unsigned i = 0; i < sizeof quit / sizeof *quit; i++)
    if (!strcmp(c, quit[i])) {
      g->state = ST_QUIT;
      return;
    }
  if (!strcmp(c, "e!")) { // how it was found: a door that was sealed then is sealed again, and what it held back is back
    const ScrDef *d = &g->w.scr[g->scr];
    g->opened[g->scr] = g->found_open;
    if (d->pair >= 0) g->opened[d->pair] = g->found_twin;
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
  } else if (!strcmp(c, "marks") && (g->items >> IT_CHALK & 1)) {
    marks(g);
  } else if (!strcmp(c, "w")) {
    game_say(g, "the game saves itself as you go.");
  } else {
    game_say(g, "no such command: %.40s. :keys lists the ones you hold. (vim: E492)", c);
  }
}

static void play_key(Game *g, int k) {
  bool lined = g->vi.mode == MODE_SEARCH; // a line after / ? or : was being typed
  if (vi_idle(&g->vi) && k == 'K') {
    look(g);
    return;
  }
  if (k >= K_OTHER) {
    game_say(g, k == K_ARROW ? "arrows are dead here. walk with h j k l." : "that key is dead here. K gives a hint.");
    return;
  }
  if (g->vi.mode != MODE_INSERT && g->vi.mode != MODE_SEARCH && !g->vi.vis) { // where a writing or a light began is where the hero stood, and a line typed under a light keeps that
    const Cell *at = buf_at(&g->vi.buf, g->vi.cur);
    g->feet = g->vi.cur;
    g->ground = at ? *at : (Cell){0};
  }
  // standing in a wall door, the key that walks out through that wall goes through it, though vi cannot move there
  const Cell *on = buf_at(&g->vi.buf, g->vi.cur);
  bool out = vi_idle(&g->vi) && !g->vi.vis && on && on->kind == KD_DOOR && on->id >= DR_N && on->id <= DR_W &&
             !g->w.scr[g->scr].door[on->id].hook && k == " kljh"[on->id];
  Pos was = g->vi.cur;
  const Buf *b = &g->vi.buf;
  g->was_ok = g->w.scr[g->scr].arena && b->n == ROOM_H;
  for (int r = 0; g->was_ok && r < ROOM_H; r++) {
    g->was_len[r] = b->row[r].len < ROOM_W ? b->row[r].len : ROOM_W;
    memcpy(g->was[r], b->row[r].c, (size_t)g->was_len[r] * sizeof(Cell));
  }
  int ev = stroke(g, k);
  if (g->vi.cur.r != was.r || g->vi.cur.c != was.c) g->came = g->vi.used;
  g->knock = out && g->vi.cur.r == was.r && g->vi.cur.c == was.c && !(ev & EV_CHANGED);
  char host[sizeof g->vi.line] = ""; // the game's own word, at the end of a line
  if (ev & EV_HOST) memcpy(host, g->vi.line, sizeof host);
  // nothing lit, nothing being written or typed, and the hero stands where they have not landed: the landing is due
  // now, whatever the key was. a light ends at the : typed under it, and that line may be dropped, or be a word of
  // the game's own
  bool loose = g->vi.mode != MODE_INSERT && g->vi.mode != MODE_SEARCH && !g->vi.vis && (g->vi.cur.r != g->feet.r || g->vi.cur.c != g->feet.c);
  bool word = (ev & EV_HOST) && !(ev & (EV_CHANGED | EV_MOVED)); // the line was a word of the game's own, and no more
  if (word && !loose) {
    run_cmd(g, host);
    return; // no stroke of the world
  }
  for (int i = 0; i < 26; i++) { // a capital chalked or moved in this room is remembered for every room
    Spot at = g->vi.mark[MARK_LOW + i];
    // as in vim, a big letter whose row was cut drifts on past the text's end, as far as rows come and go above it.
    // it lands on the last row all the same (room_enter), so the row kept is one a save can hold and read back
    if (at.r >= 0) g->warp[i] = (Warp){(int16_t)g->scr, (int16_t)(at.r < BUF_ROWS ? at.r : BUF_ROWS - 1), at.c};
  }
  if (ev & EV_MARKED) {
    if (k >= 'a' && k <= 'z') game_say(g, "%c is chalked here. `%c flies back to this spot, '%c to its row.", k, k, k);
    else if (k >= 'A' && k <= 'Z') game_say(g, "%c is chalked here, and it lasts: `%c flies back from any room.", k, k);
    else game_say(g, "this spot is where `` leads back to now.");
  }
  static const char *const full[] = {
    [FULL_ROW] = "this row is full. nothing more fits on it.",
    [FULL_PAGE] = "the page is full. nothing more fits here.",
    [FULL_REEL] = "the reel is full. it keeps no more strokes.",
    [FULL_REG] = "that bottle is full. it keeps what it had.",
    [FULL_PLAY] = "that is too many strokes to play at once.",
    [FULL_LINE] = "that line is too long. none of it ran.",
  };
  if (g->vi.full) game_say(g, "%s", full[g->vi.full]); // what had no room is named: a full row is not a full page
  if (g->vi.spilt) { // a bottle with a name gave up its room to another: which is said, or it is found empty later
    char names[2 * 26 + 1] = "";
    int n = 0;
    for (int i = 0; i < 26; i++)
      if (g->vi.spilt >> i & 1) names[n++] = (char)('a' + i), names[n++] = ' ';
    names[n ? n - 1 : 0] = 0;
    game_say(g, n > 2 ? "the bottles are full: bottles %s were poured out." : "the bottles are full: bottle %s was poured out.", names);
  }
  bool gap = g->vi.gap; // vim's, and left out for good or for now: the line makes no promise
  if (gap) game_say(g, "that stroke is vim's, and this land has not learned it.");
  switch (g->vi.miss) {
  case MISS_PAT: game_say(g, "nothing here is named %s.", g->vi.pat); break;
  case MISS_OLD: game_say(g, "no name to look for yet. type / and a name, then enter."); break;
  case MISS_WORD: game_say(g, "no word under you to look for."); break;
  case MISS_ODD: game_say(g, "the lodestone does not read that sign."); break;
  case MISS_MARK: {
    int ch = g->vi.miss_mark, big = ch >= 'A' && ch <= 'Z' ? ch - 'A' : -1;
    if (big >= 0 && g->warp[big].scr >= 0 && g->warp[big].scr != g->scr) { // it stands in another room
      if (g->vi.miss_by) g->fly = big + 1, g->fly_exact = g->vi.miss_by == '`';
      else game_say(g, "a cut cannot reach into another room. `%c alone flies there.", ch);
    } else if (ch == '\'' || ch == '`') {
      game_say(g, "the place your last leap began is gone.");
    } else if (ch == '[' || ch == ']') {
      game_say(g, "nothing changed or copied here to fly back to.");
    } else if (ch == '<' || ch == '>') {
      game_say(g, "nothing lit here to fly back to.");
    } else if (ch == '^') {
      game_say(g, "nothing written here to fly back to.");
    } else if (big >= 0) {
      game_say(g, "no spot is marked %c yet. m%c marks the one you stand on, and a big letter lasts from room to room.", ch, ch);
    } else {
      game_say(g, "no spot here is marked %c. m%c marks the one you stand on. a small letter stays in its room: a big one lasts.", ch, ch);
    }
    break;
  }
  case MISS_MARK_ODD: game_say(g, "the chalk writes a to z and A to Z. [ ] < > ^ chalk themselves."); break;
  case MISS_BACK: game_say(g, "nothing left to take back."); break;
  case MISS_REDO: game_say(g, "nothing left to redo."); break;
  }
  g->wrote = (ev & EV_CHANGED) != 0;
  g->vi.full = g->vi.wart = g->vi.rewound = g->vi.unrow = g->vi.gap = false;
  g->vi.spilt = 0;
  g->vi.miss = 0;
  if (g->vi.ex_err) game_say(g, "%s", ex_why(g->vi.ex_err));
  g->vi.ex_err = 0;
  if (ev & EV_LOCKED) game_say(g, "you need the %s for that. (%s)", item_name[key_item[g->vi.locked]], key_keys[g->vi.locked]);
  else if (ev & EV_NOKEY && !gap && k > 32 && k < 127) game_say(g, "%c does nothing in this land.", k);
  // the world waits while a line is typed after / ? or :, and for one dropped. enter is the stroke
  bool typing = g->vi.mode == MODE_SEARCH || (lined && k != K_ENTER && k != K_NL);
  bool due = !(ev & (EV_LOCKED | EV_NOKEY)) || (ev & (EV_REEL | EV_CHANGED)); // a reel that met a key not yet held stops there, and what it did stands. so does a change a key made before it (^V42 and a key that is none)
  if (loose && (!due || word || (typing && !(ev & EV_CHANGED)))) g->shade.dim = true; // a landing only the light's end brought: the keys before it were a line, and no walk for the shade to better
  if (due || loose) {
    shade_typed(g, ev); // the shade counts every key, a line's letters too
    if (!typing || (ev & EV_CHANGED) || loose) room_tick(g); // every key that vi took is one tick of the world, and a reel that changed the text and left a line open is one too
    shade_settle(g);
  }
  g->knock = false;
  if (host[0] && g->state != ST_CARD) run_cmd(g, host); // after what the line did before it: the room is mended first. a card the room put up meanwhile is read first, and the word is dropped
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
    if (g->card == CARD_ITEM) { // and so has the card of an item that brings more rows of keys than one page holds
      int rows = 0;
      for (int i = 0; i < SK_N; i++) rows += key_item[i] == g->card_arg;
      if (g->card_at + ITEM_ROWS < rows) {
        g->card_at += ITEM_ROWS;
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
