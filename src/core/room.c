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

// add a message to the log. a long one wraps, by words, onto as many of the three lines as it needs
void game_say(Game *g, const char *fmt, ...) {
  char text[3 * sizeof g->msg[0]];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof text, fmt, ap);
  va_end(ap);
  const size_t max = sizeof g->msg[0] - 1;
  g->msg_new = 0;
  for (const char *s = text; *s && g->msg_new < 3;) {
    size_t len = strlen(s), cut = len;
    if (len > max) {
      cut = max;
      while (cut > 0 && s[cut] != ' ') cut--;
      if (cut == 0) cut = max;
    }
    memmove(g->msg[0], g->msg[1], 2 * sizeof g->msg[0]);
    copy(g->msg[2], sizeof g->msg[2], s, cut);
    g->msg_new++;
    s += cut;
    while (*s == ' ') s++;
  }
}

static bool is_foe(int kind) { return kind == KD_FOE || kind == KD_WALKER || kind == KD_BOSS || kind == KD_SPIT || kind == KD_GROW; }
static bool is_thing(int kind) { return is_foe(kind) || kind == KD_RING || kind == KD_FRIEND || kind == KD_LOCK; }
static bool blank(int ch) { return ch == ' ' || ch == '\t'; }
static bool same(Pos a, Pos b) { return a.r == b.r && a.c == b.c; }

int room_foes(const Game *g) {
  int n = 0;
  for (int i = 1; i <= g->nth; i++) n += is_foe(g->th[i].kind) && g->th[i].hp > 0;
  return n;
}

int room_lamps(const Game *g, bool lit) {
  int n = 0;
  for (int i = 1; i <= g->nth; i++) n += g->th[i].kind == KD_RING && g->th[i].hp > 0 && g->th[i].wound == lit;
  return n;
}

int room_locks(const Game *g, bool done) {
  int n = 0;
  for (int i = 1; i <= g->nth; i++) n += g->th[i].kind == KD_LOCK && g->th[i].wound == done;
  return n;
}

// nothing left to kill, nothing left to light, nothing left to set right
bool room_clear(const Game *g) { return room_foes(g) == 0 && room_lamps(g, false) == 0 && room_locks(g, false) == 0; }

// a lock's two posts, in reading order. false: one of them has been cut away
static bool posts(const Game *g, int id, Pos *a, Pos *z) {
  const Buf *b = &g->vi.buf;
  int n = 0;
  for (int r = 0; r < b->n && n < 2; r++)
    for (int c = 0; c < b->row[r].len && n < 2; c++)
      if (b->row[r].c[c].kind == KD_LOCK && b->row[r].c[c].id == id) *(n++ ? z : a) = (Pos){r, c};
  return n == 2;
}

// the lock the hero stands in: on a post, or anywhere between the two. 0 none
int room_lock_at(const Game *g, Pos p) {
  Pos a, z;
  for (int i = 1; i <= g->nth; i++)
    if (g->th[i].kind == KD_LOCK && posts(g, i, &a, &z) && (p.r > a.r || (p.r == a.r && p.c >= a.c)) &&
        (p.r < z.r || (p.r == z.r && p.c <= z.c)))
      return i;
  return 0;
}

const char *room_want(const Game *g, int id) { return g->w.scr[g->scr].want[g->th[id].charge]; }

// does the text between a lock's posts read as it wants? blanks at either end of a row do not count,
// and neither does an empty first or last row: posts may stand on rows of their own
static bool reads_true(const Game *g, int id) {
  const Buf *b = &g->vi.buf;
  Pos a, z;
  if (!posts(g, id, &a, &z)) return false;
  char got[BUF_COLS * 2];
  int n = 0;
  bool first = true;
  for (int r = a.r; r <= z.r; r++) {
    const Line *l = &b->row[r];
    int from = r == a.r ? a.c + 1 : 0, to = r == z.r ? z.c : l->len;
    while (from < to && blank(l->c[from].ch)) from++;
    while (to > from && blank(l->c[to - 1].ch)) to--;
    if (from == to && a.r != z.r && (r == a.r || r == z.r)) continue;
    if (n + (to - from) + 2 > (int)sizeof got) return false;
    if (!first) got[n++] = '\n';
    first = false;
    for (int c = from; c < to; c++) got[n++] = l->c[c].ch;
  }
  got[n] = 0;
  return !strcmp(got, room_want(g, id));
}

bool room_sealed(const Game *g, int door) {
  return g->w.scr[g->scr].door[door].slay && !g->opened[g->scr] && !room_clear(g);
}

void room_enter(Game *g, int scr, int door) {
  const ScrDef *d = &g->w.scr[scr];
  // death brings the hero back to the door of the place: the way into a dungeon, or the last door used outside
  if (g->scr < 0 || strcmp(g->w.scr[g->scr].zone, d->zone) || !strcmp(d->zone, "surface")) {
    g->resp_scr = scr;
    g->resp_door = door;
  }
  g->scr = scr;
  g->entry_door = door;
  g->steps = 0;
  g->nth = 0;
  g->cmd = false;
  g->warned = false;
  g->in_lock = 0;
  memset(g->th, 0, sizeof g->th);
  buf_clear(&g->vi.buf);
  vi_fresh(&g->vi); // a new place: nothing here to undo yet. what the hero carries in registers stays
  g->vi.buf.n = d->rows;

  Pos start = {0, 0};
  bool found = false;
  int open_lock = 0, locks = 0; // open_lock: below zero while its first post is the one being placed
  int run = 0;                  // the thing a run of one tag letter is building
  for (int r = 0; r < d->rows; r++)
    for (int c = 0; c < d->cols && d->map[r][c]; c++) {
      char t = d->tag[r][c];
      Cell x = {d->map[r][c], (uint8_t)tag_kind(t), 0};
      if ((x.kind == KD_CHEST && g->chest_taken[scr]) || (x.kind == KD_HEART && g->heart_taken[scr]))
        x = (Cell){' ', KD_NONE, 0};
      if (x.kind == KD_DOOR) x.id = (uint8_t)(t - '0');
      if (x.kind == KD_LOCK) { // posts pair up in reading order: open, close, open, close
        if (!open_lock && g->nth + 1 < MAX_THING && locks < d->nlock) {
          open_lock = -(++g->nth);
          g->th[g->nth] = (Thing){.kind = KD_LOCK, .charge = (uint8_t)locks++, .name = "lock"};
        }
        if (!open_lock) {
          x.kind = KD_NONE;
        } else {
          x.id = (uint8_t)(open_lock < 0 ? -open_lock : open_lock);
          g->th[x.id].hp0++, g->th[x.id].hp++;
          open_lock = open_lock < 0 ? -open_lock : 0;
        }
      } else if (is_thing(x.kind)) {
        bool joins = x.kind != KD_RING && c > 0 && d->tag[r][c - 1] == t && run;
        if (!joins) run = g->nth + 1 < MAX_THING ? ++g->nth : 0; // out of slots: plain text, never a crash
        if (!run) x.kind = KD_NONE;
        if (x.kind != KD_NONE) {
          Thing *th = &g->th[run];
          th->kind = x.kind;
          if (th->hp0 < sizeof th->name - 1) th->name[th->hp0] = x.ch;
          if (th->hp0 < 250) th->hp0++, th->hp++;
          x.id = (uint8_t)run;
        }
      }
      bool here = door ? (x.kind == KD_DOOR && x.id == door) : t == '@';
      if (here && !found) {
        start = (Pos){r, c};
        found = true;
      }
      buf_push(&g->vi.buf, r, x);
    }
  static const char *const alias[][2] = {{"r", "rat"}, {"s", "spitter"}, {"o", "lamp"}};
  for (int i = 1; i <= g->nth; i++)
    for (unsigned k = 0; k < sizeof alias / sizeof *alias; k++)
      if (!strcmp(g->th[i].name, alias[k][0])) strcpy(g->th[i].name, alias[k][1]);

  for (int i = 1; i <= g->nth; i++)
    if (g->th[i].kind == KD_LOCK) g->th[i].wound = reads_true(g, i);
  g->vi.cur = g->entry = start;
  g->vi.want = start.c;
  g->vi.keys = item_keys(g->items);
  vi_reset(&g->vi);
  game_say(g, "%s", d->say);
}

static void hurt(Game *g, const char *why, const char *who) {
  g->hearts--;
  g->flow = 0;
  g->last_hurt = g->tick;
  game_say(g, why, who);
}

static void killed(Game *g, Thing *t) {
  bool again = t->slain || g->rewound; // no flow for a kill made twice, or made by turning time back
  t->slain = true;
  if (!again) {
    g->flow = g->last_kill >= 0 && g->tick - g->last_kill <= FLOW_GAP ? g->flow + 1 : 1;
    g->last_kill = g->tick;
  }
  if (again) {
    game_say(g, g->rewound ? "the %s is gone, as if it never came." : "the %s dies again.", t->name);
  } else if (g->flow >= FLOW_HEAL && g->hearts < g->max_hearts) {
    g->hearts++;
    game_say(g, "the %s dies. flow x%d: a heart returns.", t->name, g->flow);
  } else if (g->flow > 1) {
    game_say(g, "the %s dies. flow x%d.", t->name, g->flow);
  } else {
    game_say(g, "the %s dies.", t->name);
  }
  if (t->kind != KD_BOSS) return;
  for (int i = 1; i <= g->nth; i++) // linked: the ones still standing strike back
    if (g->th[i].kind == KD_BOSS && g->th[i].hp > 0) hurt(g, "the %s lashes back. cut them all in one stroke.", g->th[i].name);
}

// recount every thing's letters. letters are hit points, so the text is always the truth: what u brings
// back lives again. also notice a door cut out of the world, and keep what vi cannot know in step with it
static void census(Game *g) {
  int cnt[MAX_THING] = {0}, was[MAX_THING];
  bool door[MAX_DOOR + 1] = {false};
  Buf *b = &g->vi.buf;
  const ScrDef *d = &g->w.scr[g->scr];
  for (int r = 0; r < b->n; r++)
    for (int c = 0; c < b->row[r].len; c++) {
      Cell *x = &b->row[r].c[c];
      // a chest or a heart already taken stays taken, whatever u puts back
      if ((x->kind == KD_CHEST && g->chest_taken[g->scr]) || (x->kind == KD_HEART && g->heart_taken[g->scr])) *x = (Cell){' ', KD_NONE, 0};
      if (is_thing(x->kind) && (x->id == 0 || x->id > g->nth)) *x = (Cell){x->ch, KD_NONE, 0}; // no such thing here
      if (x->kind == KD_RING) x->ch = g->th[x->id].wound ? '*' : 'o';
      if (is_thing(x->kind)) cnt[x->id]++;
      if (x->kind == KD_DOOR && x->id <= MAX_DOOR) door[x->id] = true;
    }
  // u and ^R put old rows back, and a walker that has moved since may stand in them a second time.
  // the living keep their place: the copies in the rows put back go
  for (int r = g->vi.back_top; g->rewound && r < g->vi.back_top + g->vi.back_rows && r < b->n; r++)
    for (int c = 0; c < b->row[r].len; c++) {
      Cell *x = &b->row[r].c[c];
      if (x->kind != KD_WALKER || !g->th[x->id].hp || cnt[x->id] <= g->th[x->id].hp) continue;
      cnt[x->id]--;
      *x = (Cell){' ', KD_NONE, 0};
    }
  for (int i = 1; i <= g->nth; i++) {
    was[i] = g->th[i].hp;
    g->th[i].hp = (uint8_t)(cnt[i] > 250 ? 250 : cnt[i]);
  }
  int back = 0; // foes that u brought back to life
  const Thing *first = NULL;
  for (int i = 1; i <= g->nth; i++) {
    Thing *t = &g->th[i];
    if (!was[i] && t->hp && is_foe(t->kind) && !back++) first = t;
    if (t->hp >= was[i]) continue;
    if (t->kind == KD_FRIEND) hurt(g, "you cut the %s. it was no foe of yours.", t->name);
    else if (!is_foe(t->kind)) continue;
    else if (t->hp == 0) killed(g, t);
    else game_say(g, "the %s is cut. %d left.", t->name, t->hp);
  }
  if (back > 1) game_say(g, "the %s is back, and %d more with it.", first->name, back - 1);
  else if (back) game_say(g, "the %s is back.", first->name);
  const char *lost = NULL;
  for (int i = 1; i <= g->nth; i++) {
    Thing *t = &g->th[i];
    if (t->kind != KD_LOCK) continue;
    bool ok = reads_true(g, i);
    if (ok && !t->wound) {
      int wrong = room_locks(g, false) - 1;
      if (wrong) game_say(g, "the lock reads true. %d more to set right.", wrong);
      else game_say(g, "the lock reads true.");
    }
    t->wound = ok;
    if (t->hp < 2) lost = "a lock's post";
  }
  for (int k = 1; k <= MAX_DOOR; k++)
    if (d->door[k].used && !door[k]) lost = "a door";
  if (lost && !g->warned)
    game_say(g, "you cut %s out of the world. %s", lost, g->items >> IT_ECHO & 1 ? "u takes it back." : ":e! winds the room back.");
  g->warned = lost != NULL; // told once, and again if it happens after being mended
}

// what a lock wants, in one line. a row end reads as " / "
void room_tell(Game *g, int id) {
  char line[3 * WANT_MAX];
  int n = 0;
  for (const char *w = room_want(g, id); *w && n + 16 < (int)sizeof line; w++) {
    if (*w == '\n') n += snprintf(line + n, sizeof line - (size_t)n, w[1] == '\n' ? " / (empty)" : " / ");
    else line[n++] = *w;
  }
  line[n] = 0;
  if (g->th[id].wound) game_say(g, "this lock reads true.");
  else if (!line[0]) game_say(g, "this lock wants to stand empty.");
  else game_say(g, "this lock wants to read: %s", line);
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
  if (!x || x->kind == KD_VOID || x->kind == KD_RING) {
    p = (Pos){0, 0};
    for (int r = 0; r < b->n; r++)
      for (int c = 0; c < b->row[r].len; c++)
        if (b->row[r].c[c].kind != KD_VOID && b->row[r].c[c].kind != KD_RING) {
          p = (Pos){r, c};
          r = b->n;
          break;
        }
  }
  g->vi.cur = p;
  g->vi.want = p.c;
}

static void fall(Game *g, const char *why) {
  hurt(g, why, "");
  climb_out(g);
}

// the hero stands on something new, by moving or because the row slid under them.
// true when that ended this screen's turn
static bool land(Game *g) {
  const ScrDef *d = &g->w.scr[g->scr];
  Cell *x = (Cell *)buf_at(&g->vi.buf, g->vi.cur);
  if (!x) return false;
  bool hooked = vi_hooked(&g->vi);
  switch (x->kind) {
  case KD_VOID:
    fall(g, "you fall into the void.%s");
    return false;
  case KD_RING: {
    Thing *t = &g->th[x->id];
    if (!hooked) {
      fall(g, "the ring slips from your hand. only f and its letter can hold one.%s");
    } else if (!t->wound) {
      t->wound = true;
      t->t0 = g->tick;
      x->ch = '*';
      int dark = room_lamps(g, false);
      if (dark) game_say(g, "the lamp catches. %d still dark.", dark);
      else game_say(g, "the lamp catches. every lamp burns.");
    }
    return false;
  }
  case KD_DOOR:
    if (d->door[x->id].hook && !hooked) {
      fall(g, "this door hangs over the void. only f and its letter can reach it.%s");
      return false;
    }
    if (room_sealed(g, x->id)) {
      game_say(g, room_foes(g) ? "sealed. something here still lives."
                  : room_lamps(g, false) ? "sealed. a lamp here is still dark." : "sealed. a lock here still reads wrong. K on it.");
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

// a walker takes one step toward the hero. one standing next to you rears first, then bites
static void walk(Game *g, Pos at, Cell *me, Thing *t) {
  Buf *b = &g->vi.buf;
  Pos hero = g->vi.cur;
  int dr = sign(hero.r - at.r), dc = sign(hero.c - at.c);
  bool rear = false;
  if (dr || dc) { // standing on it pins it
    int far_c = hero.c > at.c ? hero.c - at.c : at.c - hero.c;
    int far_r = hero.r > at.r ? hero.r - at.r : at.r - hero.r;
    Pos try[2] = {{at.r, at.c + dc}, {at.r + dr, at.c}};
    if (!dc || (dr && far_r > far_c)) {
      Pos swap = try[0];
      try[0] = try[1];
      try[1] = swap;
    }
    for (int k = 0; k < 2; k++) {
      if (same(try[k], at)) continue;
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

// a spitter watches along its row, as far as the first thing in the way: only bare ground and the
// void can be seen across. a hero still in sight on the third tick is hit, unless they stand on it
static void spit(Game *g, Pos at, Thing *t, bool first) {
  if (!first) return; // one count per spitter per tick, however many letters it has
  const Line *l = &g->vi.buf.row[at.r];
  Pos hero = g->vi.cur;
  bool sees = hero.r == at.r && hero.c != at.c && hero.c < l->len;
  for (int c = (hero.c < at.c ? hero.c : at.c) + 1; sees && c < (hero.c < at.c ? at.c : hero.c); c++) {
    const Cell *x = &l->c[c];
    bool mine = x->kind == KD_SPIT && &g->th[x->id] == t;
    bool clear = x->kind == KD_VOID || (x->kind == KD_NONE && x->ch == ' ');
    if (!mine && !clear) sees = false;
  }
  if (sees && l->c[hero.c].kind == KD_SPIT && &g->th[l->c[hero.c].id] == t) sees = false; // standing on it
  if (!sees) {
    t->charge = 0;
  } else if (++t->charge >= SPIT_AT) {
    hurt(g, "the %s spits. get out of its sight, or land on it.", t->name);
    t->charge = 1;
  }
  t->wound = t->charge == SPIT_AT - 1;
}

static void foes_act(Game *g) {
  Buf *b = &g->vi.buf;
  Pos at[MAX_THING];
  bool done[MAX_THING] = {false};
  int n = 0;
  for (int r = 0; r < b->n; r++)
    for (int c = 0; c < b->row[r].len; c++) {
      int kind = b->row[r].c[c].kind;
      if ((kind == KD_WALKER || kind == KD_SPIT) && n < MAX_THING) at[n++] = (Pos){r, c};
    }
  for (int i = 0; i < n; i++) {
    Cell *me = &b->row[at[i].r].c[at[i].c];
    Thing *t = &g->th[me->id];
    if (me->kind == KD_WALKER) walk(g, at[i], me, t);
    else spit(g, at[i], t, !done[me->id]);
    done[me->id] = true;
  }
}

// growers put a letter back on their tail: thorns every tick, a boss every few
static void regrow(Game *g) {
  Buf *b = &g->vi.buf;
  int every = g->w.scr[g->scr].regrow;
  bool grew[MAX_THING] = {false};
  for (int r = 0; r < b->n; r++) {
    Line *l = &b->row[r];
    for (int c = l->len - 1; c >= 0; c--) {
      Cell *x = &l->c[c];
      if (x->kind != KD_BOSS && x->kind != KD_GROW) continue;
      Thing *t = &g->th[x->id];
      if (grew[x->id] || t->hp == 0 || t->hp >= t->hp0) continue;
      grew[x->id] = true; // this is its tail, whatever happens next
      if (x->kind == KD_BOSS && g->tick % every) continue;
      bool room = c + 1 < l->len ? (l->c[c + 1].kind == KD_NONE && l->c[c + 1].ch == ' ') : l->len < BUF_COLS;
      if (!room) continue;
      if (c + 1 == l->len) l->len++;
      l->c[c + 1] = (Cell){' ', x->kind, x->id};
      t->hp++;
      // spell its name again from the first letter, so it reads as the same word growing back
      int first = c + 2 - t->hp, len = (int)strlen(t->name);
      for (int k = 0; k < t->hp && first >= 0; k++)
        if (l->c[first + k].id == x->id && l->c[first + k].kind == x->kind) l->c[first + k].ch = t->name[len ? k % len : 0];
      if (first < 0) l->c[c + 1].ch = t->name[0];
    }
  }
}

// in a dark room a lit lamp only burns so long, until every lamp burns at once
static void gutter(Game *g) {
  int dark = g->w.scr[g->scr].dark;
  if (!dark || room_lamps(g, false) == 0) return;
  Buf *b = &g->vi.buf;
  for (int r = 0; r < b->n; r++)
    for (int c = 0; c < b->row[r].len; c++) {
      Cell *x = &b->row[r].c[c];
      Thing *t = &g->th[x->id];
      if (x->kind != KD_RING || !t->wound || g->tick - t->t0 < dark) continue;
      t->wound = false;
      x->ch = 'o';
      game_say(g, "the dark puts a lamp out. light them all before it can.");
    }
}

static bool dies(Game *g) {
  if (g->hearts > 0) return false;
  g->deaths++;
  g->state = ST_CARD;
  g->card = CARD_DEAD;
  return true;
}

void room_tick(Game *g) {
  const ScrDef *d = &g->w.scr[g->scr];
  g->steps++;
  g->tick++;
  if (g->flow && g->tick - g->last_kill > FLOW_GAP) g->flow = 0; // the chain went cold
  census(g);
  if (dies(g)) return; // the cut itself was the end: no door, no chest after that
  const Cell *now = buf_at(&g->vi.buf, g->vi.cur);
  bool fresh = !same(g->feet, g->vi.cur) || (now && (now->kind != g->ground.kind || now->id != g->ground.id));
  if (g->vi.mode == MODE_INSERT) fresh = false; // writing, not walking: the landing comes at esc
  if (fresh && land(g)) return;
  int in = g->vi.mode == MODE_INSERT ? g->in_lock : room_lock_at(g, g->vi.cur);
  if (in && in != g->in_lock && !g->th[in].wound) room_tell(g, in); // stepping into a lock: it says what it wants
  g->in_lock = in;
  foes_act(g);
  regrow(g);
  gutter(g);
  if (!g->opened[g->scr] && room_clear(g))
    for (int k = 1; k <= MAX_DOOR; k++)
      if (d->door[k].used && d->door[k].slay) {
        g->opened[g->scr] = true;
        game_say(g, "a door grinds open.");
        break;
      }
  dies(g);
}
