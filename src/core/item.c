#include "item.h"
#include <string.h>

#define KEY(id, item, keys, help)
#define ITEM(id, name, blurb) name,
const char *const item_name[IT_N] = {
#include "keymap.def"
};
#undef ITEM
#define ITEM(id, name, blurb) blurb,
const char *const item_blurb[IT_N] = {
#include "keymap.def"
};
#undef ITEM
#undef KEY

#define ITEM(id, name, blurb)
#define KEY(id, item, keys, help) keys,
const char *const key_keys[SK_N] = {
#include "keymap.def"
};
#undef KEY
#define KEY(id, item, keys, help) help,
const char *const key_help[SK_N] = {
#include "keymap.def"
};
#undef KEY
#define KEY(id, item, keys, help) IT_##item,
const uint8_t key_item[SK_N] = {
#include "keymap.def"
};
#undef KEY
#undef ITEM

uint32_t item_keys(uint32_t items) {
  uint32_t k = 0;
  for (int i = 0; i < SK_N; i++)
    if (items & (1u << key_item[i])) k |= 1u << i;
  return k;
}

int item_find(const char *name) {
  for (int i = 0; i < IT_N; i++)
    if (!strcmp(name, item_name[i])) return i;
  return -1;
}
