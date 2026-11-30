/* Host test for source/pls_nav.c.
 *   cc -O1 -Wall -I../source -DTP_HOST host_nav_test.c ../source/pls_nav.c -o host_nav && ./host_nav */
#include <stdio.h>
#include <string.h>
#include "pls_nav.h"

static int g_fail = 0;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); g_fail++; } } while (0)

static PkMon g_m[8];
/* slot table: 0 mon, 1 NULL, 2 species-0 (non-NULL), 3 mon, 4 NULL, 5 mon */
static const PkMon* get2(int i, void* ctx) {
  static PkMon z; (void)ctx;
  if (i == 1 || i == 4) return NULL;
  if (i == 2) { z.species = 0; return &z; }
  return &g_m[i];
}

int main(void) {
  memset(g_m, 0, sizeof g_m);
  for (int i = 0; i < 8; i++) g_m[i].species = (uint16_t)(i + 1);
  CHECK(pls_nav_next(get2, NULL, 0, 6, +1) == 3, "down skips NULL and species-0 slots");
  CHECK(pls_nav_next(get2, NULL, 3, 6, +1) == 5, "down skips a NULL slot");
  CHECK(pls_nav_next(get2, NULL, 5, 6, +1) == 5, "down at the last mon stays put");
  CHECK(pls_nav_next(get2, NULL, 3, 6, -1) == 0, "up skips species-0 and NULL");
  CHECK(pls_nav_next(get2, NULL, 0, 6, -1) == 0, "up at the first mon stays put");
  CHECK(pls_nav_next(get2, NULL, 0, 1, +1) == 0, "count 1: down stays");
  CHECK(pls_nav_next(get2, NULL, 0, 1, -1) == 0, "count 1: up stays");
  CHECK(pls_nav_next(get2, NULL, 3, 4, +1) == 3, "nothing non-NULL beyond: stays (idx 4 NULL)");
  printf("host_nav: %d failed\n", g_fail);
  return g_fail != 0;
}
