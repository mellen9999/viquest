// drawing: turns the game state into the 60x20 picture. no state changes here.
#include "game.h"
#include "item.h"
#include <stdio.h>
#include <string.h>

enum { MAP_R = 3, MAP_C = 2, MAP_H = RM_ROWS, MAP_W = RM_COLS, RULE_LO = MAP_R + MAP_H, LAST = SCR_H - 1 };
enum { CARD_LINES = MAP_H - 3 }; // the most a card can hold: the pane, less its frame and the go line

static void put(Screen *s, int r, int c, int ch, int fg, int attr) {
  if (r < 0 || r >= SCR_H || c < 0 || c >= SCR_W) return;
  s->px[r][c] = (Px){(uint16_t)ch, (uint8_t)fg, C_BLACK, (uint8_t)attr};
}

static int text(Screen *s, int r, int c, const char *t, int fg, int attr) {
  for (; *t; t++) put(s, r, c++, (unsigned char)*t, fg, attr);
  return c;
}

static void rule(Screen *s, int r, int left, int right) {
  put(s, r, 0, left, C_WHITE, 0);
  for (int c = 1; c < SCR_W - 1; c++) put(s, r, c, G_H, C_WHITE, 0);
  put(s, r, SCR_W - 1, right, C_WHITE, 0);
}

static void frame(Screen *s, bool panes) {
  for (int r = 0; r < SCR_H; r++)
    for (int c = 0; c < SCR_W; c++) put(s, r, c, ' ', C_WHITE, 0);
  for (int r = 1; r < LAST; r++) {
    put(s, r, 0, G_V, C_WHITE, 0);
    put(s, r, SCR_W - 1, G_V, C_WHITE, 0);
  }
  rule(s, 0, G_TL, G_TR);
  rule(s, LAST, G_BL, G_BR);
  if (panes) {
    rule(s, 2, G_LT, G_RT);
    rule(s, RULE_LO, G_LT, G_RT);
  }
}

// one cell of the room: the glyph is always the text itself, only blank ground is drawn as a dot.
// lock: the lock this cell lies in, 0 none. its text is yellow until it reads true, then green
static void cell(const Game *g, Screen *s, int r, int c, const Cell *x, int lock) {
  int ch = x->ch, fg = C_WHITE, attr = 0;
  const Thing *t = &g->th[x->id < MAX_THING ? x->id : 0];
  switch (x->kind) {
  case KD_NONE:
    if (ch == ' ') ch = G_DOT, fg = C_BLUE;
    else if (lock) fg = g->th[lock].wound ? C_GREEN : C_YELLOW;
    break;
  case KD_LOCK: fg = t->wound ? C_GREEN : C_YELLOW; attr = A_BOLD; break;
  case KD_VOID: fg = C_BLUE; attr = A_REV; break;
  case KD_FOE: fg = C_RED; attr = A_BOLD; break;
  case KD_WALKER: fg = C_RED; attr = A_BOLD | (t->wound ? A_BLINK : 0); break;
  case KD_SPIT: fg = C_RED; attr = A_BOLD | A_UNDER | (t->wound ? A_BLINK : 0); break;
  case KD_GROW: fg = C_MAGENTA; break;
  case KD_BOSS: fg = C_MAGENTA; attr = A_BOLD; break;
  case KD_CHEST: fg = C_YELLOW; attr = A_BOLD; break;
  case KD_HEART: fg = C_RED; attr = A_BOLD; break;
  case KD_DOOR: fg = room_sealed(g, x->id) ? C_YELLOW : C_GREEN; attr = A_BOLD; break;
  case KD_SCENE: fg = C_CYAN; break;
  case KD_FRIEND: fg = C_CYAN; attr = A_BOLD; break;
  case KD_RING: fg = C_YELLOW; attr = t->wound ? A_BOLD : 0; break;
  }
  put(s, r, c, ch, fg, attr);
}

static void map(const Game *g, Screen *s) {
  const Buf *b = &g->vi.buf;
  const ScrDef *d = &g->w.scr[g->scr];
  Pos p = g->vi.cur;
  // the room sits in the middle of the pane, by its authored size so it does not drift as rows are cut.
  // a row joined longer than the pane scrolls sideways to keep the hero in view
  // and rows written past the foot of the pane scroll up the same way
  int oy = MAP_R + (MAP_H - d->rows) / 2, ox = MAP_C + (MAP_W - d->cols) / 2;
  int left = 0, top = 0;
  if (p.c >= MAP_C + MAP_W - ox) ox = MAP_C, left = p.c >= MAP_W ? p.c - MAP_W + 1 : 0;
  if (p.r >= MAP_R + MAP_H - oy) oy = MAP_R, top = p.r >= MAP_H ? p.r - MAP_H + 1 : 0;
  int lock = 0; // rows above the pane still count: a lock may open up there
  for (int r = 0; r < b->n && oy + r - top < MAP_R + MAP_H; r++)
    for (int c = 0; c < b->row[r].len; c++) {
      const Cell *x = &b->row[r].c[c];
      if (x->kind == KD_LOCK) lock = lock == x->id ? 0 : lock ? lock : x->id;
      if (r >= top && c >= left && ox + c - left < MAP_C + MAP_W) cell(g, s, oy + r - top, ox + c - left, x, x->kind == KD_LOCK ? 0 : lock);
    }
  int ch = buf_ch(b, p);
  bool writing = g->vi.mode == MODE_INSERT; // the hero is where the next letter goes
  put(s, oy + p.r - top, ox + p.c - left, ch && ch != ' ' ? ch : writing ? '_' : '@', writing ? C_GREEN : C_WHITE, A_REV | A_BOLD);
}

static void hud(const Game *g, Screen *s) {
  const ScrDef *d = &g->w.scr[g->scr];
  char buf[SCR_W];
  snprintf(buf, sizeof buf, " %s ", d->title);
  int c = text(s, 0, 1, buf, C_WHITE, A_BOLD);

  int hp = 0, hp0 = 0, heads = 0; // a boss shows how many letters it has left
  const char *boss = NULL;
  for (int i = 1; i <= g->nth; i++)
    if (g->th[i].kind == KD_BOSS && g->th[i].hp > 0) {
      if (!boss) boss = g->th[i].name;
      hp += g->th[i].hp;
      hp0 += g->th[i].hp0;
      heads++;
    }
  int lit = room_lamps(g, true), dark = room_lamps(g, false);
  if (boss) {
    if (heads > 1) snprintf(buf, sizeof buf, " %s +%d  %d/%d ", boss, heads - 1, hp, hp0);
    else snprintf(buf, sizeof buf, " %s  %d/%d ", boss, hp, hp0);
    text(s, 0, c + 1, buf, C_MAGENTA, A_BOLD);
  } else if (lit + dark) {
    snprintf(buf, sizeof buf, " lamps %d/%d ", lit, lit + dark);
    text(s, 0, c + 1, buf, C_YELLOW, dark ? 0 : A_BOLD);
  } else if (room_locks(g, true) + room_locks(g, false)) {
    int ok = room_locks(g, true), wrong = room_locks(g, false);
    snprintf(buf, sizeof buf, " locks %d/%d ", ok, ok + wrong);
    text(s, 0, c + 1, buf, wrong ? C_YELLOW : C_GREEN, wrong ? 0 : A_BOLD);
  }

  int flow_w = g->flow > 1 ? snprintf(buf, sizeof buf, " flow x%d", g->flow) : 0;
  c = SCR_W - 2 - g->max_hearts - flow_w - 1;
  put(s, 0, c++, ' ', C_WHITE, 0);
  for (int i = 0; i < g->max_hearts; i++) {
    bool lost_now = i == g->hearts && g->last_hurt == g->tick; // the heart just lost blinks until the next key
    put(s, 0, c++, i < g->hearts ? G_HEART : lost_now ? 'x' : G_DOT, i < g->hearts || lost_now ? C_RED : C_WHITE,
        i < g->hearts ? A_BOLD : lost_now ? A_BOLD | A_BLINK : 0);
  }
  if (flow_w) c = text(s, 0, c, buf, C_YELLOW, A_BOLD);
  put(s, 0, c, ' ', C_WHITE, 0);

  int room = SCR_W - 4;
  if (d->par > 0) {
    static const char *const medal[] = {"", " bronze", " silver", " gold", " star"};
    snprintf(buf, sizeof buf, "par %d%s", d->par, medal[g->medal[g->scr]]);
    text(s, 1, SCR_W - 2 - (int)strlen(buf), buf, g->medal[g->scr] >= MEDAL_GOLD ? C_YELLOW : C_WHITE, 0);
    room -= (int)strlen(buf) + 1;
  }
  // the key bar: when the hero holds more than fits, the oldest keys make way. :keys still lists them all
  int from = 0, wide = 0;
  for (int i = 0; i < SK_N; i++)
    if ((g->vi.keys & (1u << i)) && key_bar[i][0]) wide += (int)strlen(key_bar[i]) + 1;
  for (; wide - 1 > room - (from ? 3 : 0) && from < SK_N; from++)
    if ((g->vi.keys & (1u << from)) && key_bar[from][0]) wide -= (int)strlen(key_bar[from]) + 1;
  c = 2;
  if (from) c = text(s, 1, c, "..", C_WHITE, 0) + 1;
  for (int i = from; i < SK_N; i++)
    if ((g->vi.keys & (1u << i)) && key_bar[i][0]) c = text(s, 1, c, key_bar[i], C_WHITE, A_BOLD) + 1;

  for (int i = 0; i < 3; i++) text(s, RULE_LO + 1 + i, 2, g->msg[i], C_WHITE, i >= 3 - g->msg_new ? A_BOLD : 0);

  if (g->cmd) {
    snprintf(buf, sizeof buf, " :%s_ ", g->cmdline);
    text(s, LAST, 1, buf, C_WHITE, A_BOLD);
  } else {
    bool writing = g->vi.mode == MODE_INSERT;
    c = text(s, LAST, 1, writing ? " INSERT " : " NORMAL ", writing ? C_GREEN : C_WHITE, A_BOLD);
    if (g->vi.show[0]) {
      c = text(s, LAST, c, g->vi.show, C_YELLOW, A_BOLD);
      put(s, LAST, c, ' ', C_WHITE, 0);
    }
  }
  if (g->vi.mode == MODE_INSERT) { // : and K are letters now. say the one key that is not
    text(s, LAST, SCR_W - 2 - 19, " esc: stop writing ", C_WHITE, 0);
    return;
  }
  static const char *const legend[] = {"K hint", ":keys", ":e! retry", ":q quit"};
  c = SCR_W - 2 - 38;
  put(s, LAST, c++, ' ', C_WHITE, 0);
  for (int i = 0; i < 4; i++) {
    if (i) {
      put(s, LAST, c++, ' ', C_WHITE, 0);
      put(s, LAST, c++, G_DOT, C_WHITE, 0);
      put(s, LAST, c++, ' ', C_WHITE, 0);
    }
    c = text(s, LAST, c, legend[i], C_WHITE, 0);
  }
  put(s, LAST, c, ' ', C_WHITE, 0);
}

// a box over the map. the first line is the headline. quiet: a bit per line that is an aside
static void card(Screen *s, const char lines[][52], int n, const char *go, unsigned quiet) {
  int top = MAP_R + 1, h = n + 4, left = 3, right = SCR_W - 4;
  if (top + h > RULE_LO) top = MAP_R, h = n + 3; // a long one fills the pane and drops its empty line
  for (int r = top; r < top + h; r++)
    for (int c = left; c <= right; c++) {
      bool edge_r = r == top || r == top + h - 1, edge_c = c == left || c == right;
      int ch = edge_r && edge_c ? (r == top ? (c == left ? G_TL : G_TR) : (c == left ? G_BL : G_BR)) : edge_r ? G_H : edge_c ? G_V : ' ';
      put(s, r, c, ch, C_WHITE, 0);
    }
  for (int i = 0; i < n; i++) text(s, top + 1 + i, left + 2, lines[i], !i ? C_YELLOW : quiet >> i & 1 ? C_CYAN : C_WHITE, i ? 0 : A_BOLD);
  text(s, top + h - 2, right - 1 - (int)strlen(go), go, C_GREEN, A_BOLD);
}

// every key the hero holds, one line each, and under it the way round where a small vi lacks the key
static void codex(const Game *g, Screen *s) {
  for (int r = 1; r < LAST; r++)
    for (int c = 1; c < SCR_W - 1; c++) put(s, r, c, r == 2 ? G_H : ' ', C_WHITE, 0);
  put(s, 2, 0, G_LT, C_WHITE, 0);
  put(s, 2, SCR_W - 1, G_RT, C_WHITE, 0);
  put(s, RULE_LO, 0, G_V, C_WHITE, 0); // the lower rule is covered: its ends are plain wall again
  put(s, RULE_LO, SCR_W - 1, G_V, C_WHITE, 0);
  text(s, 1, 2, "the keys you hold", C_YELLOW, A_BOLD);
  int r = 3, skip = g->card_arg, show = game_codex_page(g, skip), held = 0;
  for (int i = 0; i < SK_N; i++) {
    if (!(g->vi.keys & (1u << i))) continue;
    if (held++ < skip || held > skip + show) continue;
    text(s, r, 2, key_keys[i], C_WHITE, A_BOLD);
    text(s, r++, 13, key_help[i], C_WHITE, 0);
    if (key_plain[i][0]) text(s, r++, 13, key_plain[i], C_CYAN, 0);
  }
  bool more = skip + show < held;
  text(s, LAST - 1, SCR_W - (more ? 13 : 8), more ? "enter more" : "enter", C_GREEN, A_BOLD);
}

static void cards(const Game *g, Screen *s) {
  char l[CARD_LINES][52] = {{0}};
  int n = 0;
  unsigned quiet = 0;
  const char *go = "enter";
  switch (g->card) {
  case CARD_ITEM:
    snprintf(l[n++], 52, "you found the %s. %s.", item_name[g->card_arg], item_blurb[g->card_arg]);
    for (int i = 0; i < SK_N; i++) {
      bool plain = key_plain[i][0];
      if (key_item[i] != g->card_arg || n + 2 + plain > CARD_LINES) continue;
      snprintf(l[n++], 52, "%s", key_keys[i]);
      snprintf(l[n++], 52, "  %.48s", key_help[i]);
      if (plain) quiet |= 1u << n, snprintf(l[n++], 52, "  %.48s", key_plain[i]);
    }
    break;
  case CARD_HEART:
    snprintf(l[n++], 52, "a heart.");
    snprintf(l[n++], 52, "you can take one more hit.");
    break;
  case CARD_DEAD:
    snprintf(l[n++], 52, "you died.");
    snprintf(l[n++], 52, "you wake at the door of this place, three hearts.");
    snprintf(l[n++], 52, "what you carry and what you opened stays.");
    break;
  case CARD_NEW:
    snprintf(l[n++], 52, "start over?");
    snprintf(l[n++], 52, "the hero you have now is thrown away for good.");
    go = "y yes   enter no";
    break;
  case CARD_END: {
    int gold = 0, rooms = 0;
    for (int i = 0; i < g->w.n; i++) {
      rooms += g->w.scr[i].par > 0;
      gold += g->medal[i] >= MEDAL_GOLD;
    }
    snprintf(l[n++], 52, "the page goes still.");
    snprintf(l[n++], 52, "this is as far as the world is written, for now.");
    snprintf(l[n++], 52, "deaths %d   hearts %d   gold %d of %d rooms", g->deaths, g->max_hearts, gold, rooms);
    snprintf(l[n++], 52, "every room keeps its par. go back and beat them.");
    break;
  }
  }
  card(s, l, n, go, quiet);
}

static void title(const Game *g, Screen *s) {
  static const char *const logo[] = {
    "       _                       _   ",
    "__   _(_) __ _ _   _  ___  ___| |_ ",
    "\\ \\ / / |/ _` | | | |/ _ \\/ __| __|",
    " \\ V /| | (_| | |_| |  __/\\__ \\ |_ ",
    "  \\_/ |_|\\__, |\\__,_|\\___||___/\\__|",
    "            |_|                    "};
  for (int i = 0; i < 6; i++) text(s, 4 + i, 12, logo[i], C_GREEN, A_BOLD);
  text(s, 12, 12, "a land made of text. you are the cursor.", C_WHITE, 0);
  text(s, 13, 12, "every key you press, the world moves once.", C_WHITE, 0);
  int c = text(s, 16, 12, "enter", C_GREEN, A_BOLD);
  c = text(s, 16, c + 1, g->resumed ? "go on" : "start", C_WHITE, 0) + 3;
  if (g->resumed) {
    c = text(s, 16, c, "n", C_GREEN, A_BOLD);
    c = text(s, 16, c + 1, "new game", C_WHITE, 0) + 3;
  }
  c = text(s, 16, c, "q", C_GREEN, A_BOLD);
  text(s, 16, c + 1, "quit", C_WHITE, 0);
}

void game_draw(const Game *g, Screen *s) {
  bool playing = g->scr >= 0 && g->state != ST_TITLE && !(g->state == ST_CARD && g->card == CARD_NEW);
  frame(s, playing);
  if (!playing) {
    title(g, s);
    if (g->state == ST_CARD) cards(g, s);
    return;
  }
  map(g, s);
  hud(g, s);
  if (g->state == ST_CARD && g->card == CARD_KEYS) codex(g, s);
  else if (g->state == ST_CARD) cards(g, s);
}
