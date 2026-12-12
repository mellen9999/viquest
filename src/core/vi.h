// the vi engine. pure: feed it one key at a time, read back the buffer and cursor.
// behaviour follows vim defaults and is checked against real vim's answers (test/golden.txt).
// known gaps, on purpose: % treats quotes, backslashes, comments and #if as plain text,
// and { } know nothing of nroff macros.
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

enum { WANT_END = 1 << 20 }; // the aimed column after $: the end of whatever row comes next

typedef struct {
  Buf buf;
  Pos cur;
  int want;            // the column j and k aim for
  int count, opcount;  // digits typed now, and digits typed before the operator. 0 = none
  int op;              // an operator waiting for its move (d), 0 none
  int wait;            // a key waiting for one more key (f t F T g), 0 none
  int find, find_ch;   // the last f t F T and its letter, for ; and ,
  int via;             // the move that carried the cursor in the last command, 0 if it was not a plain move
  uint32_t keys;       // bit per SK_* the hero owns
  int locked;          // SK_* the last key needed and did not have
  char show[12];       // pending keys, for the status line
} Vi;

void vi_reset(Vi *v);        // drop anything half typed
bool vi_idle(const Vi *v);   // nothing half typed
int vi_key(Vi *v, int key);  // returns EV_* bits
bool vi_hooked(const Vi *v); // the last command was a find (f t F T ; ,) that moved the cursor

// motions (motion.c). each moves *p and says whether vim would call it a success
bool mot_left(const Buf *b, Pos *p, int n);
bool mot_right(const Buf *b, Pos *p, int n);
bool mot_down(const Buf *b, Pos *p, int n);
bool mot_up(const Buf *b, Pos *p, int n);
bool mot_word(const Buf *b, Pos *p, int n, bool big, bool eol);
bool mot_back(const Buf *b, Pos *p, int n, bool big);
bool mot_end(const Buf *b, Pos *p, int n, bool big, bool stop);
int mot_first(const Buf *b, int r); // the column of a row's first non-blank
bool mot_find(const Buf *b, Pos *p, int n, int ch, bool fwd, bool till, bool again);
bool mot_para(const Buf *b, Pos *p, int n, bool fwd, bool *incl);
bool mot_match(const Buf *b, Pos *p);

// operators (op.c). a is where the cursor was, z where the move ended. returns EV_* bits
int op_delete(Vi *v, Pos a, Pos z, bool incl, bool line);
