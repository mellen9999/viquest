// the world as authored: screens of text with a tag layer saying what each cell is.
// parsed once from data/*.scr, which the build embeds as world_src.
#pragma once
#include <stdbool.h>

enum { RM_ROWS = 12, RM_COLS = 56, MAX_SCR = 48, MAX_DOOR = 6, TEXT_MAX = 170, MAX_LOCK = 8, WANT_MAX = 64 };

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
  KD_LOCK    // L    a lock's post. posts pair up in reading order, and the text between two must read as the lock wants
};

typedef struct {
  bool used;
  char to_name[16];
  int to_scr, to_door;
  bool slay; // sealed until every monster here is dead and every lamp is lit
  bool hook; // hangs over the void: holds only a hero who came by f t ; ,
  bool out;  // one way: the far door does not lead back here
} DoorDef;

typedef struct {
  char name[16], title[30], zone[16], say[TEXT_MAX], hint[TEXT_MAX];
  int rows, cols;
  char map[RM_ROWS][RM_COLS + 1], tag[RM_ROWS][RM_COLS + 1];
  DoorDef door[MAX_DOOR + 1]; // indexed by the digit in the tag layer
  int chest;                  // IT_* inside the chest, -1 none
  bool end;                   // the heart here ends the game as far as it is written
  int far;                    // bit per door that must not be reachable on foot from door 1: the void gates it
  bool far_heart;             // same, for the heart
  bool ragged;                // rows keep their own lengths (an empty row is a real empty row)
  int regrow;                 // a boss here grows a letter back every this many ticks
  int dark;                   // a lit lamp here goes out after this many ticks, 0 never
  char want[MAX_LOCK][WANT_MAX]; // what each lock must read, in the order the locks come. \n between rows
  int nlock;
  unsigned kit;               // items the hero is sure to hold here, beyond hands and knife. proofs may use only these
  // proof: come in by door `enter` (0 = the @), type `solve`, leave by door `leave` in `par` keys
  int enter, leave, par;
  char solve[96];
} ScrDef;

typedef struct {
  ScrDef scr[MAX_SCR];
  int n;
  char replay[2400]; // one key log that plays the whole game as far as it is written
  char err[100];    // why parsing failed, empty when fine
} World;

extern const char world_src[];
bool world_parse(World *w, const char *src);
int world_find(const World *w, const char *name);
int tag_kind(char t);                       // tag letter -> KD_*
int keys_next(const char **s);              // read one key from "jj3w<CR><Esc>", 0 at the end
