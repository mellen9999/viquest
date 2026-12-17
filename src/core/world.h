// the world as authored: screens of text with a tag layer saying what each cell is.
// parsed once from data/*.scr, which the build embeds as world_src.
#pragma once
#include <stdbool.h>

enum { RM_ROWS = 12, RM_COLS = 58, MAX_SCR = 128, MAX_DOOR = 6, TEXT_MAX = 170, MAX_LOCK = 8, WANT_MAX = 64, MAX_ZONE = 16, MAX_WAVE = 24 };

// an arena is a room of the one size, with its doors in the middle of its walls. doors 1-4 face
// north, east, south, west and lead to the room next door on the zone's grid. 5 and 6 are stairs
enum { ROOM_W = 58, ROOM_H = 7, DOOR_ROW = ROOM_H / 2, DOOR_COL = ROOM_W / 2 - 1 };
enum { DR_N = 1, DR_E, DR_S, DR_W };
enum { PK_NONE, PK_SIGIL, PK_CHART }; // what lies on the ground here: a sigil opens one sigil door, a chart shows the whole place

// what a cell is. the tag layer letter is in the comment. a run of one letter is one thing;
// the small letter is the same kind, for when two things touch
enum {
  KD_NONE,   // ' '  plain ground or plain text
  KD_VOID,   // V    land here and you fall
  KD_FOE,    // F f  a monster that stays put
  KD_WALKER, // W w  a monster that steps toward you
  KD_BOSS,   // B b  a monster that grows its letters back. several in one room are linked
  KD_CHEST,  // C    holds the screen's item
  KD_HEART,  // H    one more heart
  KD_DOOR,   // 1-6  leads to another screen
  KD_SCENE,  // S    scenery, a thing to dash to
  KD_RING,   // O    a lamp on a ring: holds only a hero who came by f t ; , and lights when touched
  KD_FRIEND, // P p  not a monster. cutting it costs a heart
  KD_SPIT,   // T t  a monster that spits down its row at a hero who lingers there
  KD_GROW,   // G g  a monster that grows a letter back every tick
  KD_LOCK,   // L    a lock's post. posts pair up in reading order, and the text between two must read as the lock wants
  KD_BEACON, // Y    a beacon: lights only for a hero who flies to it by a mark (' or `)
  KD_PICK    // K    a thing to pick up: the screen's `pick`
};

typedef struct {
  bool used;
  char to_name[16];
  int to_scr, to_door;
  bool slay; // sealed until every monster here is dead and every lamp is lit
  bool hook; // hangs over the void: holds only a hero who came by f t ; ,
  bool call; // answers only to its name: opens to a hero who came by / ? n N * #
  bool out;  // one way: the far door does not lead back here
  bool sigil; // sealed until a sigil is spent on it. it stays open after
  bool crack; // a weak place in an arena's wall: shut until a blade cuts it out. it stays open after
} DoorDef;

// how a foe must be cut and a lock emptied or filled, where a room asks for one way: by a block, or by a stroke
// that a key of one item had a part in. a stroke that does it any other way is turned away
enum { CUT_ANY, CUT_BLOCK, CUT_ITEM }; // CUT_ITEM + IT_*

// what rises out of an arena's floor once it has been emptied: its tagged cells are laid over the room
typedef struct {
  char say[TEXT_MAX];
  int cut;                    // CUT_*: how its foes must be cut
  char map[ROOM_H][ROOM_W + 1], tag[ROOM_H][ROOM_W + 1];
} Wave;

typedef struct {
  char name[16], title[30], zone[16], say[TEXT_MAX], hint[TEXT_MAX];
  char mono[TEXT_MAX];        // what it says in place of say where the screen has no colour, if say names one
  int zid;                    // which zone, as an index into World.zone
  bool placed;                // it has a place on its zone's grid (an `at` line)
  int gx, gy;                 // x grows east, y grows south
  bool arena;                 // placed, not ragged: the one room size, doors mid-wall
  int pick;                   // PK_* lying here
  bool has_heart;
  int rows, cols;
  char map[RM_ROWS][RM_COLS + 1], tag[RM_ROWS][RM_COLS + 1];
  DoorDef door[MAX_DOOR + 1]; // indexed by the digit in the tag layer
  int chest;                  // IT_* inside the chest, -1 none
  bool end;                   // the heart here ends the game as far as it is written
  int far;                    // bit per door that must not be reachable on foot from door 1: the void gates it
  bool far_heart, far_pick;   // same, for the heart and for the pick
  int over;                   // IT_* + 1: the void here is crossed only by a key of that item
  int by_door[MAX_DOOR + 1], by_heart, by_pick; // IT_* + 1: it answers only to a hero who came by a move of that item. 0: any
  bool ragged;                // rows keep their own lengths (an empty row is a real empty row)
  int dark;                   // a lit lamp or beacon here goes out after this many ticks, 0 never
  bool night;                 // no light here but the hero's own: a foe is cut only by a stroke made over a selection
  int cut;                    // CUT_*: how a foe here must be cut, and a lock emptied, until a wave says its own
  int fill;                   // CUT_*: a lock here takes only what a stroke of that kind puts in it. 0: any
  bool once;                  // the hand works here once: every other foe and lock gives only to the echo's dot
  int pair;                   // the screen whose beacons answer this one's: both rooms must burn at once. -1 none
  char pair_name[16];
  int wave, nwave;            // its waves, in order, in World.wave: a `then` line each
  char want[MAX_LOCK][WANT_MAX]; // what each lock must read, in the order the locks come. \n between rows
  int nlock;
  unsigned kit;               // items the hero is sure to hold here, beyond hands and knife. proofs may use only these
  // proof: come in by door `enter` (0 = the @), type the `nkeys` keys of `solve`, be through door `leave`
  int enter, leave, nkeys;
  char solve[96];
} ScrDef;

typedef struct {
  ScrDef scr[MAX_SCR];
  int n;
  char zone[MAX_ZONE][16];
  int nzone;
  Wave wave[MAX_WAVE];
  int nwaves;
  char replay[2400]; // one key log that plays the whole game as far as it is written
  char err[100];    // why parsing failed, empty when fine
} World;

extern const char world_src[];
bool world_parse(World *w, const char *src);
int world_find(const World *w, const char *name);
int world_at(const World *w, int zid, int gx, int gy); // the screen at that place on a zone's grid, -1 none
int tag_kind(char t);                       // tag letter -> KD_*
int keys_next(const char **s);              // read one key from "jj3w<CR><Esc>", 0 at the end
