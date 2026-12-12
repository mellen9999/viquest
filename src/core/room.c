// the rules of one screen: what loads, what a landing does, how monsters act, what opens.
#include "game.h"
#include "item.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void copy(char *dst, size_t n, const char *src, size_t len) {
  if (len > n - 1) len = n - 1;
  memcpy(dst, src, len);
  dst[len] = 0;
}

static void push(Game *g, const char *line, size_t len) {
  memmove(g->msg[0], g->msg[1], 2 * sizeof g->msg[0]);
  copy(g->msg[2], sizeof g->msg[2], line, len);
}

// add a message to the log. a long one wraps onto a second line
void game_say(Game *g, const char *fmt, ...) {
  char text[2 * sizeof g->msg[0]];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof text, fmt, ap);
  va_end(ap);
  size_t max = sizeof g->msg[0] - 1, len = strlen(text), cut = max;
  g->msg_new = 1;
  if (len <= max) {
    push(g, text, len);
    return;
  }
  while (cut > 0 && text[cut] != ' ') cut--;
  if (cut == 0) cut = max;
  const char *rest = text + cut + (text[cut] == ' ');
  push(g, text, cut);
  push(g, rest, strlen(rest));
  g->msg_new = 2;
}

static bool is_foe(int kind) { return kind == KD_FOE || kind == KD_WALKER || kind == KD_BOSS; }
static bool same(Pos a, Pos b) { return a.r == b.r && a.c == b.c; }

int room_foes(const Game *g) {
  int n = 0;
  for (int i = 1; i <= g->nth; i++) n += is_foe(g->th[i].kind) && g->th[i].hp > 0;
  return n;
}

void room_enter(Game *g, int scr, int door) {
  const ScrDef *d = &g->w.scr[scr];
  if (g->scr < 0 || strcmp(g->w.scr[g->scr].zone, d->zone)) {
    g->resp_scr = scr; // a new zone: death brings the hero back to this door
    g->resp_door = door;
  }
  g->scr = scr;
  g->entry_door = door;
  g->steps = 0;
  g->nth = 0;
  g->cmd = false;
  memset(g->th, 0, sizeof g->th);
  buf_clear(&g->vi.buf);
  g->vi.buf.n = d->rows;

  Pos start = {0, 0};
  bool found = false;
  for (int r = 0; r < d->rows; r++)
    for (int c = 0; c < d->cols; c++) {
      char t = d->tag[r][c];
      Cell x = {d->map[r][c], (uint8_t)tag_kind(t), 0};
      if ((x.kind == KD_CHEST && g->chest_taken[scr]) || (x.kind == KD_HEART && g->heart_taken[scr]))
        x = (Cell){' ', KD_NONE, 0};
      if (x.kind == KD_DOOR) x.id = (uint8_t)(t - '0');
      if (is_foe(x.kind)) {
        bool joins = c > 0 && d->tag[r][c - 1] == t;
        if (!joins && g->nth + 1 < MAX_THING) g->nth++;
        if (!joins && g->th[g->nth].kind) x.kind = KD_NONE; // out of slots: plain text, never a crash
        if (x.kind != KD_NONE) {
          Thing *th = &g->th[g->nth];
          th->kind = x.kind;
          if (th->hp0 < sizeof th->name - 1) th->name[th->hp0] = x.ch;
          th->hp0++;
          th->hp++;
          x.id = (uint8_t)g->nth;
        }
      }
      bool here = door ? (x.kind == KD_DOOR && x.id == door) : t == '@';
      if (here && !found) {
        start = (Pos){r, c};
        found = true;
      }
      buf_push(&g->vi.buf, r, x);
    }
  for (int i = 1; i <= g->nth; i++)
    if (!strcmp(g->th[i].name, "r")) strcpy(g->th[i].name, "rat");

  g->vi.cur = g->entry = start;
  g->vi.want = start.c;
  g->vi.keys = item_keys(g->items);
  vi_reset(&g->vi);
  game_say(g, "%s", d->say);
}

static void hurt(Game *g, const char *why, const char *who) {
  g->hearts--;
  g->flow = 0;
  game_say(g, why, who);
}

static void killed(Game *g, const Thing *t) {
  g->flow = g->last_kill >= 0 && g->tick - g->last_kill <= FLOW_GAP ? g->flow + 1 : 1;
  g->last_kill = g->tick;
  if (g->flow >= FLOW_HEAL && g->hearts < g->max_hearts) {
    g->hearts++;
    game_say(g, "the %s dies. flow x%d: a heart returns.", t->name, g->flow);
  } else if (g->flow > 1) {
    game_say(g, "the %s dies. flow x%d.", t->name, g->flow);
  } else {
    game_say(g, "the %s dies.", t->name);
  }
}

// recount every monster's letters. letters are hit points
static void census(Game *g) {
  int cnt[MAX_THING] = {0};
  const Buf *b = &g->vi.buf;
  for (int r = 0; r < b->n; r++)
    for (int c = 0; c < b->row[r].len; c++) {
      const Cell *x = &b->row[r].c[c];
      if (is_foe(x->kind) && x->id < MAX_THING) cnt[x->id]++;
    }
  for (int i = 1; i <= g->nth; i++) {
    Thing *t = &g->th[i];
    if (!is_foe(t->kind) || t->hp == 0) continue;
    int was = t->hp;
    t->hp = (uint8_t)cnt[i];
    if (t->hp == 0) killed(g, t);
    else if (t->hp < was) game_say(g, "the %s is cut. %d left.", t->name, t->hp);
  }
}

static void blank_kind(Game *g, int kind) {
  Buf *b = &g->vi.buf;
  for (int r = 0; r < b->n; r++)
    for (int c = 0; c < b->row[r].len; c++)
      if (b->row[r].c[c].kind == kind) b->row[r].c[c] = (Cell){' ', KD_NONE, 0};
}

static void leave_by(Game *g, int door) {
  const ScrDef *d = &g->w.scr[g->scr];
  if (d->par > 0 && door == d->leave && g->entry_door == d->enter) {
    int medal = g->steps < d->par ? MEDAL_STAR : g->steps == d->par ? MEDAL_GOLD : g->steps <= d->par + (d->par + 1) / 2 ? MEDAL_SILVER : MEDAL_BRONZE;
    static const char *const name[] = {"", "bronze", "silver", "gold", "a star, under par"};
    if (medal > g->medal[g->scr]) g->medal[g->scr] = (uint8_t)medal;
    if (!g->best[g->scr] || g->steps < g->best[g->scr]) g->best[g->scr] = g->steps;
    game_say(g, "%s: %s. %d keys, par %d.", d->title, name[medal], g->steps, d->par);
  }
  room_enter(g, d->door[door].to_scr, d->door[door].to_door);
}

// after a fall: back where the hero came in. if cutting has moved the ground since, the nearest
// solid cell in reading order, so the hero is never left standing on nothing
static void climb_out(Game *g) {
  const Buf *b = &g->vi.buf;
  Pos p = g->entry;
  const Cell *x = buf_at(b, p);
  if (!x || x->kind == KD_VOID) {
    p = (Pos){0, 0};
    for (int r = 0; r < b->n; r++)
      for (int c = 0; c < b->row[r].len; c++)
        if (b->row[r].c[c].kind != KD_VOID) {
          p = (Pos){r, c};
          r = b->n;
          break;
        }
  }
  g->vi.cur = p;
  g->vi.want = p.c;
}

// the hero stands on something new, by moving or because the row slid under them.
// true when that ended this screen's turn
static bool land(Game *g) {
  const ScrDef *d = &g->w.scr[g->scr];
  const Cell *x = buf_at(&g->vi.buf, g->vi.cur);
  if (!x) return false;
  switch (x->kind) {
  case KD_VOID:
    hurt(g, "you fall into the void.%s", "");
    climb_out(g);
    return false;
  case KD_DOOR:
    if (d->door[x->id].slay && !g->opened[g->scr] && room_foes(g) > 0) {
      game_say(g, "sealed. something here still lives.");
      return false;
    }
    leave_by(g, x->id);
    return true;
  case KD_CHEST:
    g->chest_taken[g->scr] = true;
    g->items |= 1u << d->chest;
    g->vi.keys = item_keys(g->items);
    blank_kind(g, KD_CHEST);
    g->state = ST_CARD;
    g->card = CARD_ITEM;
    g->card_arg = d->chest;
    return true;
  case KD_HEART:
    g->heart_taken[g->scr] = true;
    g->hearts = ++g->max_hearts;
    blank_kind(g, KD_HEART);
    g->ended |= d->end;
    g->state = ST_CARD;
    g->card = d->end ? CARD_END : CARD_HEART;
    return true;
  }
  return false;
}

static int sign(int v) { return (v > 0) - (v < 0); }

// every walker takes one step toward the hero. one standing next to you rears first, then bites
static void walkers(Game *g) {
  Buf *b = &g->vi.buf;
  Pos at[MAX_THING];
  int n = 0;
  for (int r = 0; r < b->n; r++)
    for (int c = 0; c < b->row[r].len; c++)
      if (b->row[r].c[c].kind == KD_WALKER && n < MAX_THING) at[n++] = (Pos){r, c};

  for (int i = 0; i < n; i++) {
    Cell *me = &b->row[at[i].r].c[at[i].c];
    Thing *t = &g->th[me->id];
    Pos hero = g->vi.cur;
    int dr = sign(hero.r - at[i].r), dc = sign(hero.c - at[i].c);
    bool rear = false;
    if (dr || dc) { // standing on it pins it
      int far_c = hero.c > at[i].c ? hero.c - at[i].c : at[i].c - hero.c;
      int far_r = hero.r > at[i].r ? hero.r - at[i].r : at[i].r - hero.r;
      Pos try[2] = {{at[i].r, at[i].c + dc}, {at[i].r + dr, at[i].c}};
      if (!dc || (dr && far_r > far_c)) {
        Pos swap = try[0];
        try[0] = try[1];
        try[1] = swap;
      }
      for (int k = 0; k < 2; k++) {
        if (same(try[k], at[i])) continue;
        if (same(try[k], hero)) {
          if (t->wound) hurt(g, "the %s bites.", t->name);
          else rear = true;
          break;
        }
        Cell *to = (Cell *)buf_at(b, try[k]);
        if (to && to->kind == KD_NONE && to->ch == ' ') {
          Cell tmp = *to;
          *to = *me;
          *me = tmp;
          break;
        }
      }
    }
    t->wound = rear;
  }
}

// a boss puts a letter back on its tail every few ticks
static void regrow(Game *g) {
  if (g->tick % BOSS_REGROW) return;
  Buf *b = &g->vi.buf;
  for (int r = 0; r < b->n; r++)
    for (int c = b->row[r].len - 2; c >= 0; c--) {
      Cell *x = &b->row[r].c[c], *next = x + 1;
      if (x->kind != KD_BOSS || next->kind != KD_NONE || next->ch != ' ') continue;
      Thing *t = &g->th[x->id];
      if (t->hp == 0 || t->hp >= t->hp0) continue;
      *next = (Cell){t->name[t->hp % strlen(t->name)], KD_BOSS, x->id};
      t->hp++;
      return;
    }
}

void room_tick(Game *g, Pos before, Cell under) {
  const ScrDef *d = &g->w.scr[g->scr];
  g->steps++;
  g->tick++;
  census(g);
  const Cell *now = buf_at(&g->vi.buf, g->vi.cur);
  bool fresh = !same(before, g->vi.cur) || (now && (now->kind != under.kind || now->id != under.id));
  if (fresh && land(g)) return;
  walkers(g);
  regrow(g);
  if (!g->opened[g->scr] && room_foes(g) == 0)
    for (int k = 1; k <= MAX_DOOR; k++)
      if (d->door[k].used && d->door[k].slay) {
        g->opened[g->scr] = true;
        game_say(g, "a door grinds open.");
        break;
      }
  if (g->hearts <= 0) {
    g->deaths++;
    g->state = ST_CARD;
    g->card = CARD_DEAD;
  }
}
