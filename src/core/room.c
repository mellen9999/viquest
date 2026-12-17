// the rules of one screen: what loads, what a landing does, how monsters act, what opens.
#include "game.h"
#include "item.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

// add a message to the log. the picture wraps it to whatever width the log has
static void push(Game *g, int kind, const char *fmt, va_list ap) {
  memmove(&g->msg[0], &g->msg[1], (MSG_N - 1) * sizeof g->msg[0]);
  Msg *m = &g->msg[MSG_N - 1];
  vsnprintf(m->text, sizeof m->text, fmt, ap);
  m->seq = g->seq;
  m->kind = (uint8_t)kind;
}

// the one thing here that is not the hero's: what kind of screen the words will be read on. a frontend sets it once
static bool mono;
void game_mono(bool on) { mono = on; }

void game_say(Game *g, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  push(g, MSG_PLAIN, fmt, ap);
  va_end(ap);
}

void game_whisper(Game *g, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  push(g, MSG_SHADE, fmt, ap);
  va_end(ap);
}

static bool is_foe(int kind) { return kind == KD_FOE || kind == KD_WALKER || kind == KD_BOSS || kind == KD_SPIT || kind == KD_GROW; }
static bool is_thing(int kind) { return is_foe(kind) || kind == KD_RING || kind == KD_FRIEND || kind == KD_LOCK || kind == KD_BEACON; }
static bool blank(int ch) { return ch == ' ' || ch == '\t'; }
static bool same(Pos a, Pos b) { return a.r == b.r && a.c == b.c; }

int room_foes(const Game *g) {
  int n = 0;
  for (int i = 1; i <= g->nth; i++) n += is_foe(g->th[i].kind) && g->th[i].hp > 0;
  return n;
}

// a lamp cut away is no lamp. a beacon cut away is a dark one: no cut lights a room
int room_lamps(const Game *g, bool lit) {
  int n = 0;
  for (int i = 1; i <= g->nth; i++) {
    const Thing *t = &g->th[i];
    if (t->kind == KD_RING) n += t->hp > 0 && t->wound == lit;
    else if (t->kind == KD_BEACON) n += (t->wound && t->hp > 0) == lit;
  }
  return n;
}

bool room_beacons(const Game *g) {
  for (int i = 1; i <= g->nth; i++)
    if (g->th[i].kind == KD_BEACON) return true;
  return false;
}

// a room whose beacons answer another room's: that room's must still burn, and a beacon burns only so long
static bool twin_burns(const Game *g) {
  const ScrDef *d = &g->w.scr[g->scr];
  if (d->pair < 0 || g->opened[g->scr]) return true;
  long lit = g->glow[d->pair];
  return lit && g->tick - (lit - 1) <= d->dark;
}

// a lamp burns here that the dark will put out: the room's text is about to change by itself
bool room_gutters(const Game *g) {
  return g->w.scr[g->scr].dark && room_lamps(g, true) > 0 && !(room_lamps(g, false) == 0 && twin_burns(g));
}

int room_locks(const Game *g, bool done) {
  int n = 0;
  for (int i = 1; i <= g->nth; i++) n += g->th[i].kind == KD_LOCK && g->th[i].wound == done;
  return n;
}

// waves still under the floor. a room once opened has none: what comes back there is only what stood at first
static int waves_left(const Game *g) { return g->opened[g->scr] ? 0 : g->w.scr[g->scr].nwave - g->wave; }

// nothing left to kill, nothing left to light, nothing left to set right, nothing left to rise
bool room_clear(const Game *g) {
  return room_foes(g) == 0 && room_lamps(g, false) == 0 && room_locks(g, false) == 0 && waves_left(g) == 0 && twin_burns(g);
}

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

// what that lock must read
static const char *room_want(const Game *g, int id) { return g->w.scr[g->scr].want[g->th[id].charge]; }

// does the text between a lock's posts read as it wants? blanks at either end of a row do not count,
// and neither does an empty first or last row: posts may stand on rows of their own. a walker that has
// stepped in stands on bare ground, and reads as that: it is no letter of the lock's
static int read_as(const Cell *x) { return x->kind == KD_WALKER ? ' ' : x->ch; }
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
    while (from < to && blank(read_as(&l->c[from]))) from++;
    while (to > from && blank(read_as(&l->c[to - 1]))) to--;
    if (from == to && a.r != z.r && (r == a.r || r == z.r)) continue;
    if (n + (to - from) + 2 > (int)sizeof got) return false;
    if (!first) got[n++] = '\n';
    first = false;
    for (int c = from; c < to; c++) got[n++] = (char)read_as(&l->c[c]);
  }
  got[n] = 0;
  return !strcmp(got, room_want(g, id));
}

// a sigil door before its sigil, a cracked wall before the blade
static bool barred(const Game *g, int door) {
  const DoorDef *o = &g->w.scr[g->scr].door[door];
  return (o->sigil || o->crack) && !(g->unlocked[g->scr] >> door & 1);
}

// open for good, and from both sides
static void unbar(Game *g, int door) {
  const DoorDef *o = &g->w.scr[g->scr].door[door];
  g->unlocked[g->scr] |= (uint8_t)(1u << door);
  g->unlocked[o->to_scr] |= (uint8_t)(1u << o->to_door);
}

static const Pos wall_at[DR_W + 1] = {{0, 0}, {0, DOOR_COL}, {DOOR_ROW, ROOM_W - 1}, {ROOM_H - 1, DOOR_COL}, {DOOR_ROW, 0}};
static bool wall_door(const Cell *x) { return x && x->kind == KD_DOOR && x->id >= DR_N && x->id <= DR_W; }
// how a wall door reads: the way it leads, or a crack that has not been cut out yet
static char door_face(const Game *g, int door) { return g->w.scr[g->scr].door[door].crack && barred(g, door) ? ':' : " ^>v<"[door]; }

bool room_sealed(const Game *g, int door) {
  const DoorDef *o = &g->w.scr[g->scr].door[door];
  if (barred(g, door)) return true;
  return o->slay && !g->opened[g->scr] && !room_clear(g);
}

// one more letter of a thing. it joins the thing being built, or begins the next.
// out of slots: plain text, never a crash
static void add_letter(Game *g, Cell *x, bool joins, int *run, int r) {
  if (!joins) *run = g->nth + 1 < MAX_THING ? ++g->nth : 0;
  if (!*run) {
    x->kind = KD_NONE;
    return;
  }
  Thing *th = &g->th[*run];
  if (!joins) th->home = (uint8_t)r;
  th->kind = x->kind;
  if (th->hp0 < sizeof th->name - 1) th->name[th->hp0] = x->ch;
  if (th->hp0 < 250) th->hp0++, th->hp++;
  x->id = (uint8_t)*run;
}

// a thing laid as one word three times or more running is called by the word: the shadow is gloom, however far it
// lies. a name is also what a beast spells as it grows back, so this is what keeps a long one spelled right. and a
// thing of one letter is called by what it is
static void name_things(Game *g, int from) {
  static const char *const alias[][2] = {{"r", "rat"}, {"s", "spitter"}, {"o", "lamp"}, {"Y", "beacon"}};
  for (int i = from; i <= g->nth; i++) {
    char *n = g->th[i].name;
    int len = (int)strlen(n);
    for (int p = 1; p * 3 <= len; p++) {
      int k = p;
      while (k < len && n[k] == n[k - p]) k++;
      if (k == len) n[len = p] = 0;
    }
    for (unsigned k = 0; k < sizeof alias / sizeof *alias; k++)
      if (!strcmp(n, alias[k][0])) strcpy(n, alias[k][1]);
  }
}

// the hero stands here, newly come: '' leads back to this spot, no small mark is chalked yet, and the
// capitals chalked in this room are vi's to keep while the hero is in it
static void arrive(Game *g, Pos at) {
  Vi *v = &g->vi;
  v->cur = g->entry = at;
  v->want = at.c;
  mark_reset(v);
  for (int i = 0; i < 26; i++)
    if (g->warp[i].scr == g->scr) v->mark[MARK_LOW + i] = (Spot){(int16_t)(g->warp[i].r < v->buf.n ? g->warp[i].r : v->buf.n - 1), g->warp[i].c};
}

void room_enter(Game *g, int scr, int door) {
  const ScrDef *d = &g->w.scr[scr];
  // death brings the hero back to the door of the place: the way into a dungeon, or the last door used outside
  if (g->scr < 0 || strcmp(g->w.scr[g->scr].zone, d->zone) || !strcmp(d->zone, "surface")) {
    g->resp_scr = scr;
    g->resp_door = door;
  }
  if (g->scr != scr) g->found_open = g->opened[scr], g->found_twin = d->pair >= 0 && g->opened[d->pair]; // not for :e!, nor for a death here
  g->hand = g->hand_live = g->hand_new = false;
  g->came = 0;
  g->scr = scr;
  g->seen[scr] = true;
  g->entry_door = door;
  g->was_ok = false; // the rows the last key began from were another room's
  g->before = NULL;  // and so is the text a stroke would be turned back to: flown here, nothing of this room is weighed against it
  g->steps = 0;
  g->wave = 0;
  g->nth = 0;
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
      if ((x.kind == KD_CHEST && g->chest_taken[scr]) || (x.kind == KD_HEART && g->heart_taken[scr]) || (x.kind == KD_PICK && g->picked[scr]))
        x = (Cell){' ', KD_NONE, 0};
      if (x.kind == KD_DOOR) x.id = (uint8_t)(t - '0');
      if (d->arena && wall_door(&x)) x.ch = door_face(g, x.id);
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
        add_letter(g, &x, x.kind != KD_RING && x.kind != KD_BEACON && c > 0 && d->tag[r][c - 1] == t && run, &run, r);
      }
      bool here = door ? (x.kind == KD_DOOR && x.id == door) : t == '@';
      if (here && !found) {
        start = (Pos){r, c};
        found = true;
      }
      buf_push(&g->vi.buf, r, x);
    }
  name_things(g, 1);
  for (int i = 1; i <= g->nth; i++)
    if (g->th[i].kind == KD_LOCK) g->th[i].wound = reads_true(g, i);
  for (int r = 0; g->opened[scr] && r < g->vi.buf.n; r++) // beacons lit for good still burn
    for (int c = 0; c < g->vi.buf.row[r].len; c++) {
      Cell *x = &g->vi.buf.row[r].c[c];
      if (x->kind == KD_BEACON) g->th[x->id].wound = true, x->ch = '*';
    }
  arrive(g, start);
  g->vi.keys = item_keys(g->items);
  vi_reset(&g->vi);
  game_say(g, "%s", mono && d->mono[0] ? d->mono : d->say);
  shade_begin(g);
}

static void hurt(Game *g, const char *why, const char *who) {
  g->hearts--;
  g->flow = 0;
  g->last_hurt = g->tick;
  game_say(g, why, who);
}

// quiet: one of many felled by the same stroke. the stroke gets one line for all of them
static void killed(Game *g, Thing *t, bool quiet) {
  bool again = t->slain || g->rewound; // no flow for a kill made twice, or made by turning time back
  t->slain = true;
  if (!again) {
    g->flow = g->last_kill >= 0 && g->tick - g->last_kill <= FLOW_GAP ? g->flow + 1 : 1;
    g->last_kill = g->tick;
  }
  if (quiet) {
    if (!again && g->flow >= FLOW_HEAL && g->hearts < g->max_hearts) g->hearts++;
  } else if (again) {
    game_say(g, g->rewound ? "the %s is gone, as if it never came." : "the %s dies again.", t->name);
  } else if (g->flow >= FLOW_HEAL && g->hearts < g->max_hearts) {
    g->hearts++;
    game_say(g, "the %s dies. flow x%d: a heart returns.", t->name, g->flow);
  } else if (g->flow == 2) { // the first rung is where the word is met: say what it counts and what it is for
    game_say(g, "the %s dies. two quick kills: flow x2. x%d heals.", t->name, FLOW_HEAL);
  } else if (g->flow > 1) {
    game_say(g, "the %s dies. flow x%d.", t->name, g->flow);
  } else {
    game_say(g, "the %s dies.", t->name);
  }
  if (t->kind != KD_BOSS) return;
  for (int i = 1; i <= g->nth; i++) // linked. no stroke gets this far (room_turned): should one part die alone some other way, the rest strike
    if (g->th[i].kind == KD_BOSS && g->th[i].hp > 0 && g->hearts > 0) hurt(g, "the %s lashes back. cut them all in one stroke.", g->th[i].name);
}

// how a foe must be cut here and now, and a lock emptied: the room's way, or the way of the wave that is up
int room_cut(const Game *g) {
  const ScrDef *d = &g->w.scr[g->scr];
  return g->wave ? g->w.wave[d->wave + g->wave - 1].cut : d->cut;
}

// that way in words, for whoever is turned away or looks: what it gives to, and the stroke that is
bool room_cut_how(const Game *g, char *to, int n) {
  static const char *const how[IT_N] = {
    [IT_TALLY] = "a number, then the cut",
    [IT_BLADE] = "d, then a move",
    [IT_STRIDE] = "d, then } or {",
    [IT_QUILL] = "c, then a move: cut and write in one",
    [IT_LENS] = "d or c, then i or a, and what holds it",
    [IT_STONE] = "d, then / and a name",
    [IT_CHALK] = "d, then ` and a mark",
    [IT_LANTERN] = "v, a move, then d",
    [IT_REEL] = "qa, the strokes, q. then @a",
    [IT_CROWN] = "a command: : and a line",
  };
  int cut = room_cut(g), it = cut - CUT_ITEM;
  if (cut == CUT_BLOCK) snprintf(to, (size_t)n, "a block: ctrl-v, a move, then d");
  else if (cut >= CUT_ITEM && how[it]) snprintf(to, (size_t)n, "the %s: %s", item_name[it], how[it]);
  else if (cut >= CUT_ITEM) snprintf(to, (size_t)n, "the %s", item_name[it]);
  return cut != CUT_ANY;
}

// what a lock here takes, where it takes only one thing. brief: for the lock's own line
static const char *fill_how(const Game *g, bool brief) {
  int fill = g->w.scr[g->scr].fill;
  if (fill == CUT_BLOCK) return brief ? "a block writes" : "a block writes: ctrl-v, a move, I, the words, esc.";
  if (fill == CUT_ITEM + IT_BOTTLE) return brief ? "the bottle pours" : "the bottle pours: p, after a cut or a copy. nothing written by hand holds in it.";
  if (fill == CUT_ITEM + IT_REEL) return brief ? "a reel writes" : "a reel writes: qa, the strokes, q. then @a plays them.";
  if (fill == CUT_ITEM + IT_CROWN) return brief ? "a command writes" : "a command writes: : and a line. nothing written by hand holds in it.";
  return brief ? "its own item writes" : "its own item writes.";
}

bool room_watched(const Game *g) {
  const ScrDef *d = &g->w.scr[g->scr];
  for (int i = 1; i <= g->nth; i++)
    if (g->th[i].hp && (is_foe(g->th[i].kind) || g->th[i].kind == KD_FRIEND)) return true;
  return d->nlock && (d->fill || d->once || room_cut(g));
}

// the room's say in what a key did, by the text as it was before it. a stroke is turned away when it
//   took a letter from a foe with no light on it, where there is no light but the hero's own
//   took a letter from a foe, or anything out of a lock, where the room gives only to one kind of stroke
//   cut by hand a foe of a second row, where foes give only to the reel: the hand has one row to show it, and
//   the reel plays that on the rest. the row taken back (u) frees the hand for another
//   put into a lock that takes only what one kind of stroke puts there. cutting out of that one is free
//   was the hand's second piece of work in a room that says once, or more than a row of its first: the echo
//   does the rest there. the work taken back (u) frees the hand
//   took a letter from a friend
//   killed one part of a boss in parts and left another standing: one beast, one stroke
// in that order. the first four cost nothing and say what the room wants, the last two cost a heart.
// asked twice of every key: when vi is done with it, and again when the walls and the void have had theirs,
// for a letter pushed into them is gone like one that was cut
enum { TURN_NONE, TURN_DARK, TURN_CUT, TURN_ROW, TURN_EMPTY, TURN_FILL, TURN_ONCE, TURN_FRIEND, TURN_LASH };
// what stands between a lock's posts in a text, row ends and all. false: the lock is not whole there
static bool held(const Buf *b, int id, char *to, int max) {
  int n = 0, posts = 0;
  for (int r = 0; r < b->n; r++) {
    for (int c = 0; c < b->row[r].len; c++) {
      const Cell *x = &b->row[r].c[c];
      if (x->kind == KD_LOCK && x->id == id) posts++;
      else if (posts == 1 && n < max - 2) to[n++] = (char)read_as(x); // one that walked in is no text of the lock's
    }
    if (posts == 1 && n < max - 2) to[n++] = '\n';
  }
  to[n] = 0;
  return posts == 2;
}

// is `now` what is left of `was` when letters are only taken out
static bool only_cut(const char *was, const char *now) {
  for (; *now; was++) {
    if (!*was) return false;
    if (*was == *now) now++;
  }
  return true;
}

// was the stroke of the kind a rule names: a key of the item had a part in it, or it ran over a block, lit or
// being written down
static bool by(const Game *g, int how) {
  if (how == CUT_BLOCK) { // more than one row deep: a block of one cell is the hand's way with a ^V before it
    const Vi *v = &g->vi, *was = g->before;
    return (was->bins.op ? was->bins.k.bot - was->bins.k.top + 1 : v->lit == K_CTRL_V && v->dot.vis == K_CTRL_V ? v->dot.rows : 0) > 1;
  }
  if (how == CUT_ITEM + IT_REEL && g->taped) return true; // what a reel is taking down is the reel's work, as what it plays is
  return how && (g->vi.used & item_keys(1u << (how - CUT_ITEM)));
}

// the foes laid on one row with a foe. where they stand now is no matter: rows are joined, cut and poured
static uint64_t row_of(const Game *g, int id) {
  uint64_t set = 0;
  for (int i = 1; i <= g->nth; i++)
    if (is_foe(g->th[i].kind) && g->th[i].home == g->th[id].home) set |= 1ull << i;
  return set;
}

static char lock_was[BUF_ROWS * (BUF_COLS + 1) + 2], lock_now[BUF_ROWS * (BUF_COLS + 1) + 2];

// every foe's letters and every lock's text, as one number: what the work in a room has come to. where a foe
// stands is no part of it
static uint64_t worked(const Game *g, const Buf *b) {
  uint64_t sum = 0;
  for (int r = 0; r < b->n; r++)
    for (int c = 0; c < b->row[r].len; c++)
      if (is_foe(b->row[r].c[c].kind)) sum += ((uint64_t)(b->row[r].c[c].id << 8 | b->row[r].c[c].ch) + 1) * 0x9e3779b97f4a7c15ull;
  for (int i = 1; i <= g->nth; i++) {
    if (g->th[i].kind != KD_LOCK || !held(b, i, lock_now, sizeof lock_now)) continue;
    uint64_t h = 1469598103934665603ull ^ (uint64_t)i;
    for (const char *t = lock_now; *t; t++) h = (h ^ (uint8_t)*t) * 1099511628211ull;
    sum += h;
  }
  return sum;
}

// work: the stroke cut a foe or changed what a lock holds, and no dot made it. in a room that says once, that is the
// hand's. row: where foes give only to the reel, the foes the hand may cut while its strokes are taken down
static int turns(const Game *g, const Buf *was, int *who, bool *work, uint64_t *row) {
  const ScrDef *d = &g->w.scr[g->scr];
  int had[MAX_THING] = {0}, has[MAX_THING] = {0};
  const Buf *b = &g->vi.buf;
  for (int r = 0; r < was->n; r++)
    for (int c = 0; c < was->row[r].len; c++)
      if (is_foe(was->row[r].c[c].kind) || was->row[r].c[c].kind == KD_FRIEND) had[was->row[r].c[c].id % MAX_THING]++;
  for (int r = 0; r < b->n; r++)
    for (int c = 0; c < b->row[r].len; c++)
      if (is_foe(b->row[r].c[c].kind) || b->row[r].c[c].kind == KD_FRIEND) has[b->row[r].c[c].id % MAX_THING]++;
  int foe = 0, friend = 0, fell = 0, stands = 0, wrote = 0;
  uint64_t hit = 0;
  for (int i = g->nth; i >= 1; i--) {
    int kind = g->th[i].kind;
    bool cut = has[i] < had[i];
    if (cut && is_foe(kind)) foe = i, hit |= 1ull << i % MAX_THING;
    if (cut && kind == KD_FRIEND) friend = i;
    if (kind == KD_BOSS && had[i] && !has[i]) fell = i;
    if (kind == KD_BOSS && has[i]) stands = i;
  }
  int cut = room_cut(g);
  bool made = by(g, cut);
  if (foe && d->night && !g->vi.lit) return *who = foe, TURN_DARK;
  if (foe && cut && !made) return *who = foe, TURN_CUT;
  if (foe && cut == CUT_ITEM + IT_REEL && !(g->vi.used >> SK_MACRO & 1)) { // cut by hand, on a reel that is running
    *row = g->hand && worked(g, was) != g->hand_was ? g->hand_set : row_of(g, foe);
    if (hit & ~*row) return *who = foe, TURN_ROW;
  }
  // a backspace over what this same writing wrote takes nothing of the lock's
  bool own = g->before->mode == MODE_INSERT && g->vi.mode == MODE_INSERT && (g->vi.cur.r > g->before->ins_from.r || (g->vi.cur.r == g->before->ins_from.r && g->vi.cur.c >= g->before->ins_from.c));
  for (int i = 1; !g->unrow && (cut || d->fill || d->once) && i <= g->nth; i++) { // U takes back what the hand wrote, as u does
    if (g->th[i].kind != KD_LOCK || !held(was, i, lock_was, sizeof lock_was) || !held(b, i, lock_now, sizeof lock_now)) continue;
    bool took = !only_cut(lock_now, lock_was), gave = !only_cut(lock_was, lock_now);
    if (took && cut && !made && !(own && !gave)) return *who = i, TURN_EMPTY;
    if (gave && d->fill && !by(g, d->fill)) return *who = i, TURN_FILL;
    if (took || gave) wrote = i; // emptied or written in: either is work on it
  }
  *work = d->once && (foe || wrote) && !(g->vi.used & (1ull << SK_DOT));
  int rows = b->n - was->n; // the hand's one piece of work is a row at most: no count on a p, no enter while writing
  bool on = g->hand_live && !g->hand_new; // the work was under way before this key
  if (*work && (rows > 1 || (on ? rows > 0 : g->hand && worked(g, was) != g->hand_was))) return *who = foe ? foe : wrote, TURN_ONCE;
  if (friend) return *who = friend, TURN_FRIEND;
  if (fell && stands) return *who = stands, TURN_LASH;
  return TURN_NONE;
}

// a blank written over a foe's letter takes that letter, as it would in vim: what is left is bare ground. r and
// a space, R, a lit r: each left a foe with a letter no one could see, that walked and bit all the same. so it
// is a cut like any other, and weighed as one. a friend's name may hold a blank of its own, and keeps it
static void blanked(Game *g) {
  Buf *b = &g->vi.buf;
  for (int r = 0; r < b->n; r++)
    for (int c = 0; c < b->row[r].len; c++)
      if (is_foe(b->row[r].c[c].kind) && blank(b->row[r].c[c].ch)) b->row[r].c[c] = (Cell){' ', KD_NONE, 0};
}

bool room_turned(Game *g) {
  blanked(g);
  int who = 0;
  bool work = false;
  uint64_t row = 0;
  int why = g->before ? turns(g, &g->before->buf, &who, &work, &row) : TURN_NONE;
  if (!why && row && (!g->hand || row != g->hand_set)) g->hand = true, g->hand_set = row, g->hand_was = worked(g, &g->before->buf); // the hand's row
  if (!why && work) { // the hand's one piece of work here begins, or goes on
    if (!g->hand_live) g->hand_was = worked(g, &g->before->buf), g->hand_new = true;
    g->hand = g->hand_live = true;
  }
  if (!why) return false;
  g->vi = *g->before;
  g->shade.dim = true; // keys the room turned away are no walk to better: the shade says nothing of this stretch
  if (g->vi.mode == MODE_SEARCH || (g->vi.mode == MODE_NORMAL && !vi_idle(&g->vi))) vi_key(&g->vi, K_ESC); // a line, or a stroke, half typed
  const char *name = g->th[who].name;
  char how[80];
  room_cut_how(g, how, sizeof how);
  if (why == TURN_DARK) {
    game_say(g, "your blade finds no %s in the dark. light it first: v, then a move, then the stroke.", name);
  } else if (why == TURN_CUT) {
    game_say(g, "your stroke slides off the %s. here it gives only to %s.", name, how);
  } else if (why == TURN_ROW) {
    game_say(g, "your hand works one row here, and the reel has its strokes. play them on the rest: @ and the reel's name. u takes the row back.");
  } else if (why == TURN_EMPTY) {
    game_say(g, "the lock gives up nothing to that stroke. here what it holds comes out only by %s.", how);
  } else if (why == TURN_FILL) {
    game_say(g, "the lock takes only what %s", fill_how(g, false));
  } else if (why == TURN_ONCE) {
    game_say(g, "here your hand does its work once, a row of it at most. the echo does it again: a dot. u takes the work back.");
  } else if (why == TURN_FRIEND) {
    hurt(g, "the %s is no foe of yours. your stroke is turned away.", name);
  } else {
    hurt(g, "the %s lashes back, and what you cut is whole again. take them all in one stroke.", name);
  }
  return true;
}

// put an arena back in shape: 7 rows of 58, its wall doors lifted out and set back where the walls are.
// a cracked wall whose door the hero has just cut away is a wall no longer, if what cut it was a blade
static void reshape(Game *g) {
  const ScrDef *d = &g->w.scr[g->scr];
  static const int order[] = {DR_W, DR_N, DR_S, DR_E}; // west before east: both sit in one row
  Buf *b = &g->vi.buf;
  Pos *cur = &g->vi.cur;
  bool stands[DR_W + 1] = {false};
  for (int r = 0; r < b->n; r++)
    for (int c = b->row[r].len - 1; c >= 0; c--)
      if (wall_door(&b->row[r].c[c])) stands[b->row[r].c[c].id] = true, buf_del(b, r, c, 1);
  for (int k = DR_N; k <= DR_W; k++) {
    if (!d->door[k].crack || !barred(g, k) || stands[k] || !g->wrote || g->rewound) continue;
    if (g->vi.used & item_keys(g->items & 1u << IT_BLADE)) unbar(g, k), game_say(g, "the cracked wall comes down. there is a way through.");
    else if (g->items >> IT_BLADE & 1) game_say(g, "that stroke only scratches the crack. it wants the blade's own: d and a move, or D.");
    else game_say(g, "the knife only scratches the crack. it wants a blade.");
  }
  if (b->n > ROOM_H) buf_del_rows(b, ROOM_H, b->n - ROOM_H);
  buf_ins_rows(b, b->n, ROOM_H - b->n);
  b->bare = false;
  for (int r = 0; r < ROOM_H; r++) {
    Line *l = &b->row[r];
    int want = ROOM_W;
    for (int k = DR_N; k <= DR_W; k++) want -= d->door[k].used && wall_at[k].r == r;
    if (l->len > want) l->len = want;
    while (l->len < want) l->c[l->len++] = (Cell){' ', KD_NONE, 0};
  }
  for (int i = 0; i < 4; i++) {
    int k = order[i];
    if (d->door[k].used) buf_ins(b, wall_at[k].r, wall_at[k].c, (Cell){door_face(g, k), KD_DOOR, (uint8_t)k});
  }
  // the cursor stays inside too. writing may rest past the end of a row, and so may a light, but never past a door
  if (cur->r >= ROOM_H) cur->r = ROOM_H - 1;
  bool past = (g->vi.mode == MODE_INSERT || g->vi.vis) && !(d->door[DR_E].used && cur->r == DOOR_ROW);
  if (cur->c > ROOM_W - !past) cur->c = ROOM_W - !past;
  Pos *far = &g->vi.vis_at; // and so does the end a light began at
  if (far->r >= ROOM_H) far->r = ROOM_H - 1;
  if (far->c >= ROOM_W) far->c = ROOM_W - 1;
}

// an arena's walls hold. it is 58 wide and 7 deep whatever is cut or written: ground comes in from the
// east and the south as the text closes up, what is pushed past a wall is gone, and a door in a wall
// stays where the wall is while the row slides by. and only a hero's own step takes them through one:
// when a change to the text leaves them standing in a doorway, they step aside.
// the void is the room's too: no stroke moves it, closes it up, cuts it or makes more. to the letters each void
// is what the east wall is: those before it close up to its edge, bare ground coming in there, and what is
// pushed against it falls in. nothing past a void moves for a change made before it
static const Cell bare = {' ', KD_NONE, 0};
static bool hole(const Cell *x) { return x->kind == KD_VOID; }

// the void runs of a row: where each begins, and how long it is
static int runs(const Cell *c, int n, int *at, int *len) {
  int k = 0;
  for (int i = 0; i < n; i++)
    if (!hole(&c[i])) continue;
    else if (i && hole(&c[i - 1])) len[k - 1]++;
    else at[k] = i, len[k++] = 1;
  return k;
}

// one row, after a stroke that left the rows where they were. the letters between two voids are a lane: each new
// cell is given the lane it belongs to, every lane is laid from its west edge with ground after it, and what no
// longer fits falls in, from its east end. the last lane runs to the wall, which cuts it in reshape. a door in
// the wall is never what falls
static void hold_row(Game *g, int r) {
  Line *l = &g->vi.buf.row[r];
  const Cell *o = g->was[r];
  int ol = g->was_len[r], nl = l->len;
  int oat[ROOM_W], olen[ROOM_W], nat[BUF_COLS], nlen[BUF_COLS];
  int on = runs(o, ol, oat, olen), nn = runs(l->c, nl, nat, nlen);
  bool kept = on == nn, same = kept;
  for (int k = 0; kept && k < on; k++) kept = olen[k] == nlen[k], same = kept && same && oat[k] == nat[k];
  if (same) return;
  static int lane_of[ROOM_W + 1], lane[BUF_COLS], spot[BUF_COLS + 1];
  for (int i = 0, k = 0; i <= ol; i++) { // the lane of each old cell, -1 in the void
    while (k < on && i >= oat[k] + olen[k]) k++;
    lane_of[i] = k < on && i >= oat[k] ? -1 : k;
  }
  // lane[j]: the lane new cell j goes to. -1: it is on the void, at old cell spot[j]: the void itself, or a letter
  // that fell in
  if (kept) { // the void came through whole, only moved: run k is run k
    for (int j = 0, k = 0; j < nl; j++) {
      while (k < nn && j >= nat[k] + nlen[k]) k++;
      lane[j] = k < nn && j >= nat[k] ? -1 : k;
      spot[j] = lane[j] < 0 ? oat[k] + j - nat[k] : 0;
    }
  } else { // it was cut, joined or brought: what came before and after the change keeps its place
    int p = 0, s = 0;
    while (p < ol && p < nl && !memcmp(&o[p], &l->c[p], sizeof(Cell))) p++;
    while (s < ol - p && s < nl - p && !memcmp(&o[ol - 1 - s], &l->c[nl - 1 - s], sizeof(Cell))) s++;
    int at = lane_of[p], k = 0; // where the change began. in the void: at its west edge the lane before it, else after
    while (at < 0 && oat[k] + olen[k] <= p) k++;
    if (at < 0) at = p == oat[k] ? k : k + 1;
    bool swap = nl - s - p == ol - s - p; // as long as it was: cell for cell
    for (int j = 0; j < nl; j++) {
      int i = j < p ? j : j >= nl - s ? j - nl + ol : swap ? j : -1; // the old cell it is, if one
      lane[j] = i < 0 ? at : lane_of[i];
      spot[j] = i;
      if (lane[j] >= 0 && hole(&l->c[j])) l->c[j] = bare; // void brought into a lane is ground
    }
  }
  static Line out;
  out.len = on ? oat[on - 1] + olen[on - 1] : 0;
  for (int k = 0; k < on; k++) memcpy(&out.c[oat[k]], &o[oat[k]], (size_t)olen[k] * sizeof(Cell));
  bool ends = g->vi.mode == MODE_INSERT || g->vi.vis;
  for (int k = 0; k <= on; k++) {
    int from = k ? oat[k - 1] + olen[k - 1] : 0, end = k < on ? oat[k] : BUF_COLS, n = 0, c = from;
    for (int j = 0; j < nl; j++) n += lane[j] == k;
    for (int j = nl - 1; j >= 0 && n > end - from; j--)
      if (lane[j] == k && !wall_door(&l->c[j])) lane[j] = -2, spot[j] = end - !ends, n--; // pushed in: its spot is the edge
    for (int j = 0; j < nl; j++)
      if (lane[j] == k) spot[j] = c, out.c[c++] = l->c[j];
    if (k < on) while (c < end) out.c[c++] = bare;
    if (c > out.len) out.len = c;
  }
  spot[nl] = out.len;
  Pos *cur = &g->vi.cur;
  if (cur->r == r && cur->c <= nl) {
    int c = spot[cur->c] < 0 ? 0 : spot[cur->c];
    if (c != cur->c) cur->c = c, g->vi.want = c;
  }
  memcpy(l->c, out.c, (size_t)out.len * sizeof(Cell));
  l->len = out.len;
}

// after the rows are mended: the void lies where it lay before the stroke, under rows that came or went too. what
// came onto it fell in, and void that went anywhere else is ground
static void hold_void(Game *g) {
  Buf *b = &g->vi.buf;
  for (int r = 0; r < ROOM_H && r < b->n; r++)
    for (int c = 0; c < b->row[r].len && c < ROOM_W; c++) {
      bool was = c < g->was_len[r] && hole(&g->was[r][c]);
      Cell *x = &b->row[r].c[c];
      if (was) *x = g->was[r][c];
      else if (hole(x)) *x = bare;
    }
}

static void mend(Game *g) {
  const ScrDef *d = &g->w.scr[g->scr];
  if (!d->arena) return;
  Buf *b = &g->vi.buf;
  Pos *cur = &g->vi.cur;
  bool hold = g->was_ok && !g->rewound; // u and ^R give back a whole earlier text, void and all
  g->was_ok = false;
  for (int r = 0; hold && b->n == ROOM_H && r < ROOM_H; r++) hold_row(g, r);
  bool ends = g->vi.mode == MODE_INSERT || g->vi.vis; // writing, or lighting, the hero may stand on a row's end
  bool whole = b->n == ROOM_H && cur->r < ROOM_H && cur->c <= ROOM_W - !ends;
  int doors = 0;
  for (int r = 0; whole && r < ROOM_H; r++) {
    whole = b->row[r].len == ROOM_W;
    for (int c = 0; whole && c < ROOM_W; c++) doors += wall_door(&b->row[r].c[c]);
  }
  for (int k = DR_N; whole && k <= DR_W; k++) {
    const Cell *x = &b->row[wall_at[k].r].c[wall_at[k].c];
    if (d->door[k].used) whole = wall_door(x) && x->id == k && doors-- > 0;
  }
  if (!whole || doors) reshape(g); // most keys leave nothing to mend
  if (hold) hold_void(g);
  const Cell *on = buf_at(b, *cur);
  if (wall_door(on) && g->wrote && g->vi.mode != MODE_INSERT) cur->c += on->id == DR_W ? 1 : -1;
}

// recount every thing's letters. letters are hit points, so the text is always the truth: what u brings
// back lives again. also notice a door cut out of the world, and keep what vi cannot know in step with it
static void census(Game *g) {
  int cnt[MAX_THING] = {0}, put[MAX_THING] = {0}, kept[MAX_THING] = {0}, out[MAX_THING], was[MAX_THING] = {0};
  bool door[MAX_DOOR + 1] = {false};
  Buf *b = &g->vi.buf;
  const ScrDef *d = &g->w.scr[g->scr];
  for (int r = 0; r < b->n; r++)
    for (int c = 0; c < b->row[r].len; c++) {
      Cell *x = &b->row[r].c[c];
      // a chest or a heart already taken stays taken, whatever u puts back
      if ((x->kind == KD_CHEST && g->chest_taken[g->scr]) || (x->kind == KD_HEART && g->heart_taken[g->scr]) ||
          (x->kind == KD_PICK && g->picked[g->scr]))
        *x = (Cell){' ', KD_NONE, 0};
      if (is_thing(x->kind) && (x->id == 0 || x->id > g->nth)) *x = (Cell){x->ch, KD_NONE, 0}; // no such thing here
      if (x->kind == KD_RING) x->ch = g->th[x->id].wound ? '*' : 'o';
      if (x->kind == KD_BEACON) x->ch = g->th[x->id].wound ? '*' : 'Y';
      if (d->arena && wall_door(x)) x->ch = door_face(g, x->id); // u may put an old row back. the wall is as it is now
      if (is_thing(x->kind)) cnt[x->id]++, put[x->id] += b->row[r].back != BACK_NONE;
      if (x->kind == KD_DOOR && x->id <= MAX_DOOR) door[x->id] = true;
    }
  // u, ^R and U put old rows back, and a thing that has moved since stands in them a second time: a walker on its
  // own feet, and under U anything at all, since U knows its row by number and rows come and go above it. the living
  // keep their place: where a thing stood whole outside the rows put back, its letters in them are copies and go.
  // a lock may span rows, so a post U gives back is its own while the lock is short of one. and whatever comes
  // back, nothing has more letters than it began with
  for (int i = 1; i <= g->nth; i++) out[i] = cnt[i] - put[i];
  for (int r = 0; r < BUF_ROWS; r++) {
    Line *l = &b->row[r];
    for (int c = 0; l->back && r < b->n && c < l->len; c++) {
      Cell *x = &l->c[c];
      if (!is_thing(x->kind)) continue;
      const Thing *t = &g->th[x->id];
      int i = x->id, most = t->hp0 - out[i];
      bool copies = t->hp && out[i] >= t->hp && (put[i] > most || (l->back == BACK_ROW && x->kind != KD_LOCK));
      if (!copies && kept[i] < most) {
        kept[i]++;
        continue;
      }
      cnt[i]--;
      *x = (Cell){' ', KD_NONE, 0};
    }
    l->back = BACK_NONE;
  }
  for (int i = 1; i <= g->nth; i++) {
    was[i] = g->th[i].hp;
    g->th[i].hp = (uint8_t)(cnt[i] > 250 ? 250 : cnt[i]);
  }
  int back = 0, fell = 0; // foes that u brought back to life, foes this key felled
  const Thing *first = NULL;
  for (int i = 1; i <= g->nth; i++) fell += is_foe(g->th[i].kind) && was[i] && !g->th[i].hp;
  int hearts = g->hearts;
  for (int i = 1; i <= g->nth; i++) {
    Thing *t = &g->th[i];
    if (!was[i] && t->hp && is_foe(t->kind) && !back++) first = t;
    if (t->hp >= was[i]) continue;
    if (t->kind == KD_FRIEND) hurt(g, "you cut the %s. it was no foe of yours.", t->name);
    else if (!is_foe(t->kind)) continue;
    else if (t->hp == 0) killed(g, t, fell > 2), shade_killed(g, i);
    else if (t->kind == KD_BOSS || t->kind == KD_GROW) game_say(g, "the %s is cut to %d, and grows one back. one stroke must take all of it.", t->name, t->hp); // or the room shows it whole again and the line says otherwise
    else game_say(g, "the %s is cut. %d left.", t->name, t->hp);
  }
  if (fell > 2 && g->rewound) game_say(g, "%d are gone, as if they never came.", fell);
  else if (fell > 2) game_say(g, g->hearts > hearts ? "%d fall to one stroke. flow x%d: hearts return." : "%d fall to one stroke. flow x%d.", fell, g->flow);
  if (back > 1) game_say(g, "the %s is back, and %d more with it.", first->name, back - 1);
  else if (back) game_say(g, "the %s is back.", first->name);
  const char *lost = NULL;
  for (int i = 1; i <= g->nth; i++) {
    Thing *t = &g->th[i];
    if (t->kind == KD_BEACON && !t->hp) lost = "a beacon";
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
  char how[80];
  if (g->th[id].wound) return;
  if (g->w.scr[g->scr].fill) game_say(g, "and it takes only what %s.", fill_how(g, true));
  if (room_cut_how(g, how, sizeof how)) game_say(g, "and what it holds comes out only by %s.", how);
  if (g->w.scr[g->scr].once) game_say(g, "and here your hand writes once: the echo's dot does the rest.");
}

static void blank_kind(Game *g, int kind) {
  Buf *b = &g->vi.buf;
  for (int r = 0; r < b->n; r++)
    for (int c = 0; c < b->row[r].len; c++)
      if (b->row[r].c[c].kind == kind) b->row[r].c[c] = (Cell){' ', KD_NONE, 0};
}

static void leave_by(Game *g, int door) {
  const DoorDef *o = &g->w.scr[g->scr].door[door];
  room_enter(g, o->to_scr, o->to_door);
}

// no place to be set back on: the void and a ring drop the hero, and a chest, a heart or a sigil is taken by landing on it
static bool no_rest(const Cell *x) { return x->kind == KD_VOID || x->kind == KD_RING || x->kind == KD_HEART || x->kind == KD_PICK || x->kind == KD_CHEST; }

// after a fall, or turned back with no step to go back to: where the hero came in. when that is gone, or was a
// flight that set them on the very thing that sends them back, the first plain cell in reading order, failing
// that a bare row, failing that any cell that will hold them: the hero is never left standing on nothing
static void climb_out(Game *g) {
  const Buf *b = &g->vi.buf;
  Pos p = g->entry;
  const Cell *x = buf_at(b, p);
  if (!x || no_rest(x)) {
    p = (Pos){0, 0};
    int best = 0; // 3: plain ground. 2: a bare row. 1: a cell that holds
    for (int r = 0; r < b->n && best < 3; r++) {
      if (!b->row[r].len && best < 2) p = (Pos){r, 0}, best = 2;
      for (int c = 0; c < b->row[r].len && best < 3; c++) {
        const Cell *y = &b->row[r].c[c];
        int how = y->kind == KD_NONE || y->kind == KD_SCENE ? 3 : !no_rest(y);
        if (how > best) p = (Pos){r, c}, best = how;
      }
    }
  }
  g->vi.cur = p;
  g->vi.want = p.c;
}

static void fall(Game *g, const char *why) {
  hurt(g, why, "");
  climb_out(g);
  g->came = 0;
  g->vi.vis = 0; // and the light goes out
  g->shade.over = true;
}

// not let in: back to the step the hero came from, when it is still there under the same thing
static bool step_back(Game *g) {
  const Buf *b = &g->vi.buf;
  const Cell *was = buf_at(b, g->feet);
  bool empty = !was && !g->feet.c && g->feet.r >= 0 && g->feet.r < b->n && !b->row[g->feet.r].len && !g->ground.kind; // a row of nothing is ground too: its one step
  if (!empty && !(was && was->kind == g->ground.kind && was->id == g->ground.id)) return false;
  g->vi.cur = g->feet, g->vi.want = g->feet.c;
  return true;
}

// and told the keys of the item that would have carried them. no step left to go back to: the way they came in
static void turn_back(Game *g, const char *why, int item) {
  int sk = 0;
  while (sk < SK_N - 1 && key_item[sk] != item) sk++;
  game_say(g, "%s the %s: %s.", why, item_name[item], key_keys[sk]);
  g->shade.dim = true; // the shade has nothing to add
  if (!step_back(g)) climb_out(g);
}

// a hero could walk from one place to the other: no void lies between them, and no ring
static bool joined(const Game *g, Pos a, Pos b) {
  const Buf *buf = &g->vi.buf;
  bool seen[RM_ROWS][RM_COLS] = {{false}};
  Pos q[RM_ROWS * RM_COLS];
  int head = 0, tail = 0;
  if (a.r < 0 || a.r >= RM_ROWS || a.c < 0 || a.c >= RM_COLS) return true; // they stood nowhere in this room: nothing to weigh
  seen[a.r][a.c] = true, q[tail++] = a;
  while (head < tail) {
    Pos p = q[head++];
    if (same(p, b)) return true;
    for (int k = 0; k < 4; k++) {
      Pos n = {p.r + (k == 0) - (k == 1), p.c + (k == 2) - (k == 3)};
      if (n.r < 0 || n.r >= buf->n || n.r >= RM_ROWS || n.c < 0 || n.c >= RM_COLS || seen[n.r][n.c]) continue;
      const Cell *x = buf_at(buf, n);
      if (x && (x->kind == KD_VOID || x->kind == KD_RING)) continue;
      seen[n.r][n.c] = true, q[tail++] = n;
    }
  }
  return false;
}

// the hero stands on something new, by moving or because the row slid under them.
// true when that ended this screen's turn
static bool land(Game *g) {
  const ScrDef *d = &g->w.scr[g->scr];
  Cell *x = (Cell *)buf_at(&g->vi.buf, g->vi.cur);
  if (!x) return false;
  bool hooked = vi_hooked(&g->vi), called = vi_called(&g->vi), marked = vi_marked(&g->vi);
  bool hook = x->kind == KD_RING || (x->kind == KD_DOOR && d->door[x->id].hook);
  bool call = x->kind == KD_DOOR && d->door[x->id].call;
  bool ground = x->kind == KD_NONE || x->kind == KD_SCENE || x->kind == KD_LOCK || x->kind == KD_VOID;
  bool onto = x->kind != g->ground.kind || x->id != g->ground.id; // not one more letter of the same thing
  // it answers only to a hero carried here by a move of one item: a key of it had a part in the stroke that came.
  // one who walks out by the door they stand in came through it, and goes back the same
  int by = x->kind == KD_DOOR ? d->by_door[x->id] : x->kind == KD_HEART ? d->by_heart : x->kind == KD_PICK ? d->by_pick : 0;
  bool came = !by || g->knock || (g->came & item_keys(1u << (by - 1)));
  if (x->kind == KD_BEACON && marked) g->shade.over = true; // flown to: the shade knows no shorter way than a mark
  else if (!ground && onto && came && (!hook || hooked) && (!call || called)) shade_landed(g, hook ? 'f' : call ? '/' : by ? SHADE_BY + by - 1 : 0);
  if (!came) { // not let in, and turned back as a call door turns one back
    turn_back(g, x->kind == KD_DOOR ? "the way does not open. it answers only to a hero who came by" : "it stays where it is. it answers only to a hero who came by", by - 1);
    return false;
  }
  // the void here is crossed by one item only: set down on ground they could not have walked to, by any other stroke
  if (d->over && x->kind != KD_VOID && x->kind != KD_RING && !(g->came & item_keys(1u << (d->over - 1))) && !joined(g, g->feet, g->vi.cur)) {
    turn_back(g, "the void will not be crossed that way. here it is crossed only by", d->over - 1);
    return false;
  }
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
  case KD_BEACON: {
    Thing *t = &g->th[x->id];
    if (t->wound) return false;
    if (!marked) {
      if (onto) game_say(g, "a cold beacon. it lights only for one who flies to it by a mark: ma here, then `a from anywhere.");
      return false;
    }
    t->wound = true;
    t->t0 = g->tick;
    x->ch = '*';
    int dark = room_lamps(g, false);
    if (dark) {
      game_say(g, "the beacon catches. %d still dark.", dark);
      return false;
    }
    g->glow[g->scr] = g->tick + 1;
    if (d->pair < 0 || g->opened[g->scr]) game_say(g, "the beacon catches. every beacon here burns.");
    else if (twin_burns(g)) game_say(g, "the beacon catches, and its twin still burns in %s: the two fires answer each other.", g->w.scr[d->pair].title);
    else game_say(g, "the beacon catches. its twin in %s is dark. be there, and light it, before this one dies.", g->w.scr[d->pair].title);
    return false;
  }
  case KD_DOOR:
    if (d->door[x->id].hook && !hooked) {
      fall(g, "this door hangs over the void. only f and its letter can reach it.%s");
      return false;
    }
    if (call && !called) {
      game_say(g, "the door does not stir. it answers only to its name: / and the name, then enter.");
      step_back(g);
      return false;
    }
    if (d->door[x->id].sigil && !(g->unlocked[g->scr] >> x->id & 1)) {
      if (!g->sigils[d->zid]) {
        game_say(g, "sealed. this door wants a sigil. one lies somewhere in this place.");
        return false;
      }
      g->sigils[d->zid]--; // spent for good
      unbar(g, x->id);
      game_say(g, "the sigil fits. this door stays open now.");
    }
    if (barred(g, x->id)) {
      game_say(g, "the wall is cracked here. a blade that cuts this far would bring it down.");
      return false;
    }
    if (room_sealed(g, x->id)) {
      game_say(g, room_foes(g) ? "sealed. something here still lives."
                  : room_lamps(g, false) ? (room_beacons(g) ? "sealed. a beacon here is still dark." : "sealed. a lamp here is still dark.")
                  : room_locks(g, false) ? "sealed. a lock here still reads wrong. K on it." : "sealed. this room is not done with you.");
      return false;
    }
    leave_by(g, x->id);
    return true;
  case KD_PICK:
    if (room_beacons(g) && room_lamps(g, false)) {
      game_say(g, "held fast. it comes free when every beacon here burns.");
      return false;
    }
    g->picked[g->scr] = true;
    blank_kind(g, KD_PICK);
    if (d->pick == PK_SIGIL) {
      g->sigils[d->zid]++;
      game_say(g, "a sigil. it opens one sealed door in this place, for good.");
    } else {
      g->chart[d->zid] = true;
      game_say(g, "a chart of this place. the map shows every room now, and what is still in them.");
    }
    return false;
  case KD_CHEST:
    g->chest_taken[g->scr] = true;
    g->items |= 1u << d->chest;
    g->vi.keys = item_keys(g->items);
    blank_kind(g, KD_CHEST);
    g->state = ST_CARD;
    g->card = CARD_ITEM;
    g->card_arg = d->chest;
    g->card_at = 0;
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

// growers put a letter back on their tail with every key, a thorn and a boss alike: cut a letter at a time
// and they are whole again as fast. only a stroke that takes all of one ends it.
// the letter goes in after the tail, and what stands past it moves over: the row closed up when the letter was
// cut, and now it is as it was. so nothing that stands hard by a tail, or walks up to one, stops it growing.
// an arena is no wider for it: the bare cell at the end of the lane, before the void or the wall, is given up
static void regrow(Game *g) {
  Buf *b = &g->vi.buf;
  bool arena = g->w.scr[g->scr].arena;
  bool grew[MAX_THING] = {false};
  for (int r = 0; r < b->n; r++) {
    Line *l = &b->row[r];
    for (int c = l->len - 1; c >= 0; c--) {
      const Cell tail = l->c[c];
      if (tail.kind != KD_BOSS && tail.kind != KD_GROW) continue;
      Thing *t = &g->th[tail.id];
      if (grew[tail.id] || t->hp == 0 || t->hp >= t->hp0) continue;
      grew[tail.id] = true; // this is its tail, whatever happens next
      int at = c + 1, end = l->len; // the cells from at up to end move over by one
      if (arena) {
        end = at;
        while (end < l->len && !hole(&l->c[end]) && !wall_door(&l->c[end])) end++;
        bool next = at < l->len && !memcmp(&l->c[at], &bare, sizeof bare);
        if (end > at && !memcmp(&l->c[end - 1], &bare, sizeof bare)) end--; // the lane's last cell is bare: that one goes
        else if (next) end = at; // the lane is full to its end, but the cell after the tail is free: it grows into that
        else continue;           // no room
      } else if (l->len >= BUF_COLS) {
        continue;
      } else {
        l->len++;
      }
      memmove(&l->c[at + 1], &l->c[at], (size_t)(end - at) * sizeof(Cell));
      l->c[at] = (Cell){' ', tail.kind, tail.id};
      t->hp++;
      // spell its name again from the first letter, so it reads as the same word growing back
      int first = at + 1 - t->hp, len = (int)strlen(t->name);
      for (int k = 0; k < t->hp && first >= 0; k++)
        if (l->c[first + k].id == tail.id && l->c[first + k].kind == tail.kind) l->c[first + k].ch = t->name[len ? k % len : 0];
      if (first < 0) l->c[at].ch = t->name[0];
    }
  }
}

// in a dark room a lit lamp only burns so long, until every lamp burns at once
static void gutter(Game *g) {
  int dark = g->w.scr[g->scr].dark;
  if (!room_gutters(g)) return;
  Buf *b = &g->vi.buf;
  for (int r = 0; r < b->n; r++)
    for (int c = 0; c < b->row[r].len; c++) {
      Cell *x = &b->row[r].c[c];
      Thing *t = &g->th[x->id];
      if ((x->kind != KD_RING && x->kind != KD_BEACON) || !t->wound || g->tick - t->t0 < dark) continue;
      t->wound = false;
      x->ch = x->kind == KD_RING ? 'o' : 'Y';
      game_say(g, x->kind == KD_RING ? "the dark puts a lamp out. light them all before it can." : "a beacon dies down. they must all burn at once.");
    }
}

// an emptied room that has more to give: the next wave rises out of the floor. a trap waits for the hand
// that takes what lies there. what was cut before stays cut: there is no undoing back across a wave
static void rise(Game *g) {
  const ScrDef *d = &g->w.scr[g->scr];
  if (!waves_left(g) || room_foes(g) || g->vi.mode != MODE_NORMAL || !vi_idle(&g->vi) || g->vi.vis) return; // not into a half-made stroke
  if ((d->chest >= 0 && !g->chest_taken[g->scr]) || (d->pick && !g->picked[g->scr])) return;
  const Wave *v = &g->w.wave[d->wave + g->wave++];
  Buf *b = &g->vi.buf;
  int run = 0, first = g->nth + 1;
  for (int r = 0; r < ROOM_H && r < b->n; r++)
    for (int c = 0; c < ROOM_W && c < b->row[r].len; c++) {
      char t = v->tag[r][c];
      Cell *at = &b->row[r].c[c], x = {v->map[r][c], (uint8_t)tag_kind(t), 0};
      if (t == ' ' || wall_door(at)) continue;
      if (x.kind == KD_VOID && same((Pos){r, c}, g->vi.cur)) continue; // never the floor from under the hero's feet
      if (is_thing(x.kind)) add_letter(g, &x, c > 0 && v->tag[r][c - 1] == t && run, &run, r);
      *at = x;
    }
  name_things(g, first);
  vi_fresh(&g->vi);
  g->shade.over = true;
  game_say(g, "%s", v->say);
}

static bool dies(Game *g) {
  if (g->hearts > 0) return false;
  g->deaths++;
  g->state = ST_CARD;
  g->card = CARD_DEAD;
  return true;
}

// a capital mark chalked in another room was called: the hero is there on this very tick, and lands on
// the mark as on any step. death, or :e!, puts them at a door of that room
static void fly(Game *g) {
  Warp to = g->warp[g->fly - 1];
  bool exact = g->fly_exact;
  g->fly = 0;
  int door = 0;
  for (int k = MAX_DOOR; k >= 1; k--)
    if (g->w.scr[to.scr].door[k].used) door = k;
  room_enter(g, to.scr, door);
  const Buf *b = &g->vi.buf;
  Pos at = {to.r < b->n ? to.r : b->n - 1, 0};
  int last = b->row[at.r].len - 1;
  at.c = !exact ? mot_first(b, at.r) : to.c > last ? (last < 0 ? 0 : last) : to.c;
  arrive(g, at);
  g->vi.via = exact ? '`' : '\'';
  // wherever they stood was another room: this is a landing. but not onto a doorstep: whoever comes
  // into a room stands in its door without being sent through it, by a letter as on foot
  const Cell *on = buf_at(b, at);
  bool step = on && on->kind == KD_DOOR;
  g->feet = step ? at : (Pos){-1, -1};
  g->ground = step ? *on : (Cell){0};
  shade_begin(g);
}

void room_tick(Game *g) {
  g->steps++;
  g->tick++;
  if (g->fly) fly(g);
  const ScrDef *d = &g->w.scr[g->scr];
  if (g->flow && g->tick - g->last_kill > FLOW_GAP) g->flow = 0; // the chain went cold
  mend(g);
  room_turned(g); // what the walls and the void took of a boss or a friend is turned away too
  undo_amend(&g->vi);
  census(g);
  if (dies(g)) return; // the cut itself was the end: no door, no chest after that
  const Cell *now = buf_at(&g->vi.buf, g->vi.cur);
  bool fresh = g->knock || !same(g->feet, g->vi.cur) || (now && (now->kind != g->ground.kind || now->id != g->ground.id));
  if (now && now->kind == KD_DOOR && g->w.scr[g->scr].door[now->id].call && vi_called(&g->vi)) fresh = true; // called by name from its own step
  if (now && now->kind == KD_BEACON && vi_marked(&g->vi)) fresh = true; // and a beacon flown to from where it stands
  if (g->vi.mode == MODE_INSERT || g->vi.vis) fresh = false; // writing or lighting, not walking: the landing comes when it ends
  if (fresh && land(g)) return;
  int in = g->vi.mode == MODE_INSERT ? g->in_lock : room_lock_at(g, g->vi.cur);
  if (in && in != g->in_lock && !g->th[in].wound) room_tell(g, in); // stepping into a lock: it says what it wants
  g->in_lock = in;
  foes_act(g);
  regrow(g);
  gutter(g);
  rise(g);
  if (!g->opened[g->scr] && room_clear(g)) { // done for good: its sealed doors stay open, its beacons stay lit, and its twin's too
    bool door = false, far = false;
    for (int k = 1; k <= MAX_DOOR; k++) {
      door |= d->door[k].used && d->door[k].slay;
      far |= d->pair >= 0 && g->w.scr[d->pair].door[k].used && g->w.scr[d->pair].door[k].slay;
    }
    if (door || room_beacons(g)) g->opened[g->scr] = true;
    if (d->pair >= 0) g->opened[d->pair] = true;
    if (door) game_say(g, "a door grinds open.");
    else if (far) game_say(g, "far off, in %s, a door grinds open.", g->w.scr[d->pair].title);
  }
  dies(g);
}
