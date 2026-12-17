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

static struct termios saved, mine; // the line as it was found, and as the game sets it
static volatile sig_atomic_t raw, resized;
// bytes read and handed back, the next one to read first: the rest of a key that was no arrow after all, and
// what was typed while the terminal was being asked a question
static unsigned char ahead[64];
static int ahead_n;

static void unread(int c) { // read next
  if (c < 0 || ahead_n >= (int)sizeof ahead) return;
  memmove(ahead + 1, ahead, (size_t)ahead_n++);
  ahead[0] = (unsigned char)c;
}

static void later(int c) { // read after what already waits
  if (ahead_n < (int)sizeof ahead) ahead[ahead_n++] = (unsigned char)c;
}

// all of it, whatever the line does meanwhile: a signal can cut a write short, and a program that ran here
// before may have left the terminal set not to wait. only a terminal that is gone ends it early
void term_write(const char *s, size_t n) {
  while (n) {
    ssize_t w = write(STDOUT_FILENO, s, n);
    if (w > 0) {
      s += w;
      n -= (size_t)w;
    } else if (w < 0 && errno == EAGAIN) {
      struct pollfd p = {STDOUT_FILENO, POLLOUT, 0};
      poll(&p, 1, -1);
    } else if (w == 0 || errno != EINTR) {
      return;
    }
  }
}

static volatile sig_atomic_t lines; // the vt100's line drawing set is drawn with

void term_lines(void) { lines = 1; }

// the picture is wiped before the screen is handed back: a terminal with no second screen (a vt320, a wyse)
// would keep it under the prompt
void term_restore(void) {
  if (!raw) return;
  raw = 0;
  static const char leave[] = "\x1b(B\x1b[0m\x1b[H\x1b[2J\x1b[?25h\x1b[?1049l";
  size_t skip = lines ? 0 : 3; // killed mid-frame, the line drawing set may be where the letters go: they are put back
  term_write(leave + skip, sizeof leave - 1 - skip);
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

static const char enter[] = "\x1b[?1049h\x1b[?25l\x1b[2J";

// the line and the second screen are the game's again, and the next frame is drawn whole. from a signal, so what
// it broke in on finds errno as it left it. a game set going in the background is stopped at the first of these
// for writing to a terminal that is not its own, and goes on from there when it is brought forward
static void take(void) {
  int err = errno;
  while (tcsetattr(STDIN_FILENO, TCSAFLUSH, &mine) && errno == EINTR) {}
  raw = 1;
  term_write(enter, sizeof enter - 1);
  resized = 1;
  errno = err;
}

// asked to stop, from outside: no key here asks, a kill -TSTP can. whoever has the terminal meanwhile has it as it
// was found. then the game stops, there in the raise, and goes on from there when it is set going. a group with
// no shell over it may not stop at all (posix drops the stop): that one goes straight on
static void on_stop(int sig) {
  int err = errno;
  term_restore();
  struct sigaction sa = {0};
  sa.sa_handler = SIG_DFL;
  sigaction(sig, &sa, NULL);
  sigset_t it;
  sigemptyset(&it);
  sigaddset(&it, sig);
  sigprocmask(SIG_UNBLOCK, &it, NULL);
  raise(sig);
  sa.sa_handler = on_stop;
  sigaction(sig, &sa, NULL);
  take();
  errno = err;
}

// set going again after a stop that cannot be seen coming (SIGSTOP): the line may have been set back meanwhile
// and the screen written on. not after the terminal was given back: then it is on_stop's to take, or nobody's
static void on_cont(int sig) {
  (void)sig;
  if (raw) take();
}

// a line with modem wires is a real serial line, and the terminal at its far end says wait (xoff) when it
// cannot keep up. a pty and a console have no wires, and nothing at their far end to overrun
static bool wired(void) {
#ifdef TIOCMGET
  int wires;
  return !ioctl(STDIN_FILENO, TIOCMGET, &wires);
#else
  return false;
#endif
}

bool term_init(void) {
  if (tcgetattr(STDIN_FILENO, &saved)) return false;
  struct termios t = saved;
  // only what the game needs: every key at once, unechoed, none of them a signal. how big a character is, its
  // parity and the speed belong to the line, and a line set to seven bits and a parity must stay that way
  t.c_iflag &= ~(tcflag_t)(BRKINT | ICRNL);
  if (!wired()) t.c_iflag &= ~(tcflag_t)IXON; // ^S here would only freeze the picture. on a wire it is the terminal's own
  t.c_oflag &= ~(tcflag_t)OPOST;
  t.c_lflag &= ~(tcflag_t)(ECHO | ICANON | IEXTEN | ISIG);
  t.c_cc[VMIN] = 1;
  t.c_cc[VTIME] = 0;
  mine = t;
  if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &mine)) return false;
  raw = 1;
  atexit(term_restore);

  struct sigaction sa = {0};
  sa.sa_handler = on_winch; // no SA_RESTART: a resize must wake the read
  sigaction(SIGWINCH, &sa, NULL);
  // neither restarts a read: the frame drawn whole is the main loop's to draw. and where whoever started the
  // game said nothing under it stops (a shell with no job control), a stop stays nothing
  struct sigaction was;
  sa.sa_handler = on_stop;
  if (!sigaction(SIGTSTP, NULL, &was) && was.sa_handler != SIG_IGN) sigaction(SIGTSTP, &sa, NULL);
  sa.sa_handler = on_cont;
  sigaction(SIGCONT, &sa, NULL);
  sigaddset(&sa.sa_mask, SIGTSTP); // not stopped half way out: set going again, it would take the terminal and then go
  sa.sa_handler = on_gone;
  // every signal that ends a program left to itself. no key sends one here, but a kill can, or a limit on the
  // machine's time, and the terminal is not left taken for any of them
  static const int gone[] = {SIGHUP, SIGTERM, SIGINT, SIGQUIT, SIGPIPE, SIGALRM, SIGUSR1, SIGUSR2, SIGXCPU, SIGXFSZ, SIGVTALRM, SIGPROF};
  for (unsigned i = 0; i < sizeof gone / sizeof *gone; i++) // one that is someone's already, a profiler's or nohup's, stays theirs
    if (!sigaction(gone[i], NULL, &was) && was.sa_handler == SIG_DFL) sigaction(gone[i], &sa, NULL);
  sa.sa_handler = on_fatal;
  static const int fatal[] = {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL};
  for (unsigned i = 0; i < sizeof fatal / sizeof *fatal; i++) sigaction(fatal[i], &sa, NULL);

  term_write(enter, sizeof enter - 1);
  return true;
}

void term_size(int *w, int *h) {
  struct winsize ws;
  bool ok = !ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) && ws.ws_col && ws.ws_row;
  *w = ok ? ws.ws_col : 80;
  *h = ok ? ws.ws_row : 24;
}

// one byte off the terminal, or -1 when nothing comes within ms (ms < 0 waits forever)
static int fresh(int ms) {
  // the wait is poll's, never read's: a terminal left set not to wait answers a read at once with nothing,
  // and that is no key and no end either
  struct pollfd p = {STDIN_FILENO, POLLIN, 0};
  int ready = poll(&p, 1, ms);
  if (!ready || (ready < 0 && (ms >= 0 || errno == EINTR))) return -1;
  unsigned char c;
  ssize_t n = read(STDIN_FILENO, &c, 1);
  if (n == 1) return c;
  return n < 0 && (errno == EINTR || errno == EAGAIN) ? -1 : -2; // -2: the terminal is gone
}

// the next byte: one handed back, else a fresh one
static int byte(int ms) {
  if (!ahead_n) return fresh(ms);
  int c = ahead[0];
  memmove(ahead, ahead + 1, (size_t)--ahead_n);
  return c;
}

// b[0..n) ends in R. if its tail is a cursor report (esc [ ROW ; COL R, or the one-byte csi a terminal set to
// 8-bit controls sends), the column, and where the report begins. -1: that R was something else
static int report(const unsigned char *b, int n, int *from) {
  int i = n - 2, col = 0, mul = 1, cols = 0, rows = 0;
  for (; i >= 0 && b[i] >= '0' && b[i] <= '9' && cols < 5; i--, cols++, mul *= 10) col += (b[i] - '0') * mul;
  if (!cols || i < 0 || b[i] != ';') return -1;
  for (i--; i >= 0 && b[i] >= '0' && b[i] <= '9'; i--) rows++;
  if (!rows || i < 0) return -1;
  if (b[i] == 0x9b) return *from = i, col;
  if (b[i] == '[' && i > 0 && b[i - 1] == 0x1b) return *from = i - 1, col;
  return -1;
}

// does this terminal read utf-8? no name can say: the encoding belongs to the terminal, not to the system it
// hangs off. so ask it. one character goes out that is two bytes in utf-8 and two printable ones in latin-1,
// then the question where the cursor is: column 2 and it read one character, further and it drew the bytes.
// U+00B7 and no box glyph: the tail bytes of every three-byte character are C1 controls to an eight-bit terminal.
// 1 yes, 0 no, -1 it did not say (a slow link, no cursor report), and the caller's guess stands.
// what was typed meanwhile is kept
int term_utf8(void) {
  static const char ask[] = "\r\xc2\xb7\x1b[6n";
  term_write(ask, sizeof ask - 1);
  unsigned char got[48];
  int n = 0, col = -1, from = 0;
  while (col < 0 && n < (int)sizeof got) {
    int c = fresh(300);
    if (c < 0) break;
    got[n++] = (unsigned char)c;
    if (c == 'R') col = report(got, n, &from);
  }
  for (int i = 0; i < (col < 0 ? n : from); i++) later(got[i]);
  return col < 0 ? -1 : col == 2;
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
    // an arrow or a function key begins esc [ or esc O. a terminal set to 8-bit controls sends one byte for each
    int lead = c == 0x9b ? '[' : c == 0x8f ? 'O' : 0;
    if (c == 0x1b) {
      int d = byte(40); // a lone escape, or the start of an arrow key?
      if (d < 0) return K_ESC;
      if (d != '[' && d != 'O') {
        unread(d);
        return K_ESC;
      }
      lead = d;
    }
    // esc then O is also what a writer types. only the keys a terminal sends this way unasked count: the arrows, home,
    // end and the keypad's middle key when a program before left the cursor keys set so, f1 to f4, and rxvt's arrows
    // with ctrl held. the one byte is no writer's: whatever follows it is the key's
    if (lead == 'O') {
      int e = byte(40);
      if (e > 0 && (c != 0x1b || strchr("ABCDEFHPQRSabcd", e))) return strchr("ABCDabcd", e) ? K_ARROW : K_OTHER;
      unread(e);
      if (c != 0x1b) continue;
      unread('O');
      return K_ESC;
    }
    if (lead == '[') {
      int d = byte(40);
      bool said = d >= '<' && d <= '?'; // one of < = > ? first: the terminal on its own kind or its modes. no key is sent so
      if (d == '[') d = '~', byte(40); // the linux console's f1 to f5: a second [ and one letter, and the letter is no key
      while (d >= 0 && (d < 0x40 || d > 0x7e)) d = byte(40);
      if (d == 'R' || said) continue; // that, or a cursor report that came late: an answer, not a key
      return d > 0 && strchr("ABCDabcd", d) ? K_ARROW : K_OTHER; // an arrow, whatever was held with it: the game has a word for those
    }
    if (c == '\r' || c == '\n') return K_ENTER;
    if (c == 8 || c == 127) return K_BS;
    if (c == 3) return K_CTRL_C;
    if (c == 12) return T_REDRAW;
    // every control key the game has (cell.h). one left out here is a key that does nothing: tools/lint.sh checks the two agree
    if (c == K_CTRL_A || c == K_CTRL_D || c == K_TAB || c == K_CTRL_O || c == K_CTRL_R || c == K_CTRL_T || c == K_CTRL_U || c == K_CTRL_V || c == K_CTRL_W || c == K_CTRL_X) return c;
    if (c >= 32 && c < 127) return c;
    if (c >= 0xc0) { // a utf-8 character: not a vi key here. its tail is swallowed too, and a slow line brings it late
      for (int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : 1; more > 0; more--) {
        int d = byte(40);
        if (d >= 0x80 && d < 0xc0) continue;
        unread(d);
        break;
      }
    }
  }
}
