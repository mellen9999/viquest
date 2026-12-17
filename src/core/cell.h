// the picture the core hands to a frontend: a fixed grid of coloured glyphs.
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { C_BLACK, C_RED, C_GREEN, C_YELLOW, C_BLUE, C_MAGENTA, C_CYAN, C_WHITE };
enum { A_BOLD = 1, A_UNDER = 2, A_REV = 4, A_BLINK = 8, A_DIM = 16 }; // dim: half-bright, the one shade below plain
// what a cell means, said a second time for a screen that has no colour to say it with. a frontend with colour
// may ignore all three: the colour already carries them
enum {
  A_HOT = 32, // a foe: a thing to cut down. most of them bite
  A_ON = 64,  // it is open, lit, true, or yours to take
  A_YOU = 128 // the hero stands here
};
enum { SCR_W = 60, SCR_H = 20 };

typedef struct { uint16_t ch; uint8_t fg, bg, attr; } Px;
// under: the cell the hero stands on, as it would be drawn were the hero not there. where the terminal's own
// cursor is the hero, this is what is drawn beneath it
typedef struct { Px px[SCR_H][SCR_W]; Px under; } Screen;

// every glyph past ascii is in cp437, so the linux console font has it
enum {
  G_H = 0x2500, G_V = 0x2502, G_TL = 0x250c, G_TR = 0x2510, G_BL = 0x2514, G_BR = 0x2518,
  G_LT = 0x251c, G_RT = 0x2524, G_TT = 0x252c, G_BT = 0x2534, G_HEART = 0x2665, G_DOT = 0x00b7, G_ROOM = 0x25a0
};

// keys a frontend sends in. printable ascii is itself
enum { K_CTRL_A = 1, K_CTRL_C = 3, K_CTRL_D = 4, K_TAB = 9, K_NL = 10, K_ENTER = 13, K_CTRL_O = 15, K_CTRL_R = 18, K_CTRL_T = 20, K_CTRL_U = 21, K_CTRL_V = 22, K_CTRL_W = 23, K_CTRL_X = 24, K_ESC = 27, K_BS = 127, K_OTHER = 256, K_ARROW };
