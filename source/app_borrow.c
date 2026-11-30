/* Borrowed-RAM bookkeeping (pure C, host-tested): the canary word sits right BEHIND the borrowed
 * bytes, and a borrow is stale once the directory was rescanned (gen changed). */
#include "app_borrow.h"
#include <string.h>
#include <assert.h>

#define AB_CANARY 0x5A5AC3C3u

static uint32_t s_end;   /* byte offset of the canary from the array base; 0 = nothing borrowed */
static uint32_t s_gen;   /* scan generation at borrow time */

uint8_t* ab_borrow(uint8_t* arr, uint32_t esz, uint32_t n, uint32_t max, uint32_t gen, uint32_t need) {
  assert(arr != NULL);
  assert(esz % 4u == 0u && n <= max);
  uint32_t base = n * esz;
  uint32_t room = (max - n) * esz;
  need = (need + 3u) & ~3u;
  if (need + 4u > room) return NULL;
  uint32_t c = AB_CANARY;
  memcpy(arr + base + need, &c, 4);
  s_end = base + need;
  s_gen = gen;
  return arr + base;
}

bool ab_canary_ok(const uint8_t* arr, uint32_t gen) {
  assert(arr != NULL);
  uint32_t c;
  if (s_end == 0) return false;
  memcpy(&c, arr + s_end, 4);
  return c == AB_CANARY && s_gen == gen;
}
