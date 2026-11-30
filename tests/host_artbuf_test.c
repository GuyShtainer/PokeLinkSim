/* Host test for source/artbuf.c: owner discipline of the shared 8 KiB arena.
 *   cd tests && cc -O1 -Wall -I../source -DTP_HOST host_artbuf_test.c ../source/artbuf.c -o host_artbuf && ./host_artbuf */
#include <stdio.h>
#include <string.h>
#include "artbuf.h"

static int g_fail = 0;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); g_fail++; } } while (0)

int main(void) {
  CHECK(artbuf_holder() == AB_NONE, "starts free");
  uint32_t e0 = artbuf_epoch;
  uint8_t* a = artbuf_take(AB_WALLPAPER);
  CHECK(a != NULL && ((uintptr_t)a & 3) == 0, "take returns a 4-aligned buffer");
  CHECK(artbuf_epoch == e0 + 1, "epoch bumps on take");
  CHECK(artbuf_holder() == AB_WALLPAPER, "holder recorded");
  CHECK(artbuf_take(AB_TEAMPREFS) == NULL, "take while held by another is refused");
  CHECK(artbuf_take(AB_ANIM) == NULL, "second foreign take refused too");
  CHECK(artbuf_epoch == e0 + 1, "a refused take does not bump the epoch");
  CHECK(artbuf_holder() == AB_WALLPAPER, "refusal leaves the holder");
  artbuf_give(AB_TEAMPREFS);
  CHECK(artbuf_holder() == AB_WALLPAPER, "give by a non-holder is ignored");
  CHECK(artbuf_take(AB_WALLPAPER) == a, "re-take by the holder returns the same buffer");
  CHECK(artbuf_epoch == e0 + 2, "re-take bumps the epoch");
  memset(a, 0xA5, ARTBUF_BYTES);                         /* the whole arena is writable */
  artbuf_give(AB_WALLPAPER);
  CHECK(artbuf_holder() == AB_NONE, "give by the holder frees it");
  uint8_t* b = artbuf_take(AB_TEAMPREFS);
  CHECK(b == a, "same single arena for every owner");
  artbuf_give(AB_TEAMPREFS);
  artbuf_give(AB_TEAMPREFS);                             /* double give: harmless */
  CHECK(artbuf_holder() == AB_NONE, "double give leaves it free");
  CHECK(artbuf_take(AB_NONE) == NULL, "AB_NONE cannot take");
  /* soft hold: a cache holder is stolen from silently; a hard holder never is */
  uint8_t* c = artbuf_take(AB_WALLPAPER);
  CHECK(artbuf_cached(AB_WALLPAPER) == c, "cached() returns the arena for its holder");
  CHECK(artbuf_cached(AB_TEAMPREFS) == NULL, "cached() is NULL for a non-holder");
  artbuf_soft(AB_TEAMPREFS);
  CHECK(artbuf_take(AB_ANIM) == NULL, "soft by a non-holder does not soften the hold");
  artbuf_soft(AB_WALLPAPER);
  uint32_t e1 = artbuf_epoch;
  CHECK(artbuf_take(AB_TEAMPREFS) == c && artbuf_holder() == AB_TEAMPREFS, "soft hold is stolen");
  CHECK(artbuf_epoch == e1 + 1 && artbuf_cached(AB_WALLPAPER) == NULL, "the steal drops the cache");
  CHECK(artbuf_take(AB_WALLPAPER) == NULL, "the thief's hold is hard");
  artbuf_give(AB_TEAMPREFS);
  (void)artbuf_take(AB_WALLPAPER); artbuf_soft(AB_WALLPAPER);
  (void)artbuf_take(AB_WALLPAPER);                       /* a re-take clears the soft mark */
  CHECK(artbuf_take(AB_ANIM) == NULL, "re-take by the holder makes the hold hard again");
  artbuf_give(AB_WALLPAPER);
  /* AB_PORTRAIT (L2): a valid owner; it steals the WALLPAPER soft hold; AB_COUNT is not an owner */
  uint8_t* w = artbuf_take(AB_WALLPAPER);
  artbuf_soft(AB_WALLPAPER);
  uint8_t* pt = artbuf_take(AB_PORTRAIT);
  CHECK(pt != NULL && pt == w && artbuf_holder() == AB_PORTRAIT, "AB_PORTRAIT steals the WALLPAPER soft hold");
  CHECK(artbuf_cached(AB_WALLPAPER) == NULL, "the steal dropped the wallpaper cache");
  CHECK(artbuf_take(AB_WALLPAPER) == NULL, "portrait hold is hard");
  CHECK(artbuf_take(AB_COUNT) == NULL, "AB_COUNT is not an owner");
  artbuf_give(AB_WALLPAPER);
  CHECK(artbuf_holder() == AB_PORTRAIT, "give by a non-holder is ignored (portrait)");
  artbuf_give(AB_PORTRAIT);
  CHECK(artbuf_holder() == AB_NONE, "portrait give frees it");
  printf(g_fail ? "host_artbuf: %d FAILED\n" : "host_artbuf: all passed\n", g_fail);
  return g_fail != 0;
}
