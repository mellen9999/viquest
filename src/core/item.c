#include "item.h"
#include <string.h>

#define KEY(id, item, keys, bar, cmds, help, plain)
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
#define KEY(id, item, keys, bar, cmds, help, plain) keys,
const char *const key_keys[SK_N] = {
#include "keymap.def"
};
#undef KEY
#define KEY(id, item, keys, bar, cmds, help, plain) bar,
const char *const key_bar[SK_N] = {
#include "keymap.def"
};
#undef KEY
#define KEY(id, item, keys, bar, cmds, help, plain) cmds,
const char *const key_cmds[SK_N] = {
#include "keymap.def"
};
#undef KEY
#define KEY(id, item, keys, bar, cmds, help, plain) help,
const char *const key_help[SK_N] = {
#include "keymap.def"
};
#undef KEY
#define KEY(id, item, keys, bar, cmds, help, plain) plain,
const char *const key_plain[SK_N] = {
#include "keymap.def"
};
#undef KEY
#define KEY(id, item, keys, bar, cmds, help, plain) IT_##item,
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

int key_skill(const char *cmd) {
  size_t n = strlen(cmd);
  for (int i = 0; i < SK_N; i++)
    for (const char *s = key_cmds[i]; *s;) {
      size_t len = strcspn(s, " ");
      if (len == n && !strncmp(s, cmd, n)) return i;
      s += len;
      while (*s == ' ') s++;
    }
  return -1;
}
