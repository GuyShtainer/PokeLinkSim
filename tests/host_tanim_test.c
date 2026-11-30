/* Host test for source/trade_anim.c (pure half): path math, frame counts, the artless orb.
 *   cc -O1 -Wall -Wextra -Isource -DTP_HOST tests/host_tanim_test.c source/trade_anim.c -o host_tanim */
#include <stdio.h>
#include <string.h>
#include "trade_anim.h"

static int g_fail = 0;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); g_fail++; } } while (0)

static int px(const uint8_t t[512], int x, int y) {
  int off = ((y / 8) * 4 + x / 8) * 32 + (y % 8) * 4 + (x % 8) / 2;
  return (x & 1) ? (t[off] >> 4) : (t[off] & 15);
}

static void test_path(void) {
  for (int n = 1; n <= TANIM_MAX_PAIRS; n++) {
    int prev_max = -1000;
    for (int i = 0; i < n; i++) {
      int x, y, x2, y2;
      tanim_pos(i, 0, n, 0, &x, &y);
      CHECK(x == 8, "side 0 starts at the left end");
      tanim_pos(i, 1, n, 0, &x2, &y2);
      CHECK(x2 == 200, "side 1 starts at the right end");
      tanim_pos(i, 0, n, TANIM_T_END, &x, &y);
      CHECK(x == 200, "side 0 ends at the right end");
      tanim_pos(i, 1, n, TANIM_T_END, &x2, &y2);
      CHECK(x2 == 8, "side 1 ends at the left end");
      int lo = 100000, hi = -100000;                       /* swing band of this pair */
      for (int t = 0; t <= TANIM_T_END; t++)
        for (int s = 0; s < 2; s++) {
          tanim_pos(i, s, n, t, &x, &y);
          CHECK(x >= 8 && x <= 200, "x stays between the lane ends");
          if (y < lo) lo = y;
          if (y > hi) hi = y;
        }
      CHECK(lo > prev_max, "lane bands never overlap in y");
      prev_max = hi;
      CHECK(lo >= 0 && hi + TANIM_SPR <= 160, "sprite stays on screen");
      tanim_pos(i, 0, n, TANIM_T_END / 2, &x, &y);
      tanim_pos(i, 1, n, TANIM_T_END / 2, &x2, &y2);
      CHECK(y < y2, "at mid side 0 is above side 1");
      int ys0, ys1;
      tanim_pos(i, 0, n, 0, &x, &ys0);
      tanim_pos(i, 1, n, 0, &x, &ys1);
      CHECK(ys0 == ys1, "both start on the lane centre");
    }
  }
  CHECK(tanim_frames(true) < tanim_frames(false), "fast has fewer frames");
  for (int fast = 0; fast < 2; fast++) {
    int p = 0, fr = 0;
    while (p < TANIM_P_END && fr < 1000) { p = tanim_advance(p, fast != 0); fr++; }
    CHECK(fr == tanim_frames(fast != 0), "loop frame count matches tanim_frames");
    CHECK(tanim_t_of(p) == TANIM_T_END && tanim_t_of(0) == 0, "progress maps to 0..T_END");
  }
  CHECK(tanim_frames(false) == 96 && tanim_frames(true) == 32, "96 normal, 32 fast");
  int x, y; tanim_pos(0, 0, 1, -50, &x, &y); CHECK(x == 8, "t below 0 clamps");
  tanim_pos(0, 0, 1, 9999, &x, &y); CHECK(x == 200, "t above end clamps");
}

static void test_orb(void) {
  uint8_t t[512]; memset(t, 0xEE, sizeof t);
  tanim_orb_tiles(t);
  CHECK(px(t, 16, 16) == 1 && px(t, 15, 15) == 1, "orb centre is index 1");
  CHECK(px(t, 0, 0) == 0 && px(t, 31, 31) == 0 && px(t, 31, 0) == 0 && px(t, 0, 31) == 0, "corners are index 0");
  CHECK(px(t, 27, 15) == 2 && px(t, 4, 16) == 2 && px(t, 15, 4) == 2, "rim is index 2");
  CHECK(px(t, 28, 15) == 0, "outside the radius is index 0");
  int ones = 0, twos = 0;
  for (int y = 0; y < 32; y++) for (int x = 0; x < 32; x++) {
    int v = px(t, x, y); CHECK(v <= 2, "only indices 0..2"); ones += v == 1; twos += v == 2;
  }
  CHECK(ones > 300 && twos > 40, "fill and rim both present");
  uint16_t p[16];
  for (int s = 0; s < 3; s++) {
    tanim_orb_pal(s, p);
    CHECK(p[0] == 0 && p[1] != 0 && p[2] != 0 && p[1] != p[2] && !(p[1] & 0x8000), "orb palette sane");
  }
}

int main(void) {
  test_path();
  test_orb();
  if (g_fail) { printf("host_tanim: %d FAILED\n", g_fail); return 1; }
  printf("host_tanim: all passed\n");
  return 0;
}
