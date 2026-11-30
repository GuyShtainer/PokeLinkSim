/* Trade crossing animation -- see trade_anim.h. New in Trade UI v2 (L4), original code.
 * The pure half (path math, orb) builds under -DTP_HOST; tanim_cross is GBA-only. */
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include "trade_anim.h"

#define X_LEFT   8                       /* sprite x at the left lane end  */
#define X_RIGHT  (240 - 8 - TANIM_SPR)   /* sprite x at the right lane end */
#define Y_TOP    16                      /* lane centres run 16..144, so a 32 px sprite */
#define Y_AREA   128                     /* plus its swing stays on screen            */
#define LANE_MAX 36
#define STAGGER  16                      /* t units each later pair starts after the previous */
#define FRAMES_NORMAL 96
#define FRAMES_FAST   32

int tanim_frames(bool fast) { return fast ? FRAMES_FAST : FRAMES_NORMAL; }

int tanim_advance(int p, bool fast) {
  assert(p >= 0 && p <= TANIM_P_END);
  p += fast ? TANIM_P_END / FRAMES_FAST : TANIM_P_END / FRAMES_NORMAL;
  assert(p > 0);
  return p > TANIM_P_END ? TANIM_P_END : p;
}

int tanim_t_of(int p) {
  assert(p >= 0 && p <= TANIM_P_END);
  return p * TANIM_T_END / TANIM_P_END;
}

static int lane_pitch(int n) {
  assert(n >= 1 && n <= TANIM_MAX_PAIRS);
  int p = Y_AREA / n;
  return p > LANE_MAX ? LANE_MAX : p;
}

int tanim_lane_y(int i, int n) {
  assert(i >= 0 && i < n);
  int p = lane_pitch(n);
  int top = Y_TOP + (Y_AREA - p * n) / 2;           /* centre the block of lanes */
  return top + p * i + p / 2;
}

int tanim_swing(int n) {
  int s = lane_pitch(n) / 2 - 2;                    /* bands [cy-s, cy+s] stay disjoint */
  assert(s >= 1);
  return s > 14 ? 14 : s;
}

void tanim_pos(int i, int side, int n, int t, int* x, int* y) {
  assert(i >= 0 && i < n && n <= TANIM_MAX_PAIRS);
  assert(side == 0 || side == 1);
  assert(x != 0 && y != 0);
  if (t < 0) t = 0;
  if (t > TANIM_T_END) t = TANIM_T_END;
  /* stretch t over the staggered span, then shift by this pair's delay */
  int u = t * (TANIM_T_END + STAGGER * (n - 1)) / TANIM_T_END - STAGGER * i;
  if (u < 0) u = 0;
  if (u > TANIM_T_END) u = TANIM_T_END;
  int x0 = side == 0 ? X_LEFT : X_RIGHT, x1 = side == 0 ? X_RIGHT : X_LEFT;
  *x = x0 + (x1 - x0) * u / TANIM_T_END;
  /* parabola 0..1..0 over u, scaled to +-swing: side 0 goes up, side 1 down */
  int bump = tanim_swing(n) * 4 * u * (TANIM_T_END - u) / (TANIM_T_END * TANIM_T_END);
  *y = tanim_lane_y(i, n) - TANIM_SPR / 2 + (side == 0 ? -bump : bump);
}

/* ---- artless orb ---------------------------------------------------------------------- */

static int orb_index(int px, int py) {
  int dx = 2 * px - 31, dy = 2 * py - 31;           /* pixel centre, doubled coordinates */
  int d2 = dx * dx + dy * dy;
  if (d2 > 24 * 24) return 0;                       /* radius 12 */
  if (d2 > 22 * 22) return 2;                       /* 1 px rim  */
  return 1;
}

void tanim_orb_tiles(uint8_t out[512]) {
  assert(out != 0);
  for (int py = 0; py < 32; py++)
    for (int px = 0; px < 32; px += 2) {
      int tile = (py / 8) * 4 + px / 8;
      int off = tile * 32 + (py % 8) * 4 + (px % 8) / 2;
      assert(off >= 0 && off < 512);
      out[off] = (uint8_t)(orb_index(px, py) | (orb_index(px + 1, py) << 4));
    }
}

#define C15(r, g, b) ((uint16_t)((r) | ((g) << 5) | ((b) << 10)))
void tanim_orb_pal(int set, uint16_t out[16]) {
  static const uint16_t fill[3] = { C15(31, 10, 8), C15(8, 22, 31), C15(10, 28, 12) };
  static const uint16_t rim[3]  = { C15(14, 2, 2),  C15(2, 8, 16),  C15(2, 12, 4) };
  assert(set >= 0 && set < 3);
  assert(out != 0);
  for (int i = 0; i < 16; i++) out[i] = 0;
  out[1] = fill[set];
  out[2] = rim[set];
}

/* ---- GBA half ------------------------------------------------------------------------- */
#ifndef TP_HOST
#include <tonc.h>
#include "rom_art.h"
#include "gen3_names.h"
#include "ui.h"
#include "sfx.h"

#define ANIM_TILE0   512                 /* first OBJ tile id valid in a bitmap mode */
#define PB_ROM       0                   /* palette banks 0..2: the ROM's icon palettes */
#define PB_ORB       3                   /* banks 3..5: the three orb colour sets       */
#define MOVERS_MAX   (2 * TANIM_MAX_PAIRS)

static void tag_draw(int x, int y, uint16_t species) {
  assert(y >= 0 && y + 8 <= 160);
  assert(x >= 0 && x + 28 <= 240);
  char t[4]; const char* nm = gen3_species_name(species);
  int i = 0; for (; i < 3 && nm[i]; i++) t[i] = nm[i];
  t[i] = 0;
  ui_fill_rect(x + 4, y, 24, 8, UI_BG);
  ui_text(x + 4, y, UI_TEXT, t);
}

/* tags under the lane ends: end = false the departure column, true the arrival column */
static void tags_draw(const uint16_t spA[], const uint16_t spB[], int n, const uint8_t used_orb[], bool end) {
  assert(n >= 1 && n <= TANIM_MAX_PAIRS);
  assert(used_orb != 0);
  for (int i = 0; i < n; i++) {
    int y = tanim_lane_y(i, n) + 13;
    if (end) {                                      /* wipe the departure tags first */
      ui_fill_rect(X_LEFT + 4, y, 24, 8, UI_BG);
      ui_fill_rect(X_RIGHT + 4, y, 24, 8, UI_BG);
    } else if (n >= 4) {
      continue;                                     /* lane tags would sit under the next lane's orb */
    }
    if (used_orb[2 * i])     tag_draw(end ? X_RIGHT : X_LEFT,  y, spA[i]);
    if (used_orb[2 * i + 1]) tag_draw(end ? X_LEFT  : X_RIGHT, y, spB[i]);
  }
}

/* Upload mover k (tile id 512 + 16k): the ROM icon when art and readable, else the orb.
 * Returns the palette bank, and sets *orb when it fell back. */
static int mover_upload(int k, uint16_t sp, bool art, uint8_t* orb) {
  assert(k >= 0 && k < MOVERS_MAX);
  assert(orb != 0);
  uint32_t* dst = (uint32_t*)((uint8_t*)tile_mem_obj[0] + (uint32_t)(ANIM_TILE0 + 16 * k) * 32u);
  int bank = 0;
  if (art && romart_icon_frame(sp, false, &bank)) {
    memcpy32(dst, romart_stage(), 512 / 4);
    *orb = 0;
    return PB_ROM + bank;
  }
  tanim_orb_tiles(romart_stage());                  /* the stage is free between icon reads */
  memcpy32(dst, romart_stage(), 512 / 4);
  *orb = 1;
  return PB_ORB + (int)(sp % 3);
}

static void place(int k, int tile_bank, int x, int y) {
  assert(k >= 0 && k < MOVERS_MAX);
  assert(tile_bank >= 0 && tile_bank < 16);
  obj_set_attr(&oam_mem[k], ATTR0_SQUARE | ATTR0_4BPP | ATTR0_Y(y & 0xFF),
               ATTR1_SIZE_32 | ATTR1_X(x & 0x1FF),
               ATTR2_ID(ANIM_TILE0 + 16 * k) | ATTR2_PALBANK(tile_bank) | ATTR2_PRIO(0));
}

static void frame_set(int n, const uint8_t bank[], int t) {
  assert(n >= 1 && n <= TANIM_MAX_PAIRS);
  assert(t >= 0 && t <= TANIM_T_END);
  for (int i = 0; i < n; i++)
    for (int s = 0; s < 2; s++) {
      int x, y;
      tanim_pos(i, s, n, t, &x, &y);
      place(2 * i + s, bank[2 * i + s], x, y);
    }
}

/* The crossing's t (0..TANIM_T_END), 0 outside tanim_cross: only the emulator chains peek it (until:g_tanim_t>=N). */
volatile uint16_t g_tanim_t;

void tanim_cross(const uint16_t spA[], const uint16_t spB[], int n, bool art, bool anim_on) {
  if (!anim_on) return;
  assert(spA != 0 && spB != 0);
  assert(n >= 1 && n <= TANIM_MAX_PAIRS);
  assert((REG_DISPCNT & DCNT_OBJ) == 0);            /* caller ran boxoam_exit */
  if (n < 1 || n > TANIM_MAX_PAIRS) return;
  oam_init(oam_mem, 128);                           /* hides all 128, whatever box_oam left behind */
  art = art && romart_status() == RA_OK;

  uint8_t bank[MOVERS_MAX], orb[MOVERS_MAX];
  for (int s = 0; s < 3; s++) {
    uint16_t pal[16];
    tanim_orb_pal(s, pal);
    memcpy16(&pal_obj_mem[(PB_ORB + s) * 16], pal, 16);
  }
  if (art) memcpy16(pal_obj_mem, romart_icon_pals(), 3 * 16);
  for (int i = 0; i < n; i++) {                      /* SD reads happen here, OBJ still off */
    bank[2 * i]     = (uint8_t)mover_upload(2 * i,     spA[i], art, &orb[2 * i]);
    bank[2 * i + 1] = (uint8_t)mover_upload(2 * i + 1, spB[i], art, &orb[2 * i + 1]);
  }
  tags_draw(spA, spB, n, orb, false);

  int bg2 = REG_BG2CNT & 3;
  REG_BG2CNT = (REG_BG2CNT & ~3) | 3;               /* sprites above the bitmap */
  g_tanim_t = 0;
  frame_set(n, bank, 0);
  REG_DISPCNT |= DCNT_OBJ | DCNT_OBJ_1D;
  int p = 0;                                        /* progress in 96ths: 96 frames normal */
  for (int guard = 0; guard < TANIM_P_END && p < TANIM_P_END; guard++) {
    VBlankIntrWait(); key_poll(); sfx_tick();      /* the trade jingle steps once per frame */
    p = tanim_advance(p, key_is_down(KEY_R) != 0);
    frame_set(n, bank, tanim_t_of(p));
    g_tanim_t = (uint16_t)tanim_t_of(p);      /* after the OAM: a peek that sees t finds t's frame placed */
  }
  g_tanim_t = 0;
  VBlankIntrWait();
  for (int k = 0; k < 2 * n; k++) obj_hide(&oam_mem[k]);
  REG_DISPCNT &= ~DCNT_OBJ;
  REG_BG2CNT = (REG_BG2CNT & ~3) | bg2;
  tags_draw(spA, spB, n, orb, true);
}
#endif /* TP_HOST */
