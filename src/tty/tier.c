// what a terminal's name says it can do. colour is the default, and the names here are only the terminals known
// to lack it, or to lack esc [ itself: DEC's line and wyse's, both of which ended in the nineties, so the lists
// are closed. every name the terminfo database has for the two is in test/terms.txt, and the tests hold this
// file to each one. between colour and none the doubt goes to the marks: they say everything colour does.
#include "tier.h"
#include <stdbool.h>
#include <string.h>

static bool starts(const char *s, const char *with) { return !strncmp(s, with, strlen(with)); }

static bool ends(const char *s, const char *with) {
  size_t n = strlen(s), m = strlen(with);
  return n >= m && !strcmp(s + n - m, with);
}

static bool digit(char c) { return c >= '0' && c <= '9'; }

int tier_of(const char *term) {
  if (!term || !*term) return TIER_COLOUR;
  if (!strcmp(term, "dumb")) return TIER_NONE; // it cannot place text at all
  if (starts(term, "dec-")) term += 4;         // dec-vt220 is a vt220
  if (starts(term, "vt") && digit(term[2])) {
    int digits = 1;
    while (digit(term[2 + digits])) digits++;
    // two digits is before ansi: a vt50, vt52 or vt61 places text with esc Y and cannot mark it. vt52 is not vt520
    if (digits < 3) return TIER_NONE;
    // text has colour on the last of the line alone. a vt241 and a vt340 colour their pictures, not their text
    return starts(term, "vt525") ? TIER_COLOUR : TIER_MONO;
  }
  if (ends(term, "-m") || ends(term, "-mono") || ends(term, "-nc")) return TIER_MONO;
  if (starts(term, "wy")) { // wyse: a few models speak ansi, the others wyse's own codes
    const char *model = term + (starts(term, "wyse") ? 4 : 2);
    if (*model == '-') model++;
    if (ends(model, "-tek")) return TIER_NONE; // set to draw as a tektronix
    if (starts(model, "370")) return TIER_COLOUR;
    if (starts(model, "75") || starts(model, "85") || starts(model, "185") || starts(model, "520")) return TIER_MONO;
    // and an older one set to its ansi or pc mode
    if (ends(model, "-ansi") || ends(model, "-AT") || ends(model, "-PC")) return TIER_MONO;
    return TIER_NONE;
  }
  return TIER_COLOUR;
}

// the line drawing set every dec terminal since the vt100 carries beside its letters, and every wyse that
// speaks as one: frame lines, and a dot in the middle of its cell. a wyse in its pc mode has the pc's glyphs
// in their place, and of any other name nothing is known
bool tier_lines(const char *term) {
  if (!term || tier_of(term) == TIER_NONE) return false;
  if (starts(term, "dec-")) term += 4;
  if (starts(term, "vt") && digit(term[2])) return true;
  return starts(term, "wy") && !ends(term, "-AT") && !ends(term, "-PC");
}
