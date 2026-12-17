// registers: where cut and yanked text waits. all of them share one pool, so none has a size of its own.
// which register a cut or a yank lands in is vim's rule (ops.c: op_delete, op_yank).
#include "vi.h"
#include "cell.h"
#include <string.h>

int pack_cells(const Cell *c, int n, uint8_t *out) {
  out[0] = (uint8_t)n;
  memcpy(out + 1, c, (size_t)n * sizeof(Cell));
  return 1 + n * (int)sizeof(Cell);
}

bool pool_put(uint8_t *pool, int cap, int *used, int off, int old, const uint8_t *data, int n) {
  if (*used - old + n > cap) return false;
  memmove(pool + off + n, pool + off + old, (size_t)(*used - off - old));
  if (n) memcpy(pool + off, data, (size_t)n);
  *used += n - old;
  return true;
}

int reg_name(int k) {
  if (k >= 'a' && k <= 'z') return REG_A + k - 'a';
  if (k >= 'A' && k <= 'Z') return REG_A + k - 'A';
  if (k >= '0' && k <= '9') return k - '0';
  if (k == '-') return REG_SMALL;
  if (k == '_') return REG_HOLE;
  if (k == '"') return REG_QUOTE;
  if (k == ':') return REG_COLON;
  if (k == '/') return REG_SLASH;
  if (k == '.') return REG_DOT;
  return REG_BAD;
}

static void drop(Vi *v, int i) {
  Reg *g = &v->regs[i];
  if (!g->rows) return;
  pool_put(v->rpool, REG_POOL, &v->rused, g->off, g->len, NULL, 0);
  for (int k = 0; k < REG_N; k++)
    if (v->regs[k].rows && v->regs[k].off > g->off) v->regs[k].off -= g->len;
  *g = (Reg){0};
}

// when the pool is full it makes room. the oldest cuts go first, then the small cut and the last copy, which nobody
// named, and the named ones last of all, from z down: each of those that goes is noted. spare: the named ones are
// not to go for this, and with no room without them nothing is kept, and nothing given up. kind: line, block and width
static bool store(Vi *v, int i, const uint8_t *data, int len, int rows, Reg kind, bool spare) {
  static const int8_t unnamed[] = {9, 8, 7, 6, 5, 4, 3, 2, 1, REG_SMALL, 0};
  drop(v, i);
  int room = REG_POOL - v->rused;
  for (size_t k = 0; spare && k < sizeof unnamed; k++) room += v->regs[unnamed[k]].len;
  if (spare && room < len) return false;
  for (size_t k = 0; k < sizeof unnamed && v->rused + len > REG_POOL; k++)
    if (unnamed[k] != i) drop(v, unnamed[k]);
  for (int k = REG_N - 1; k >= REG_A && v->rused + len > REG_POOL; k--) {
    if (k == i || !v->regs[k].rows) continue;
    v->spilt |= 1u << (k - REG_A);
    drop(v, k);
  }
  if (v->rused + len > REG_POOL || rows > 255) return false;
  memcpy(v->rpool + v->rused, data, (size_t)len);
  v->regs[i] = (Reg){(uint16_t)v->rused, (uint16_t)len, (uint8_t)rows, kind.line, kind.block && !kind.line, kind.width};
  v->rused += len;
  return true;
}

// a register named in capitals grows: rows are added, or the text runs on from its last row.
// it keeps its kind and width, unless whole rows join it: then it holds rows. false: no room, and it keeps what it had
static bool append(Vi *v, int i, const uint8_t *data, int len, int rows, Reg kind) {
  const Reg *g = &v->regs[i];
  if (!g->rows) return store(v, i, data, len, rows, kind, false);
  uint8_t tmp[REG_POOL];
  if (g->len + len > REG_POOL || g->rows + rows > 255) return false;
  memcpy(tmp, v->rpool + g->off, g->len);
  int n = g->len, total = g->rows + rows;
  if (g->line || kind.line || g->block) {
    memcpy(tmp + n, data, (size_t)len);
    n += len;
  } else { // both are runs of text: the new one carries on from the old one's last row
    int last = 0;
    for (int r = 0; r < g->rows - 1; r++) last += 1 + tmp[last] * (int)sizeof(Cell);
    if (tmp[last] + data[0] > BUF_COLS) return false;
    tmp[last] = (uint8_t)(tmp[last] + data[0]);
    memcpy(tmp + n, data + 1, (size_t)(len - 1));
    n += len - 1;
    total--;
  }
  return store(v, i, tmp, n, total, (Reg){.line = g->line || kind.line, .block = g->block, .width = g->width}, false);
}

void reg_set(Vi *v, bool cut, bool big, const uint8_t *data, int len, int rows, bool line, int width) {
  Reg kind = {.line = line, .block = width >= 0, .width = (uint8_t)(width > 0 ? width : 0)};
  if (v->reg == REG_HOLE || v->reg == REG_COLON || v->reg == REG_SLASH || v->reg == REG_DOT) return; // the last three are read only: see run
  int named = v->reg == REG_QUOTE ? 0 : v->reg; // "" typed out writes to register 0
  if (named != REG_NONE) {
    if (!(v->reg_up ? append(v, named, data, len, rows, kind) : store(v, named, data, len, rows, kind, false))) v->full = FULL_REG; // vim's registers have no end
    v->reg_last = named;
  }
  if (!cut) {
    if (named == REG_NONE) {
      store(v, 0, data, len, rows, kind, false);
      v->reg_last = 0;
    }
    return;
  }
  if (big) { // a cut with a row end in it, or made by % { }: the numbered registers shift down, it becomes 1
    drop(v, 9);
    for (int k = 9; k > 1; k--) v->regs[k] = v->regs[k - 1];
    v->regs[1] = (Reg){0};
    // a cut that has its own bottle is kept here too, but never at a named bottle's cost: its own would be the next to go
    if (store(v, 1, data, len, rows, kind, named != REG_NONE) && !v->reg_up) v->reg_last = 1;
  }
  if (named == REG_NONE && !line && rows == 1) { // a cut within one row with no register named: the small register
    store(v, REG_SMALL, data, len, rows, kind, false);
    v->reg_last = REG_SMALL;
  }
}

// a recording: the keys as one row of text (stuff_yank). added to a register, it runs on from the last row, whatever
// the register held
bool reg_tape(Vi *v, int i, bool up, const uint8_t *keys, int n) {
  const Reg *g = &v->regs[i];
  uint8_t tmp[REG_POOL];
  int len = 0, rows = 1, last = 0;
  Reg kind = {0};
  if (up && g->rows) {
    memcpy(tmp, v->rpool + g->off, g->len);
    len = g->len;
    rows = g->rows;
    kind = *g;
    for (int r = 0; r < rows - 1; r++) last += 1 + tmp[last] * (int)sizeof(Cell);
  } else {
    tmp[len++] = 0;
  }
  if (tmp[last] + n > BUF_COLS || len + n * (int)sizeof(Cell) > REG_POOL) return false;
  tmp[last] = (uint8_t)(tmp[last] + n);
  for (int k = 0; k < n; k++, len += (int)sizeof(Cell)) memcpy(tmp + len, &(Cell){(char)keys[k], 0, 0}, sizeof(Cell));
  return store(v, i, tmp, len, rows, kind, false);
}

int reg_keys(const Vi *v, int i, int *out, int cap) {
  const Reg *g = i >= 0 && i < REG_N ? &v->regs[i] : NULL;
  if (!g || !g->rows) return -1;
  const uint8_t *p = v->rpool + g->off;
  int n = 0;
  for (int r = 0; r < g->rows; r++) {
    int len = *p++;
    Cell c[BUF_COLS];
    memcpy(c, p, (size_t)len * sizeof(Cell));
    p += len * (int)sizeof(Cell);
    for (int k = 0; k < len; k++) {
      int key = (uint8_t)c[k].ch;
      if (key == 0x80) { // a key vim writes down in three bytes: the backspace is the only one a hero can type
        if (k + 2 >= len || c[k + 1].ch != 'k' || c[k + 2].ch != 'b') return -2;
        key = K_BS;
        k += 2;
      }
      if (n == cap) return -2;
      out[n++] = key;
    }
    if (r < g->rows - 1 || g->line) {
      if (n == cap) return -2;
      out[n++] = K_NL;
    }
  }
  return n;
}

// what p would put, NULL when nothing
static const Reg *reg_get(const Vi *v) {
  int i = v->reg == REG_NONE || v->reg == REG_QUOTE ? v->reg_last : v->reg;
  if (i < 0 || i >= REG_N || !v->regs[i].rows) return NULL;
  return &v->regs[i];
}

bool reg_read(const Vi *v, Reg *g, uint8_t *text) {
  if (v->reg == REG_HOLE) { // the black hole pours one empty run of text, as vim's does
    *g = (Reg){.len = 1, .rows = 1};
    text[0] = 0;
    return true;
  }
  if (v->reg == REG_COLON || v->reg == REG_SLASH) { // one run of text: the line or the pattern, none when there is none yet
    const char *s = v->reg == REG_COLON ? v->cmd_last : find_used(v);
    Cell c[BUF_COLS];
    int n = (int)strlen(s);
    if (!n || n > BUF_COLS) return false;
    for (int k = 0; k < n; k++) c[k] = (Cell){s[k], 0, 0};
    *g = (Reg){.len = (uint16_t)pack_cells(c, n, text), .rows = 1};
    return true;
  }
  const Reg *have = reg_get(v);
  if (!have) return false;
  *g = *have;
  memcpy(text, v->rpool + g->off, g->len);
  return true;
}
