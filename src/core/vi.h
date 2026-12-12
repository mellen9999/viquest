// the vi engine. pure: feed it one key at a time, read back the buffer and cursor.
// behaviour follows vim defaults and is checked against real vim's answers (test/golden.txt).
#pragma once
#include "buf.h"

enum {
  EV_MOVED = 1,   // the cursor is somewhere else
  EV_CHANGED = 2, // the text changed
  EV_BELL = 4,    // the command could not do what it was asked
  EV_LOCKED = 8,  // the hero does not own that key yet (see vi.locked). costs no tick
  EV_NOKEY = 16,  // not a vi key here at all. costs no tick
  EV_PENDING = 32 // waiting for the rest of the command
};

typedef struct {
  Buf buf;
  Pos cur;
  int want;        // the column j and k aim for
  int count;       // digits typed so far, 0 = none
  uint32_t keys;   // bit per SK_* the hero owns
  int locked;      // SK_* the last key needed and did not have
  char show[12];   // pending keys, for the status line
} Vi;

void vi_reset(Vi *v);        // drop anything half typed
bool vi_idle(const Vi *v);   // nothing half typed
int vi_key(Vi *v, int key);  // returns EV_* bits

// motions (motion.c). each moves *p and says whether vim would call it a success
bool mot_left(const Buf *b, Pos *p, int n);
bool mot_right(const Buf *b, Pos *p, int n);
bool mot_down(const Buf *b, Pos *p, int n);
bool mot_up(const Buf *b, Pos *p, int n);
bool mot_word(const Buf *b, Pos *p, int n, bool big, bool eol);
bool mot_back(const Buf *b, Pos *p, int n, bool big);
bool mot_end(const Buf *b, Pos *p, int n, bool big, bool stop);
