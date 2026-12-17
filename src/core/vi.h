// the vi engine. pure: feed it one key at a time, read back the buffer and cursor.
// behaviour follows vim defaults and is checked against real vim's answers (test/golden.txt).
// known gaps, on purpose: % does not pair /* */ or #if #else #endif,
// . after a change whose command now fails types nothing (vim would run the typed text as commands),
// a search pattern is read for the common part of vim's regex and refused for the rest (search.c),
// and the marks are a-z, A-Z, the jump-back mark (' or `), [ ] < > and ^: the others vim keeps are refused (mark.c).
// visual mode is v, V and the block (^V), and dv dV d^V take any move by the letter, by the row or as a block.
// refused: r and enter over v or V (vim writes a ^M into every cell). a block reads every cell as one column
// wide: no tab gets into the text. q records the keys as typed and @ plays them; @: @. @= @/ and the clipboard are
// refused, and a key kept as text is poured as its byte (vim writes F5 and the arrows as three).
// the line after : is read in ex.c, which says what of vim's ex is kept and what is left out.
#pragma once
#include "buf.h"

enum {
  EV_MOVED = 1,   // the cursor is somewhere else
  EV_CHANGED = 2, // the text changed
  EV_BELL = 4,    // the command could not do what it was asked
  EV_LOCKED = 8,  // the hero does not own that key yet (see vi.locked). costs no tick
  EV_NOKEY = 16,  // not a vi key here at all. costs no tick
  EV_PENDING = 32, // waiting for the rest of the command
  EV_YANKED = 64,  // text was copied into a register, and the page is as it was
  EV_MARKED = 128, // a mark was set
  EV_REEL = 256,   // keys were kept in a register or played from one: what one key did, many strokes did
  EV_HOST = 512    // a line typed after : names no command vi knows, or ZZ ZQ were typed: it is the host's to read in vi.line
};

enum { WANT_END = 1 << 20 }; // the aimed column after $: the end of whatever row comes next
enum { MODE_NORMAL, MODE_INSERT, MODE_SEARCH }; // search: the line after / ? or : is being typed
enum { PAT_MAX = 48, EXL_MAX = 100 };            // the longest pattern, and the longest line after :, in characters
// why a line after : failed, for whoever tells the hero: vim's own words (ex.c: ex_why)
enum { EXE_RANGE = 1, EXE_PAT, EXE_NOPAT, EXE_NOSUB, EXE_MARK, EXE_NAME, EXE_TRAIL, EXE_ARG, EXE_BANG, EXE_NORANGE, EXE_SELF, EXE_DEEP, EXE_REG, EXE_NOCMD, EXE_DELIM, EXE_NESTED, EXE_ZERO,
       EXE_GLOBAL, EXE_SLASH, EXE_MARKARG, EXE_EMPTY, EXE_INVARG, EXE_BADARG, EXE_NODELIM };
// why a search failed: nothing matches, there is no pattern yet, no word is under the cursor,
// or the pattern asks for something this engine does not read (see search.c).
// and why a jump to a mark failed: it is not set (or its row is gone), or it is a mark this engine does not keep.
// and a taking back that found nothing to take: u or U, and ^R
enum { MISS_PAT = 1, MISS_OLD, MISS_WORD, MISS_ODD, MISS_MARK, MISS_MARK_ODD, MISS_BACK, MISS_REDO };

// registers: 0 holds the last yank, 1-9 the last big cuts, then the small cut ("-), then a-z
// quote: "" typed out. bad: no register. colon and slash: ": and "/, the last line typed after : and the last pattern,
// which vim fills itself and only lets be read
enum { REG_SMALL = 10, REG_A = 11, REG_N = 37, REG_NONE = -1, REG_HOLE = -2, REG_QUOTE = -3, REG_BAD = -4, REG_COLON = -5, REG_SLASH = -6, REG_DOT = -7 };
enum { REG_POOL = 12288, UNDO_N = 64, UNDO_POOL = 16384, REC_MAX = 128 };
enum { JUMPS_KEEP = 16, JL_N = 100 }; // the jumps an object keeps note of. the jump list's length (JUMPLISTSIZE)
// q and @: the most keys one recording keeps (a register's row), the most a register may have waiting to play,
// and the most it may play for one key typed: a register that plays itself without failing stops there
enum { TAPE_MAX = BUF_COLS, AHEAD_MAX = 4096, PLAY_MAX = 1 << 16 };
// what had no room: a row for more letters, the page for more rows, a reel for more keys, a register for what was
// added to it, a play for that many keys at once, and the line after / ? or : for another key
enum { FULL_ROW = 1, FULL_PAGE, FULL_REEL, FULL_REG, FULL_PLAY, FULL_LINE };
enum { PACK_ROW = 1 + BUF_COLS * 3, PACK_MAX = BUF_ROWS * PACK_ROW }; // rows packed as: length byte, then the cells

typedef struct { uint16_t off, len; uint8_t rows; bool line, block; uint8_t width; } Reg; // rows 0: empty. line: whole rows. block: a column of text, width + 1 wide
// a block: rows top to bot, columns sc to ec. max: each row to its end ($), ec is then the longest row's length
typedef struct { int top, bot, sc, ec; bool max; } Blk;
// a named place. r < 0: not set. a mark may stand past the end of its row, or of the text: a jump to it
// then lands on the last character, or fails
typedef struct { int16_t r, c; } Spot;
enum { MARK_LOW = 26, MARK_N = 52, MARK_GONE = 1 << 20, MARK_EOL = 30000 }; // a-z, then A-Z. EOL: a row's end, whatever its length
// what vim saves for undo, as it saves it (undo.c: u_save): nold rows from row top, which the command left as nnew rows.
// the text is not put back from these (see Undo), but the marks are moved by them when u or ^R runs
typedef struct { uint8_t top, nold, nnew; } Saved;
enum { SAVED_N = BUF_ROWS + 4, SAVED_END = 255 }; // nnew while the command runs: the save reached the last row, so whatever stands below its top in the end
typedef struct {
  uint16_t off, len; uint8_t top, nold, nnew; bool bare_old, bare_new; Pos cur; // nold rows are stored, nnew rows stand in the buffer from row top
  Saved saved[SAVED_N]; // oldest first
  uint8_t nsaved;
  Spot mark[MARK_LOW];  // a-z as they stood before the command. after u, as they stood before the u
  Spot was[2];          // and the last selection, the same way (vim: uh_visual)
  uint8_t was_mode;
  int was_want;
} Undo;
// one command as typed, less its count and register. ins: where its typed text starts, 0 none.
// vis: it was typed over a selection, v V or ^V, and . runs it over one as big: rows of them, and cols along
// (on one row, or in a block: that many cells. on more: up to that column. WANT_END: up to the row's end)
typedef struct { uint8_t key[REC_MAX]; int n, count, reg, ins; bool up, ok; int vis, rows, cols; } Rec;
typedef struct { bool on, hex, oct; int uni, cc, i; } Lit; // ^V while writing: a number read so far, i digits of it (get_literal)

typedef struct {
  Buf buf;
  Pos cur;
  int want;            // the column j and k aim for
  bool held;           // the last stroke left it as it was. one that set it clears this, and :normal over rows reads it
  bool want_due;       // a name found for a range let go of it: whatever reads it next takes the cursor's column (w_set_curswant)
  int mode;
  int count, opcount;  // digits typed now, and digits typed before the operator. 0 = none
  int op;              // an operator waiting for its move (d c y), 0 none
  int force;           // dv dV d^V: the move is to be taken by the letter, by whole rows, or as a block's corners. 0 none
  bool force_one;      // and after d^V, the move was one whose cut always goes to register 1 (% / } and the like)
  int wait;            // a key waiting for one more key (f t F T g r " and i a after an operator), 0 none
  int find, find_ch;   // the last f t F T and its letter, for ; and ,
  char line[EXL_MAX + 1]; // the line after / ? or : as typed so far, and the key that opened it
  int line_dir;
  bool line_typed, line_lit; // a key of it came from the hand (not a register, not :normal). lit: ^V, the next key goes in as it is
  bool line_over;      // a key had no room on it and was dropped, and ^U has not emptied it since: enter runs none of it
  char pat[PAT_MAX + 1];  // the last pattern looked for, and which way (/ or ?), for n and N. it outlives the room
  int pat_dir;
  char spat[PAT_MAX + 1]; // the last pattern :s or :g used (vim's RE_SUBST)
  bool plast;          // and it was used after pat: a search with no pattern of its own takes it (vim's last_idx)
  bool off_line, off_end; // what came after the last /pat/, kept for n and N too (vim's spats[0].off): +N rows, or eN from the end
  int16_t off;         // and how far: rows, or letters (sN bN: from the start)
  char sub_old[EXL_MAX + 1]; // what the last :s wrote, as typed (old_sub), and whether there was one
  bool sub_had;
  char sub_prev[EXL_MAX + 1]; // and with its ~ filled in, for the next ~ (reg_prev_sub)
  bool sub_all, sub_err, sub_count, sub_ic; // the flags of the last :s, which & keeps: g, not e, n, i (I takes it off)
  char cmd_last[EXL_MAX + 1]; // the last line typed after :, for @: (last_cmdline)
  char cmd_new[EXL_MAX + 1];  // a line typed after : that is to become it, when a line next runs to its end. empty: none (new_last_cmdline)
  int ex_err;          // why the last line after : failed, EXE_*. whoever reads it clears it
  int norm_depth;      // :normal running inside :normal, so many deep
  bool gbusy, gline;   // :g is running its command on each row it marked. gline: a :s in it means the cursor ends on a first thing
  int miss;            // why a search, a jump to a mark or a taking back just came to nothing, MISS_*. whoever reads it clears it
  int miss_mark;       // and the mark that jump named
  int miss_by;         // and the key that asked, ' or `, when it was a plain move. 0 when an operator was waiting on it
  Spot mark[MARK_N];   // a-z die with their row and come back with u. A-Z only move
  Spot pc, pc_was;     // where the last jump began, for '' and ``. and what that was before, should the jump go nowhere
  Spot jl[JL_N];       // the jump list: where each jump began, the latest last. ^O walks back along it, ^I on again
  int jl_n, jl_at;     // how many, and where ^O ^I stand in it (jl_n: past the end, at the newest)
  bool jl_lost;        // an object made more jumps than it kept note of: the list is not vim's now
  bool rolled;         // a count came before a mark's jump: nvim rolls its window to where it stood when the mark was made, and H M L there are not this engine's
  Spot span[2];        // '[ and ']: where the text the last command changed or copied begins and ends. they stay put as the text moves
  Spot stop;           // '^: where insert mode was last left. it moves with the rows, as a-z do
  Pos ins_from;        // where the writing now going on began (Insstart): '[ once it is over
  int mark_ch;         // the letter typed after ' or `
  int via;             // the move that carried the cursor in the last command, 0 if it was not a plain move
  int vis;             // a selection is open: v by the letter, V by the row, K_CTRL_V a block. 0: none
  Pos vis_at;          // its other end, where it began. o swaps the two
  bool vis_redo;       // . is running a command over a selection it has just laid out
  bool vis_gn;         // an operator takes what gn lit: . does it again by its keys, not by the selection's size
  Spot was[2];         // the last selection, for gv: where it began and where the cursor stood. was[0].r < 0: none yet
  int was_mode, was_want; // and its kind, and the column it aimed for
  bool hexup;             // ^A writes hex letters in capitals: the last letter of a number it cut was one (a static in vim)
  int vis_orig;         // vim's VIsual_mode_orig: a kind . left behind when it took rows whole. the next gv opens that kind. 0: none
  int vis_kind;        // vim's VIsual_mode: the kind of the last selection, as the last command left it. . over I or A reads it
  int lit;             // the kind of selection the last command worked on, 0 if it worked on none
  int vis_w;           // . is laying out a block: how many columns wide
  int sel_mode, sel_rows, sel_cols; // the last selection an operator worked on, for a count before v V ^V (resel_VIsual). mode 0: none
  int svcol, evcol;    // the columns vim's operator last measured, start and end. it keeps them from one command to the next
  // I A c over a block: at esc, what was written on its top row goes on every row (op_insert, op_change).
  // op 0: none. col len: the top row's part of the block. pre: the length of the row past it (c: of the row).
  // at: where the block's top row begins, where the cursor goes back to. from: where the writing began.
  // ind: how many blanks led the top row then: vim reads more leading blanks after as indent that kicked in
  struct { int op, col, len, pre, at, from, ind, rows; Blk k; } bins; // rows: how many the text had when the writing began
  uint64_t keys;       // bit per SK_* the hero owns
  uint64_t used;       // bit per SK_* that had a part in the stroke being made. whoever reads it clears it when a new one begins
  int locked;          // SK_* the last key needed and did not have
  char show[12];       // pending keys, for the status line
  uint8_t full;        // a command was refused for lack of room, and what had none: FULL_ROW and the rest. whoever reads it clears it
  uint32_t spilt;      // named registers emptied to make room for another, a bit each from a. whoever reads it clears it
  bool wart;           // a vim slip met, where this engine does the plain thing on purpose: . repeated a change whose
                       // command failed (vim would run the typed text as commands, this types nothing), or a block's
                       // c was written onto rows that a backspace had pulled up (vim's u then misses the last of them,
                       // this one puts them all back), or a . of ~ p P played with keys still to come (nvim then drops
                       // them), or // ?? with only :s's pattern held (vim looks for that one, but keeps an empty
                       // pattern that n then finds everywhere, do_search), or g& after an operator (the :s runs, and
                       // the operator takes the jump by the kind of whatever move came last), or a column of vim's
                       // gone stale: after a block join took the last row, or a g~~ changed no letter (it goes on
                       // by a column it measured on the way and never let go of). whoever reads it clears it

  bool gap;            // a command vim has and this engine leaves out on purpose was asked for. whoever reads it clears it
  bool rewound;        // u or ^R just put rows back, and each says so itself (Line.back). whoever reads it clears it
  bool unrow;          // U just traded a row for the one it kept: a taking back too. whoever reads it clears it

  int reg;             // the register named for this command, REG_NONE when none was
  bool reg_up;         // named in capitals: add to it
  int reg_last;        // the register p uses when none is named
  Reg regs[REG_N];
  uint8_t rpool[REG_POOL];
  int rused;

  Undo un[UNDO_N];     // changes, oldest first. the first un_at are done, the rest undone
  int un_n, un_at;
  uint8_t upool[UNDO_POOL];
  int uused;
  Buf ubase;           // the text before the command now running
  bool uopen, uforce;  // uforce: the command counts as a change even if the text came out the same
  bool ufresh;         // this key closed a command and its record is the newest: undo_amend may fold more into it
  Pos ucur;            // where undo puts the cursor back
  Line uline;          // for U: a row as it stood before a change saved it alone (u_saveline), kept by its number
  int uline_r, uline_col; // which row, -1 none, and where the cursor stood in it then
  Saved usaved[SAVED_N]; // what the command now running has saved, oldest first
  int usaved_n;
  int upend, ulines;   // the save whose nnew is not known yet, -1 none, and how many rows the text had when it was made
  Spot umark[MARK_LOW]; // a-z as they stood when the command began
  Spot uwas[2];         // and the last selection, as it stood when the command first saved for undo
  int uwas_mode, uwas_want;

  Rec rec, dot;        // the command being typed, and the last change, for .
  bool dot_lost;       // the last change had more keys than rec holds: . cannot do it again as vim's would
  int ins_cmd, ins_n;  // insert mode: the key that began it, and how many times its text goes in
  Lit ins_lit;         // ^V was typed while writing: the keys after it make one letter
  int ins_reg;         // ^R was typed while writing: the next key names a register. 2: ^R^R, its text as it is
  int ins_last;        // the key typed before this one while writing (0^D reads it)
  int ins_row;         // the row it began on: a backspace that joins that row to the one above saves both for undo
  uint8_t li[REC_MAX]; // the last writing, for ^A ". @. (last_insert): its keys as vim keeps them, an enter a line feed, less the esc
  int li_n, li_has;    // li_has: 0 none yet, 1 kept, -1 too long to keep
  uint8_t rstack[2 * BUF_ROWS * (BUF_COLS + 1)]; // what R and r wrote over, for a backspace in R to put back (vim's replace stack)
  int rsp;
  // q and @. what q records is the keys as typed, a backspace as vim writes it down (0x80 k b). what @ plays waits
  // in ahead, as in vim's typeahead, the next key last: a failure drops the rest (flush_buffers)
  int taping;          // the register q is writing into, -1 none
  char tape_as;        // and its name as typed, for the bottom line
  bool tape_up, tape_full; // named in capitals: add to it. full: more keys than a register's row holds
  uint8_t tape[TAPE_MAX];
  int tape_n;
  uint8_t ahead[AHEAD_MAX];
  int ahead_n;
  int played;          // the register @@ plays again (its key), 0 none
  bool playing;        // the key running came from a register: q does nothing (reg_executing)
  bool uhold, uheld;   // a register is playing: all its commands make one change for u. held: one has saved
  Pos uhold_cur;       // and where u puts the cursor back, as that first command set it
  bool ins_save;       // nothing has been typed yet: the first key that changes the text saves its row
} Vi;

void vi_init(Vi *v);         // an empty buffer, no keys owned, no history
void vi_fresh(Vi *v);        // forget undo history (after loading new text). the marks stay: mark_reset drops them
void vi_reset(Vi *v);        // drop anything half typed
bool vi_idle(const Vi *v);   // nothing half typed
void vi_want(Vi *v);         // the column j and k aim for, read anew if a name found for a range let go of it
int vi_key(Vi *v, int key);  // returns EV_* bits
bool vi_hooked(const Vi *v); // the last command was a find (f t F T ; ,) that moved the cursor
bool vi_called(const Vi *v); // the last command was a search (/ ? n N * #) that found its match, be it right where the cursor stood
bool vi_marked(const Vi *v); // the last command was a jump to a mark (' or `) that got there, be it right where the cursor stood
const char *ex_why(int err);  // EXE_* in the game's words, vim's number for it last
enum { SORT_GAP = -128 };
// :sort's order for rows r1..r2: the rows to keep, counted from r1, into to. how many, or -EXE_* or SORT_GAP
int sort_order(const Vi *v, int r1, int r2, bool rev, char *arg, char **next, uint8_t *to);
// the cells a selection covers on row r: from column *a up to, not with, column *z. z one past the row's
// length: the row's end is taken too. false: no selection is open, or it does not reach that row
bool vi_lit(const Vi *v, int r, int *a, int *z);
// where one move would take the cursor from where it stands, without making it. cmd g: gg. ch: the letter
// for f t F T. false: the hero does not hold the key, or the move fails, or it goes nowhere
bool vi_peek(Vi *v, int cmd, int n, bool counted, int ch, Pos *to);

// motions (motion.c). each moves *p and says whether vim would call it a success
bool mot_left(const Buf *b, Pos *p, int n);
bool mot_right(const Buf *b, Pos *p, int n);
bool mot_down(const Buf *b, Pos *p, int n);
bool mot_up(const Buf *b, Pos *p, int n);
bool mot_word(const Buf *b, Pos *p, int n, bool big, bool eol);
bool mot_back(const Buf *b, Pos *p, int n, bool big);
bool mot_end(const Buf *b, Pos *p, int n, bool big, bool stop, bool empty);
bool mot_bend(const Buf *b, Pos *p, int n, bool big);
int mot_inc(const Buf *b, Pos *p); // one cell on, over row ends: 0 moved, 2 onto a row's end, 1 onto the next row, -1 no more
int mot_dec(const Buf *b, Pos *p); // one cell back: 0 moved, 1 onto the end of the row above, -1 no more
int mot_incl(const Buf *b, Pos *p); // the same, and never left on a row's end unless the buffer ends there
int mot_decl(const Buf *b, Pos *p);
int mot_first(const Buf *b, int r); // the column of a row's first non-blank
bool mot_parabreak(const Buf *b, int r); // the row begins a paragraph: empty, or an nroff macro
bool mot_sent(const Buf *b, Pos *p, int n, bool fwd); // ( ). *p may be left on a row's end
bool mot_find(const Buf *b, Pos *p, int n, int ch, bool fwd, bool till, bool again);
int mot_para(const Buf *b, Pos *p, int n, bool fwd, int what, bool both, bool *incl); // { } with what 0, [[ ]] [] ][ with { or }. 0: no
bool mot_match(const Buf *b, Pos *p);
bool mot_pair(const Buf *b, Pos *p, int init, int find, bool back, bool smart, bool esc);

// text objects (textobj.c): iw a( i" ap and the rest. which: i or a. false: there is none here,
// and *z is where the failed search leaves the cursor.
// s: a selection is open, from s->at to cur, of kind s->mode. the object stretches it, or takes its place:
// *z is then where the cursor goes, and s says where the other end and the kind end up. NULL: none is open
typedef struct { Pos at; int mode; } Sel;
typedef struct { Pos at[JUMPS_KEEP]; int n; } Jumps; // the jumps an object made on its way, n of them: the last JUMPS_KEEP kept, the latest last
bool obj_find(const Buf *b, Pos cur, int which, int kind, int n, Pos *a, Pos *z, bool *incl, bool *line, Sel *s, Jumps *j);
bool obj_sent(const Buf *b, Pos cur, bool around, int n, Pos *a, Pos *z, bool *incl, Sel *s, Jumps *j);

// search (search.c). the pattern is the one last set
bool find_set(Vi *v, int dir, const char *typed);        // the line typed after / or ? becomes the pattern. false: nothing to look for
bool find_star(Vi *v, int cmd, bool whole);               // * and #: the word under or after the cursor becomes the pattern, whole: in \< \>. false: no word
bool find_ident(const Buf *b, Pos p, int *at, int *n);    // that word: its first column and its length
// the nth match from p, moved by the offset. rev: against the pattern's own way. again: n or N. *line: the offset
// was rows. 0: none, p stays. -1: not read here
int find_go(const Vi *v, Pos *p, int n, bool rev, bool again, bool *line);
// the same in two steps, for whoever looks many times over one page: the matches on it, then the walk from one to the next.
// end: 0 when the walk along the row meets no match at that column, else one more than where the one it meets ends.
// any: the row holds one
typedef struct { uint8_t end[BUF_ROWS][BUF_COLS + 1]; bool any[BUF_ROWS]; } Hits;
bool find_map(const Vi *v, Hits *h);                                   // false: no pattern, one that is not read here, or one too slow to try
// the nth match from p. past: the cursor may rest on a row's end, as it may with a selection open. tail: on the last
// letter of the match (the e offset). false: none, p stays
bool find_step(const Buf *b, const Hits *h, Pos *p, int n, bool back, bool past, bool tail);
// gn gN: *cur and *at become the ends of the match to light (*at kept when a selection is open). 0: none, -1: too much to try
int find_gn(const Vi *v, int n, bool fwd, Pos *cur, Pos *at);
// the offset after a closing / or ? (do_search): +N -N N rows, and with opt (a search typed in normal mode) eN sN bN
// letters from the end or the start. it is kept in v for n. returns what follows it
const char *find_off(Vi *v, const char *p, bool opt);
const char *find_pat(const Vi *v);                        // the pattern n would look for: the last one used, which may be :s's
const char *find_used(const Vi *v);                       // the last one used, and no other: what "/ holds
void find_last(Vi *v);                                     // a search with none of its own takes that one up: it is the search pattern now
// the pattern typed after a sign (/ ? or the one :s and :g open with), up to that sign again, which a set may hold
// (vim: skip_regexp). after ?, \? is a plain ?. out gets the pattern (NULL: not wanted). returns how far it ran. -1: too long, or a set not read here
int find_scan(const char *s, int dir, char *out);
bool find_read(const char *pat);                           // false: the pattern holds something this engine does not read
// the matches on one row, as Hits keeps them, for :g and a search after :. 1: a match. 0: none at all. -1: not
// read here, or too much to try
int find_row(const char *pat, const Line *l, uint8_t end[BUF_COLS + 1]);
// the first match from column c on, for :s (vim_regexec_multi): where it and each group begin and end, group 0 the
// whole match, -1 a group that took nothing. 1: found. 0: none. -1: not read here, or too much to try
enum { GROUPS = 10 };
typedef struct { int16_t m[GROUPS], e[GROUPS]; } Groups;
int find_next(const char *pat, bool ic, const Line *l, int c, Groups *at);

// marks (mark.c)
int mark_index(int key);                                  // a-z: 0-25, A-Z: 26-51, else -1
void mark_reset(Vi *v);                                   // no marks, and '' leads to where the cursor stands
void mark_jump(Vi *v);                                    // a jump begins here: '' will lead back
void mark_jumps(Vi *v, const Jumps *j);                   // the jumps an object made, as if made one by one
bool mark_jumplist(Vi *v, int n, Spot *to);               // ^O ^I: n along the jump list (back when < 0). false: it runs out
void mark_check(Vi *v);                                   // a command is over. a jump that went nowhere leaves '' as it was
bool mark_get(const Vi *v, int key, Spot *at);            // where ' or ` and this key lead. false: nowhere, and why is in *at.r (MISS_*)
void mark_rows(Vi *v, int r1, int r2, int by, int after); // rows r1..r2 moved by `by` (MARK_GONE: cut), every row below by `after`
void mark_cols(Vi *v, int r, int rows, int cols, int gone); // row r became part of the row `rows` away: its marks move that far and `cols` along. gone: the blanks it lost in front
void mark_span(Vi *v, Pos a, Pos z);                      // '[ and '] are set: the last command's text ran from a to z
Pos mark_dec(const Buf *b, Pos p);                        // one cell back, onto the end of the row above from a row's start (dec)
Pos mark_decl(const Buf *b, Pos p);                       // the same, and from a row's start onto the last letter of the row above, not past it (decl)

// operators (op.c). a is where the range starts, z where the move ended. each returns EV_* bits
typedef struct { Pos a, z; bool incl, line, one, vis, keep; } Range; // one: a move whose cut always goes to register 1. vis: it was a selection.
// keep: an exclusive end in a row's first column stays there (d and c after <BS> onto the row above: CA_NO_ADJ_OP_END)
int op_run(Vi *v, int op, Range g);           // d c y, and > <
int num_add(Vi *v, bool sub, int n); // ^A ^X: n more or less on the number here (num.c)
int num_over(Vi *v, bool sub, bool more, int n, Range g, const Blk *k); // and over a selection's rows, k for a block. more: g^A g^X
char op_letter(int op, int ch, char was); // a letter after r (to ch), ~ u U (its case) or ? (rot13)
int op_put(Vi *v, bool before, int n, bool end); // p P, and gp gP: end
enum { PUT_PLAIN, PUT_ROWS, PUT_SPLIT, PUT_END = 8 }; // PUT_END, with any of them: the cursor goes just past what came in (gp)
int op_pour(Vi *v, const Reg *g, const uint8_t *text, bool before, int n, int how, Pos *first, Pos *last); // p P with a register read earlier
int op_join(Vi *v, int n, bool spaces);       // J, and gJ: no spaces
int op_tilde(Vi *v, int n);                   // ~
int op_replace(Vi *v, int ch, int n);         // r
int op_over(Vi *v, int op, int ch, Range g);  // r ~ u U over a selection. ch: the letter for r
enum { SHIFT_W = 2 };                         // the blanks one > or < moves a row by: vim's 'shiftwidth', with 'expandtab'
// > < over rows r1..r2, or the block k, amount times. top: the cursor goes to the first row's first thing (>>), else to
// the last row (:>). '[ goes to from. it saves for undo, with the cursor where it stands
int op_shift(Vi *v, bool left, int amount, int r1, int r2, Pos from, const Blk *k, bool top);

// insert mode (insert.c)
int ins_begin(Vi *v, int cmd, int n);         // i a I A o O, or c once its cut is done (cmd 'c')
int ins_key(Vi *v, int key);
int ins_again(Vi *v, int cmd, int count, bool no_esc, int tail); // the last writing typed again: ^A ". (stuff_inserted)
void ins_over(Vi *v, int was);                 // a letter written over in place, by R or r: was is what stood there, 0 none

// registers (reg.c)
void reg_set(Vi *v, bool cut, bool big, const uint8_t *data, int len, int rows, bool line, int width); // width >= 0: a block that wide less one
bool reg_read(const Vi *v, Reg *g, uint8_t *text); // the same, copied out into text (REG_POOL bytes), for whoever changes the registers before putting. false: nothing
int reg_name(int key);                        // the register a key names after ", less than REG_QUOTE when none
bool reg_tape(Vi *v, int i, bool up, const uint8_t *keys, int n); // what q recorded, as one row of text. false: too long
int reg_keys(const Vi *v, int i, int *out, int cap); // register i read as keys, rows ending in a line feed. -1: empty, -2: too long
int pack_cells(const Cell *c, int n, uint8_t *out);
bool pool_put(uint8_t *pool, int cap, int *used, int off, int old, const uint8_t *data, int n);

// undo (undo.c)
void undo_open(Vi *v);                        // a command that may change the text begins
void undo_save(Vi *v, int top, int n, int after); // it is about to change n rows from row top, as vim's u_save is told.
                                              // after: how many rows will stand there instead, -1 when only the end will tell
void undo_close(Vi *v);                       // it is over: remember what it changed
void undo_keep(Vi *v, int r, Pos at);         // U keeps row r as it stands, vim's cursor at at. undo_save does it for one row, after unknown
void undo_forget_line(Vi *v);                 // U has no row to put back now: rows came or went (u_clearline)
int undo_line(Vi *v);                         // U: the row kept and the row there now trade places (u_undoline)
bool undo_step(Vi *v, bool redo);             // false: nothing to undo
void undo_amend(Vi *v);                       // the world changed the text because of the command just over: its record takes that in

// visual mode (visual.c)
enum { CMD_GG = 'g' << 8 | 'g', CMD_GV = 'g' << 8 | 'v', CMD_GI = 'g' << 8 | 'i', CMD_GE = 'g' << 8 | 'e', CMD_GEE = 'g' << 8 | 'E', CMD_GJ = 'g' << 8 | 'J', CMD_GP = 'g' << 8 | 'p', CMD_GPP = 'g' << 8 | 'P', CMD_GROT = 'g' << 8 | '?', CMD_GII = 'g' << 8 | 'I', CMD_GUND = 'g' << 8 | '_', CMD_GSTAR = 'g' << 8 | '*', CMD_GHASH = 'g' << 8 | '#', CMD_GN = 'g' << 8 | 'n', CMD_GNN = 'g' << 8 | 'N', CMD_GCA = 'g' << 8 | 1, CMD_GCX = 'g' << 8 | 24, CMD_OBJ = 1 << 16 }; // g^A g^X: ^A is 1, ^X 24. an object is CMD_OBJ | i or a << 8 | its key
enum { VIS_MOVE = -1 };
// a whole command typed while a selection is open, or v V gv typed when none is. key: its last key (the letter for r).
// n: its count.
// returns EV_* bits, or VIS_MOVE: it is a move like any other, for normal.c to make
int vis_key(Vi *v, int cmd, int key, int n, bool counted);
int vis_gn(Vi *v, int op, Pos from);          // the operator waiting takes the match gn has lit
// d^V: the two ends of a move become a block's corners and op works on it as if it had been drawn. want: the column aimed for.
// empty: an exclusive move that went nowhere, which d cuts nothing of and c only writes at
int vis_forced(Vi *v, int op, Pos from, Pos to, int want, bool empty);
void vis_redo(Vi *v, const Rec *d);           // . lays out a selection as big as the one the command was typed over

// block mode (block.c). op: d c y r ~ u U I A over block k, the cursor on its top row. ch: the letter for r. n: the count for I A
int blk_run(Vi *v, int op, int ch, int n, Blk k);
int blk_put(Vi *v, const Reg *g, const uint8_t *text, bool before, int n, Pos *first, Pos *last); // a block register put at the cursor
// a plain run of text p P put over a block goes on its other rows too, rows top+1 to bot, at column col
bool blk_spread(Vi *v, const uint8_t *text, int n, int col, int top, int bot);
void blk_esc(Vi *v, bool cut);                // insert mode is over: I A c spread what was written to every row. cut: ^C, they do not

// normal.c, for the other modes
int vi_gate(Vi *v, int cmd);                  // 0 when the hero may use the command, else the event to return. -1: no such command
void vi_rec(Vi *v, int key);
void vi_commit(Vi *v);                        // the command just typed is now what . repeats
int vi_finish(Vi *v, int ev);
int vi_undo(Vi *v, int n, bool redo);         // u and ^R, n times. EV_* bits
bool vi_setmark(Vi *v, int key);              // m and a key: the cursor's place becomes that mark. false: no such mark here
int vi_norm(Vi *v, const char *keys);         // :normal: the keys typed as commands, then esc for one left half typed. EV_* bits

// ex (ex.c): the line after :
int ex_enter(Vi *v);                          // enter was typed on it. EV_* bits, the command over
int ex_do(Vi *v, const char *line);           // a line run as & and g& run theirs: not typed, so never the host's
int vis_colon(Vi *v);                         // : with a selection open: it closes, and the line begins '<,'>
