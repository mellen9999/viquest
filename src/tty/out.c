// picture out: only the cells that changed are sent, so a slow serial line or a phone link stays quick.
// colours are ansi 0-7, attributes are bold / underline / blink / reverse. nothing else is ever sent.
#include "term.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static bool ascii, colour = true, have;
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

static void style(Px p) {
  char s[40];
  int n = snprintf(s, sizeof s, "\x1b[0");
  if (p.attr & A_BOLD) n += snprintf(s + n, sizeof s - (size_t)n, ";1");
  if (p.attr & A_DIM) n += snprintf(s + n, sizeof s - (size_t)n, ";2");
  if (p.attr & A_UNDER) n += snprintf(s + n, sizeof s - (size_t)n, ";4");
  if (p.attr & A_BLINK) n += snprintf(s + n, sizeof s - (size_t)n, ";5");
  if (p.attr & A_REV) n += snprintf(s + n, sizeof s - (size_t)n, ";7");
  if (colour) n += snprintf(s + n, sizeof s - (size_t)n, ";3%d;4%d", p.fg & 7, p.bg & 7);
  snprintf(s + n, sizeof s - (size_t)n, "m");
  emit(s);
}

void out_frame(const Screen *s, int w, int h, bool full) {
  char mv[48];
  if (w != prev_w || h != prev_h) full = true;
  prev_w = w;
  prev_h = h;
  if (full) {
    emit("\x1b[0m\x1b[2J");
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
  Px last = {0, 255, 255, 255}; // no style sent yet
  for (int r = 0; r < SCR_H; r++) {
    int at = -1; // column the terminal cursor sits on in this row
    for (int c = 0; c < SCR_W; c++) {
      Px p = s->px[r][c];
      if (have && !memcmp(&p, &prev.px[r][c], sizeof p)) continue;
      if (at != c) {
        snprintf(mv, sizeof mv, "\x1b[%d;%dH", oy + r + 1, ox + c + 1);
        emit(mv);
      }
      if (p.fg != last.fg || p.bg != last.bg || p.attr != last.attr) style(p);
      last = p;
      glyph(p.ch);
      at = c + 1;
    }
  }
  emit("\x1b[0m");
  prev = *s;
  have = true;
  flush();
}
