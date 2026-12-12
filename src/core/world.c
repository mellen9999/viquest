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
  }
  return t >= '1' && t <= '0' + MAX_DOOR ? KD_DOOR : KD_NONE;
}

int keys_next(const char **s) {
  static const struct { const char *name; int key; } named[] = {
    {"<CR>", K_ENTER}, {"<Esc>", K_ESC}, {"<BS>", K_BS}, {"<Space>", ' '}, {"<lt>", '<'}, {"<C-r>", K_CTRL_R}};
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
  for (int r = 0; r < d->rows; r++) {
    int ml = (int)strlen(d->map[r]), tl = (int)strlen(d->tag[r]);
    if (ml > d->cols) d->cols = ml;
    if (tl > d->cols) d->cols = tl;
  }
  int posts = 0;
  for (int r = 0; r < d->rows; r++) {
    int ml = (int)strlen(d->map[r]);
    int tl = (int)strlen(d->tag[r]); // a ragged row ends where its map ends, or where its tags do: _ tags lay bare ground
    for (int c = ml; c < d->cols; c++) d->map[r][c] = d->ragged && c >= tl ? 0 : ' ';
    for (int c = (int)strlen(d->tag[r]); c < d->cols; c++) d->tag[r][c] = ' ';
    d->map[r][d->cols] = d->tag[r][d->cols] = 0;
    for (int c = 0; c < d->cols && d->map[r][c]; c++) {
      if ((unsigned char)d->map[r][c] < 32 || (unsigned char)d->map[r][c] > 126) return fail(w, d, "map is not plain ascii");
      if (tag_kind(d->tag[r][c]) == KD_DOOR && !d->door[d->tag[r][c] - '0'].used) return fail(w, d, "a door in the tag layer has no door line");
      posts += tag_kind(d->tag[r][c]) == KD_LOCK;
    }
  }
  if (posts != 2 * d->nlock) return fail(w, d, "every lock line needs two L posts in the tag layer");
  return true;
}

bool world_parse(World *w, const char *src) {
  memset(w, 0, sizeof *w);
  ScrDef *d = NULL;
  int block = 0, tag_rows = 0; // block: 1 map, 2 tag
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
      int *rows = block == 1 ? &d->rows : &tag_rows;
      if (*rows >= RM_ROWS) return fail(w, d, "too many rows");
      strcpy((block == 1 ? d->map : d->tag)[(*rows)++], line + 1);
      continue;
    }
    block = 0;
    const char *s = word(line, key, sizeof key);
    if (!key[0] || key[0] == '#') continue;
    if (d && d->regrow < 1) d->regrow = 1;

    if (!strcmp(key, "screen")) {
      if (d && !finish(w, d, tag_rows)) return false;
      if (w->n >= MAX_SCR) return fail(w, NULL, "too many screens");
      d = &w->scr[w->n++];
      tag_rows = 0;
      d->chest = -1;
      d->regrow = 3;
      d->kit = kit;
      word(s, d->name, sizeof d->name);
    } else if (!strcmp(key, "replay")) {
      snprintf(w->replay + strlen(w->replay), sizeof w->replay - strlen(w->replay), "%s", s);
    } else if (!d) {
      return fail(w, NULL, "a line before the first screen");
    } else if (!strcmp(key, "title")) snprintf(d->title, sizeof d->title, "%s", s);
    else if (!strcmp(key, "zone")) word(s, d->zone, sizeof d->zone);
    else if (!strcmp(key, "say")) snprintf(d->say, sizeof d->say, "%s", s);
    else if (!strcmp(key, "hint")) snprintf(d->hint, sizeof d->hint, "%s", s);
    else if (!strcmp(key, "map")) block = 1;
    else if (!strcmp(key, "tag")) block = 2;
    else if (!strcmp(key, "end")) d->end = true;
    else if (!strcmp(key, "ragged")) d->ragged = true;
    else if (!strcmp(key, "regrow")) d->regrow = number(&s);
    else if (!strcmp(key, "dark")) d->dark = number(&s);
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
    else if (!strcmp(key, "far")) {
      word(s, arg, sizeof arg);
      if (!strcmp(arg, "heart")) d->far_heart = true;
      else if (arg[0] >= '1' && arg[0] <= '0' + MAX_DOOR) d->far |= 1 << (arg[0] - '0');
      else return fail(w, d, "far wants a door number or heart");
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
      s = word(s, o->to_name, sizeof o->to_name);
      o->to_door = number(&s);
      while (*s) {
        s = word(s, arg, sizeof arg);
        if (!strcmp(arg, "slay")) o->slay = true;
        else if (!strcmp(arg, "hook")) o->hook = true;
        else if (!strcmp(arg, "out")) o->out = true;
        else return fail(w, d, "unknown word after a door");
      }
    } else if (!strcmp(key, "proof")) {
      d->enter = number(&s);
      d->leave = number(&s);
      d->par = number(&s);
      word(s, d->solve, sizeof d->solve);
    } else {
      return fail(w, d, "unknown line");
    }
  }
  if (!d) return fail(w, NULL, "no screens");
  if (!finish(w, d, tag_rows)) return false;

  for (int i = 0; i < w->n; i++)
    for (int k = 1; k <= MAX_DOOR; k++) {
      DoorDef *o = &w->scr[i].door[k];
      if (!o->used) continue;
      o->to_scr = world_find(w, o->to_name);
      if (o->to_scr < 0) return fail(w, &w->scr[i], "a door leads to an unknown screen");
    }
  return true;
}
