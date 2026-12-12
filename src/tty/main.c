#include "game.h"
#include "term.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

// box glyphs only when the locale says utf-8 and the terminal is not a real vt
static bool want_ascii(void) {
  const char *term = getenv("TERM");
  if (getenv("VIQUEST_ASCII") || (term && !strncmp(term, "vt", 2))) return true;
  static const char *const vars[] = {"LC_ALL", "LC_CTYPE", "LANG"};
  for (int i = 0; i < 3; i++) {
    const char *v = getenv(vars[i]);
    if (v && *v) return !(env_has(vars[i], "UTF-8") || env_has(vars[i], "utf8") || env_has(vars[i], "UTF8") || env_has(vars[i], "utf-8"));
  }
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
  bool ascii = want_ascii();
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
           "NO_COLOR=1 turns colour off. needs a terminal of 60x20 or more.");
      return strcmp(argv[i], "--help") ? 2 : 0;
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
  const char *nc = getenv("NO_COLOR");
  out_setup(ascii, !(nc && *nc));
  if (!term_init()) {
    fputs("viquest: could not take over the terminal\n", stderr);
    return 2;
  }
  bool full = true;
  while (game.state != ST_QUIT) {
    int w, h;
    term_size(&w, &h);
    game_draw(&game, &screen);
    out_frame(&screen, w, h, full);
    full = false;
    int k = term_key();
    if (k == T_EOF) break;
    if (k == T_RESIZE || k == T_REDRAW) full = true;
    else game_key(&game, k);
  }
  term_restore();
  return 0;
}
