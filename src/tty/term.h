// the terminal frontend: keys in (term.c), picture out (out.c).
#pragma once
#include "cell.h"
#include <stddef.h>

enum { T_EOF = -1, T_RESIZE = -2, T_REDRAW = -3 };

bool term_init(void);            // raw mode + alternate screen. false when stdin is not a terminal
int term_utf8(void);             // ask the terminal whether it reads utf-8: 1 yes, 0 no, -1 it did not say. after term_init
void term_lines(void);           // the vt100's line drawing set will be drawn with: leaving puts its letters back first
void term_restore(void);         // safe to call twice, and from a signal
void term_size(int *w, int *h);
void term_write(const char *s, size_t n); // every byte, or the terminal is gone
int term_key(void);              // a K_* key, printable ascii, or T_*

// what the frame and the bare ground are drawn with: utf-8, the vt100's own line drawing set, or ascii alone
enum { GLYPH_UTF8, GLYPH_LINES, GLYPH_ASCII };

void out_setup(int glyphs, bool colour); // colour false: a screen with none. meaning moves to reverse, underline and the cursor
void out_frame(const Screen *s, int w, int h, bool full); // draws only the cells that changed
