// the world as authored: screens of text with a tag layer saying what each cell is.
// parsed once from data/*.scr, which the build embeds as world_src.
#pragma once
#include <stdbool.h>

enum { RM_ROWS = 12, RM_COLS = 56, MAX_SCR = 16, MAX_DOOR = 6 };

// what a cell is. the tag layer letter is in the comment
enum {
  KD_NONE,   // ' '  plain ground or plain text
  KD_VOID,   // V    land here and you fall
  KD_FOE,    // F f  a monster that stays put
  KD_WALKER, // W w  a monster that steps toward you
  KD_BOSS,   // B    a monster that grows its letters back
  KD_CHEST,  // C    holds the screen's item
  KD_HEART,  // H    one more heart
  KD_DOOR,   // 1-6  leads to another screen
  KD_SCENE   // S    scenery, a thing to dash to
};

typedef struct {
  bool used;
  char to_name[16];
  int to_scr, to_door;
  bool slay; // sealed until every monster here is dead
} DoorDef;

typedef struct {
  char name[16], title[30], zone[16], say[100], hint[100];
  int rows, cols;
  char map[RM_ROWS][RM_COLS + 1], tag[RM_ROWS][RM_COLS + 1];
  DoorDef door[MAX_DOOR + 1]; // indexed by the digit in the tag layer
  int chest;                  // IT_* inside the chest, -1 none
  bool end;                   // the heart here ends the slice
  int far;                    // this door must not be reachable on foot from door 1: the void gates it
  bool far_heart;             // same, for the heart
  // proof: come in by door `enter` (0 = the @), type `solve`, leave by door `leave` in `par` keys
  int enter, leave, par;
  char solve[64];
} ScrDef;

typedef struct {
  ScrDef scr[MAX_SCR];
  int n;
  char replay[400]; // one key log that plays the whole slice
  char err[100];    // why parsing failed, empty when fine
} World;

extern const char world_src[];
bool world_parse(World *w, const char *src);
int world_find(const World *w, const char *name);
int tag_kind(char t);                       // tag letter -> KD_*
int keys_next(const char **s);              // read one key from "jj3w<CR><Esc>", 0 at the end
