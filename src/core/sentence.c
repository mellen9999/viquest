// sentences: ( ) and the objects is as. vim's own algorithms (textobject.c: findsent, current_sent,
// find_first_blank, findsent_forward), kept step for step. a sentence ends at . ! or ? with any ) ] " ' after
// it and then a blank or the row's end. a paragraph's first row (see mot_parabreak) ends one too.
#include "vi.h"
#include <string.h>

static bool white(int c) { return c == ' ' || c == '\t'; }
static bool any(const char *set, int c) {
  for (; c && *set; set++)
    if (*set == c) return true;
  return false;
}
static bool before(Pos a, Pos b) { return a.r < b.r || (a.r == b.r && a.c < b.c); }
static bool same(Pos a, Pos b) { return a.r == b.r && a.c == b.c; }
static int step(const Buf *b, Pos *p, bool fwd) { return fwd ? mot_incl(b, p) : mot_decl(b, p); }

// vim findsent(). false: the buffer ran out with sentences still to go, and *p is as it was
bool mot_sent(const Buf *b, Pos *p, int count, bool fwd) {
  Pos pos = *p;
  bool noskip = false; // the search ran off the end: the blanks there stay
  int c;
  while (count--) {
    Pos prev = pos;
    bool found = false; // at the next sentence already, with blanks to skip
    if (!buf_ch(b, pos)) { // an empty row: on to one with text
      do
        if (step(b, &pos, fwd) == -1) break;
      while (!buf_ch(b, pos));
      found = fwd;
    } else if (fwd && pos.c == 0 && mot_parabreak(b, pos.r)) {
      if (pos.r == b->n - 1) return false;
      pos.r++;
      found = true;
    } else if (!fwd) {
      mot_decl(b, &pos);
    }
    if (!found) {
      // back to the last character that is neither blank nor what ends a sentence
      bool dot = false;
      while (c = buf_ch(b, pos), white(c) || any(".!?)]\"'", c)) {
        Pos t = pos;
        if (mot_decl(b, &t) == -1 || (!b->row[t.r].len && fwd)) break;
        if (dot) break;
        if (any(".!?", c)) dot = true;
        if (any(")]\"'", c) && !any(".!?)]\"'", buf_ch(b, t))) break;
        mot_decl(b, &pos);
      }
      int start = pos.r;
      for (;;) { // to where this sentence ends
        c = buf_ch(b, pos);
        if (!c || (pos.c == 0 && mot_parabreak(b, pos.r))) {
          if (!fwd && pos.r != start) pos.r++;
          break;
        }
        if (any(".!?", c)) {
          Pos t = pos;
          do
            if ((c = mot_inc(b, &t)) == -1) break;
          while (any(")]\"'", c = buf_ch(b, t)));
          if (c == -1 || white(c) || !c) {
            pos = t;
            if (!buf_ch(b, pos)) mot_inc(b, &pos);
            break;
          }
        }
        if (step(b, &pos, fwd) == -1) {
          if (count) return false;
          noskip = true;
          break;
        }
      }
    }
    while (!noskip && white(buf_ch(b, pos)))
      if (mot_incl(b, &pos) == -1) break;
    if (same(prev, pos)) { // it did not move: one cell on, and again
      if (step(b, &pos, fwd) == -1) {
        if (count) return false;
        break;
      }
      count++;
    }
  }
  *p = pos;
  return true;
}

// a findsent that worked is a jump (setpcmark): it is kept, with the ones before it
static void sent(const Buf *b, Pos *w, bool fwd, Jumps *j) {
  Pos was = *w;
  if (!mot_sent(b, w, 1, fwd) || !j) return;
  if (j->n >= JUMPS_KEEP) memmove(j->at, j->at + 1, (JUMPS_KEEP - 1) * sizeof *j->at);
  j->at[j->n < JUMPS_KEEP ? j->n : JUMPS_KEEP - 1] = was;
  j->n++;
}

// back over the blanks before *p, to the first of them (find_first_blank)
static void first_blank(const Buf *b, Pos *p) {
  while (mot_decl(b, p) != -1)
    if (!white(buf_ch(b, *p))) {
      mot_incl(b, p);
      break;
    }
}

// over count halves: a sentence, then the blanks after it, and so on (findsent_forward)
static void forward(const Buf *b, Pos *w, int count, bool at_start, Jumps *j) {
  while (count--) {
    sent(b, w, true, j);
    if (at_start) first_blank(b, w);
    if (count == 0 || at_start) mot_decl(b, w);
    at_start = !at_start;
  }
}

// a selection of more than one cell grows by sentences, toward the end the cursor is on
static void grow(const Buf *b, Pos start, Pos pos, Pos *w, Pos vis, bool around, int count, Jumps *j) {
  bool at_start = true;
  if (before(start, vis)) { // the cursor is the front end
    mot_decl(b, &pos);
    while (before(pos, *w)) {
      if (!white(buf_ch(b, pos))) {
        at_start = false;
        break;
      }
      mot_incl(b, &pos);
    }
    if (!at_start) {
      sent(b, w, false, j);
      if (same(*w, start)) at_start = true; // just at a sentence's start
      else sent(b, w, true, j);             // inside one: to its end
    }
    if (around) count *= 2; // as takes twice what is takes
    while (count--) {
      if (at_start) first_blank(b, w);
      if (!at_start || (!around && !white(buf_ch(b, *w)))) sent(b, w, false, j);
      at_start = !at_start;
    }
    return;
  }
  mot_incl(b, &pos);
  if (!same(pos, *w)) { // not just before a sentence
    at_start = false;
    while (before(pos, *w)) {
      if (!white(buf_ch(b, pos))) {
        at_start = true;
        break;
      }
      mot_incl(b, &pos);
    }
    if (at_start) sent(b, w, false, j); // in the sentence
    else *w = start;                    // in the blanks before one
  }
  forward(b, w, around ? count * 2 : count, at_start, j);
}

// is as (current_sent). with a selection: s holds its far end and kind, and *z is where the cursor goes.
// without: *a to *z is the range, *incl whether it takes *z too
bool obj_sent(const Buf *b, Pos cur, bool around, int count, Pos *a, Pos *z, bool *incl, Sel *s, Jumps *j) {
  Pos start = cur, pos = cur, w = cur; // w: where vim's cursor is as it goes
  sent(b, &w, true, j);
  if (s && !same(start, s->at)) {
    grow(b, start, pos, &w, s->at, around, count, j);
    *z = w;
    return true;
  }
  // on a blank: is it the blank just before the next sentence?
  while (white(buf_ch(b, pos))) mot_incl(b, &pos);
  bool start_blank = same(pos, w);
  if (start_blank) {
    first_blank(b, &start);
  } else {
    sent(b, &w, false, j);
    start = w;
  }
  int n = around ? count * 2 : count - start_blank;
  if (n > 0) forward(b, &w, n, true, j);
  else mot_decl(b, &w);
  if (around) { // blanks on one side only: the ones after, or failing those the ones before
    if (start_blank) {
      first_blank(b, &w);
      if (white(buf_ch(b, w))) mot_decl(b, &w);
    } else if (!white(buf_ch(b, w))) {
      first_blank(b, &start);
    }
  }
  if (s) {
    if (same(start, w)) { // is on one blank before a sentence would stay put: it grows instead
      grow(b, start, pos, &w, s->at, around, count, j);
      *z = w;
      return true;
    }
    s->at = start;
    s->mode = 'v';
    *z = w;
    return true;
  }
  *incl = mot_incl(b, &w) == -1; // the row break after the sentence comes too, if there is one
  if (w.c > 0 && w.c >= b->row[w.r].len) w.c--; // not left on the row's end (adjust_cursor_col)
  *a = start;
  *z = w;
  return true;
}
