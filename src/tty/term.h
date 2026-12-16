// the terminal frontend: keys in (term.c), picture out (out.c).
#pragma once
#include "cell.h"
#include <stddef.h>

enum { T_EOF = -1, T_RESIZE = -2, T_REDRAW = -3 };

bool term_init(void);            // raw mode + alternate screen. false when stdin is not a terminal
int term_utf8(void);             // ask the terminal whether it reads utf-8: 1 yes, 0 no, -1 it did not say. after term_init
void term_restore(void);         // safe to call twice, and from a signal
void term_size(int *w, int *h);
void term_write(const char *s, size_t n); // every byte, or the terminal is gone
int term_key(void);              // a K_* key, printable ascii, or T_*

void out_setup(bool ascii, bool colour); // colour false: a screen with none. meaning moves to reverse, underline and the cursor
void out_frame(const Screen *s, int w, int h, bool full); // draws only the cells that changed
