// items the hero holds and the vi keys they unlock. data lives in keymap.def.
#pragma once
#include <stdint.h>

#define ITEM(id, name, blurb) IT_##id,
#define KEY(id, item, keys, bar, cmds, help, plain)
enum {
#include "keymap.def"
  IT_N
};
#undef ITEM
#undef KEY

#define ITEM(id, name, blurb)
#define KEY(id, item, keys, bar, cmds, help, plain) SK_##id,
enum {
#include "keymap.def"
  SK_N
};
#undef ITEM
#undef KEY

extern const char *const item_name[IT_N], *const item_blurb[IT_N];
extern const char *const key_keys[SK_N], *const key_bar[SK_N], *const key_cmds[SK_N], *const key_help[SK_N];
extern const char *const key_plain[SK_N]; // "" or: which of these keys a small vi lacks, and the way round
extern const uint8_t key_item[SK_N];

uint32_t item_keys(uint32_t items); // set of items -> set of keys
int item_find(const char *name);    // -1 when unknown
int key_skill(const char *cmd);     // the SK_* that unlocks a command ("w", "gg", "#"), -1 when none does
