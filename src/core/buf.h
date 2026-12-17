// the text buffer vi edits. every cell carries what it is, so a monster travels with its letters.
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { BUF_ROWS = 24, BUF_COLS = 120 };

typedef struct { char ch; uint8_t kind, id; } Cell;
enum { BACK_NONE, BACK_TIME, BACK_ROW }; // what took back: nothing, u or ^R, U
// hit: :g marked it, and has not run on it yet. back: u, ^R or U has just put this row back. whoever reads it clears it
typedef struct { Cell c[BUF_COLS]; int len; bool hit; uint8_t back; } Line;
// bare: the last row there was has been cut. the one empty row left is a stand-in, and vim cuts nothing from it
typedef struct { Line row[BUF_ROWS]; int n; bool bare; } Buf;
typedef struct { int r, c; } Pos;

void buf_clear(Buf *b);                         // one empty row
int buf_ch(const Buf *b, Pos p);                // 0 at and past the end of a row
const Cell *buf_at(const Buf *b, Pos p);        // NULL past the end
bool buf_push(Buf *b, int r, Cell x);           // append to row r, adding rows as needed
void buf_del(Buf *b, int r, int c, int n);      // cut n cells out of a row, the rest closes up
void buf_del_rows(Buf *b, int r, int n);        // cut whole rows. one empty row is always left
bool buf_ins(Buf *b, int r, int c, Cell x);      // put a cell in before column c. false: the row is full
bool buf_ins_rows(Buf *b, int r, int n);         // open n empty rows at r. false: no room
bool buf_split(Buf *b, int r, int c);            // row r ends at c, the rest becomes a new row below
bool buf_join(Buf *b, int r);                    // row r+1 moves onto the end of row r. false: it would not fit
