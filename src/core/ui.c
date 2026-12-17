// drawing: turns the game state into the 60x20 picture. no state changes here.
#include "game.h"
#include "item.h"
#include <stdio.h>
#include <string.h>

enum { MAP_R = 3, MAP_C = 1, MAP_W = RM_COLS, LAST = SCR_H - 1 };
enum { MINI_W = 17, MINI_C = SCR_W - 1 - MINI_W, CARD_LINES = 1 + 2 * ITEM_ROWS };

// how this screen shares the picture: the room on top, then the log, and beside the log the map
// when the room leaves it the rows. an arena is 7 rows; a tall page takes the pane whole
typedef struct {
  int pane_h, rule_lo, log_w;
  bool mini;
} Lay;

static Lay layout(const Game *g) {
  const ScrDef *d = &g->w.scr[g->scr];
  Lay l;
  l.pane_h = d->ragged ? RM_ROWS : d->rows < ROOM_H ? ROOM_H : d->rows;
  l.rule_lo = MAP_R + l.pane_h;
  l.mini = d->placed && LAST - 1 - l.rule_lo >= 7;
  l.log_w = (l.mini ? MINI_C : SCR_W - 1) - 3;
  return l;
}

static void put(Screen *s, int r, int c, int ch, int fg, int attr) {
  if (r < 0 || r >= SCR_H || c < 0 || c >= SCR_W) return;
  if (ch < 32 || (ch >= 127 && ch < 256 && ch != G_DOT)) ch = '?'; // nothing that is no glyph reaches the screen
  s->px[r][c] = (Px){(uint16_t)ch, (uint8_t)fg, C_BLACK, (uint8_t)attr};
}

// how a byte of the room is shown: itself, or as vim shows a key poured out as text, ^[ as a [. past ascii: ?
static int shown(int ch) { return ch < 32 ? '@' + ch : ch >= 127 ? '?' : ch; }

static int text(Screen *s, int r, int c, const char *t, int fg, int attr) {
  for (; *t; t++) put(s, r, c++, (unsigned char)*t, fg, attr);
  return c;
}

static void rule(Screen *s, int r, int left, int right) {
  put(s, r, 0, left, C_WHITE, 0);
  for (int c = 1; c < SCR_W - 1; c++) put(s, r, c, G_H, C_WHITE, 0);
  put(s, r, SCR_W - 1, right, C_WHITE, 0);
}

static void frame(Screen *s) {
  s->under = (Px){' ', C_WHITE, C_BLACK, 0};
  for (int r = 0; r < SCR_H; r++)
    for (int c = 0; c < SCR_W; c++) put(s, r, c, ' ', C_WHITE, 0);
  for (int r = 1; r < LAST; r++) {
    put(s, r, 0, G_V, C_WHITE, 0);
    put(s, r, SCR_W - 1, G_V, C_WHITE, 0);
  }
  rule(s, 0, G_TL, G_TR);
  rule(s, LAST, G_BL, G_BR);
}

// a room with a way to somewhere the map does not show: a stair, or a door into another place
static bool leads_out(const World *w, const ScrDef *d) {
  for (int k = 1; k <= MAX_DOOR; k++) {
    const ScrDef *to = &w->scr[d->door[k].to_scr];
    if (d->door[k].used && (!to->placed || to->zid != d->zid)) return true;
  }
  return false;
}

// the rules above and below the room are its walls, and so is the frame left and right of it.
// where an arena has a door, the wall has a gap
static void walls(const Game *g, Screen *s, Lay l) {
  const ScrDef *d = &g->w.scr[g->scr];
  rule(s, 2, G_LT, G_RT);
  rule(s, l.rule_lo, G_LT, G_RT);
  if (l.mini) {
    put(s, l.rule_lo, MINI_C, G_TT, C_WHITE, 0);
    for (int r = l.rule_lo + 1; r < LAST; r++) put(s, r, MINI_C, G_V, C_WHITE, 0);
    put(s, LAST, MINI_C, G_BT, C_WHITE, 0);
  }
  if (!d->arena) return;
  bool gap[DR_W + 1]; // a cracked wall is whole until it is cut out
  for (int k = DR_N; k <= DR_W; k++) gap[k] = d->door[k].used && !(d->door[k].crack && !(g->unlocked[g->scr] >> k & 1));
  for (int c = -1; c <= 1; c++) {
    if (gap[DR_N]) put(s, 2, MAP_C + DOOR_COL + c, ' ', C_WHITE, 0);
    if (gap[DR_S]) put(s, l.rule_lo, MAP_C + DOOR_COL + c, ' ', C_WHITE, 0);
  }
  if (gap[DR_W]) put(s, MAP_R + DOOR_ROW, 0, ' ', C_WHITE, 0);
  if (gap[DR_E]) put(s, MAP_R + DOOR_ROW, SCR_W - 1, ' ', C_WHITE, 0);
}

// one cell of the room: the glyph is always the text itself, only blank ground is drawn as a dot.
// colour says what a thing is, and A_HOT and A_ON say the part that matters once more, for a screen with none
// lock: the lock this cell lies in, 0 none. its text is yellow until it reads true, then green
static void cell(const Game *g, Screen *s, int r, int c, const Cell *x, int lock, bool lit) {
  int ch = (unsigned char)x->ch, fg = C_WHITE, attr = 0;
  const Thing *t = &g->th[x->id < MAX_THING ? x->id : 0];
  switch (x->kind) {
  case KD_NONE:
    if (ch == ' ') ch = G_DOT, fg = C_BLUE;
    else if (ch < 32 || ch >= 127) ch = shown(ch), attr = A_REV; // a key poured as text: vim's ^[ is a [ in reverse here
    else if (lock) fg = g->th[lock].wound ? C_GREEN : C_YELLOW, attr = g->th[lock].wound ? A_ON : 0;
    break;
  case KD_LOCK: fg = t->wound ? C_GREEN : C_YELLOW; attr = A_BOLD | (t->wound ? A_ON : 0); break;
  case KD_VOID: fg = C_BLUE; attr = A_REV; break;
  case KD_FOE: fg = C_RED; attr = A_BOLD | A_HOT; break;
  case KD_WALKER: fg = C_RED; attr = A_BOLD | A_HOT | (t->wound ? A_BLINK : 0); break;
  case KD_SPIT: fg = C_RED; attr = A_BOLD | A_UNDER | A_HOT | (t->wound ? A_BLINK : 0); break;
  case KD_GROW: fg = C_MAGENTA; attr = A_HOT; break;
  case KD_BOSS: fg = C_MAGENTA; attr = A_BOLD | A_HOT; break;
  case KD_CHEST: case KD_PICK: fg = C_YELLOW; attr = A_BOLD | A_ON; break;
  case KD_HEART: fg = C_RED; attr = A_BOLD | A_ON; break;
  case KD_DOOR: // underlined: it answers only to its name
    fg = room_sealed(g, x->id) ? C_YELLOW : C_GREEN;
    attr = A_BOLD | (g->w.scr[g->scr].door[x->id].call ? A_UNDER : 0) | (room_sealed(g, x->id) ? 0 : A_ON);
    break;
  case KD_SCENE: fg = C_CYAN; break;
  case KD_FRIEND: fg = C_CYAN; attr = A_BOLD; break;
  case KD_RING: case KD_BEACON: fg = C_YELLOW; attr = t->wound ? A_BOLD | A_ON : 0; break;
  }
  bool foe = x->kind == KD_FOE || x->kind == KD_WALKER || x->kind == KD_BOSS || x->kind == KD_SPIT || x->kind == KD_GROW;
  if (foe && g->w.scr[g->scr].night && !lit) fg = C_BLUE, attr &= A_BLINK | A_HOT; // in the dark a foe is only a shape, until the light finds it
  if (lit && ch == G_DOT) fg = C_WHITE; // the light on bare ground is a white bar. left blue it is the void's look, all but the glyph
  put(s, r, c, ch, fg, attr | (lit ? A_REV : 0));
}

static void map(const Game *g, Screen *s, Lay l) {
  const Buf *b = &g->vi.buf;
  const ScrDef *d = &g->w.scr[g->scr];
  Pos p = g->vi.cur;
  // a room smaller than the pane sits in its middle, by its authored size so it does not drift as rows are cut.
  // a row joined longer than the pane scrolls sideways to keep the hero in view
  // and rows written past the foot of the pane scroll up the same way
  int oy = MAP_R + (l.pane_h - d->rows) / 2, ox = MAP_C + (MAP_W - d->cols) / 2;
  int left = 0, top = 0;
  if (p.c >= MAP_C + MAP_W - ox) ox = MAP_C, left = p.c >= MAP_W ? p.c - MAP_W + 1 : 0;
  if (p.r >= MAP_R + l.pane_h - oy) oy = MAP_R, top = p.r >= l.pane_h ? p.r - l.pane_h + 1 : 0;
  int lock = 0; // rows above the pane still count: a lock may open up there
  for (int r = 0; r < b->n && oy + r - top < MAP_R + l.pane_h; r++) {
    int la = 0, lz = 0; // the light: cells la to lz-1 of this row. one past the end is the row's break
    bool lit = vi_lit(&g->vi, r, &la, &lz);
    for (int c = 0; c < b->row[r].len; c++) {
      const Cell *x = &b->row[r].c[c];
      if (x->kind == KD_LOCK) lock = lock == x->id ? 0 : lock ? lock : x->id;
      if (r >= top && c >= left && ox + c - left < MAP_C + MAP_W) cell(g, s, oy + r - top, ox + c - left, x, x->kind == KD_LOCK ? 0 : lock, lit && c >= la && c < lz);
    }
    int end = b->row[r].len; // a lit break, or an empty row lit whole, shows as one lit cell
    if (lit && lz > end && la <= end && r >= top && end >= left && ox + end - left < MAP_C + MAP_W) put(s, oy + r - top, ox + end - left, ' ', C_WHITE, A_REV);
  }
  int ch = (unsigned char)buf_ch(b, p);
  bool writing = g->vi.mode == MODE_INSERT; // the hero is where the next letter goes
  int hr = oy + p.r - top, hc = ox + p.c - left;
  if (hr >= 0 && hr < SCR_H && hc >= 0 && hc < SCR_W) s->under = s->px[hr][hc];
  // a block. but all the light falls on is a block too, of its own colour, and white for ground and plain words:
  // in the light the hero is the one cell that is not lit, bold and underlined
  put(s, hr, hc, ch && ch != ' ' ? shown(ch) : writing ? '_' : '@', writing ? C_GREEN : C_WHITE, (g->vi.vis ? A_UNDER : A_REV) | A_BOLD | A_YOU);
}

// the zone as a grid of rooms, two cells a room: the room, and the door to its east. the row between
// two rows of rooms holds the doors south. only rooms the hero has seen, until the chart is found.
// a way a sigil still shuts is an x, and a room the chart knows that no one has walked is a dot: said by the
// glyph, since a screen with no colour is told nothing by yellow and blue
static void minimap(const Game *g, Screen *s, int top, int left, int h, int w) {
  const ScrDef *cur = &g->w.scr[g->scr];
  int z = cur->zid, x0 = 99, x1 = -99, y0 = 99, y1 = -99;
  for (int i = 0; i < g->w.n; i++) {
    const ScrDef *d = &g->w.scr[i];
    if (!d->placed || d->zid != z) continue;
    if (d->gx < x0) x0 = d->gx;
    if (d->gx > x1) x1 = d->gx;
    if (d->gy < y0) y0 = d->gy;
    if (d->gy > y1) y1 = d->gy;
  }
  int vw = (w + 1) / 2, vh = (h + 1) / 2; // rooms that fit. a bigger zone scrolls to keep the hero's room in view
  if (x1 - x0 + 1 > vw) x0 = cur->gx - vw / 2 < x0 ? x0 : cur->gx - vw / 2 > x1 - vw + 1 ? x1 - vw + 1 : cur->gx - vw / 2;
  if (y1 - y0 + 1 > vh) y0 = cur->gy - vh / 2 < y0 ? y0 : cur->gy - vh / 2 > y1 - vh + 1 ? y1 - vh + 1 : cur->gy - vh / 2;
  // a zone that fits sits in the middle, and stays there: it is centred on its whole shape, seen or not
  int ox = x1 - x0 + 1 > vw ? 0 : (w - (x1 - x0) * 2 - 1) / 2, oy = y1 - y0 + 1 > vh ? 0 : (h - (y1 - y0) * 2 - 1) / 2;
#define MPUT(R, C, CH, FG, AT) \
  do { \
    if ((R) >= 0 && (R) < h && (C) >= 0 && (C) < w) put(s, top + (R), left + (C), CH, FG, AT); \
  } while (0)
  static const int dr[] = {0, -1, 0, 1, 0}, dc[] = {0, 0, 1, 0, -1};
  for (int i = 0; i < g->w.n; i++) {
    const ScrDef *d = &g->w.scr[i];
    if (!d->placed || d->zid != z || !(g->seen[i] || g->chart[z])) continue;
    int r = oy + (d->gy - y0) * 2, c = ox + (d->gx - x0) * 2;
    for (int k = DR_N; k <= DR_W; k++) {
      const DoorDef *o = &d->door[k];
      if (!o->used || !g->w.scr[o->to_scr].placed || g->w.scr[o->to_scr].zid != z) continue;
      bool shut = o->sigil && !(g->unlocked[i] >> k & 1);
      if (o->crack && !(g->unlocked[i] >> k & 1)) continue; // no one has drawn a way through a wall
      MPUT(r + dr[k], c + dc[k], shut ? 'x' : dr[k] ? G_V : G_H, shut ? C_YELLOW : C_WHITE, 0);
    }
  }
  for (int i = 0; i < g->w.n; i++) { // rooms after doors: a room is never hidden by a door's stub
    const ScrDef *d = &g->w.scr[i];
    if (!d->placed || d->zid != z || !(g->seen[i] || g->chart[z])) continue;
    int r = oy + (d->gy - y0) * 2, c = ox + (d->gx - x0) * 2;
    if (i == g->scr) MPUT(r, c, '@', C_WHITE, A_REV | A_BOLD);
    else if (d->chest >= 0 && !g->chest_taken[i]) MPUT(r, c, 'c', C_YELLOW, A_BOLD);
    else if (d->has_heart && !g->heart_taken[i]) MPUT(r, c, G_HEART, C_RED, A_BOLD);
    else MPUT(r, c, leads_out(&g->w, d) ? '>' : g->seen[i] ? G_ROOM : G_DOT, g->seen[i] ? C_WHITE : C_BLUE, 0);
  }
#undef MPUT
}

// break a message into lines no wider than w, at spaces. returns how many
static int wrap(const char *t, int w, char out[][SCR_W], int max) {
  int n = 0;
  while (*t && n < max) {
    int len = (int)strlen(t), cut = len;
    if (len > w) {
      cut = w;
      while (cut > 0 && t[cut] != ' ') cut--;
      if (cut == 0) cut = w;
    }
    memcpy(out[n], t, (size_t)cut);
    out[n++][cut] = 0;
    t += cut;
    while (*t == ' ') t++;
  }
  return n;
}

// the log fills from the bottom: the newest message last. it fades with age: what the last key said is bold,
// what the key before that said is plain, and all older is dim
static void logpane(const Game *g, Screen *s, Lay l) {
  int row = LAST - 1;
  long prev = -1; // the newest key before this one that said anything
  for (int i = MSG_N - 1; i >= 0; i--)
    if (g->msg[i].text[0] && g->msg[i].seq != g->seq) {
      prev = g->msg[i].seq;
      break;
    }
  for (int i = MSG_N - 1; i >= 0 && row > l.rule_lo; i--) {
    const Msg *m = &g->msg[i];
    char lines[8][SCR_W];
    int n = wrap(m->text, l.log_w, lines, 8);
    if (n > row - l.rule_lo && i < MSG_N - 1) break; // an older message shows whole or not at all
    for (int k = n - 1; k >= 0 && row > l.rule_lo; k--)
      text(s, row--, 2, lines[k], m->kind == MSG_SHADE ? C_CYAN : C_WHITE, m->seq == g->seq ? A_BOLD : m->seq == prev ? 0 : A_DIM);
  }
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
  int lit = room_lamps(g, true), dark = room_lamps(g, false), fg = C_WHITE, at = 0;
  buf[0] = 0;
  if (boss) {
    if (heads > 1) snprintf(buf, sizeof buf, " %s +%d  %d/%d ", boss, heads - 1, hp, hp0);
    else snprintf(buf, sizeof buf, " %s  %d/%d ", boss, hp, hp0);
    fg = C_MAGENTA, at = A_BOLD;
  } else if (lit + dark) {
    snprintf(buf, sizeof buf, " %s %d/%d ", room_beacons(g) ? "beacons" : "lamps", lit, lit + dark);
    fg = C_YELLOW, at = dark ? 0 : A_BOLD;
  } else if (room_locks(g, true) + room_locks(g, false)) {
    int ok = room_locks(g, true), wrong = room_locks(g, false);
    snprintf(buf, sizeof buf, " locks %d/%d ", ok, ok + wrong);
    fg = wrong ? C_YELLOW : C_GREEN, at = wrong ? 0 : A_BOLD;
  }

  // the right end: hearts, then the flow. past eight hearts they are counted, not drawn. when the bar is
  // full the flow makes way first, then what the room counts. the hearts always show
  char flow[16], count[16];
  int flow_w = g->flow > 1 ? snprintf(flow, sizeof flow, " flow x%d", g->flow) : 0;
  bool counted = g->max_hearts > 8;
  int hearts_w = counted ? 1 + snprintf(count, sizeof count, "%d/%d", g->hearts, g->max_hearts) : g->max_hearts;
  int need = c + 1 + (int)strlen(buf), right = SCR_W - 2 - hearts_w - 1;
  if (right - flow_w < need) flow_w = 0;
  right -= flow_w;
  if (buf[0] && need <= right) text(s, 0, c + 1, buf, fg, at);
  c = right;
  put(s, 0, c++, ' ', C_WHITE, 0);
  bool hurt_now = g->last_hurt == g->tick; // the heart just lost blinks until the next key
  if (counted) {
    put(s, 0, c++, G_HEART, C_RED, A_BOLD);
    c = text(s, 0, c, count, C_RED, hurt_now ? A_BOLD | A_BLINK : A_BOLD);
  }
  for (int i = 0; !counted && i < g->max_hearts; i++) {
    bool lost_now = i == g->hearts && hurt_now;
    put(s, 0, c++, i < g->hearts ? G_HEART : lost_now ? 'x' : G_DOT, i < g->hearts || lost_now ? C_RED : C_WHITE,
        i < g->hearts ? A_BOLD : lost_now ? A_BOLD | A_BLINK : 0);
  }
  if (flow_w) c = text(s, 0, c, flow, C_YELLOW, A_BOLD);
  put(s, 0, c, ' ', C_WHITE, 0);

  int room = SCR_W - 4;
  if (g->sigils[d->zid]) {
    snprintf(buf, sizeof buf, "sigil %d", g->sigils[d->zid]);
    text(s, 1, SCR_W - 2 - (int)strlen(buf), buf, C_YELLOW, A_BOLD);
    room -= (int)strlen(buf) + 1;
  }
  // the key bar: when the hero holds more than fits, the oldest keys make way. :keys still lists them all
  int from = 0, wide = 0;
  for (int i = 0; i < SK_N; i++)
    if ((g->vi.keys & (1ull << i)) && key_bar[i][0]) wide += (int)strlen(key_bar[i]) + 1;
  for (; wide - 1 > room - (from ? 3 : 0) && from < SK_N; from++)
    if ((g->vi.keys & (1ull << from)) && key_bar[from][0]) wide -= (int)strlen(key_bar[from]) + 1;
  c = 2;
  if (from) c = text(s, 1, c, "..", C_WHITE, 0) + 1;
  for (int i = from; i < SK_N; i++)
    if ((g->vi.keys & (1ull << i)) && key_bar[i][0]) c = text(s, 1, c, key_bar[i], C_WHITE, A_BOLD) + 1;

  if (g->vi.mode == MODE_SEARCH) { // the stroke so far and the line being typed. a long line shows its end
    char typed[sizeof g->vi.show + 2 * EXL_MAX + 8], line[2 * EXL_MAX + 2];
    int o = 0;
    for (const char *l = g->vi.line; *l; l++) { // a key put in after ^V shows as vim shows it: ^ and its letter
      unsigned char ch = (unsigned char)*l;
      if (ch < 32 || ch > 126) line[o++] = '^', line[o++] = ch == 127 ? '?' : ch > 127 ? '?' : (char)(ch + 64);
      else line[o++] = (char)ch;
    }
    line[o] = 0;
    int n = snprintf(typed, sizeof typed, " %s%c%s%s ", g->vi.show, g->vi.line_dir, line, g->vi.line_lit ? "^" : "_"), fit = SCR_W - 2 - 23;
    text(s, LAST, 1, n > fit ? typed + n - fit : typed, C_WHITE, A_BOLD);
    text(s, LAST, SCR_W - 2 - 22, " enter: go  esc: drop ", C_WHITE, 0);
    return;
  } else {
    bool writing = g->vi.mode == MODE_INSERT;
    const char *mode = writing ? (g->vi.ins_cmd == 'R' ? " REPLACE " : " INSERT ") : g->vi.vis == 'V' ? " VISUAL LINE " : g->vi.vis == K_CTRL_V ? " VISUAL BLOCK " : g->vi.vis ? " VISUAL " : " NORMAL ";
    c = text(s, LAST, 1, mode, writing ? C_GREEN : C_WHITE, A_BOLD | (g->vi.vis ? A_REV : 0));
    if (g->vi.taping >= 0) { // as vim says it
      snprintf(buf, sizeof buf, "recording @%c ", g->vi.tape_as);
      c = text(s, LAST, c, buf, C_WHITE, A_BOLD);
    }
    if (g->vi.show[0]) {
      c = text(s, LAST, c, g->vi.show, C_YELLOW, A_BOLD);
      put(s, LAST, c, ' ', C_WHITE, 0);
    }
  }
  if (g->vi.mode == MODE_INSERT) { // : and K are letters now. say the one key that is not
    text(s, LAST, SCR_W - 2 - 19, " esc: stop writing ", C_WHITE, 0);
    return;
  }
  if (g->vi.taping >= 0) { // the one key that ends it
    text(s, LAST, SCR_W - 2 - 9, " q: stop ", C_WHITE, 0);
    return;
  }
  static const char *const legend[] = {"K hint", ":keys", ":map", ":e!", ":q"};
  c = SCR_W - 2 - 33;
  put(s, LAST, c++, ' ', C_WHITE, 0);
  for (int i = 0; i < 5; i++) {
    if (i) {
      put(s, LAST, c++, ' ', C_WHITE, 0);
      put(s, LAST, c++, G_DOT, C_WHITE, 0);
      put(s, LAST, c++, ' ', C_WHITE, 0);
    }
    c = text(s, LAST, c, legend[i], C_WHITE, 0);
  }
  put(s, LAST, c, ' ', C_WHITE, 0);
}

// an empty box over the room, h rows from the top of the pane
static void box(Screen *s, int top, int h) {
  int left = 3, right = SCR_W - 4;
  for (int r = top; r < top + h; r++)
    for (int c = left; c <= right; c++) {
      bool edge_r = r == top || r == top + h - 1, edge_c = c == left || c == right;
      int ch = edge_r && edge_c ? (r == top ? (c == left ? G_TL : G_TR) : (c == left ? G_BL : G_BR)) : edge_r ? G_H : edge_c ? G_V : ' ';
      put(s, r, c, ch, C_WHITE, 0);
    }
}

// a box of text. the first line is the headline
// rule: the row of the rule under the room, -1 none. a card that would end on it is a row taller: no edge over an edge
static void card(Screen *s, const char lines[][52], int n, const char *go, int rule) {
  int top = MAP_R, h = n + 4;
  if (top + h - 1 == rule) h++;
  box(s, top, h);
  for (int i = 0; i < n; i++) text(s, top + 1 + i, 5, lines[i], i ? C_WHITE : C_YELLOW, i ? 0 : A_BOLD);
  text(s, top + h - 2, SCR_W - 5 - (int)strlen(go), go, C_GREEN, A_BOLD);
}

// every key the hero holds, one line each
static void codex(const Game *g, Screen *s) {
  rule(s, 2, G_LT, G_RT);
  text(s, 1, 2, "the keys you hold", C_YELLOW, A_BOLD);
  int r = 3, skip = g->card_arg, left = 0;
  for (int i = 0; i < SK_N; i++) {
    if (!(g->vi.keys & (1ull << i)) || skip-- > 0) continue;
    if (r >= 3 + CODEX_ROWS) {
      left++;
      continue;
    }
    text(s, r, 2, key_keys[i], C_WHITE, A_BOLD);
    text(s, r++, 13, key_help[i], C_WHITE, 0);
  }
  text(s, LAST - 1, 2, ":e! winds the room back. :q leaves.", C_WHITE, 0); // the two on the bar that do not say what they do
  text(s, LAST - 1, SCR_W - (left ? 13 : 8), left ? "enter more" : "enter", C_GREEN, A_BOLD);
}

// the map takes the whole picture too: the place the hero is in, as far as they have seen it
static void mapcard(const Game *g, Screen *s) {
  const ScrDef *d = &g->w.scr[g->scr];
  char buf[SCR_W];
  rule(s, 2, G_LT, G_RT);
  snprintf(buf, sizeof buf, "the map: %s", g->w.zone[d->zid]);
  text(s, 1, 2, buf, C_YELLOW, A_BOLD);
  if (d->placed) {
    minimap(g, s, 4, 2, LAST - 7, SCR_W - 4);
    int c = text(s, LAST - 1, 2, "@ you   c chest   ", C_WHITE, 0);
    put(s, LAST - 1, c, G_HEART, C_RED, A_BOLD);
    text(s, LAST - 1, c + 1, " heart   > way out", C_WHITE, 0);
    c = text(s, LAST - 2, 2, "x", C_YELLOW, 0);
    c = text(s, LAST - 2, c, " sealed   ", C_WHITE, 0);
    put(s, LAST - 2, c, G_DOT, C_BLUE, 0);
    text(s, LAST - 2, c + 1, " not walked", C_WHITE, 0);
  } else {
    text(s, 4, 2, "no one has drawn this place yet.", C_WHITE, 0);
  }
  text(s, LAST - 1, SCR_W - 8, "enter", C_GREEN, A_BOLD);
}

static void cards(const Game *g, Screen *s, int rule) {
  char l[CARD_LINES][52] = {{0}};
  int n = 0;
  const char *go = "enter";
  switch (g->card) {
  case CARD_ITEM:
    snprintf(l[n++], 52, "you found the %s. %s.", item_name[g->card_arg], item_blurb[g->card_arg]);
    for (int i = 0, skip = g->card_at; i < SK_N; i++) {
      if (key_item[i] != g->card_arg || skip-- > 0) continue;
      if (n + 2 > CARD_LINES) { // more rows than a page holds: enter turns to the next
        go = "enter more";
        break;
      }
      snprintf(l[n++], 52, "%s", key_keys[i]);
      snprintf(l[n++], 52, "  %.48s", key_help[i]);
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
  case CARD_END:
    snprintf(l[n++], 52, "the page goes still.");
    snprintf(l[n++], 52, "the blot is gone, and every word is back.");
    snprintf(l[n++], 52, "deaths %d   hearts %d", g->deaths, g->max_hearts);
    break;
  }
  card(s, l, n, go, rule);
}

static void title(const Game *g, Screen *s) {
  static const char *const logo[] = {
    "       _                       _   ",
    "__   _(_) __ _ _   _  ___  ___| |_ ",
    "\\ \\ / / |/ _` | | | |/ _ \\/ __| __|",
    " \\ V /| | (_| | |_| |  __/\\__ \\ |_ ",
    "  \\_/ |_|\\__, |\\__,_|\\___||___/\\__|",
    "            |_|                    "};
  text(s, 12, 12, "a land made of text. you are the cursor.", C_WHITE, 0);
  text(s, 13, 12, "every key you press, the world moves once.", C_WHITE, 0);
  if (g->state == ST_CARD) return; // a card asks its own question over this: the only keys on the screen are its own
  for (int i = 0; i < 6; i++) text(s, 4 + i, 12, logo[i], C_GREEN, A_BOLD);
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
  frame(s);
  if (!playing) {
    title(g, s);
    if (g->state == ST_CARD) cards(g, s, -1);
    return;
  }
  if (g->state == ST_CARD && (g->card == CARD_KEYS || g->card == CARD_MAP)) { // these take the whole picture
    if (g->card == CARD_KEYS) codex(g, s);
    else mapcard(g, s);
    return;
  }
  Lay l = layout(g);
  walls(g, s, l);
  map(g, s, l);
  if (l.mini) minimap(g, s, l.rule_lo + 1, MINI_C + 2, LAST - 1 - l.rule_lo, MINI_W - 2);
  logpane(g, s, l);
  hud(g, s);
  if (g->state == ST_CARD) cards(g, s, l.rule_lo);
}
