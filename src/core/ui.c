// drawing: turns the game state into the 60x20 picture. no state changes here.
#include "game.h"
#include "item.h"
#include <stdio.h>
#include <string.h>

enum { MAP_R = 3, MAP_C = 2, MAP_H = RM_ROWS, MAP_W = RM_COLS, RULE_LO = MAP_R + MAP_H, LAST = SCR_H - 1 };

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

static bool sealed(const Game *g, int door) {
  return g->w.scr[g->scr].door[door].slay && !g->opened[g->scr] && room_foes(g) > 0;
}

static void map(const Game *g, Screen *s) {
  const Buf *b = &g->vi.buf;
  const ScrDef *d = &g->w.scr[g->scr];
  // the room sits in the middle of the pane, by its authored size so it does not drift as rows are cut
  int oy = MAP_R + (MAP_H - d->rows) / 2, ox = MAP_C + (MAP_W - d->cols) / 2;
  for (int r = 0; r < b->n && r < MAP_H; r++)
    for (int c = 0; c < b->row[r].len && c < MAP_W; c++) {
      const Cell *x = &b->row[r].c[c];
      int fg = C_WHITE, attr = 0;
      switch (x->kind) {
      case KD_VOID: fg = C_BLUE; break;
      case KD_FOE: fg = C_RED; attr = A_BOLD; break;
      case KD_WALKER: fg = C_RED; attr = A_BOLD | (g->th[x->id].wound ? A_BLINK : 0); break;
      case KD_BOSS: fg = C_MAGENTA; attr = A_BOLD; break;
      case KD_CHEST: fg = C_YELLOW; attr = A_BOLD; break;
      case KD_HEART: fg = C_RED; attr = A_BOLD; break;
      case KD_DOOR: fg = sealed(g, x->id) ? C_YELLOW : C_GREEN; attr = A_BOLD; break;
      case KD_SCENE: fg = C_CYAN; break;
      }
      put(s, oy + r, ox + c, x->ch, fg, attr);
    }
  Pos p = g->vi.cur;
  if (p.r < MAP_H && p.c < MAP_W) {
    int ch = buf_ch(b, p);
    put(s, oy + p.r, ox + p.c, ch && ch != ' ' ? ch : '@', C_WHITE, A_REV | A_BOLD);
  }
}

static void hud(const Game *g, Screen *s) {
  const ScrDef *d = &g->w.scr[g->scr];
  char buf[SCR_W];
  snprintf(buf, sizeof buf, " %s ", d->title);
  text(s, 0, 1, buf, C_WHITE, A_BOLD);

  int flow_w = g->flow > 1 ? snprintf(buf, sizeof buf, " flow x%d", g->flow) : 0;
  int c = SCR_W - 2 - g->max_hearts - flow_w - 1;
  put(s, 0, c++, ' ', C_WHITE, 0);
  for (int i = 0; i < g->max_hearts; i++)
    put(s, 0, c++, i < g->hearts ? G_HEART : G_DOT, i < g->hearts ? C_RED : C_WHITE, i < g->hearts ? A_BOLD : 0);
  if (flow_w) c = text(s, 0, c, buf, C_YELLOW, A_BOLD);
  put(s, 0, c, ' ', C_WHITE, 0);

  c = text(s, 1, 2, "keys", C_WHITE, 0) + 2;
  for (int i = 0; i < SK_N; i++)
    if (g->vi.keys & (1u << i)) c = text(s, 1, c, key_keys[i], C_WHITE, A_BOLD) + 3;
  if (d->par > 0) {
    static const char *const medal[] = {"", " bronze", " silver", " gold", " star"};
    snprintf(buf, sizeof buf, "par %d%s", d->par, medal[g->medal[g->scr]]);
    text(s, 1, SCR_W - 2 - (int)strlen(buf), buf, g->medal[g->scr] >= MEDAL_GOLD ? C_YELLOW : C_WHITE, 0);
  }

  for (int i = 0; i < 3; i++) text(s, RULE_LO + 1 + i, 2, g->msg[i], C_WHITE, i >= 3 - g->msg_new ? A_BOLD : 0);

  if (g->cmd) {
    snprintf(buf, sizeof buf, " :%s_ ", g->cmdline);
    text(s, LAST, 1, buf, C_WHITE, A_BOLD);
  } else {
    c = text(s, LAST, 1, " NORMAL ", C_WHITE, A_BOLD);
    if (g->vi.show[0]) {
      c = text(s, LAST, c, g->vi.show, C_YELLOW, A_BOLD);
      put(s, LAST, c, ' ', C_WHITE, 0);
    }
  }
  static const char *const legend[] = {"K hint", ":e! retry", ":q quit"};
  c = SCR_W - 2 - 30;
  put(s, LAST, c++, ' ', C_WHITE, 0);
  for (int i = 0; i < 3; i++) {
    if (i) {
      put(s, LAST, c++, ' ', C_WHITE, 0);
      put(s, LAST, c++, G_DOT, C_WHITE, 0);
      put(s, LAST, c++, ' ', C_WHITE, 0);
    }
    c = text(s, LAST, c, legend[i], C_WHITE, 0);
  }
  put(s, LAST, c, ' ', C_WHITE, 0);
}

// a box over the map. the first line is the headline
static void card(Screen *s, const char lines[][52], int n) {
  int top = MAP_R + 1, h = n + 4, left = 3, right = SCR_W - 4;
  for (int r = top; r < top + h; r++)
    for (int c = left; c <= right; c++) {
      bool edge_r = r == top || r == top + h - 1, edge_c = c == left || c == right;
      int ch = edge_r && edge_c ? (r == top ? (c == left ? G_TL : G_TR) : (c == left ? G_BL : G_BR)) : edge_r ? G_H : edge_c ? G_V : ' ';
      put(s, r, c, ch, C_WHITE, 0);
    }
  for (int i = 0; i < n; i++) text(s, top + 1 + i, left + 2, lines[i], i ? C_WHITE : C_YELLOW, i ? 0 : A_BOLD);
  text(s, top + h - 2, right - 6, "enter", C_GREEN, A_BOLD);
}

static void cards(const Game *g, Screen *s) {
  char l[6][52] = {{0}};
  int n = 0;
  switch (g->card) {
  case CARD_ITEM:
    snprintf(l[n++], 52, "you found the %s. %s.", item_name[g->card_arg], item_blurb[g->card_arg]);
    for (int i = 0; i < SK_N && n < 5; i++)
      if (key_item[i] == g->card_arg) {
        snprintf(l[n++], 52, "%s", key_keys[i]);
        snprintf(l[n++], 52, "  %.49s", key_help[i]);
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
  case CARD_END: {
    int gold = 0, rooms = 0;
    for (int i = 0; i < g->w.n; i++) {
      rooms += g->w.scr[i].par > 0;
      gold += g->medal[i] >= MEDAL_GOLD;
    }
    snprintf(l[n++], 52, "the sunken stair is beaten.");
    snprintf(l[n++], 52, "this is as far as the world is written, for now.");
    snprintf(l[n++], 52, "deaths %d   gold %d of %d rooms", g->deaths, gold, rooms);
    snprintf(l[n++], 52, "one more heart waits past the void outside.");
    break;
  }
  }
  card(s, l, n);
}

static void title(Screen *s) {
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
  text(s, 16, 12, "enter", C_GREEN, A_BOLD);
  text(s, 16, 18, "start", C_WHITE, 0);
  text(s, 16, 27, "q", C_GREEN, A_BOLD);
  text(s, 16, 29, "quit", C_WHITE, 0);
}

void game_draw(const Game *g, Screen *s) {
  frame(s, g->state != ST_TITLE);
  if (g->state == ST_TITLE || g->scr < 0) {
    title(s);
    return;
  }
  map(g, s);
  hud(g, s);
  if (g->state == ST_CARD) cards(g, s);
}
