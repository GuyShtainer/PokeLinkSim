/*
 * Mode-3 mon icons from the user's ROM -- see art_draw.h. New code (PokeDNA draws its
 * non-OBJ icons through its RGB15 icon store; PokeLinkSim reads the 4bpp frame directly and
 * expands it through the ROM's own 16-colour palette).
 */
#include <tonc.h>
#include <assert.h>
#include "artbuf.h"
#include "rom_art.h"
#include "rom_mon.h"          /* ROM_MON_PALS */
#include "art_draw.h"

#define FRAME_BYTES 512
static uint8_t* s_pre = 0;             /* the AB_ANIM arena while art_prefetch2 holds two valid frames */

/* "Not chosen" look (same luma + 62% dim as ui_icon32_grey / boxoam grey_px). */
static uint16_t dim_px(uint16_t p) {
  int r = p & 31, g = (p >> 5) & 31, b = (p >> 10) & 31;
  int lum = (((r * 77 + g * 150 + b * 29) >> 8) * 5) >> 3;
  assert(r <= 31 && g <= 31 && b <= 31);
  assert(lum >= 0 && lum <= 31);
  return (uint16_t)(lum | (lum << 5) | (lum << 10));
}

/* One pixel (px,py) of a 512 B 32x32 4bpp frame in 1D tile order (4x4 tiles). */
static uint8_t frame_px(const uint8_t* fr, int px, int py) {
  assert(fr != 0);
  assert(px >= 0 && px < 32 && py >= 0 && py < 32);
  uint8_t b = fr[((py >> 3) * 4 + (px >> 3)) * 32 + (py & 7) * 4 + ((px & 7) >> 1)];
  return (uint8_t)((px & 1) ? (b >> 4) : (b & 0x0F));
}

/* Draw `size` x `size` (32 or 16) pixels sampled every 32/size from the frame. */
static void draw_frame(const uint8_t* fr, const uint16_t* pal, int x, int y, int size, AdMode m) {
  assert(size == 32 || size == 16);
  assert(fr != 0 && pal != 0);
  assert(m == AD_NORMAL || m == AD_GREY);
  int step = 32 / size;
  assert(step * size == 32);
  for (int j = 0; j < size; j++) {
    int py = y + j;
    if ((unsigned)py >= 160u) continue;
    for (int i = 0; i < size; i++) {
      int px = x + i;
      if ((unsigned)px >= 240u) continue;
      uint8_t idx = frame_px(fr, i * step, j * step);
      if (!idx) continue;                               /* index 0 = transparent */
      uint16_t c = (uint16_t)(pal[idx] & 0x7FFF);
      vid_mem[py * 240 + px] = (m == AD_GREY) ? dim_px(c) : c;
    }
  }
}

static bool art_icon(int x, int y, uint16_t species, bool egg, int size, AdMode m) {
  assert(size == 32 || size == 16);
  assert(m == AD_NORMAL || m == AD_GREY);
  int bank;
  if (!romart_icon_frame(species, egg, &bank)) return false;
  assert(bank >= 0 && bank < ROM_MON_PALS);
  draw_frame(romart_stage(), romart_icon_pals() + bank * 16, x, y, size, m);
  return true;
}

bool art_icon32(int x, int y, uint16_t species, bool egg, AdMode m) {
  assert(m == AD_NORMAL || m == AD_GREY);
  assert(romart_status() >= RA_NONE && romart_status() <= RA_UNSUPPORTED);
  return art_icon(x, y, species, egg, 32, m);
}
bool art_icon16(int x, int y, uint16_t species, bool egg, AdMode m) {
  assert(m == AD_NORMAL || m == AD_GREY);
  assert(romart_status() >= RA_NONE && romart_status() <= RA_UNSUPPORTED);
  return art_icon(x, y, species, egg, 16, m);
}

/* arena layout: [0,512) frame A, [512,1024) frame B, [1024] bank A, [1025] bank B */
bool art_prefetch2(uint16_t spA, uint16_t spB) {
  assert(2 * FRAME_BYTES + 2 <= ARTBUF_BYTES);      /* two frames + two bank bytes fit the arena */
  s_pre = 0;
  uint8_t* ar = artbuf_take(AB_ANIM);
  if (!ar) return false;
  uint16_t sp[2] = { spA, spB };
  for (int k = 0; k < 2; k++) {
    int bank;
    if (!romart_icon_frame(sp[k], false, &bank)) { artbuf_give(AB_ANIM); return false; }
    for (int i = 0; i < FRAME_BYTES; i++) ar[k * FRAME_BYTES + i] = romart_stage()[i];
    assert(bank >= 0 && bank < ROM_MON_PALS);
    ar[2 * FRAME_BYTES + k] = (uint8_t)bank;
  }
  assert(artbuf_holder() == AB_ANIM);
  s_pre = ar;
  return true;
}

bool art_icon32_prefetched(int which, int x, int y) {
  assert(which == 0 || which == 1);
  if (!s_pre || artbuf_holder() != AB_ANIM || (which != 0 && which != 1)) return false;
  const uint8_t* ar = s_pre;
  assert(ar[2 * FRAME_BYTES + which] < ROM_MON_PALS);
  assert(s_pre != 0);
  draw_frame(ar + which * FRAME_BYTES, romart_icon_pals() + ar[2 * FRAME_BYTES + which] * 16, x, y, 32, AD_NORMAL);
  return true;
}

void art_prefetch_drop(void) {
  s_pre = 0;
  if (artbuf_holder() == AB_ANIM) artbuf_give(AB_ANIM);
  assert(s_pre == 0 && artbuf_holder() != AB_ANIM);
}
