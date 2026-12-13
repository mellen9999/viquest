// registers: where cut and yanked text waits. all of them share one pool, so none has a size of its own.
// which register a cut or a yank lands in is vim's rule (ops.c: op_delete, op_yank).
#include "vi.h"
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
  return REG_QUOTE - 1;
}

static void drop(Vi *v, int i) {
  Reg *g = &v->regs[i];
  if (!g->rows) return;
  pool_put(v->rpool, REG_POOL, &v->rused, g->off, g->len, NULL, 0);
  for (int k = 0; k < REG_N; k++)
    if (v->regs[k].rows && v->regs[k].off > g->off) v->regs[k].off -= g->len;
  *g = (Reg){0};
}

// when the pool is full the oldest cuts go first, then the named ones from z down. kind: line, block and width
static bool store(Vi *v, int i, const uint8_t *data, int len, int rows, Reg kind) {
  drop(v, i);
  for (int k = 9; k >= 1 && v->rused + len > REG_POOL; k--)
    if (k != i) drop(v, k);
  for (int k = REG_N - 1; k >= 0 && v->rused + len > REG_POOL; k--)
    if (k != i) drop(v, k);
  if (v->rused + len > REG_POOL || rows > 255) return false;
  memcpy(v->rpool + v->rused, data, (size_t)len);
  v->regs[i] = (Reg){(uint16_t)v->rused, (uint16_t)len, (uint8_t)rows, kind.line, kind.block && !kind.line, kind.width};
  v->rused += len;
  return true;
}

// a register named in capitals grows: rows are added, or the text runs on from its last row.
// it keeps its kind and width, unless whole rows join it: then it holds rows
static void append(Vi *v, int i, const uint8_t *data, int len, int rows, Reg kind) {
  const Reg *g = &v->regs[i];
  if (!g->rows) {
    store(v, i, data, len, rows, kind);
    return;
  }
  uint8_t tmp[REG_POOL];
  if (g->len + len > REG_POOL) return;
  memcpy(tmp, v->rpool + g->off, g->len);
  int n = g->len, total = g->rows + rows;
  if (g->line || kind.line || g->block) {
    memcpy(tmp + n, data, (size_t)len);
    n += len;
  } else { // both are runs of text: the new one carries on from the old one's last row
    int last = 0;
    for (int r = 0; r < g->rows - 1; r++) last += 1 + tmp[last] * (int)sizeof(Cell);
    if (tmp[last] + data[0] > BUF_COLS) return;
    tmp[last] = (uint8_t)(tmp[last] + data[0]);
    memcpy(tmp + n, data + 1, (size_t)(len - 1));
    n += len - 1;
    total--;
  }
  store(v, i, tmp, n, total, (Reg){.line = g->line || kind.line, .block = g->block, .width = g->width});
}

void reg_set(Vi *v, bool cut, bool big, const uint8_t *data, int len, int rows, bool line, int width) {
  Reg kind = {.line = line, .block = width >= 0, .width = (uint8_t)(width > 0 ? width : 0)};
  if (v->reg == REG_HOLE) return;
  int named = v->reg == REG_QUOTE ? 0 : v->reg; // "" typed out writes to register 0
  if (named != REG_NONE) {
    if (v->reg_up) append(v, named, data, len, rows, kind);
    else store(v, named, data, len, rows, kind);
    v->reg_last = named;
  }
  if (!cut) {
    if (named == REG_NONE) {
      store(v, 0, data, len, rows, kind);
      v->reg_last = 0;
    }
    return;
  }
  if (big) { // a cut with a row end in it, or made by % { }: the numbered registers shift down, it becomes 1
    drop(v, 9);
    for (int k = 9; k > 1; k--) v->regs[k] = v->regs[k - 1];
    v->regs[1] = (Reg){0};
    store(v, 1, data, len, rows, kind);
    if (!v->reg_up) v->reg_last = 1;
  }
  if (named == REG_NONE && !line && rows == 1) { // a cut within one row with no register named: the small register
    store(v, REG_SMALL, data, len, rows, kind);
    v->reg_last = REG_SMALL;
  }
}

bool reg_read(const Vi *v, Reg *g, uint8_t *text) {
  if (v->reg == REG_HOLE) { // the black hole pours one empty run of text, as vim's does
    *g = (Reg){.len = 1, .rows = 1};
    text[0] = 0;
    return true;
  }
  const Reg *have = reg_get(v);
  if (!have) return false;
  *g = *have;
  memcpy(text, v->rpool + g->off, g->len);
  return true;
}

const Reg *reg_get(const Vi *v) {
  int i = v->reg == REG_NONE || v->reg == REG_QUOTE ? v->reg_last : v->reg;
  if (i < 0 || i >= REG_N || !v->regs[i].rows) return NULL;
  return &v->regs[i];
}
