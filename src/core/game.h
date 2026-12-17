// the game: one hero, the screen they stand on, and the rules of what hurts and what opens.
// pure: keys in, picture out. the same keys always give the same game.
#pragma once
#include "cell.h"
#include "vi.h"
#include "world.h"
#include <stddef.h>

enum { MAX_THING = 64, START_HEARTS = 3, FLOW_GAP = 6, FLOW_HEAL = 3, SPIT_AT = 3, SAVE_MAX = 8192 };
enum { ST_TITLE, ST_PLAY, ST_CARD, ST_QUIT };
enum { CARD_ITEM, CARD_HEART, CARD_DEAD, CARD_END, CARD_KEYS, CARD_NEW, CARD_MAP };
enum { CODEX_ROWS = SCR_H - 6, ITEM_ROWS = 4 }; // keys on one page of the codex, and rows of keys on one page of an item's card
enum { MSG_N = 8, MSG_PLAIN = 0, MSG_SHADE };

typedef struct {
  uint8_t kind, hp0, hp, charge;
  uint8_t home; // the row it was laid on. joined, cut and poured rows carry it about: it is still of that row
  bool wound; // a walker about to bite, a spitter about to spit, a lamp or a beacon that is lit
  bool slain; // it died once already. a thing brought back by u gives no flow the second time
  long t0;    // the tick a lamp was lit
  char name[16];
} Thing;

// where a capital mark stands: a screen, and a cell of it. scr < 0: nowhere yet
typedef struct { int16_t scr, r, c; } Warp;

typedef struct {
  char text[TEXT_MAX];
  long seq;     // the key it was said on: the log draws the last key's bold, the key before's plain, older dim
  uint8_t kind; // MSG_*
} Msg;

// the shade's memory of one stretch: from the last stop to the next
enum { TIP_NONE, TIP_WALK, TIP_CUT, TIP_KILL, SHADE_TIP = 40, SHADE_BY = 256 };
typedef struct {
  Buf buf;       // the text when the stretch began
  Pos at;        // where the hero stood then
  int want;      // and the column j and k aimed for
  uint64_t held; // and the keys they held
  char pat[PAT_MAX + 1]; // and what n would have looked for, and which way, and the offset it carried
  int pat_dir;
  bool off_line, off_end;
  int16_t off;
  bool lined;    // a name was typed in this stretch. it serves n from here on, so only a shorter search is worth telling
  int keys;      // keys typed since
  Pos rest;      // where the hero last stood between commands, the text still untouched
  int rest_keys; // and the keys that took
  bool cut;      // the hero has changed the text in this stretch
  bool cut_now;  // for the first time, on this key
  bool live;     // something here moved, spat or grew by itself when it began: only a single key is sure
  bool over;     // the stretch ended on this key. the next begins when the key is done
  bool dim;      // a selection stood open when it began: the keys of this stretch read otherwise, and the shade keeps quiet
  // the last thing said, for the tests: which kind, the keys named, where or whom they were for
  int told, tip_kind, tip_id;
  Pos tip_at;
  char tip[SHADE_TIP];
} Shade;

typedef struct {
  World w;
  int state, card, card_arg, card_at; // card_at: how many of an item's rows of keys the pages before this one told
  Vi vi;
  const Vi *before;    // vi as it was before this key, while the room may still turn the key away. NULL: it will not
  Thing th[MAX_THING]; // things on this screen, by cell id. 0 is unused
  int nth;
  int scr, hearts, max_hearts, flow;
  long tick, last_kill, last_hurt; // last_hurt: the tick a heart was lost, for the hud
  uint32_t items;
  Pos entry;                // where the hero came in. the void drops them back here
  Pos feet;                 // where the hero last stood outside insert mode, and on what.
  Cell ground;              // a hero who is writing lands on nothing until esc
  int entry_door;
  Cell was[ROOM_H][ROOM_W]; // an arena's rows before this key: what a change did to each row is read against them
  int was_len[ROOM_H];
  bool was_ok;
  bool knock;               // this key walked against the wall the hero's door is in: it takes them through
  int resp_scr, resp_door;  // where death, or the next start, puts them
  int steps;                // keys spent on this visit
  int wave;                 // waves that have risen on this visit
  long seq;                 // keys pressed in all, for telling new messages from old
  bool rewound;             // this key gave a whole earlier text back and did no more: u, ^R
  bool unrow;               // this key traded one row back and did no more: U
  bool wrote;               // this key changed the text
  bool warned;              // told once that a door or a lock's post was cut away
  int in_lock;              // the lock the hero stands in, 0 none: stepping into one makes it speak
  bool resumed;             // this game came from a save
  Msg msg[MSG_N];           // the log, newest last. wrapped when drawn
  bool opened[MAX_SCR], chest_taken[MAX_SCR], heart_taken[MAX_SCR];
  bool found_open, found_twin; // opened[] of this room and of its pair, as the hero found them on coming in: :e! winds back to that
  bool hand, hand_live, hand_new; // in a room that says once: the hand has done its work. live: the stroke, or the writing, that did it is
                            // not over. new: it began on this key, which the room weighs twice
  uint64_t hand_was;        // what the foes and locks came to before it: back at that (u), the hand is free
  uint64_t hand_set;        // where foes give only to the reel: the foes of the one row the hand cuts, as its strokes are taken down
  bool taped;               // a reel was taking this key down
  uint64_t came;            // the keys of the stroke that last moved the hero: how they came to stand where they do
  bool picked[MAX_SCR], seen[MAX_SCR]; // the pick here was taken; the hero has been here
  uint8_t unlocked[MAX_SCR];           // bit per door a sigil has opened, or a blade has cut out of a cracked wall
  uint8_t sigils[MAX_ZONE];            // sigils in hand, per zone: one opens one door there
  bool chart[MAX_ZONE];                // the chart of that zone is held
  bool ended;               // the last heart there is has been taken
  Warp warp[26];            // A-Z: marks that last from room to room. vi holds the ones of the room the hero is in
  int fly;                  // a capital mark of another room was called on this key: its number + 1. the tick takes the hero there
  bool fly_exact;           // called by ` and not by '
  long glow[MAX_SCR];       // the tick + 1 on which that room's beacons last all burned, 0 never
  int deaths;
  Shade shade;
} Game;

bool game_init(Game *g);                  // false: the world data is broken, see g->w.err
void game_key(Game *g, int key);
void game_draw(const Game *g, Screen *s); // ui.c
bool game_selfcheck(Game *g);             // play the embedded key log, true when it reaches the end

// save.c: the hero as text. no files here: a frontend decides where the text lives
size_t game_save(const Game *g, char *out, size_t n); // 0: nothing worth saving yet, or it did not fit
bool game_load(Game *g, const char *text);            // into a game fresh from game_init. false: not a save this game can trust, and g is left fresh

// room.c: the rules of one screen
void room_enter(Game *g, int scr, int door);
void room_tick(Game *g);                  // one key went by: g->feet and g->ground are from before it
void game_mono(bool on);                  // the frontend's screen has no colour: a room that names one says its mono line
void game_say(Game *g, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void game_whisper(Game *g, const char *fmt, ...) __attribute__((format(printf, 2, 3))); // the shade's voice
int room_foes(const Game *g);
int room_cut(const Game *g);               // CUT_*: how a boss must be cut here and now
bool room_cut_how(const Game *g, char *to, int n); // that in words, false when any cut will do
bool room_watched(const Game *g);          // a foe or a friend stands here: a key may be turned away
bool room_turned(Game *g);                 // the room will not have what this key did: all is as g->before has it, and it is said why
int room_lamps(const Game *g, bool lit);         // lamps and beacons
bool room_gutters(const Game *g);                // one of them burns, and the dark will put it out
bool room_beacons(const Game *g);                // this room has beacons
int room_locks(const Game *g, bool done);
int room_lock_at(const Game *g, Pos p);          // the lock around a cell, 0 none
void room_tell(Game *g, int id);                 // say it
bool room_clear(const Game *g);
bool room_sealed(const Game *g, int door);

// shade.c: was there a shorter way
void shade_begin(Game *g);             // a stretch begins here
void shade_typed(Game *g, int ev);     // vi took a key. before the world moves
void shade_settle(Game *g);            // after it has
void shade_landed(Game *g, int by);     // the hero has come to rest on a thing. by: f when only a find reaches it, / when only a search does, SHADE_BY + an item when only a key of that item does
void shade_killed(Game *g, int id);    // that foe died
