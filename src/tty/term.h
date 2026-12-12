// the terminal frontend: keys in (term.c), picture out (out.c).
#pragma once
#include "cell.h"

enum { T_EOF = -1, T_RESIZE = -2, T_REDRAW = -3 };

bool term_init(void);            // raw mode + alternate screen. false when stdin is not a terminal
void term_restore(void);         // safe to call twice, and from a signal
void term_size(int *w, int *h);
int term_key(void);              // a K_* key, printable ascii, or T_*

void out_setup(bool ascii, bool colour);
void out_frame(const Screen *s, int w, int h, bool full); // draws only the cells that changed
