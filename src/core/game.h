// the game: one hero, the screen they stand on, and the rules of what hurts and what opens.
// pure: keys in, picture out. the same keys always give the same game.
#pragma once
#include "cell.h"
#include "vi.h"
#include "world.h"

enum { MAX_THING = 48, START_HEARTS = 3, FLOW_GAP = 6, FLOW_HEAL = 3, BOSS_REGROW = 3 };
enum { ST_TITLE, ST_PLAY, ST_CARD, ST_QUIT };
enum { CARD_ITEM, CARD_HEART, CARD_DEAD, CARD_END };
enum { MEDAL_NONE, MEDAL_BRONZE, MEDAL_SILVER, MEDAL_GOLD, MEDAL_STAR }; // star: fewer keys than par

typedef struct {
  uint8_t kind, hp0, hp;
  bool wound; // a walker that is about to bite
  char name[12];
} Thing;

typedef struct {
  World w;
  int state, card, card_arg;
  Vi vi;
  Thing th[MAX_THING]; // things on this screen, by cell id. 0 is unused
  int nth;
  int scr, hearts, max_hearts, flow;
  long tick, last_kill;
  uint32_t items;
  Pos entry;                // where the hero came in. the void drops them back here
  int entry_door;
  int resp_scr, resp_door;  // where death sends them
  int steps;                // keys spent on this visit
  bool cmd;                 // typing a : line
  char cmdline[20];
  char msg[3][SCR_W - 3];   // a three line log, newest last
  int msg_new;              // how many of those lines are the newest message
  bool opened[MAX_SCR], chest_taken[MAX_SCR], heart_taken[MAX_SCR];
  uint8_t medal[MAX_SCR];
  int best[MAX_SCR];
  bool ended;               // the slice's last heart has been taken
  int deaths;
} Game;

bool game_init(Game *g);                  // false: the world data is broken, see g->w.err
void game_key(Game *g, int key);
void game_draw(const Game *g, Screen *s); // ui.c
bool game_selfcheck(Game *g);             // play the embedded key log, true when it ends the slice

// room.c: the rules of one screen
void room_enter(Game *g, int scr, int door);
void room_tick(Game *g, Pos before, Cell under); // where the hero stood, and on what, before the key
void game_say(Game *g, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
int room_foes(const Game *g);
