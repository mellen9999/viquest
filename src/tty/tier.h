// what a terminal's name says it can do. src/tty/tier.c
#ifndef TIER_H
#define TIER_H
#include <stdbool.h>

enum {
  TIER_COLOUR, // esc [ codes, and colour
  TIER_MONO,   // esc [ codes and no colour: old glass. everything is said in marks
  TIER_NONE    // no esc [ codes: the game cannot be drawn
};

int tier_of(const char *term);
bool tier_lines(const char *term); // it is a vt100 or its kin, and has that terminal's own line drawing set

#endif
