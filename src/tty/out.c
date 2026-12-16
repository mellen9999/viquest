// picture out: only the cells that changed are sent, so a slow serial line or a phone link stays quick.
// colours are ansi 0-7, attributes are bold / underline / blink / reverse. nothing else is ever sent.
// every style begins with 0 and none is ever switched off alone: a vt100 has no code for that.
#include "term.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static bool ascii, colour = true, have;
static bool shown;          // the terminal's own cursor is on: where there is no colour, it is the hero
static int park_r, park_c;  // and where it was last left
static Screen prev;
static int prev_w, prev_h;
static char buf[1 << 15];
static size_t len;

void out_setup(bool want_ascii, bool want_colour) {
  ascii = want_ascii;
  colour = want_colour;
}

static void flush(void) {
  for (size_t off = 0; off < len;) {
    ssize_t w = write(STDOUT_FILENO, buf + off, len - off);
    if (w <= 0) break;
    off += (size_t)w;
  }
  len = 0;
}

static void emit(const char *s) {
  size_t n = strlen(s);
  if (len + n > sizeof buf) flush();
  memcpy(buf + len, s, n);
  len += n;
}

static void glyph(int ch) {
  char g[4] = {0};
  if (ch < 0x80) {
    g[0] = (char)(ch >= 32 && ch < 127 ? ch : '?');
  } else if (ascii) {
    g[0] = ch == G_H ? '-' : ch == G_V ? '|' : ch == G_HEART ? '*' : ch == G_DOT ? '.' : ch == G_ROOM ? '#' : '+';
  } else if (ch < 0x800) {
    g[0] = (char)(0xc0 | ch >> 6);
    g[1] = (char)(0x80 | (ch & 0x3f));
  } else {
    g[0] = (char)(0xe0 | ch >> 12);
    g[1] = (char)(0x80 | ((ch >> 6) & 0x3f));
    g[2] = (char)(0x80 | (ch & 0x3f));
  }
  emit(g);
}

// how a cell is drawn, as one number: two cells that agree need no new style between them.
// with no colour, what the colours said moves to the three marks a vt320 has (bold is a shade more phosphor
// there, and marks nothing). reverse: it hurts. the light is reverse too, so a lit foe turns plain and still
// stands out of it. underline: open, lit, true, or yours to take. and the hero is the terminal's own cursor,
// the one mark that is never anything else
static unsigned look(Px p) {
  unsigned a = p.attr & (A_BOLD | A_UNDER | A_REV | A_BLINK | A_DIM);
  if (colour) return a | (unsigned)(p.fg & 7) << 8 | (unsigned)(p.bg & 7) << 11;
  if (p.attr & A_HOT) a ^= A_REV;
  if (p.attr & A_ON) a |= A_UNDER;
  if (p.attr & A_YOU) a &= ~(unsigned)A_REV;
  return a;
}

static void style(unsigned k) {
  char s[40];
  int n = snprintf(s, sizeof s, "\x1b[0");
  if (k & A_BOLD) n += snprintf(s + n, sizeof s - (size_t)n, ";1");
  if (k & A_DIM) n += snprintf(s + n, sizeof s - (size_t)n, ";2");
  if (k & A_UNDER) n += snprintf(s + n, sizeof s - (size_t)n, ";4");
  if (k & A_BLINK) n += snprintf(s + n, sizeof s - (size_t)n, ";5");
  if (k & A_REV) n += snprintf(s + n, sizeof s - (size_t)n, ";7");
  if (colour) n += snprintf(s + n, sizeof s - (size_t)n, ";3%u;4%u", k >> 8 & 7, k >> 11 & 7);
  snprintf(s + n, sizeof s - (size_t)n, "m");
  emit(s);
}

void out_frame(const Screen *s, int w, int h, bool full) {
  char mv[48];
  if (w != prev_w || h != prev_h) full = true;
  prev_w = w;
  prev_h = h;
  if (full) { // the cursor is said again too: a terminal switched off and on has forgotten it, and ^L mends that
    emit("\x1b[0m\x1b[2J");
    emit(shown ? "\x1b[?25h" : "\x1b[?25l");
    have = false;
  }
  if (w < SCR_W || h < SCR_H) {
    snprintf(mv, sizeof mv, "\x1b[1;1Hneeds %dx%d, this is %dx%d", SCR_W, SCR_H, w, h);
    emit(mv);
    have = false;
    flush();
    return;
  }
  int oy = (h - SCR_H) / 2, ox = (w - SCR_W) / 2;
  unsigned last = ~0u; // no style sent yet
  bool drew = !have;
  int you_r = -1, you_c = -1;
  for (int r = 0; r < SCR_H; r++) {
    int at = -1; // column the terminal cursor sits on in this row
    for (int c = 0; c < SCR_W; c++) {
      Px p = s->px[r][c];
      if (p.attr & A_YOU) you_r = r, you_c = c;
      if (have && !memcmp(&p, &prev.px[r][c], sizeof p)) continue;
      if (at != c) {
        snprintf(mv, sizeof mv, "\x1b[%d;%dH", oy + r + 1, ox + c + 1);
        emit(mv);
      }
      if (look(p) != last) style(last = look(p));
      glyph(p.ch);
      at = c + 1;
      drew = true;
    }
  }
  if (drew) emit("\x1b[0m");
  if (!colour && you_r >= 0) { // back onto the hero after whatever was drawn, and on
    if (drew || !shown || you_r != park_r || you_c != park_c) {
      snprintf(mv, sizeof mv, "\x1b[%d;%dH", oy + you_r + 1, ox + you_c + 1);
      emit(mv);
    }
    if (!shown) emit("\x1b[?25h");
    shown = true;
    park_r = you_r, park_c = you_c;
  } else if (shown) { // a card or the title: no hero to stand on
    emit("\x1b[?25l");
    shown = false;
  }
  prev = *s;
  have = true;
  flush();
}
