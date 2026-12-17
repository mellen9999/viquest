// the far end of the wire, played by a pty: the terminals tmux cannot pretend to be. one that is not utf-8
// under a locale that says it is, one that never answers, one set to 8-bit controls, a line with its own
// parity, old glass with no colour, and the ones that cannot draw the game at all. and, with no pty, every
// DEC and wyse terminal the terminfo database has a name for: what the game makes of each name.
//   viquest-pty BINARY TERMS
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "tier.h"

static const char *bin;
static bool nowait;                // the game is handed a terminal set not to wait
static bool homeless;              // and no word on where a save could go
static char state[64];             // a save directory of the test's own
static int fd = -1;                // the terminal's side
static pid_t pid;
static unsigned char out[1 << 18]; // everything the game has sent
static size_t out_n, asked;        // asked: how far that has been searched for the question
static int answer;                 // the column this terminal says its cursor is in after the probe. 0: it never says
static bool hold;                  // it answers only once let go
static struct termios before;      // the line as the game finds it
static int checks, failed;

#define CHECK(ok, ...) \
  do { \
    checks++; \
    if (!(ok)) { \
      failed++; \
      printf("FAIL %s:%d: ", __FILE__, __LINE__); \
      printf(__VA_ARGS__); \
      putchar('\n'); \
    } \
  } while (0)

// since the first call: where a long is 32 bits, the machine's own count of milliseconds does not fit in one
static long now_ms(void) {
  static time_t first;
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  if (!first) first = t.tv_sec;
  return (long)(t.tv_sec - first) * 1000L + t.tv_nsec / 1000000L;
}

static long find(const char *what, size_t n, size_t from) {
  for (size_t i = from; i + n <= out_n; i++)
    if (!memcmp(out + i, what, n)) return (long)i;
  return -1;
}

static void wire(const char *s, size_t n) {
  if (write(fd, s, n) != (ssize_t)n) CHECK(false, "could not type into the terminal");
}

// read what the game sends for up to ms, and answer the question a terminal answers
static void pump(int ms) {
  struct pollfd p = {fd, POLLIN, 0};
  if (poll(&p, 1, ms) > 0 && out_n < sizeof out) {
    ssize_t n = read(fd, out + out_n, sizeof out - out_n);
    if (n > 0) out_n += (size_t)n;
  }
  long q = find("\x1b[6n", 4, asked);
  if (q >= 0 && answer && !hold) {
    char r[24];
    wire(r, (size_t)snprintf(r, sizeof r, "\x1b[1;%dR", answer));
    asked = (size_t)q + 4;
  }
}

// how long a thing that must come is waited for. only a check that fails waits it out, so it is long: the game
// writes its save before it reads the next key, and a disk that is slow to take one holds that key back
enum { SOON = 20000 };

// true once the game has sent this text after `from`, within ms
static bool shows(const char *text, size_t from, int ms) {
  for (long end = now_ms() + ms; find(text, strlen(text), from) < 0;) {
    if (now_ms() > end) return false;
    pump(20);
  }
  return true;
}

static void type(const char *keys) {
  wire(keys, strlen(keys));
  pump(150);
}

// run the game on a fresh pty, 80 by 24, with nothing in its environment but these
static void start(const char *term, const char *lang, int col, tcflag_t iflag) {
  out_n = asked = 0;
  answer = col;
  hold = false;
  fd = posix_openpt(O_RDWR | O_NOCTTY);
  if (fd < 0 || grantpt(fd) || unlockpt(fd)) {
    perror("pty");
    exit(2);
  }
  const char *name = ptsname(fd);
  int line = open(name, O_RDWR | O_NOCTTY);
  struct termios t;
  struct winsize ws = {24, 80, 0, 0};
  if (line < 0 || tcgetattr(line, &t)) {
    perror("pty line");
    exit(2);
  }
  t.c_iflag |= iflag;
  tcsetattr(line, TCSANOW, &t);
  tcgetattr(line, &before);
  ioctl(line, TIOCSWINSZ, &ws);
  pid = fork();
  if (pid < 0) {
    perror("fork");
    exit(2);
  }
  if (!pid) {
    setsid();
    int tty = open(name, O_RDWR); // the first terminal a session leader opens is its own
    if (tty < 0) _exit(126);
    if (nowait) fcntl(tty, F_SETFL, O_RDWR | O_NONBLOCK);
    dup2(tty, 0);
    dup2(tty, 1);
    dup2(tty, 2);
    for (int i = 3; i < 64; i++) close(i);
    char e_term[64], e_lang[64], e_state[96];
    snprintf(e_term, sizeof e_term, "TERM=%s", term);
    snprintf(e_lang, sizeof e_lang, "LANG=%s", lang);
    snprintf(e_state, sizeof e_state, "XDG_STATE_HOME=%s", state);
    char *env[] = {e_term, e_lang, homeless ? NULL : e_state, NULL};
    char *argv[] = {(char *)bin, NULL};
    execve(bin, argv, env);
    _exit(127);
  }
  close(line);
}

// the game's exit status once it has gone, -1 if it would not go. what it sent on the way out is kept
static int gone(void) {
  int status = 0;
  for (long end = now_ms() + SOON; now_ms() < end;) {
    pump(20);
    if (waitpid(pid, &status, WNOHANG) == pid) {
      for (int i = 0; i < 10; i++) pump(10);
      close(fd);
      return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
  }
  kill(pid, SIGKILL);
  waitpid(pid, &status, 0);
  close(fd);
  return -1;
}

// a key vi has not, typed in the hut of a game begun for it: it is told what it is, an arrow or some other key,
// never taken for the other kind, and no byte of it is played
static void odd_key(const char *seq, bool arrow, const char *what) {
  const char *says = arrow ? "arrows are dead" : "that key is dead", *other = arrow ? "that key is dead" : "arrows are dead";
  start("xterm", "en_US.UTF-8", 2, 0);
  CHECK(shows("enter", 0, SOON), "odd keys: no title for %s", what);
  type("\r");
  CHECK(shows("the hut", 0, SOON), "odd keys: the hut did not come for %s", what);
  size_t mark = out_n;
  type(seq);
  type("\x0c"); // drawn whole: only the cells that changed are sent, and words in pieces cannot be looked for
  CHECK(shows(says, mark, SOON), "odd keys: %s was not told what it is", what);
  CHECK(!shows("you need the", mark, 300) && find("INSERT", 6, mark) < 0, "odd keys: a byte of %s was played as a key", what);
  CHECK(find(other, strlen(other), 0) < 0, "odd keys: %s was taken for the other kind", what);
  type(":q\r");
  CHECK(gone() == 0, "odd keys: :q did not quit after %s", what);
}

static bool high_after(size_t from) { // a byte past ascii
  for (size_t i = from; i < out_n; i++)
    if (out[i] >= 0x80) return true;
  return false;
}

// a style with a colour in it: esc [ ... m holding 30-37 or 40-47
static bool coloured(void) {
  for (size_t i = 0; i + 2 < out_n; i++) {
    if (out[i] != 0x1b || out[i + 1] != '[') continue;
    size_t j = i + 2;
    int v = 0;
    bool any = false;
    for (; j < out_n && (out[j] == ';' || (out[j] >= '0' && out[j] <= '9')); j++) {
      if (out[j] != ';') {
        v = v * 10 + (out[j] - '0');
        continue;
      }
      any |= (v >= 30 && v <= 37) || (v >= 40 && v <= 47);
      v = 0;
    }
    if (j < out_n && out[j] == 'm' && (any || (v >= 30 && v <= 37) || (v >= 40 && v <= 47))) return true;
  }
  return false;
}

// leaving wipes the picture, puts the cursor back and hands the first screen back, in that order and last of all
static bool left_clean(void) {
  static const char bye[] = "\x1b[0m\x1b[H\x1b[2J\x1b[?25h\x1b[?1049l";
  size_t n = sizeof bye - 1;
  return out_n >= n && !memcmp(out + out_n - n, bye, n);
}

// the terminfo database's word on every DEC and wyse terminal (TERMS, recorded by tools/terms.sh), held against
// what the game reads from the name alone. and the names that are neither: colour, unless they say otherwise
// a save of the test's own making, its sum made right: the hero is as the lines say
// what the sanitizers say goes to the terminal too: a find of theirs is in what the game sent
static bool sane(void) { return find("runtime error:", 14, 0) < 0 && find("ERROR: AddressSanitizer", 23, 0) < 0 && find("ERROR: LeakSanitizer", 20, 0) < 0; }

// a storm on the line: every byte it can carry, thick with the ones that begin a key, a report or a character,
// in bursts, with the screen made bigger and smaller under it, down to nothing. the game must stand whatever
// comes: it may leave by its own door (a q that happened to fit), and is started again, but it never dies, and
// when the storm is over it still answers and still goes when the terminal does. no save: a disk would only slow it
static void storm(const char *term, int col, unsigned seed, int bytes) {
  static const unsigned char hot[] = {0x1b, 0x1b, '[', 'O', ';', 'R', '0', '1', '9', 0x9b, 0x8f, 0xc2, 0xe2, 0xf0, 0x80, 0xbf, '\r', ':', 'q', 'i',
                                      3, 12, 22, 18, 'A', '~', 'y', 'n', 'x', 'd', 'j', 'l', 'w', 'u', 'p', 'v', '/', '@', '.', 'G', 'K'};
  unsigned x = seed ? seed : 1;
  #define RND (x ^= x << 13, x ^= x >> 17, x ^= x << 5, x)
  int runs = 0, went = 0;
  bool ok = true;
  homeless = true;
  for (int sent = 0; ok && sent < bytes;) {
    if (!runs || went) { // the first time, and after each time it left by its own door
      start(term, "en_US.UTF-8", col, 0);
      ok = shows("enter", 0, SOON);
      fcntl(fd, F_SETFL, O_RDWR | O_NONBLOCK);
      wire("\r", 1); // into the game: the title takes a q for the door
      runs++, went = 0;
    }
    unsigned char burst[8];
    size_t n = 1 + RND % sizeof burst;
    for (size_t i = 0; i < n; i++) burst[i] = RND % 3 ? hot[RND % sizeof hot] : (unsigned char)RND;
    for (size_t off = 0; off < n;) { // the line may be full: what the game sends is read meanwhile, or both would wait for ever
      ssize_t w = write(fd, burst + off, n - off);
      if (w > 0) off += (size_t)w;
      else if (errno == EAGAIN || errno == EINTR) pump(1);
      else break; // it has gone
    }
    sent += (int)n;
    if (RND % 24 == 0) {
      static const unsigned short rows[] = {24, 20, 19, 1, 0, 50, 300}, cols[] = {80, 60, 59, 1, 0, 132, 1000};
      unsigned short tall = rows[RND % 7], wide = cols[RND % 7]; // one after the other: in a list, which is reckoned first is the compiler's choice
      struct winsize ws = {tall, wide, 0, 0};
      ioctl(fd, TIOCSWINSZ, &ws);
    }
    for (int i = 0; i < 64; i++) { // what it sends is read, so it never waits on a full line
      struct pollfd p = {fd, POLLIN, 0};
      if (poll(&p, 1, 0) <= 0) break;
      pump(0);
    }
    if (out_n > sizeof out / 2) {
      ok = ok && sane();
      memmove(out, out + out_n - 64, 64); // the end of it is kept: a word of the sanitizers' may lie across the cut
      out_n = 64, asked = 0;
    }
    int status = 0;
    if (waitpid(pid, &status, WNOHANG) == pid) {
      for (int i = 0; i < 10; i++) pump(10);
      ok = ok && sane() && WIFEXITED(status) && WEXITSTATUS(status) == 0;
      CHECK(ok, "storm on %s, seed %u: the game died %d bytes in (status %d)", term, seed, sent, WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status));
      close(fd);
      went = 1;
    }
  }
  #undef RND
  homeless = false;
  if (went || !ok) return;
  struct winsize ws = {24, 80, 0, 0}; // it still answers: a screen that fits, and a redraw asked for, bring the frame
  ioctl(fd, TIOCSWINSZ, &ws);
  for (int i = 0; i < 50; i++) pump(10);
  size_t mark = out_n > sizeof out / 2 ? 0 : out_n;
  if (!mark) out_n = asked = 0;
  bool drew = false, left = false; // asked until it does: the game may still be working through the storm, and its last
  int status = 0;                  // bytes may be the start of a key that takes the asking for its end. or a q for its door
  for (long until = now_ms() + SOON; !drew && !left && now_ms() < until;) {
    wire("\x0c", 1);
    drew = shows("\x1b[2J", mark, 500);
    left = waitpid(pid, &status, WNOHANG) == pid;
  }
  if (left) {
    CHECK(sane() && WIFEXITED(status) && WEXITSTATUS(status) == 0, "storm on %s, seed %u: the game died at the end of the storm (status %d)", term, seed, WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status));
    close(fd);
    return;
  }
  CHECK(drew && sane(), "storm on %s, seed %u: after %d bytes the game is there and no longer draws when asked", term, seed, bytes);
  close(fd); // and the terminal goes: so does the game, by the door
  long end = now_ms() + SOON;
  while (waitpid(pid, &status, WNOHANG) != pid && now_ms() < end) poll(NULL, 0, 2);
  if (now_ms() >= end) kill(pid, SIGKILL), waitpid(pid, &status, 0);
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0, "storm on %s, seed %u: the terminal went and the game did not go with it (status %d)", term, seed, WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status));
  CHECK(runs > 0, "storm on %s: never ran", term);
}

static bool plant(const char *path, const char *lines) {
  unsigned h = 2166136261u;
  for (const char *s = lines; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
  FILE *f = fopen(path, "w");
  bool ok = f && fprintf(f, "%ssum %08x\n", lines, h) > 0;
  return f && !fclose(f) && ok;
}

static void names(const char *path) {
  static const char *const word[] = {[TIER_COLOUR] = "colour", [TIER_MONO] = "mono", [TIER_NONE] = "none"};
  FILE *f = fopen(path, "r");
  CHECK(f, "%s: cannot be read", path);
  if (!f) return;
  char line[128], name[64], says[16], set[16];
  int n = 0, drawn = 0;
  while (fgets(line, sizeof line, f)) {
    if (line[0] == '#') continue;
    int want = -1, got = sscanf(line, "%63s %15s %15s", name, says, set);
    if (got < 3) set[0] = 0;
    if (got >= 2)
      for (int t = 0; t < 3; t++)
        if (!strcmp(says, word[t])) want = t;
    CHECK(want >= 0, "%s: a line that is no terminal: %s", path, line);
    if (want < 0) continue;
    CHECK(tier_of(name) == want, "%s: the database says %s, the game says %s", name, says, word[tier_of(name)]);
    // the vt100's line drawing set: drawn with wherever the database has it, and never where it names another
    CHECK(!tier_lines(name) || strcmp(set, "chars"), "%s: the database gives it a line set of its own, and the game draws with the vt100's", name);
    CHECK(want == TIER_NONE || strcmp(set, "lines") || tier_lines(name), "%s: the database gives it the vt100's line set, and the game does not draw with it", name);
    drawn += tier_lines(name);
    n++;
  }
  fclose(f);
  CHECK(n >= 300, "%s: %d terminals in it, and there are over 300", path, n);
  CHECK(drawn >= 150, "%s: %d terminals drawn with the vt100's line set, and over 150 have it", path, drawn);
  static const char *const plain[] = {NULL, "", "xterm", "xterm-256color", "linux", "tmux-256color", "xterm-mono", "ansi", "vt52", "dumb", "wy60-AT", "wyse60-PC", "wy50"};
  for (unsigned i = 0; i < sizeof plain / sizeof *plain; i++)
    CHECK(!tier_lines(plain[i]), "%s: the game would draw with the vt100's line set", plain[i] ? plain[i] : "(no TERM)");
  static const struct { const char *term; int tier; } rest[] = {{NULL, TIER_COLOUR}, {"", TIER_COLOUR}, {"xterm", TIER_COLOUR}, {"xterm-256color", TIER_COLOUR}, {"foot", TIER_COLOUR}, {"linux", TIER_COLOUR}, {"tmux-256color", TIER_COLOUR}, {"screen", TIER_COLOUR}, {"alacritty", TIER_COLOUR}, {"xterm-kitty", TIER_COLOUR}, {"vte-256color", TIER_COLOUR}, {"ansi", TIER_COLOUR}, {"vt-utf8", TIER_COLOUR}, {"xterm-mono", TIER_MONO}, {"linux-m", TIER_MONO}, {"ansi-mono", TIER_MONO}, {"vt241", TIER_MONO}, {"vt1000", TIER_MONO}, {"vt55", TIER_NONE}, {"dumb", TIER_NONE}};
  for (unsigned i = 0; i < sizeof rest / sizeof *rest; i++)
    CHECK(tier_of(rest[i].term) == rest[i].tier, "%s: the game says %s", rest[i].term ? rest[i].term : "(no TERM)", word[tier_of(rest[i].term)]);
}

int main(int argc, char **argv) {
  if (argc != 3) return puts("usage: viquest-pty BINARY TERMS"), 2;
  bin = argv[1];
  names(argv[2]);
  snprintf(state, sizeof state, "/tmp/viquest-pty-XXXXXX");
  if (!mkdtemp(state)) return perror("mkdtemp"), 2;
  static const char box[] = "\xe2\x94\x8c"; // the frame's corner, as utf-8

  // the locale says utf-8 and the terminal is latin-1: it draws the probe's two bytes as two characters
  start("xterm", "en_US.UTF-8", 3, 0);
  CHECK(shows("enter", 0, SOON), "latin-1 terminal: no title");
  long q = find("\x1b[6n", 4, 0);
  CHECK(q >= 0, "latin-1 terminal: it was never asked whether it reads utf-8");
  CHECK(q >= 0 && !high_after((size_t)q), "latin-1 terminal: bytes past ascii were sent to a terminal that said it does not read utf-8");
  CHECK(find("+--", 3, 0) >= 0, "latin-1 terminal: no ascii frame");
  type("q");
  CHECK(gone() == 0 && left_clean(), "latin-1 terminal: q at the title did not leave cleanly");

  start("xterm", "en_US.UTF-8", 2, 0);
  CHECK(shows("enter", 0, SOON) && find(box, 3, 0) >= 0, "utf-8 terminal: no box glyphs for a terminal that said it reads utf-8");
  type("q");
  CHECK(gone() == 0, "utf-8 terminal: q did not quit");

  // silence decides nothing: the locale's word stands, and the wait is short
  long t0 = now_ms();
  start("xterm", "en_US.UTF-8", 0, 0);
  CHECK(shows("enter", 0, SOON) && find(box, 3, 0) >= 0, "silent terminal: the locale's word did not stand");
  CHECK(now_ms() - t0 < 2000, "silent terminal: the title took %ld ms", now_ms() - t0);
  type("q");
  CHECK(gone() == 0, "silent terminal: q did not quit");

  // a key typed before the terminal answers is still a key. then the keys a terminal set to 8-bit controls sends
  start("xterm", "en_US.UTF-8", 2, 0);
  hold = true;
  CHECK(shows("\x1b[6n", 0, SOON), "typed early: the terminal was not asked");
  type("\r");
  hold = false;
  CHECK(shows("the hut", 0, SOON), "typed early: enter, typed before the terminal answered, was lost");
  size_t mark = out_n;
  type("\x1b[12;40R"); // a cursor report that comes late is an answer, not an arrow
  CHECK(!shows("arrows", mark, 300), "8-bit keys: a late cursor report was taken for an arrow key");
  type("\x1b[?62;1;2c" "\x1b[>1;10;0c"); // nor is what a terminal says of its own kind, though it ends in the c of rxvt's ctrl and arrow
  CHECK(!shows("arrows", mark, 300) && find("key is dead", 11, mark) < 0, "8-bit keys: a terminal's word on its own kind was taken for a key");
  type("\x9b" "A"); // the up arrow, as one csi byte and a letter
  CHECK(shows("arrows", mark, SOON), "8-bit keys: csi A was not taken for an arrow");
  CHECK(find("INSERT", 6, mark) < 0, "8-bit keys: the A of an arrow was typed as a key");
  mark = out_n;
  type("\x8f" "B"); // the down arrow in application mode: ss3 and a letter
  CHECK(shows("arrows", mark, SOON), "8-bit keys: ss3 B was not taken for an arrow");
  mark = out_n;
  type("\xc3\xa9" "\xe2\x82\xac"); // letters that are not ascii: swallowed whole, tails and all
  CHECK(!shows("arrows", mark, 300) && find("INSERT", 6, mark) < 0, "8-bit keys: a utf-8 letter was typed as keys");
  type(":q\r");
  CHECK(gone() == 0 && left_clean(), "8-bit keys: :q did not leave cleanly");

  // the keys vi has not, as terminals send them: none is played as a stroke, an arrow is told it is one, and any
  // other is not called an arrow. a game each, for a line said before is drawn again as the log moves
  odd_key("\x1b[C", true, "the right arrow");
  odd_key("\x1b[1;5C", true, "the right arrow with ctrl held");
  odd_key("\x1bOa", true, "rxvt's up arrow with ctrl held");
  odd_key("\x1b[[A", false, "f1 on the linux console");
  odd_key("\x1bOP", false, "f1");
  odd_key("\x1b[3~", false, "delete");
  odd_key("\x1b[H", false, "home");
  odd_key("\x1bOE", false, "the keypad's middle key");
  odd_key("\x8fM", false, "enter on a keypad set to send its own");

  // old glass under a utf-8 locale: asked once, and it does not read utf-8. no colour, nothing past ascii but
  // the question, and the hero is its cursor. the frame and the bare ground come from its own line drawing set:
  // a dot mid-cell, where ascii's dot would be a full stop of the text
  start("vt320", "en_US.UTF-8", 3, 0);
  CHECK(shows("enter", 0, SOON), "vt320: no title");
  q = find("\x1b[6n", 4, 0);
  CHECK(q >= 0 && find("\x1b[6n", 4, (size_t)q + 1) < 0, "vt320: old glass was not asked once whether it reads utf-8");
  CHECK(find("\x1b(0\x1b[0mlqq", 10, 0) >= 0 && find("+--", 3, 0) < 0, "vt320: the frame is not drawn with the terminal's own lines");
  type("\r");
  CHECK(shows("the hut", 0, SOON), "vt320: enter did not start");
  CHECK(shows("\x1b[?25h", 0, SOON), "vt320: the cursor was not switched on to be the hero");
  CHECK(q >= 0 && !high_after((size_t)q), "vt320: bytes past ascii");
  CHECK(!coloured(), "vt320: a colour was sent to a terminal with none");
  CHECK(find("\x1b(0\x1b[0m~", 8, 0) >= 0 && find("\x1b[0m.", 5, 0) < 0, "vt320: bare ground is not the line set's dot, or is still ascii's");
  { // every letter is sent with the letters in place: the line set is never left on under text
    bool on = false, ok = true;
    for (size_t i = 0; i + 2 < out_n && ok; i++) {
      if (out[i] == 0x1b && out[i + 1] == '(') on = out[i + 2] == '0', i += 2;
      else if (out[i] == 0x1b && out[i + 1] == '[') for (i += 2; i < out_n && (out[i] < '@' || out[i] > '~'); i++) {} // to the code's last byte
      else if (on && out[i] >= 0x20 && !strchr("qxlkmjtuwv~", out[i])) ok = false;
    }
    CHECK(ok && !on, "vt320: text was sent while the line set stood where the letters go, or a frame ended with it there");
  }
  // on a foe's letter the hero must not look like the foe, and a block cursor is reverse itself: on a letter
  // drawn plain it is the foe's look, on one drawn in reverse some terminals blot the letter out. so there
  // the cursor is put away and the letter is drawn plain and underlined. stepping off puts it all back
  mark = out_n;
  type("lllllllllllll"); // thirteen steps east of the start
  CHECK(shows("\x1b[0;1;4mh", mark, SOON) && shows("\x1b[?25l", mark, SOON), "vt320: on the h of the hay the hero is not that letter plain and underlined, with the cursor put away");
  mark = out_n;
  type("l");
  CHECK(shows("\x1b[0;1;7mh", mark, SOON) && shows("\x1b[0;1;4ma", mark, SOON), "vt320: one step on, the h is not put back and the a not marked");
  CHECK(find("\x1b[?25h", 6, mark) < 0, "vt320: the cursor came back while the hero was still on the hay");
  mark = out_n;
  type("hh");
  CHECK(shows("\x1b[0;1m@", mark, SOON) && shows("\x1b[?25h", mark, SOON), "vt320: on bare ground the hero is not a plain @ under the cursor");
  type(":q\r");
  CHECK(gone() == 0 && left_clean(), "vt320: :q did not leave cleanly");
  static const char back[] = "\x1b(B\x1b[0m\x1b[H\x1b[2J";
  CHECK(find(back, sizeof back - 1, mark) >= 0, "vt320: leaving did not put the letters back before it wiped the screen");

  // a terminal that only wears the name and reads utf-8 says so, and is drawn in utf-8: it may not know the set
  start("vt320", "C", 2, 0);
  CHECK(shows("enter", 0, SOON) && find(box, 3, 0) >= 0 && find("\x1b(0", 3, 0) < 0, "vt320 by name, utf-8 by its own word: no box glyphs, or the line set was sent");
  type("q");
  CHECK(gone() == 0 && left_clean(), "vt320 by name: q did not leave cleanly");
  // and one that says nothing is taken at its name
  t0 = now_ms();
  start("vt220", "C", 0, 0);
  CHECK(shows("enter", 0, SOON) && find("\x1b(0\x1b[0mlqq", 10, 0) >= 0, "silent vt220: not drawn with its own lines");
  CHECK(now_ms() - t0 < 2000, "silent vt220: the title took %ld ms", now_ms() - t0);
  type("q");
  CHECK(gone() == 0, "silent vt220: q did not quit");

  start("xterm", "en_US.UTF-8", 2, 0);
  CHECK(shows("enter", 0, SOON) && coloured(), "xterm: no colour for a terminal that has it");
  type("q");
  gone();

  // the name is no glob: vt520 and wy520 are mono glass, vt525 has colour, and none of them is a vt52
  static const struct { const char *term; bool colour; } plays[] = {{"vt420", false}, {"vt520", false}, {"wy520", false}, {"wyse520", false}, {"wy185", false}, {"vt100", false}, {"dec-vt220", false}, {"vt340", false}, {"wy99-ansi", false}, {"wy60-PC", false}, {"xterm-mono", false}, {"vt525", true}, {"wy370", true}, {"vte-256color", true}};
  for (unsigned i = 0; i < sizeof plays / sizeof *plays; i++) {
    start(plays[i].term, "C", 3, 0);
    CHECK(shows("enter", 0, SOON), "%s: no title", plays[i].term);
    CHECK(coloured() == plays[i].colour, "%s: colour is %s", plays[i].term, plays[i].colour ? "missing" : "sent to a terminal with none");
    // a vt100's kin is asked once whether it reads utf-8, and only that question is past ascii. it does not,
    // and is drawn with its own lines. any other name is not asked under this locale, and gets ascii alone
    q = find("\x1b[6n", 4, 0);
    bool kin = tier_lines(plays[i].term);
    CHECK((q >= 0) == kin && !high_after(kin && q >= 0 ? (size_t)q : 0), "%s: bytes past ascii under LANG=C", plays[i].term);
    CHECK((find("\x1b(0", 3, 0) >= 0) == kin && (find("mlqq", 4, 0) >= 0) == kin, "%s: the frame is %s", plays[i].term, kin ? "not drawn with the terminal's own lines" : "drawn with a line set it may not have");
    type("q");
    CHECK(gone() == 0, "%s: q did not quit", plays[i].term);
  }

  // a terminal with no esc [ is told so in plain words, and is sent no code at all
  static const char *const cannot[] = {"vt52", "vt52-x", "vt50h", "vt61", "dumb", "wy60", "wyse50", "wy325-25", "wy370-tek"};
  for (unsigned i = 0; i < sizeof cannot / sizeof *cannot; i++) {
    start(cannot[i], "C", 2, 0);
    CHECK(gone() == 2, "%s: a terminal that cannot draw the game was not turned away with 2", cannot[i]);
    CHECK(find("\x1b", 1, 0) < 0, "%s: an escape code was sent to a terminal that cannot read one", cannot[i]);
    CHECK(find("vt100", 5, 0) >= 0, "%s: it was not told what would work", cannot[i]);
    size_t wide = 0;
    for (size_t at = 0, from = 0; at <= out_n; at++)
      if (at == out_n || out[at] == '\r' || out[at] == '\n') wide = at - from > wide ? at - from : wide, from = at + 1;
    CHECK(wide <= 79, "%s: it was told so in a line %d wide, and its screen is 80 and may not wrap", cannot[i], (int)wide);
  }

  // a program that ran here before can leave the terminal set not to wait. a read with no key waiting then
  // answers at once with nothing, which is not the end of the terminal, and a write can be told to come back
  nowait = true;
  start("xterm", "en_US.UTF-8", 2, 0);
  nowait = false;
  CHECK(shows("enter", 0, SOON), "no-wait terminal: no title");
  pump(300);
  type("\r");
  CHECK(shows("the hut", 0, SOON), "no-wait terminal: no key waiting was taken for the end of the terminal");
  type(":q\r");
  CHECK(gone() == 0 && left_clean(), "no-wait terminal: :q did not leave cleanly");

  // nowhere to keep a save, not even a home: the game says so, as it does when a write fails, and plays on
  homeless = true;
  start("xterm", "C", 2, 0);
  homeless = false;
  CHECK(shows("enter", 0, SOON), "no home: no title");
  type("\r");
  CHECK(shows("the hut", 0, SOON), "no home: enter did not start");
  mark = out_n;
  type("\x0c"); // drawn whole: only the cells that changed are sent, and words in pieces cannot be looked for
  CHECK(shows("no save this run", mark, SOON), "no home: the game did not say it cannot save");
  type(":q\r");
  CHECK(gone() == 0 && left_clean(), "no home: :q did not leave cleanly");

  // two games on one save: the one that finds the other has saved since does not save over it, and says so
  char save[96], held[64] = "";
  snprintf(save, sizeof save, "%s/viquest/save", state);
  unlink(save);
  start("xterm", "C", 2, 0);
  CHECK(shows("enter", 0, SOON), "two games: no title");
  type("\r");
  CHECK(shows("the hut", 0, SOON), "two games: enter did not start");
  for (long end = now_ms() + SOON; now_ms() < end && access(save, F_OK);) pump(20);
  static const char other[] = "the save of another game\n";
  FILE *f = fopen(save, "w");
  CHECK(f && fputs(other, f) >= 0 && !fclose(f), "two games: the save could not be written over from outside");
  type("kklll"); // the chest: something new to save
  type("\r");
  mark = out_n;
  type("\x0c");
  CHECK(shows("another viquest has saved", mark, SOON), "two games: the game did not say another has saved since");
  type(":q\r");
  CHECK(gone() == 0 && left_clean(), "two games: :q did not leave cleanly");
  f = fopen(save, "r");
  CHECK(f && fgets(held, sizeof held, f) && !strcmp(held, other), "two games: the other game's save was written over");
  if (f) fclose(f);
  unlink(save);

  // a write that fails is said once and tried again: a disk that was full for a minute does not cost the sitting.
  // (who runs the tests as root writes where no one else can: nothing to see then)
  if (geteuid()) {
    char dir[96], kept[512] = "";
    snprintf(dir, sizeof dir, "%s/viquest", state);
    start("xterm", "C", 2, 0);
    CHECK(shows("enter", 0, SOON), "bad disk: no title");
    type("\r");
    CHECK(shows("the hut", 0, SOON), "bad disk: enter did not start");
    for (long end = now_ms() + SOON; now_ms() < end && access(save, F_OK);) pump(20);
    chmod(dir, 0500); // nothing new can be written beside the save
    type("kklll"); // the chest: something new to save
    type("\r");
    mark = out_n;
    type("\x0c");
    CHECK(shows("save failed", mark, SOON), "bad disk: a save that could not be written went unsaid");
    chmod(dir, 0700);
    type("www"); // the rat field: something new again
    mark = out_n;
    type("\x0c");
    CHECK(shows("the rat field", mark, SOON) && shows("written again", mark, SOON), "bad disk: the disk came back and the game did not save again, or did not say so");
    type(":q\r");
    CHECK(gone() == 0 && left_clean(), "bad disk: :q did not leave cleanly");
    f = fopen(save, "r");
    size_t got = f ? fread(kept, 1, sizeof kept - 1, f) : 0;
    kept[got] = 0;
    CHECK(strstr(kept, "item boots") && strstr(kept, "at field"), "bad disk: the save does not hold what was done while the disk was bad: %s", kept);
    if (f) fclose(f);
    unlink(save);
    // and a disk still bad at the door: said once more, after the picture is gone, where it stays to be read
    start("xterm", "C", 2, 0);
    CHECK(shows("enter", 0, SOON), "bad disk at the door: no title");
    type("\r");
    CHECK(shows("the hut", 0, SOON), "bad disk at the door: enter did not start");
    for (long end = now_ms() + SOON; now_ms() < end && access(save, F_OK);) pump(20);
    chmod(dir, 0500);
    type("kklll");
    type("\r");
    type(":q\r");
    CHECK(gone() == 0, "bad disk at the door: :q did not leave");
    long wipe = find("\x1b[?1049l", 8, 0), word = find("could not be written", 20, 0);
    CHECK(wipe >= 0 && word > wipe, "bad disk at the door: leaving with a save that never held went unsaid, or was said on the screen that is wiped");
    chmod(dir, 0700);
    unlink(save);
  }

  // the light where there is no colour. it is reverse, and so is a foe: a foe in the light keeps its reverse
  // and is underlined as far as the light reaches. the hero on it is, as on any foe, that letter plain and
  // underlined with the cursor put away. a save of the test's own hands the hero the lantern, in the hut
  char dir[96];
  snprintf(dir, sizeof dir, "%s/viquest", state);
  mkdir(dir, 0700);
  CHECK(plant(save, "viquest save 2\nhearts 3\ndeaths 0\nitem hands\nitem knife\nitem lantern\nat hut 0\n"), "the light: no save could be planted");
  start("vt320", "C", 3, 0);
  CHECK(shows("enter", 0, SOON), "the light: no title");
  type("\r");
  CHECK(shows("the hut", 0, SOON), "the light: enter did not go on from the planted save");
  type("llllllllllll"); // twelve steps east of the start: beside the hay
  mark = out_n;
  type("v");
  CHECK(shows(" VISUAL ", mark, SOON), "the light: v lit nothing, so the planted save did not hand over the lantern");
  // in the light the hero is the one cell not lit, on bare ground too: a steady block cursor there would be a
  // reverse @ in a reverse bar, and going off and on with every step from ground to word tells nothing
  CHECK(shows("\x1b[?25l", mark, SOON), "the light: on lit bare ground the cursor was not put away");
  mark = out_n;
  type("l");
  CHECK(shows("\x1b[0;1;4mh", mark, SOON), "the light: on the lit h of the hay the hero is not that letter plain and underlined");
  CHECK(find("\x1b[?25h", 6, mark) < 0, "the light: the cursor came back on the lit h of the hay");
  CHECK(shows("\x1b[0;7m~", mark, SOON), "the light: the ground the hero lit and left is not in reverse");
  mark = out_n;
  type("l");
  CHECK(shows("\x1b[0;1;4;7mh", mark, SOON) && shows("\x1b[0;1;4ma", mark, SOON), "the light: the lit h is not in reverse and underlined, or the hero on the a not plain and underlined");
  CHECK(find("\x1b[?25h", 6, mark) < 0, "the light: the cursor came back while the hero stood on the lit hay");
  mark = out_n;
  type("\x1b");
  CHECK(shows("\x1b[0;1;7mh", mark, SOON) && shows("\x1b[0m~", mark, SOON), "the light: put out, the h is not a foe's plain reverse again, or the ground not plain");
  mark = out_n;
  type("V");
  CHECK(shows("\x1b[0;1;4;7mh", mark, SOON) && shows("\x1b[0;1;4;7my", mark, SOON), "the light: under V the hay either side of the hero is not in reverse and underlined");
  CHECK(find("\x1b[?25h", 6, mark) < 0, "the light: the cursor came back under V, with the hero on the hay");
  type("\x1b");
  mark = out_n;
  type("hh"); // off the hay, the light out: bare ground again
  CHECK(shows("\x1b[0;1m@", mark, SOON) && shows("\x1b[?25h", mark, SOON), "the light: out of it and off the hay, the hero is not the cursor on a plain @ again");
  type(":q\r");
  CHECK(gone() == 0 && left_clean(), "the light: :q did not leave cleanly");
  unlink(save);

  // a terminal too small is told so, and one that grows is drawn at once, with no key typed
  start("xterm", "C", 2, 0);
  CHECK(shows("enter", 0, SOON), "resize: no title");
  struct winsize small = {15, 50, 0, 0}, big = {30, 90, 0, 0};
  mark = out_n;
  ioctl(fd, TIOCSWINSZ, &small);
  CHECK(shows("needs 60x20", mark, SOON), "resize: a terminal that shrank too far was not told what the game needs");
  // narrower than the note's lines, each goes on in a row of its own, broken between two words: none is cut in two
  // and none is written over. and with fewer rows than lines, only the rows there are get written
  struct winsize thin = {6, 20, 0, 0}, flat = {2, 50, 0, 0};
  mark = out_n;
  ioctl(fd, TIOCSWINSZ, &thin);
  CHECK(shows("\x1b[1;1Hneeds 60x20, this is\x1b[2;1H20x6\x1b[3;1Hmake it bigger\x1b[4;1Hkeys do nothing. q\x1b[5;1Hquits", mark, SOON), "resize: on a screen twenty wide the note is not broken between its words");
  mark = out_n;
  ioctl(fd, TIOCSWINSZ, &flat);
  CHECK(shows("\x1b[2;1Hmake it bigger", mark, SOON) && find("\x1b[3;1H", 6, mark) < 0, "resize: on a screen two rows tall the note writes below the last row, or not at all");
  mark = out_n;
  ioctl(fd, TIOCSWINSZ, &big);
  CHECK(shows("enter", mark, SOON), "resize: the title was not drawn again when the terminal grew");
  type("q");
  CHECK(gone() == 0, "resize: q did not quit");

  // and no key is played on a screen too small to show what it did: a phone's keyboard sliding up mid-fight
  // would walk the hero blind. q is the one way out
  start("xterm", "C", 2, 0);
  CHECK(shows("enter", 0, SOON), "blind: no title");
  type("\r");
  mark = out_n;
  ioctl(fd, TIOCSWINSZ, &small);
  CHECK(shows("\x1b[2;1Hmake it bigger\x1b[3;1Hkeys do nothing. q quits", mark, SOON), "blind: a screen too small does not say, a short line each, to make it bigger and that q quits");
  type("K"); // the room's hint, were it played
  mark = out_n;
  ioctl(fd, TIOCSWINSZ, &big);
  CHECK(shows("the hut", mark, SOON), "blind: the room was not drawn again when the terminal grew");
  CHECK(!shows("k twice", mark, 400), "blind: a key typed on a screen too small was played");
  type("K");
  mark = out_n;
  type("\x0c"); // drawn whole again: a frame sends only what changed, and half the hint's cells did not
  CHECK(shows("k twice", mark, SOON), "blind: a key typed once the screen fits was not played");
  ioctl(fd, TIOCSWINSZ, &small);
  pump(150);
  type("q");
  CHECK(gone() == 0 && left_clean(), "blind: q on a screen too small did not leave cleanly");

  // killed from outside, by any of the signals that ask: the terminal is handed back as it was found
  static const int asks[] = {SIGHUP, SIGTERM, SIGINT, SIGQUIT, SIGPIPE, SIGALRM, SIGUSR1, SIGUSR2, SIGXCPU, SIGXFSZ, SIGVTALRM, SIGPROF};
  for (unsigned i = 0; i < sizeof asks / sizeof *asks; i++) {
    void (*mine)(int) = signal(asks[i], SIG_DFL); // whatever ran the tests may take no notice of one (git, of a broken pipe): the game is started as a shell starts it
    start("xterm", "C", 2, 0);
    signal(asks[i], mine);
    CHECK(shows("enter", 0, SOON), "signal %d: no title", asks[i]);
    kill(pid, asks[i]);
    CHECK(gone() == 0 && left_clean(), "signal %d: the game did not put the terminal back and go", asks[i]);
  }
  // but one that whoever started the game said to take no notice of is still not noticed: nohup's hangup, say
  signal(SIGUSR1, SIG_IGN);
  start("xterm", "C", 2, 0);
  signal(SIGUSR1, SIG_DFL);
  CHECK(shows("enter", 0, SOON), "signal: no title");
  kill(pid, SIGUSR1);
  type("\r");
  CHECK(shows("the hut", 0, SOON), "signal: one it was started not to notice ended the game");
  type(":q\r");
  CHECK(gone() == 0 && left_clean(), "signal: after one it was started not to notice, :q did not leave cleanly");

  // stopped from outside and set going again, by a stop no program can see coming. the screen may have been written
  // on meanwhile and the line set back: both are taken again, and the picture is drawn whole
  struct termios line;
  signal(SIGTSTP, SIG_DFL); // as a shell with job control starts it, whatever started the tests
  start("xterm", "C", 2, 0);
  CHECK(shows("enter", 0, SOON), "stop: no title");
  kill(pid, SIGSTOP);
  pump(150);
  mark = out_n;
  kill(pid, SIGCONT);
  CHECK(shows("\x1b[?1049h", mark, SOON) && shows("enter", mark, SOON), "stop: set going again, the game did not take the screen and draw it whole");
  tcgetattr(fd, &line);
  CHECK(!(line.c_lflag & (ECHO | ICANON)), "stop: set going again, the line is not the game's");
  // asked to stop: no key asks here, a kill can. the terminal is given back first, as it was found. this game
  // leads a group with no shell over it, and such a group may not stop: it goes straight on, and takes it again
  mark = out_n;
  kill(pid, SIGTSTP);
  CHECK(shows("\x1b[?25h\x1b[?1049l", mark, SOON), "stop: asked to stop, the game did not give the terminal back first");
  long given = find("\x1b[?1049l", 8, mark);
  CHECK(given >= 0 && shows("\x1b[?1049h", (size_t)given, SOON) && shows("enter", (size_t)given, SOON), "stop: with no leave to stop, the game did not take the terminal again");
  pump(150);
  tcgetattr(fd, &line);
  CHECK(!(line.c_lflag & (ECHO | ICANON)), "stop: with no leave to stop, the line is not the game's again");
  type("\r");
  CHECK(shows("the hut", mark, SOON), "stop: no key is played after it");
  kill(pid, SIGTERM);
  CHECK(gone() == 0 && left_clean(), "stop: killed after it, the game did not put the terminal back and go");
  // whoever started it may have said that nothing under it stops (a shell with no job control): then a stop is
  // still nothing at all, as it was. the game does not take that word back
  signal(SIGTSTP, SIG_IGN);
  start("xterm", "C", 2, 0);
  signal(SIGTSTP, SIG_DFL);
  CHECK(shows("enter", 0, SOON), "stop: no title");
  mark = out_n;
  kill(pid, SIGTSTP);
  CHECK(!shows("\x1b[?1049l", mark, 600), "stop: told that nothing stops, the game gave the terminal back all the same");
  type("q");
  CHECK(gone() == 0 && left_clean(), "stop: told that nothing stops, q did not leave cleanly after one");

  // the line's own settings: seven bits and a parity stay (the stripping and the checking of them are the
  // line's), ^S is switched off on a pty and back on at the end, and nothing is left changed
  struct termios during, after;
  start("xterm", "C", 2, ISTRIP | INPCK | IXON);
  CHECK(shows("enter", 0, SOON), "line: no title");
  tcgetattr(fd, &during);
  CHECK((during.c_iflag & (ISTRIP | INPCK)) == (ISTRIP | INPCK), "line: the game changed how the line strips and checks its bits");
  CHECK(during.c_cflag == before.c_cflag, "line: the game changed the size or the parity of a character");
  CHECK(!(during.c_iflag & IXON) && !(during.c_lflag & (ICANON | ECHO | ISIG)), "line: not raw, or ^S can still freeze a pty");
  type("q");
  // the pty must still be open to be asked: wait for the game alone, then look
  int status = 0;
  for (long end = now_ms() + SOON; now_ms() < end && waitpid(pid, &status, WNOHANG) != pid;) pump(20);
  tcgetattr(fd, &after);
  CHECK(after.c_iflag == before.c_iflag && after.c_oflag == before.c_oflag && after.c_lflag == before.c_lflag && after.c_cflag == before.c_cflag, "line: the terminal was not put back how it was");
  close(fd);

  storm("xterm", 2, 1, 12000);  // colour, utf-8
  storm("vt320", 3, 2, 12000);  // no colour, the line drawing set
  storm("xterm-mono", 3, 3, 12000); // no colour, plain ascii

  unlink(save);
  snprintf(save, sizeof save, "%s/viquest/save.tmp", state);
  unlink(save);
  snprintf(save, sizeof save, "%s/viquest", state);
  rmdir(save);
  rmdir(state);
  printf("pty: %d checks, %d failed\n", checks, failed);
  return failed != 0;
}
