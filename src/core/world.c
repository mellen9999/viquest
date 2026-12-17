#include "world.h"
#include "cell.h"
#include "item.h"
#include <stdio.h>
#include <string.h>

int tag_kind(char t) {
  switch (t) {
  case 'V': return KD_VOID;
  case 'F': case 'f': return KD_FOE;
  case 'W': case 'w': return KD_WALKER;
  case 'B': case 'b': return KD_BOSS;
  case 'C': return KD_CHEST;
  case 'H': return KD_HEART;
  case 'S': return KD_SCENE;
  case 'O': return KD_RING;
  case 'P': case 'p': return KD_FRIEND;
  case 'T': case 't': return KD_SPIT;
  case 'G': case 'g': return KD_GROW;
  case 'L': return KD_LOCK;
  case 'Y': return KD_BEACON;
  case 'K': return KD_PICK;
  }
  return t >= '1' && t <= '0' + MAX_DOOR ? KD_DOOR : KD_NONE;
}

int keys_next(const char **s) {
  static const struct { const char *name; int key; } named[] = {
    {"<CR>", K_ENTER}, {"<Esc>", K_ESC}, {"<BS>", K_BS}, {"<Space>", ' '}, {"<lt>", '<'}, {"<C-r>", K_CTRL_R}, {"<C-v>", K_CTRL_V}, {"<C-c>", K_CTRL_C}, {"<C-u>", K_CTRL_U}, {"<C-a>", K_CTRL_A}, {"<C-x>", K_CTRL_X}, {"<C-w>", K_CTRL_W}, {"<C-t>", K_CTRL_T}, {"<C-d>", K_CTRL_D}, {"<C-o>", K_CTRL_O}, {"<C-i>", K_TAB}, {"<Tab>", K_TAB},
    {"<Left>", K_ARROW}, {"<Right>", K_ARROW}, {"<Up>", K_ARROW}, {"<Down>", K_ARROW}, {"<F1>", K_OTHER}}; // keys vi has not: the arrows, and one of the rest
  if (!**s) return 0;
  for (unsigned i = 0; i < sizeof named / sizeof *named; i++) {
    size_t n = strlen(named[i].name);
    if (!strncmp(*s, named[i].name, n)) {
      *s += n;
      return named[i].key;
    }
  }
  return (unsigned char)*(*s)++;
}

int world_find(const World *w, const char *name) {
  for (int i = 0; i < w->n; i++)
    if (!strcmp(w->scr[i].name, name)) return i;
  return -1;
}

// the screen at that place on a zone's grid, -1 none
static int world_at(const World *w, int zid, int gx, int gy) {
  for (int i = 0; i < w->n; i++)
    if (w->scr[i].placed && w->scr[i].zid == zid && w->scr[i].gx == gx && w->scr[i].gy == gy) return i;
  return -1;
}

// copy the next word of s into out, return what follows it
static const char *word(const char *s, char *out, size_t n) {
  while (*s == ' ') s++;
  size_t i = 0;
  while (*s && *s != ' ') {
    if (i + 1 < n) out[i++] = *s;
    s++;
  }
  out[i] = 0;
  while (*s == ' ') s++;
  return s;
}

static int number(const char **s) {
  char buf[12];
  *s = word(*s, buf, sizeof buf);
  int v = 0;
  for (const char *p = buf; *p >= '0' && *p <= '9'; p++) v = v * 10 + (*p - '0');
  return v;
}

static bool fail(World *w, const ScrDef *d, const char *why) {
  snprintf(w->err, sizeof w->err, "%s: %s", d ? d->name : "world", why);
  return false;
}

static bool finish(World *w, ScrDef *d, int tag_rows) {
  if (d->rows == 0) return fail(w, d, "no map");
  if (tag_rows > d->rows) return fail(w, d, "tag layer has more rows than the map");
  d->arena = d->placed && !d->ragged;
  for (int r = 0; r < d->rows; r++) {
    int ml = (int)strlen(d->map[r]), tl = (int)strlen(d->tag[r]);
    if (ml > d->cols) d->cols = ml;
    if (tl > d->cols) d->cols = tl;
  }
  if (d->arena) { // the one room size: short rows are filled out with ground
    if (d->rows != ROOM_H || d->cols > ROOM_W) return fail(w, d, "an arena is 58 by 7");
    d->cols = ROOM_W;
  }
  d->zid = -1;
  for (int i = 0; i < w->nzone; i++)
    if (!strcmp(w->zone[i], d->zone)) d->zid = i;
  if (d->zid < 0) {
    if (w->nzone >= MAX_ZONE || !d->zone[0]) return fail(w, d, "no zone, or too many zones");
    strcpy(w->zone[d->zid = w->nzone++], d->zone);
  }
  int posts = 0, picks = 0, walks = 0;
  for (int r = 0; r < d->rows; r++) {
    int ml = (int)strlen(d->map[r]);
    int tl = (int)strlen(d->tag[r]); // a ragged row ends where its map ends, or where its tags do: _ tags lay bare ground
    for (int c = ml; c < d->cols; c++) d->map[r][c] = d->ragged && c >= tl ? 0 : ' ';
    for (int c = (int)strlen(d->tag[r]); c < d->cols; c++) d->tag[r][c] = ' ';
    d->map[r][d->cols] = d->tag[r][d->cols] = 0;
    for (int c = 0; c < d->cols && d->map[r][c]; c++) {
      if ((unsigned char)d->map[r][c] < 32 || (unsigned char)d->map[r][c] > 126) return fail(w, d, "map is not plain ascii");
      int kind = tag_kind(d->tag[r][c]);
      if (kind == KD_DOOR) {
        int k = d->tag[r][c] - '0';
        if (d->placed && k <= DR_W) d->door[k].used = true; // a wall door needs no line: the grid says where it leads
        if (!d->door[k].used) return fail(w, d, "a door in the tag layer has no door line");
      }
      posts += kind == KD_LOCK;
      picks += kind == KD_PICK;
      walks += kind == KD_WALKER;
      d->has_heart |= kind == KD_HEART;
    }
  }
  for (int k = 1; k <= MAX_DOOR; k++)
    if (d->door[k].crack && !(d->arena && k <= DR_W)) return fail(w, d, "only an arena's wall can crack");
  if (d->nwave && !d->arena) return fail(w, d, "only an arena has waves");
  // u and ^R are never turned away, and a walker that has come into a row since it was changed goes when the row is
  // taken back (census). where foes give to one way only, that would be a kill made no way at all: so nothing walks there
  static const char no_walk[] = "a walker where foes are cut one way only: u would take it with its row";
  if (walks && (d->cut || d->night || d->once)) return fail(w, d, no_walk);
  for (int i = 0; i < d->nwave; i++) { // a wave lays down foes, friends, scenery and void, and only where it tags
    Wave *v = &w->wave[d->wave + i];
    walks = 0;
    for (int r = 0; r < ROOM_H; r++) {
      for (int c = (int)strlen(v->map[r]); c < ROOM_W; c++) v->map[r][c] = ' ';
      for (int c = (int)strlen(v->tag[r]); c < ROOM_W; c++) v->tag[r][c] = ' ';
      v->map[r][ROOM_W] = v->tag[r][ROOM_W] = 0;
      for (int c = 0; c < ROOM_W; c++) {
        int kind = tag_kind(v->tag[r][c]);
        walks += kind == KD_WALKER;
        bool lays = kind == KD_VOID || kind == KD_FOE || kind == KD_WALKER || kind == KD_BOSS || kind == KD_SPIT || kind == KD_GROW ||
                    kind == KD_FRIEND || kind == KD_SCENE;
        if ((unsigned char)v->map[r][c] < 32 || (unsigned char)v->map[r][c] > 126) return fail(w, d, "a wave is not plain ascii");
        if (v->tag[r][c] == ' ' ? v->map[r][c] != ' ' : !lays || v->map[r][c] == ' ') return fail(w, d, "a wave lays only what it tags: void, foes, friends, scenery");
      }
    }
    if (walks && (v->cut || d->night || d->once)) return fail(w, d, no_walk);
  }
  if (posts != 2 * d->nlock) return fail(w, d, "every lock line needs two L posts in the tag layer");
  unsigned kit = d->kit | (d->chest >= 0 ? 1u << d->chest : 0); // a room may ask only for what every hero in it holds, or finds in its chest
  for (int k = -1; k < d->nwave; k++) {
    int how = k < 0 ? d->cut : w->wave[d->wave + k].cut;
    if (how && !(kit >> (how == CUT_BLOCK ? IT_LANTERN : how - CUT_ITEM) & 1)) return fail(w, d, "cut asks for an item the kit does not hold");
  }
  if (d->fill && !(kit >> (d->fill == CUT_BLOCK ? IT_LANTERN : d->fill - CUT_ITEM) & 1)) return fail(w, d, "fill asks for an item the kit does not hold");
  if (d->fill && !d->nlock) return fail(w, d, "fill, and no lock to fill");
  if (d->once && !(kit >> IT_ECHO & 1)) return fail(w, d, "once, and the kit holds no echo to do the rest");
  if (d->over && !(kit >> (d->over - 1) & 1)) return fail(w, d, "over asks for an item the kit does not hold");
  if (d->over && !d->arena) return fail(w, d, "over wants an arena: its void holds still");
  for (int k = 1; k <= MAX_DOOR + 2; k++) { // each door, then the heart, then the pick
    int by = k <= MAX_DOOR ? d->by_door[k] : k == MAX_DOOR + 1 ? d->by_heart : d->by_pick;
    if (by && k <= MAX_DOOR && !d->door[k].used) return fail(w, d, "by names a door the room does not have");
    if (by && !(kit >> (by - 1) & 1)) return fail(w, d, "by asks for an item the kit does not hold");
  }
  if ((picks > 0) != (d->pick != PK_NONE)) return fail(w, d, "a pick line and K tags go together");
  return true;
}

// wall doors lead to the room next door, which must have the door that answers
static bool link_grid(World *w) {
  static const int dx[] = {0, 0, 1, 0, -1}, dy[] = {0, -1, 0, 1, 0}, back[] = {0, DR_S, DR_W, DR_N, DR_E};
  bool named[MAX_SCR][DR_W + 1]; // wall doors whose line says where they lead: those are not the grid's
  for (int i = 0; i < w->n; i++)
    for (int k = DR_N; k <= DR_W; k++) named[i][k] = w->scr[i].door[k].to_name[0] != 0;
  for (int i = 0; i < w->n; i++) {
    ScrDef *d = &w->scr[i];
    for (int j = 0; j < i; j++)
      if (d->placed && w->scr[j].placed && w->scr[j].zid == d->zid && w->scr[j].gx == d->gx && w->scr[j].gy == d->gy)
        return fail(w, d, "two screens in one place");
    for (int k = DR_N; k <= DR_W && d->placed; k++) {
      DoorDef *o = &d->door[k];
      if (!o->used || named[i][k]) continue;
      int to = world_at(w, d->zid, d->gx + dx[k], d->gy + dy[k]);
      if (to < 0 || !w->scr[to].door[back[k]].used || named[to][back[k]]) return fail(w, d, "a wall door has no room behind it");
      memcpy(o->to_name, w->scr[to].name, sizeof o->to_name);
      o->to_door = back[k];
    }
  }
  for (int i = 0; i < w->n; i++) // a sigil door is sealed from both sides
    for (int k = DR_N; k <= DR_W; k++) {
      DoorDef *o = &w->scr[i].door[k];
      int to = o->used ? world_find(w, o->to_name) : -1;
      if (to >= 0 && o->sigil && w->scr[i].placed) w->scr[to].door[o->to_door].sigil = true;
      if (to >= 0 && o->crack) w->scr[to].door[o->to_door].crack = true; // and a crack runs through the whole wall
    }
  return true;
}

bool world_parse(World *w, const char *src) {
  memset(w, 0, sizeof *w);
  ScrDef *d = NULL;
  int block = 0, tag_rows = 0; // block: 1 map, 2 tag, 3 and 4 the same of a wave
  Wave *wv = NULL;             // the wave being read: map and tag lines after a `then` are its own
  int wrows[2] = {0, 0};
  unsigned kit = 0;            // carries on from screen to screen until a kit line changes it
  char line[240], key[16], arg[16];

  while (*src) {
    size_t n = strcspn(src, "\n");
    size_t m = n < sizeof line - 1 ? n : sizeof line - 1;
    memcpy(line, src, m);
    line[m] = 0;
    src += n + (src[n] == '\n');
    if (m && line[m - 1] == '\r') line[--m] = 0;

    if (line[0] == '|') {
      if (!d || !block) return fail(w, d, "a | line outside map or tag");
      if (m - 1 > RM_COLS) return fail(w, d, "a row is wider than the screen");
      if (block >= 3) {
        if (wrows[block - 3] >= ROOM_H) return fail(w, d, "a wave has too many rows");
        strcpy((block == 3 ? wv->map : wv->tag)[wrows[block - 3]++], line + 1);
        continue;
      }
      int *rows = block == 1 ? &d->rows : &tag_rows;
      if (*rows >= RM_ROWS) return fail(w, d, "too many rows");
      strcpy((block == 1 ? d->map : d->tag)[(*rows)++], line + 1);
      continue;
    }
    block = 0;
    const char *s = word(line, key, sizeof key);
    if (!key[0] || key[0] == '#') continue;

    if (!strcmp(key, "screen")) {
      if (d && !finish(w, d, tag_rows)) return false;
      if (w->n >= MAX_SCR) return fail(w, NULL, "too many screens");
      d = &w->scr[w->n++];
      wv = NULL;
      tag_rows = 0;
      d->chest = -1;
      d->pair = -1;
      d->kit = kit;
      word(s, d->name, sizeof d->name);
    } else if (!strcmp(key, "replay")) {
      snprintf(w->replay + strlen(w->replay), sizeof w->replay - strlen(w->replay), "%s", s);
    } else if (!d) {
      return fail(w, NULL, "a line before the first screen");
    } else if ((!strcmp(key, "say") || !strcmp(key, "mono") || !strcmp(key, "hint") || !strcmp(key, "then")) && strlen(s) >= TEXT_MAX) {
      return fail(w, d, "a line of words is too long to keep whole"); // never cut short without a word
    } else if (!strcmp(key, "title")) snprintf(d->title, sizeof d->title, "%s", s);
    else if (!strcmp(key, "zone")) word(s, d->zone, sizeof d->zone);
    else if (!strcmp(key, "say")) snprintf(d->say, sizeof d->say, "%s", s);
    else if (!strcmp(key, "mono")) snprintf(d->mono, sizeof d->mono, "%s", s);
    else if (!strcmp(key, "hint")) snprintf(d->hint, sizeof d->hint, "%s", s);
    else if (!strcmp(key, "map")) block = wv ? 3 : 1;
    else if (!strcmp(key, "tag")) block = wv ? 4 : 2;
    else if (!strcmp(key, "then")) { // then TEXT: the next wave, and what the room says when it rises
      if (w->nwaves >= MAX_WAVE) return fail(w, d, "too many waves");
      if (!d->nwave++) d->wave = w->nwaves;
      wv = &w->wave[w->nwaves++];
      wrows[0] = wrows[1] = 0;
      snprintf(wv->say, sizeof wv->say, "%s", s);
    }
    else if (!strcmp(key, "end")) d->end = true;
    else if (!strcmp(key, "ragged")) d->ragged = true;
    else if (!strcmp(key, "at")) {
      d->placed = true;
      d->gx = number(&s);
      d->gy = number(&s);
    } else if (!strcmp(key, "pick")) {
      word(s, arg, sizeof arg);
      d->pick = !strcmp(arg, "sigil") ? PK_SIGIL : !strcmp(arg, "chart") ? PK_CHART : PK_NONE;
      if (!d->pick) return fail(w, d, "pick wants sigil or chart");
    }
    else if (!strcmp(key, "dark")) d->dark = number(&s);
    else if (!strcmp(key, "night")) d->night = true;
    else if (!strcmp(key, "once")) d->once = true;
    else if (!strcmp(key, "cut")) { // cut ITEM | block: the only way a foe here is cut and a lock emptied. after a `then`: in that wave
      word(s, arg, sizeof arg);
      int it = item_find(arg), how = !strcmp(arg, "block") ? CUT_BLOCK : it >= 0 ? CUT_ITEM + it : CUT_ANY;
      if (!how) return fail(w, d, "cut wants an item, or block");
      *(wv ? &wv->cut : &d->cut) = how;
    }
    else if (!strcmp(key, "fill")) { // fill ITEM | block: a lock here takes only what a stroke of that kind puts in it
      word(s, arg, sizeof arg);
      if (strcmp(arg, "block") && item_find(arg) < 0) return fail(w, d, "fill wants an item, or block");
      d->fill = !strcmp(arg, "block") ? CUT_BLOCK : CUT_ITEM + item_find(arg);
    }
    else if (!strcmp(key, "pair")) word(s, d->pair_name, sizeof d->pair_name); // pair SCREEN: its beacons and this one's must burn at once
    else if (!strcmp(key, "lock")) { // lock TEXT: what the next lock must read. " / " stands for a row end
      if (d->nlock >= MAX_LOCK || strlen(s) >= WANT_MAX) return fail(w, d, "too many locks, or one wants too much");
      char *o = d->want[d->nlock++];
      for (; *s; s++) {
        if (!strncmp(s, " / ", 3)) *o++ = '\n', s += 2;
        else *o++ = *s;
      }
    }
    else if (!strcmp(key, "kit")) {
      kit = 0;
      while (*s) {
        s = word(s, arg, sizeof arg);
        int it = item_find(arg);
        if (it < 0) return fail(w, d, "kit names an unknown item");
        kit |= 1u << it;
      }
      d->kit = kit;
    }
    else if (!strcmp(key, "over")) { // over ITEM: the void here is crossed only by a move of the item
      word(s, arg, sizeof arg);
      d->over = item_find(arg) + 1;
      if (!d->over) return fail(w, d, "over wants an item");
    }
    else if (!strcmp(key, "by")) { // by ITEM N | heart | pick: that door, the heart or the pick answers only to a move of the item
      s = word(s, arg, sizeof arg);
      int it = item_find(arg);
      if (it < 0) return fail(w, d, "by wants an item");
      word(s, arg, sizeof arg);
      if (!strcmp(arg, "heart")) d->by_heart = it + 1;
      else if (!strcmp(arg, "pick")) d->by_pick = it + 1;
      else if (arg[0] >= '1' && arg[0] <= '0' + MAX_DOOR) d->by_door[arg[0] - '0'] = it + 1;
      else return fail(w, d, "by wants a door number, heart or pick after the item");
    }
    else if (!strcmp(key, "far")) {
      word(s, arg, sizeof arg);
      if (!strcmp(arg, "heart")) d->far_heart = true;
      else if (!strcmp(arg, "pick")) d->far_pick = true;
      else if (arg[0] >= '1' && arg[0] <= '0' + MAX_DOOR) d->far |= 1 << (arg[0] - '0');
      else return fail(w, d, "far wants a door number, heart or pick");
    }
    else if (!strcmp(key, "chest")) {
      word(s, arg, sizeof arg);
      if ((d->chest = item_find(arg)) < 0) return fail(w, d, "chest holds an unknown item");
      kit |= 1u << d->chest; // whoever walks on from here holds it
    } else if (!strcmp(key, "door")) {
      int id = number(&s);
      if (id < 1 || id > MAX_DOOR) return fail(w, d, "door number out of range");
      DoorDef *o = &d->door[id];
      o->used = true;
      bool named = false; // door N [SCREEN M] [flags]: a wall door of a placed room may leave the target to the grid
      while (*s) {
        s = word(s, arg, sizeof arg);
        if (!strcmp(arg, "slay")) o->slay = true;
        else if (!strcmp(arg, "hook")) o->hook = true;
        else if (!strcmp(arg, "call")) o->call = true;
        else if (!strcmp(arg, "out")) o->out = true;
        else if (!strcmp(arg, "sigil")) o->sigil = true;
        else if (!strcmp(arg, "crack")) o->crack = true;
        else if (!named) {
          named = true;
          snprintf(o->to_name, sizeof o->to_name, "%s", arg);
          o->to_door = number(&s);
        } else return fail(w, d, "unknown word after a door");
      }
    } else if (!strcmp(key, "proof")) {
      d->enter = number(&s);
      d->leave = number(&s);
      d->nkeys = number(&s);
      word(s, d->solve, sizeof d->solve);
    } else {
      return fail(w, d, "unknown line");
    }
  }
  if (!d) return fail(w, NULL, "no screens");
  if (!finish(w, d, tag_rows)) return false;
  if (!link_grid(w)) return false;

  for (int i = 0; i < w->n; i++)
    for (int k = 1; k <= MAX_DOOR; k++) {
      DoorDef *o = &w->scr[i].door[k];
      if (!o->used) continue;
      o->to_scr = world_find(w, o->to_name);
      if (o->to_scr < 0) return fail(w, &w->scr[i], "a door leads to an unknown screen");
    }
  for (int i = 0; i < w->n; i++) {
    ScrDef *p = &w->scr[i];
    if (p->pair_name[0]) p->pair = world_find(w, p->pair_name);
  }
  for (int i = 0; i < w->n; i++) { // a pair is two rooms that name each other, and each beacon burns only so long
    const ScrDef *p = &w->scr[i];
    if (!p->pair_name[0]) continue;
    if (p->pair < 0 || p->pair == i || w->scr[p->pair].pair != i || !p->dark) return fail(w, p, "a pair is two rooms that name each other, each with a dark line");
  }
  return true;
}
