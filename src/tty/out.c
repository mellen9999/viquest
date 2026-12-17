// picture out: only the cells that changed are sent, so a slow serial line or a phone link stays quick.
// colours are ansi 0-7, attributes are bold / underline / blink / reverse. nothing else is ever sent.
// every style begins with 0 and none is ever switched off alone: a vt100 has no code for that.
#include "term.h"
#include <stdio.h>
#include <string.h>

static int glyphs = GLYPH_UTF8;
static bool colour = true, have;
static bool drawing;        // the vt100's line drawing set is where its letters go: only a glyph of that set may be sent
static bool shown;          // the terminal's own cursor is on: where there is no colour, it is the hero
static int park_r, park_c;  // and where it was last left
static Screen prev;
static int prev_w, prev_h;
static char buf[1 << 15];
static size_t len;

void out_setup(int want_glyphs, bool want_colour) {
  glyphs = want_glyphs;
  colour = want_colour;
}

static void flush(void) {
  term_write(buf, len);
  len = 0;
}

static void emit(const char *s) {
  size_t n = strlen(s);
  if (len + n > sizeof buf) flush();
  memcpy(buf + len, s, n);
  len += n;
}

// the letter that is this glyph in the vt100's line drawing set, 0 when the set has none (a heart, a room).
// its dot sits mid-cell: no full stop of the text can be taken for bare ground, which ascii's dot could be
static int line_of(int ch) {
  static const struct { int ch, as; } set[] = {{G_H, 'q'}, {G_V, 'x'}, {G_TL, 'l'}, {G_TR, 'k'}, {G_BL, 'm'}, {G_BR, 'j'},
                                               {G_LT, 't'}, {G_RT, 'u'}, {G_TT, 'w'}, {G_BT, 'v'}, {G_DOT, '~'}};
  for (unsigned i = 0; glyphs == GLYPH_LINES && i < sizeof set / sizeof *set; i++)
    if (set[i].ch == ch) return set[i].as;
  return 0;
}

// esc ( 0 puts the line drawing set where the letters are, esc ( B the letters back. a vt100 has both, and
// neither is a byte a serial line's handshake could take for its own
static void draw_with(bool lines) {
  if (lines != drawing) emit(lines ? "\x1b(0" : "\x1b(B");
  drawing = lines;
}

static void glyph(int ch) {
  char g[4] = {0};
  int line = line_of(ch);
  draw_with(line);
  if (line) {
    g[0] = (char)line;
  } else if (ch < 0x80) {
    g[0] = (char)(ch >= 32 && ch < 127 ? ch : '?');
  } else if (glyphs != GLYPH_UTF8) {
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
// there, and marks nothing). reverse: a foe, always. underline: open, lit, true, or yours to take.
// the light is reverse too, and a foe handed over in reverse already is in it: lit, so underlined as well.
// were the two reverses to undo each other, lighting a foe would put it out
static unsigned marks(unsigned attr) {
  unsigned a = attr & (A_BOLD | A_UNDER | A_REV | A_BLINK | A_DIM);
  if (attr & A_HOT) a |= a & A_REV ? A_UNDER : A_REV;
  if (attr & A_ON) a |= A_UNDER;
  return a;
}

// field by field: a cell has a byte of padding, and what is in it says nothing
static bool same(Px a, Px b) { return a.ch == b.ch && a.fg == b.fg && a.bg == b.bg && a.attr == b.attr; }

// the hero is the terminal's own cursor, and a block cursor is reverse itself: on a letter drawn in reverse
// one terminal turns it plain and another blots the letter out, and on a letter drawn plain it is a foe's
// look exactly. so on anything that is in reverse without the hero (a foe, all that is in the light, its bare
// ground too) the cursor is put away, and the hero is the one cell there not in reverse: on a letter that
// letter plain and underlined, on lit ground a plain @
static bool put_away(Px under) { return marks(under.attr) & A_REV; }

// under the cursor nothing is ever in reverse. on bare ground the @ says it. on a letter the underline is
// turned over, for a cursor that is only a line or a bar
static unsigned look(Px p, Px under) {
  if (colour) return (unsigned)(p.attr & (A_BOLD | A_UNDER | A_REV | A_BLINK | A_DIM)) | (unsigned)(p.fg & 7) << 8 | (unsigned)(p.bg & 7) << 11;
  if (!(p.attr & A_YOU)) return marks(p.attr);
  if (p.ch != under.ch) return A_BOLD;
  unsigned was = marks(under.attr);
  return A_BOLD | (was & A_REV || !(was & A_UNDER) ? A_UNDER : 0);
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

// the note for a screen too small: three short lines, each begun on a row of its own. where the screen is narrower
// than a line, the line goes on in the next row, broken between two words. the terminal's own wrap would cut a word
// in two, and the row placed after it would write over what was carried down. rows the screen has no room for are
// not sent, and under them nothing scrolls
static void too_small(int w, int h) {
  char note[80], part[40];
  snprintf(note, sizeof note, "needs %dx%d, this is %dx%d\nmake it bigger\nkeys do nothing. q quits", SCR_W, SCR_H, w, h);
  int row = 0, col = 0;
  bool begin = true;
  for (const char *p = note; *p; p += *p != 0) {
    int n = (int)strcspn(p, " \n");
    if (begin || col + 1 + n > w) {
      if (++row > h) break;
      snprintf(part, sizeof part, "\x1b[%d;1H", row);
      emit(part);
      col = 0;
    } else {
      emit(" ");
      col++;
    }
    snprintf(part, sizeof part, "%.*s", n, p);
    emit(part);
    col += n;
    p += n;
    begin = *p == '\n';
  }
}

void out_frame(const Screen *s, int w, int h, bool full) {
  char mv[32];
  if (w != prev_w || h != prev_h) full = true;
  prev_w = w;
  prev_h = h;
  if (full) { // the cursor is said again too: a terminal switched off and on has forgotten it, and ^L mends that
    emit("\x1b[0m\x1b[2J");
    emit(shown ? "\x1b[?25h" : "\x1b[?25l");
    have = false;
  }
  if (w < SCR_W || h < SCR_H) {
    too_small(w, h);
    have = false;
    flush();
    return;
  }
  int oy = (h - SCR_H) / 2, ox = (w - SCR_W) / 2;
  unsigned last = ~0u; // no style sent yet
  bool drew = !have;
  int you_r = -1, you_c = -1; // where the cursor goes to be the hero, if anywhere
  for (int r = 0; r < SCR_H; r++) {
    int at = -1; // column the terminal cursor sits on in this row
    for (int c = 0; c < SCR_W; c++) {
      Px p = s->px[r][c];
      if ((p.attr & A_YOU) && !put_away(s->under)) you_r = r, you_c = c;
      // the hero's cell is drawn from what is under it too, and that can change while the hero does not
      if (have && same(p, prev.px[r][c]) && (!(p.attr & A_YOU) || same(s->under, prev.under))) continue;
      if (at != c) {
        snprintf(mv, sizeof mv, "\x1b[%d;%dH", oy + r + 1, ox + c + 1);
        emit(mv);
      }
      draw_with(line_of(p.ch)); // before the style: a letter follows its style with nothing between
      if (look(p, s->under) != last) style(last = look(p, s->under));
      glyph(p.ch);
      at = c + 1;
      drew = true;
    }
  }
  draw_with(false); // between frames the terminal is as any program expects it
  if (drew) emit("\x1b[0m");
  if (!colour && you_r >= 0) { // back onto the hero after whatever was drawn, and on
    if (drew || !shown || you_r != park_r || you_c != park_c) {
      snprintf(mv, sizeof mv, "\x1b[%d;%dH", oy + you_r + 1, ox + you_c + 1);
      emit(mv);
    }
    if (!shown) emit("\x1b[?25h");
    shown = true;
    park_r = you_r, park_c = you_c;
  } else if (shown) { // a card or the title: no hero to stand on. or a letter the cursor would spoil
    emit("\x1b[?25l");
    shown = false;
  }
  prev = *s;
  have = true;
  flush();
}
