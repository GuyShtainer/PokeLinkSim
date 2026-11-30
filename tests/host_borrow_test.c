/* Host test for source/app_borrow.c.
 *   cd tests && cc -O1 -Wall -I../source -DTP_HOST host_borrow_test.c ../source/app_borrow.c -o host_borrow && ./host_borrow */
#include <stdio.h>
#include <string.h>
#include "app_borrow.h"

static int g_fail = 0;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); g_fail++; } } while (0)

#define ESZ 164u
#define MAXN 128u
static uint32_t arr_w[MAXN * ESZ / 4 + 1];

int main(void) {
  uint8_t* arr = (uint8_t*)arr_w;
  CHECK(!ab_canary_ok(arr, 1), "nothing borrowed yet -> not ok");
  uint8_t* p = ab_borrow(arr, ESZ, 10, MAXN, 1, 15360u);
  CHECK(p == arr + 10 * ESZ, "borrow starts at entry n");
  CHECK(ab_canary_ok(arr, 1), "fresh borrow is ok");
  memset(p, 0xAB, 15360u);                       /* filling exactly need bytes keeps it ok */
  CHECK(ab_canary_ok(arr, 1), "in-bounds use keeps the canary");
  p[15360] = 0;                                  /* one byte over: the canary sits right behind */
  CHECK(!ab_canary_ok(arr, 1), "a 1-byte overrun is caught");
  p = ab_borrow(arr, ESZ, 10, MAXN, 1, 15360u);
  CHECK(ab_canary_ok(arr, 1), "re-borrow rewrites the canary");
  CHECK(!ab_canary_ok(arr, 2), "borrow, then a rescan (gen 2): stale -> not ok");
  /* the rewrite-from-entry-0 case: a rescan that fills 10 entries must not hide behind the canary */
  memset(arr, 0x11, 10 * ESZ);
  CHECK(!ab_canary_ok(arr, 2), "still stale after the entries were rewritten");
  /* fit limits: n=34 fits 15360+4, n=35 does not */
  CHECK(ab_borrow(arr, ESZ, 34, MAXN, 3, 15360u) != NULL, "n=34 fits");
  CHECK(ab_borrow(arr, ESZ, 35, MAXN, 3, 15360u) == NULL, "n=35 refused");
  CHECK(ab_borrow(arr, ESZ, 0, MAXN, 3, 1u) != NULL && ab_canary_ok(arr, 3), "need rounds up to 4");
  printf(g_fail ? "BORROW TESTS FAILED (%d)\n" : "BORROW TESTS PASSED\n", g_fail);
  return g_fail != 0;
}
