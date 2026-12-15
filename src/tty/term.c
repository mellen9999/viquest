// the terminal: raw mode, key decoding, and a promise to always put it back how it was.
#include "term.h"
#include "cell.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

static struct termios saved;
static volatile sig_atomic_t raw, resized;
static int pushed = -1, pushed2 = -1; // bytes read ahead and handed back

static void put(const char *s, size_t n) {
  while (n) {
    ssize_t w = write(STDOUT_FILENO, s, n);
    if (w <= 0) return;
    s += w;
    n -= (size_t)w;
  }
}

void term_restore(void) {
  if (!raw) return;
  raw = 0;
  static const char leave[] = "\x1b[0m\x1b[?25h\x1b[?1049l";
  put(leave, sizeof leave - 1);
  tcsetattr(STDIN_FILENO, TCSAFLUSH, &saved);
}

// a crash still leaves a usable terminal, then dies the way it was going to
static void on_fatal(int sig) {
  term_restore();
  signal(sig, SIG_DFL);
  raise(sig);
}

// hangup or kill: nothing is half written, so put the terminal back and go
static void on_gone(int sig) {
  (void)sig;
  term_restore();
  _exit(0);
}

static void on_winch(int sig) {
  (void)sig;
  resized = 1;
}

bool term_init(void) {
  if (tcgetattr(STDIN_FILENO, &saved)) return false;
  struct termios t = saved;
  t.c_iflag &= ~(tcflag_t)(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
  t.c_oflag &= ~(tcflag_t)OPOST;
  t.c_cflag |= CS8;
  t.c_lflag &= ~(tcflag_t)(ECHO | ICANON | IEXTEN | ISIG);
  t.c_cc[VMIN] = 1;
  t.c_cc[VTIME] = 0;
  if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &t)) return false;
  raw = 1;
  atexit(term_restore);

  struct sigaction sa = {0};
  sa.sa_handler = on_winch; // no SA_RESTART: a resize must wake the read
  sigaction(SIGWINCH, &sa, NULL);
  sa.sa_handler = on_gone;
  sigaction(SIGHUP, &sa, NULL);
  sigaction(SIGTERM, &sa, NULL);
  sa.sa_handler = on_fatal;
  static const int fatal[] = {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL};
  for (unsigned i = 0; i < sizeof fatal / sizeof *fatal; i++) sigaction(fatal[i], &sa, NULL);

  static const char enter[] = "\x1b[?1049h\x1b[?25l\x1b[2J";
  put(enter, sizeof enter - 1);
  return true;
}

void term_size(int *w, int *h) {
  struct winsize ws;
  bool ok = !ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) && ws.ws_col && ws.ws_row;
  *w = ok ? ws.ws_col : 80;
  *h = ok ? ws.ws_row : 24;
}

// one byte, or -1 when nothing comes within ms (ms < 0 waits forever)
static int byte(int ms) {
  if (pushed >= 0) {
    int c = pushed;
    pushed = pushed2;
    pushed2 = -1;
    return c;
  }
  if (ms >= 0) {
    struct pollfd p = {STDIN_FILENO, POLLIN, 0};
    if (poll(&p, 1, ms) <= 0) return -1;
  }
  unsigned char c;
  ssize_t n = read(STDIN_FILENO, &c, 1);
  if (n == 1) return c;
  return n < 0 && errno == EINTR ? -1 : -2; // -2: the terminal is gone
}

int term_key(void) {
  for (;;) {
    if (resized) {
      resized = 0;
      return T_RESIZE;
    }
    int c = byte(-1);
    if (c == -2) return T_EOF;
    if (c < 0) continue;
    if (c == 0x1b) {
      int d = byte(40); // a lone escape, or the start of an arrow key?
      if (d < 0) return K_ESC;
      if (d != '[' && d != 'O') {
        pushed = d;
        return K_ESC;
      }
      if (d == 'O') { // esc then O is also what a writer types. only the few keys a terminal sends this way count
        int e = byte(40);
        if (e > 0 && strchr("ABCDHFPQRS", e)) return K_OTHER;
        pushed = 'O';
        pushed2 = e > 0 ? e : -1;
        return K_ESC;
      }
      while ((d = byte(40)) >= 0 && (d < 0x40 || d > 0x7e)) {}
      return K_OTHER;
    }
    if (c == '\r' || c == '\n') return K_ENTER;
    if (c == 8 || c == 127) return K_BS;
    if (c == 3) return K_CTRL_C;
    if (c == 12) return T_REDRAW;
    // every control key the game has (cell.h). one left out here is a key that does nothing: tools/lint.sh checks the two agree
    if (c == K_CTRL_A || c == K_CTRL_D || c == K_TAB || c == K_CTRL_O || c == K_CTRL_R || c == K_CTRL_T || c == K_CTRL_U || c == K_CTRL_V || c == K_CTRL_W || c == K_CTRL_X) return c;
    if (c >= 32 && c < 127) return c;
    if (c >= 0xc0) { // a utf-8 character: not a vi key here, swallow all of it
      while ((c = byte(0)) >= 0x80 && c < 0xc0) {}
      if (c >= 0) pushed = c;
    }
  }
}
