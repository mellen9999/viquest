// what a terminal's name says it can do. colour is the default, and the names here are only the terminals known
// to lack it, or to lack esc [ itself: the glass that spoke its own codes -- DEC's early line, wyse's, lear
// siegler's adm, televideo's, hazeltine's, the heathkit h19, hp's block-mode terminals -- all of which ended
// in the nineties, so the lists are closed. every name the terminfo database has for them is in test/terms.txt,
// and the tests hold this file to each one. between colour and none the doubt goes to the marks: they say
// everything colour does.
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
  if (starts(term, "adm"))                  // lear siegler: glass, bar the adm36 that speaks ansi
    return starts(term, "adm36") ? TIER_MONO : TIER_NONE;
  if (starts(term, "tvi"))                  // televideo: its own codes, bar the 955 and 970 in ansi
    return starts(term, "tvi955") || starts(term, "tvi970") ? TIER_MONO : TIER_NONE;
  if (starts(term, "hazel")) return TIER_MONO;   // the hazeltine generic entry drives it as ansi
  if (starts(term, "hz")) return TIER_NONE;      // a numbered hazeltine (hz1500) speaks its own
  if (starts(term, "h19"))                  // heathkit h19: vt52-like, bar its ansi mode (h19-a)
    return starts(term, "h19a") || starts(term, "h19-a") ? TIER_MONO : TIER_NONE;
  if (starts(term, "hp")) {                 // hp block-mode glass, bar hp700 and the hpansi entry
    if (starts(term, "hpansi")) return TIER_MONO;
    if (!strcmp(term, "hp700")) return TIER_MONO; // only this one; hp700-wy and hp70092 speak their own
    return TIER_NONE;
  }
  if (!strcmp(term, "teleray")) return TIER_NONE;
  return TIER_COLOUR;
}

// the line drawing set every dec terminal since the vt100 carries beside its letters, and every wyse that
// speaks as one: frame lines, and a dot in the middle of its cell. a wyse in its pc mode has the pc's glyphs
// in their place, and of any other name nothing is known
bool tier_lines(const char *term) {
  if (!term || tier_of(term) == TIER_NONE) return false;
  if (starts(term, "dec-")) term += 4;
  if (starts(term, "vt") && digit(term[2])) return true;
  if (starts(term, "adm36")) return true; // the one adm with the vt100's line set, not its own
  return starts(term, "wy") && !ends(term, "-AT") && !ends(term, "-PC");
}
