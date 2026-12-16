#include "game.h"
#include "term.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef VIQUEST_VERSION
#define VIQUEST_VERSION "dev"
#endif
#ifndef VIQUEST_COMMIT
#define VIQUEST_COMMIT "unknown"
#endif

static Game game;
static Screen screen;

static bool env_has(const char *name, const char *part) {
  const char *v = getenv(name);
  return v && strstr(v, part);
}

// the locale says utf-8. that is the system's word, not the terminal's: term_utf8 asks the terminal itself
static bool says_utf8(void) {
  static const char *const vars[] = {"LC_ALL", "LC_CTYPE", "LANG"};
  for (int i = 0; i < 3; i++) {
    const char *v = getenv(vars[i]);
    if (v && *v) return env_has(vars[i], "UTF-8") || env_has(vars[i], "utf8") || env_has(vars[i], "UTF8") || env_has(vars[i], "utf-8");
  }
  return false;
}

// what the terminal's name says it can do. colour is the default, and the lists name only what is known to lack
// it: a terminal that drops a colour it has not got loses nothing, one wrongly denied colour loses it all.
// they are closed lists. those lines of terminals ended in the nineties
enum { TIER_COLOUR, TIER_MONO, TIER_NONE };

static bool starts(const char *s, const char *with) { return !strncmp(s, with, strlen(with)); }

static bool ends(const char *s, const char *with) {
  size_t n = strlen(s), m = strlen(with);
  return n >= m && !strcmp(s + n - m, with);
}

// that name, or it and a -variant. never a longer number: vt52 is not vt520
static bool named(const char *s, const char *name) {
  size_t n = strlen(name);
  return !strncmp(s, name, n) && (!s[n] || s[n] == '-');
}

static int tier_of(const char *term) {
  if (!term || !*term) return TIER_COLOUR;
  // no esc [ at all: the vt52 and its kin place text with esc Y and cannot mark it, a dumb one cannot place it
  if (!strcmp(term, "dumb") || named(term, "vt50") || named(term, "vt50h") || named(term, "vt52")) return TIER_NONE;
  if (starts(term, "vt241") || starts(term, "vt340") || starts(term, "vt525")) return TIER_COLOUR; // the DEC terminals with colour
  if (starts(term, "vt") && term[2] >= '0' && term[2] <= '9') return TIER_MONO;                     // and the rest of that line
  if (ends(term, "-m") || ends(term, "-mono") || ends(term, "-nc")) return TIER_MONO;
  if (starts(term, "wy")) { // wyse: the 75, 85, 185, 370 and 520 speak ansi. the others speak wyse's own codes
    const char *model = term + (starts(term, "wyse") ? 4 : 2);
    if (starts(model, "370")) return TIER_COLOUR;
    if (starts(model, "75") || starts(model, "85") || starts(model, "185") || starts(model, "520")) return TIER_MONO;
    return TIER_NONE;
  }
  return TIER_COLOUR;
}

// ---- the save file: $XDG_STATE_HOME/viquest/save, else $HOME/.local/state/viquest/save.
// a save that cannot be read or written is never an error: the game just runs without one.
static char save_dir[400], save_file[420], save_tmp[420], saved[SAVE_MAX], fresh[SAVE_MAX];
static size_t saved_len;
static bool save_off; // nowhere to write, or a write failed: stop trying, say so once

static void save_where(void) {
  const char *x = getenv("XDG_STATE_HOME"), *h = getenv("HOME");
  int n = -1;
  if (x && x[0] == '/') n = snprintf(save_dir, sizeof save_dir, "%s/viquest", x);
  else if (h && h[0] == '/') n = snprintf(save_dir, sizeof save_dir, "%s/.local/state/viquest", h);
  if (n < 0 || (size_t)n >= sizeof save_dir) {
    save_off = true;
    return;
  }
  snprintf(save_file, sizeof save_file, "%s/save", save_dir);
  snprintf(save_tmp, sizeof save_tmp, "%s/save.tmp", save_dir);
}

// read the save, if there is a good one. a damaged one is moved aside, never deleted
static void save_read(void) {
  if (save_off) return;
  int fd = open(save_file, O_RDONLY | O_NOFOLLOW);
  if (fd < 0) return;
  ssize_t n = read(fd, saved, sizeof saved - 1);
  close(fd);
  if (n <= 0) return;
  saved[n] = 0;
  saved_len = (size_t)n;
  if (game_load(&game, saved)) return;
  char aside[440];
  snprintf(aside, sizeof aside, "%s.bad", save_file);
  rename(save_file, aside);
  saved_len = 0;
}

static bool make_dirs(void) {
  char path[sizeof save_dir];
  snprintf(path, sizeof path, "%s", save_dir);
  for (char *p = path + 1; *p; p++)
    if (*p == '/') {
      *p = 0;
      if (mkdir(path, 0700) && errno != EEXIST) return false;
      *p = '/';
    }
  return !mkdir(path, 0700) || errno == EEXIST;
}

// whole file or nothing: written beside the old one, flushed, then swapped in
static bool save_put(const char *text, size_t n) {
  if (!make_dirs()) return false;
  int fd = open(save_tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
  if (fd < 0) return false;
  bool ok = true;
  for (size_t off = 0; ok && off < n;) {
    ssize_t w = write(fd, text + off, n - off);
    if (w <= 0) ok = false;
    else off += (size_t)w;
  }
  if (ok && fsync(fd)) ok = false;
  if (close(fd)) ok = false;
  if (ok && rename(save_tmp, save_file)) ok = false;
  if (!ok) unlink(save_tmp);
  return ok;
}

// after every key: if what would be saved has changed, save it. true when that failed, and the game said so
static bool save_sync(void) {
  if (save_off) return false;
  size_t n = game_save(&game, fresh, sizeof fresh);
  if (!n || (n == saved_len && !memcmp(fresh, saved, n))) return false;
  if (save_put(fresh, n)) {
    memcpy(saved, fresh, n);
    saved_len = n;
    return false;
  }
  save_off = true;
  game_say(&game, "no save this run: cannot write %.30s", save_dir[0] ? save_dir : "anywhere");
  return true;
}

static int selfcheck(void) {
  bool ok = game_selfcheck(&game);
  if (game.w.err[0]) printf("viquest selfcheck: FAILED, world data: %s\n", game.w.err);
  else if (!ok) printf("viquest selfcheck: FAILED, the replay stopped in %s\n", game.scr >= 0 ? game.w.scr[game.scr].name : "the title");
  else printf("viquest selfcheck: ok, %d screens, replay reached the end\n", game.w.n);
  return ok ? 0 : 1;
}

int main(int argc, char **argv) {
  bool ascii = getenv("VIQUEST_ASCII") != NULL;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--version")) return printf("viquest %s %s\n", VIQUEST_VERSION, VIQUEST_COMMIT), 0;
    if (!strcmp(argv[i], "--selfcheck")) return selfcheck();
    if (!strcmp(argv[i], "--ascii")) ascii = true;
    else {
      puts("viquest: a dungeon made of text. you move and fight with vi keys.\n\n"
           "  viquest              play\n"
           "  viquest --ascii      draw with plain ascii (also: VIQUEST_ASCII=1)\n"
           "  viquest --selfcheck  prove this binary works, no terminal needed\n"
           "  viquest --version\n\n"
           "NO_COLOR=1 turns colour off. needs a terminal of 60x20 or more.\n"
           "with no colour (NO_COLOR, or old glass: a vt100 to a vt520, a wyse 520): what bites is in\n"
           "reverse, what is open, lit or yours to take is underlined, and you are its cursor.\n"
           "the game saves itself to $XDG_STATE_HOME/viquest/save, or ~/.local/state/viquest/save.");
      return strcmp(argv[i], "--help") && strcmp(argv[i], "-h") ? 2 : 0; // asked for: 0. a word it does not know: 2
    }
  }
  if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
    fputs("viquest: needs a terminal. run it in one, or try --selfcheck\n", stderr);
    return 2;
  }
  if (!game_init(&game)) {
    fprintf(stderr, "viquest: world data is broken: %s\n", game.w.err);
    return 1;
  }
  const char *term = getenv("TERM"), *nc = getenv("NO_COLOR");
  int tier = tier_of(term);
  if (tier == TIER_NONE) {
    fprintf(stderr, "viquest: this terminal (TERM=%s) cannot draw the game. it needs the esc [ codes of a vt100 or anything later.\n"
                    "set the terminal to such a mode, and TERM to match. viquest --selfcheck runs anywhere.\n", term);
    return 2;
  }
  // box glyphs when the locale says utf-8, the terminal is not old glass (which is latin-1 at best), and the
  // terminal itself does not say otherwise
  bool boxes = !ascii && tier == TIER_COLOUR && says_utf8();
  if (nc && *nc) tier = TIER_MONO;
  save_where();
  save_read();
  if (!term_init()) {
    fputs("viquest: could not take over the terminal\n", stderr);
    return 2;
  }
  if (boxes && !term_utf8()) boxes = false;
  out_setup(!boxes, tier == TIER_COLOUR);
  game_mono(tier != TIER_COLOUR);
  bool full = true;
  while (game.state != ST_QUIT) {
    int w, h;
    term_size(&w, &h);
    game_draw(&game, &screen);
    out_frame(&screen, w, h, full);
    full = false;
    if (save_sync()) continue; // after the frame is out: a slow disk (a phone's) never holds back what the key did
    int k = term_key();
    if (k == T_EOF) break;
    if (k == T_RESIZE || k == T_REDRAW) full = true;
    else game_key(&game, k);
  }
  save_sync();
  term_restore();
  return 0;
}
