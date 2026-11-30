/*
 * Hardware-OAM layer for the PokeLinkSim PC box picker -- see box_oam.h.
 *
 * A VIEW + PICK port of PokeDNA's box_oam: the 6x5 grid of 32x32 box icons + the
 * cursor hand are GBA OBJ sprites composited over the Mode-3 BG2 bitmap. The
 * move/rename/item-carry editor paths (and their item_icons dependency) are dropped
 * -- this layer only shows icons + a cursor.
 *
 * OBJ-VRAM tile budget (bitmap mode -> only ids 512..1023 usable):
 *   ids 512..991  (480) : the 30 grid icons (slot s -> 512 + s*16, 16 tiles each)
 *   ids 992..1007 ( 16) : cursor hand (32x32)
 *
 * No art is compiled in. The 32x32 icons (frame 0 of the ROM's 2-frame icon, palette banks
 * 0..2) and the glove come out of the user's registered ROM (rom_art.c); without one every
 * icon cell is empty (boxview draws name chips) and the cursor is the original arrow below
 * (ported from PokeDNA), so navigation still reads. With a ROM the 2-frame icon pose swap runs
 * again: the other frame of every icon sits in a cache borrowed from the browser listing
 * (app_borrow.h) and boxoam_set_frame exchanges VRAM with it by CPU copy (never DMA); without a
 * cache the 1-px bob stays. The artless pointer hops between two poses either way.
 */
#include <tonc.h>
#include <assert.h>
#include "box_oam.h"
#include "rom_art.h"
#include "app_borrow.h"      /* the pose cache borrowed from the browser listing */
#include "log.h"
#include "rom_mon.h"          /* ROM_MON_OFF_NONE */
#include "ui.h"               /* UI_OK */
#include "ui_font.h"          /* the 5x7 digit bits for the pick badge */

/* grid geometry -- MUST match the box view in main.c */
#define COLS    6
#define ROWS    5
#define CELL_W  24
#define CELL_H  22
#define GRID_X  82
#define GRID_Y  30
#define WP_X    78
#define WP_W    162
#define WP_Y    12

/* OBJ tile ids (charblock-4-relative 4bpp indices; only 512..1023 valid in bitmap modes) */
#define TID_ICON0   512                 /* slot s -> TID_ICON0 + s*16            */
#define TID_HAND    992                 /* cursor hand (16 tiles)                */
#define ICON_TILES  16                  /* 4bpp tiles per 32x32 icon             */
#define ICON_BYTES  (ICON_TILES * 32)
#define TID_MARK    1008                /* "picked" mark (1 tile, procedural)    */
#define TID_BADGE   1008                /* trade pick badges: 8 x 2 tiles 1008..1023 (shares the mark's
                                         * tile -- the mix picker never shows badges, nor the trade grid marks) */

/* OBJ palette banks */
#define PB_ICON_BANKS 3                 /* ROM icon palettes 0..2 (rom_mon's three)  */
#define PB_HAND     13                  /* cursor hand                            */
#define PB_BADGE    14                  /* trade pick badge: 1 = UI_OK fill, 2 = black */
#define PB_MARK     15                  /* "picked" mark colour                  */

/* OAM entry assignment */
#define OE_ICON0    0                   /* 0..29 grid icons                       */
#define OE_HAND     30                  /* cursor hand                            */
#define OE_MARK0    31                  /* 31..36 "picked" marks (<=6 picks)      */
#define OE_MARKN    6
#define OE_BADGE0   37                  /* 37..44 trade pick badges (<=8 picks)   */
#define OE_BADGEN   8
#define OE_COUNT    (OE_BADGE0 + OE_BADGEN)

static OBJ_ATTR s_shadow[128];          /* OAM shadow; flushed in vblank          */
static uint8_t  s_iconbank[30];         /* palette bank per grid slot             */
static uint8_t  s_occupied[30];         /* 1 if slot has an icon                  */
static uint16_t s_species[30];          /* species per slot (re-read after a party-panel lend); bit 15 = egg */
static int      s_bob = 0;              /* current unison Y-bob offset (0/1)      */
static bool     s_hand_art = false;     /* glove art present (else the arrow)     */
static uint8_t  s_covered[30];          /* grid slot hidden by the party panel    */
static uint8_t  s_bstate[30];           /* 0 own, 1 party icon borrowed, 2 borrowed but empty */
static uint8_t  s_bbank[30];            /* palette bank of a borrowed party icon  */
static int8_t   s_strip_reuse[5];       /* grid slot lent to party tile row r (-1 none) */
static int8_t   s_strip_extra = -1;     /* grid slot lent to the offset tile      */
static uint8_t* s_cache;                /* APP_BOX_SWAP_BYTES borrowed from g_entries (slot s at s*512), or NULL */
static uint8_t  s_cache_ok[30];         /* slot's other icon pose is in the cache (a pose-capable slot) */
static uint8_t  s_pend;                 /* odd slots still owe the current pose (boxoam_pose_pump)  */
static uint8_t  s_frame_shown[30];      /* which pose the slot's VRAM tiles hold (0/1)  */
static uint8_t  s_pose;                 /* the pose the whole grid is on (set by boxoam_set_frame) */
static int      s_hand_bob;             /* glove nudge 0/1 px up (applied in boxoam_cursor_xy) */
static int      s_tip_x, s_tip_y;       /* last cursor tip, to re-place the glove on a pose change */
static bool     s_tip_on;
static bool     s_cache_logged;         /* the canary-failure line is logged once per enter */

static inline OBJ_ATTR* oe(int i) { return &s_shadow[i]; }
static void hide(int i) { obj_hide(oe(i)); }

/* Copy `bytes` from src into OBJ tile id `tid` (charblock-4-relative) with 32-bit CPU stores:
 * NO DMA anywhere in this file (PokeDNA's 2026-08-23 A/B: DMA in the idle path kills an Omega DE). */
static void upload_tiles(int tid, const void* src, int bytes) {
  assert((bytes & 3) == 0 && (((uintptr_t)src) & 3u) == 0);
  uint32_t* dst = (uint32_t*)((uint8_t*)tile_mem_obj[0] + (uint32_t)tid * 32);
  memcpy32(dst, src, (uint32_t)bytes / 4u);
}

static void strip_reset(void) {
  assert(sizeof s_covered == 30 && sizeof s_bstate == 30);
  assert(sizeof s_strip_reuse == 5);
  for (int s = 0; s < 30; s++) { s_covered[s] = 0; s_bstate[s] = 0; }
  for (int r = 0; r < 5; r++) s_strip_reuse[r] = -1;
  s_strip_extra = -1;
}

static void swap_cache_slot(int s);

/* Read icon (species | 0x8000 = egg) and put it in slot s's tile range; the bank comes back
 * in *bank. False = no icon for it (unreadable, or no ROM). With `pose` and a cache, ONE read fetches
 * both frames: frame 0 to VRAM, frame 1 into the slot's cache cell, and the slot joins the current pose. */
static bool put_icon(int s, uint16_t sp_egg, int* bank, bool pose) {
  assert(s >= 0 && s < 30);
  assert(bank != 0);
  s_cache_ok[s] = 0; s_frame_shown[s] = 0;
  uint16_t sp = (uint16_t)(sp_egg & 0x7FFFu);
  bool egg = (sp_egg & 0x8000u) != 0;
  if (pose && s_cache && romart_icon_frames(sp, egg, bank)) {
    upload_tiles(TID_ICON0 + s * ICON_TILES, romart_stage(), ICON_BYTES);
    memcpy32(s_cache + s * ICON_BYTES, romart_stage1(), ICON_BYTES / 4);
    s_cache_ok[s] = 1;
    if (s_pose) { swap_cache_slot(s); s_frame_shown[s] = 1; }   /* a mid-tick (re)load joins the pose on screen */
    return true;
  }
  if (!romart_icon_frame(sp, egg, bank)) return false;
  upload_tiles(TID_ICON0 + s * ICON_TILES, romart_stage(), ICON_BYTES);
  return true;
}

/* Exchange slot s's VRAM tiles with its cache cell (CPU copies through romart's stage buffer, NOT DMA:
 * no SD read is in flight during the idle tick). */
static void swap_cache_slot(int s) {
  assert(s >= 0 && s < 30);
  assert(s_cache != 0 && s_cache_ok[s]);
  uint32_t* vram = (uint32_t*)((uint8_t*)tile_mem_obj[0] + (uint32_t)(TID_ICON0 + s * ICON_TILES) * 32u);
  uint32_t* cell = (uint32_t*)(s_cache + s * ICON_BYTES);
  uint32_t* tmp  = (uint32_t*)romart_stage();
  memcpy32(tmp, vram, ICON_BYTES / 4);
  memcpy32(vram, cell, ICON_BYTES / 4);
  memcpy32(cell, tmp, ICON_BYTES / 4);
}

/* Upload grid slot s's OWN mon icon again (after a party panel lent the tiles out). */
static void upload_slot(int s) {
  assert(s >= 0 && s < 30);
  int bank;
  if (put_icon(s, s_species[s], &bank, true)) s_iconbank[s] = (uint8_t)bank;
  else s_occupied[s] = 0;                           /* the re-read failed: the cell shows its chip */
}

/* ---- the original arrow cursor (artless fallback) -------------------------------
 * ported verbatim from PokeDNA source/art_fallbacks.c L270-308 @ce6b63d4; removed: the weak attribute;
 * renamed: hand_oam_pal -> arrow_cursor_pal, hand_oam_cursor_tiles -> arrow_cursor_tiles */
const uint16_t arrow_cursor_pal[16] = {
  0x0000,          /* slot 0 transparent */
  0x7FFF,          /* 1: white fill      */
  0x0842,          /* 2: near-black line */
};
const uint8_t arrow_cursor_tiles[HAND_OAM_TILES * HAND_OAM_TILE_BYTES] __attribute__((aligned(4))) = {
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x02,0x00,0x00,0x00,0x22,0x00,0x00,0x00,0x12,0x02,0x00,0x00,0x12,0x21,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x12,0x11,0x02,0x00,0x12,0x11,0x21,0x00,0x12,0x11,0x11,0x02,0x12,0x11,0x11,0x21,
  0x12,0x11,0x11,0x11,0x12,0x11,0x11,0x11,0x12,0x11,0x11,0x22,0x12,0x21,0x11,0x02,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x02,0x00,0x00,0x00,0x21,0x00,0x00,0x00,0x22,0x02,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x12,0x02,0x12,0x21,0x22,0x00,0x12,0x21,0x02,0x00,0x20,0x11,0x00,0x00,0x20,0x11,
  0x00,0x00,0x00,0x22,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x02,0x00,0x00,0x00,0x02,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
};

const uint8_t hand_oam_bounce_tiles[HAND_OAM_TILES * HAND_OAM_TILE_BYTES] __attribute__((aligned(4))) = {
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x02,0x00,0x00,0x00,0x22,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x12,0x02,0x00,0x00,0x12,0x21,0x00,0x00,0x12,0x11,0x02,0x00,0x12,0x11,0x21,0x00,
  0x12,0x11,0x11,0x02,0x12,0x11,0x11,0x21,0x12,0x11,0x11,0x11,0x12,0x11,0x11,0x11,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x02,0x00,0x00,0x00,0x21,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x12,0x11,0x11,0x22,0x12,0x21,0x11,0x02,0x12,0x02,0x12,0x21,0x22,0x00,0x12,0x21,
  0x02,0x00,0x20,0x11,0x00,0x00,0x20,0x11,0x00,0x00,0x00,0x22,0x00,0x00,0x00,0x00,
  0x22,0x02,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x02,0x00,0x00,0x00,0x02,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
};

void boxoam_enter(void) {
  oam_init(s_shadow, 128);                          /* clears shadow to hidden      */
  for (int i = 0; i < 30; i++) { s_occupied[i] = 0; s_iconbank[i] = 0; }
  s_bob = 0;
  s_pose = 0; s_pend = 0; s_hand_bob = 0; s_tip_on = false; s_cache_logged = false;
  for (int i = 0; i < 30; i++) { s_cache_ok[i] = 0; s_frame_shown[i] = 0; }
  s_cache = 0;

  /* the ROM's three icon palettes -> OBJ banks 0..2 (zero when no ROM) */
  {
    const uint16_t* ip = romart_icon_pals();
    bool have = (romart_status() == RA_OK);
    for (int i = 0; i < PB_ICON_BANKS * 16; i++) pal_obj_mem[i] = have ? ip[i] : 0;
    if (have) {                                     /* the pose cache: the browser listing's unused tail */
      s_cache = app_entries_tail(APP_BOX_SWAP_BYTES);
      if (!s_cache) log_line("box_oam: pose swap off (listing too long or no borrow)");
    }
  }
  /* cursor: the ROM's glove (bank 13, tiles id 992) when its revision is pinned, else the
   * original arrow. The glove frame is read into romart's stage buffer, then copied. */
  {
    uint16_t hp_rom[16];
    s_hand_art = romart_hand(romart_stage(), hp_rom);
    const uint8_t*  ht = s_hand_art ? romart_stage() : arrow_cursor_tiles;
    const uint16_t* hp = s_hand_art ? hp_rom : arrow_cursor_pal;
    for (int i = 0; i < 16; i++) pal_obj_mem[PB_HAND * 16 + i] = hp[i];
    upload_tiles(TID_HAND, ht, HAND_OAM_TILES * HAND_OAM_TILE_BYTES);
  }
  strip_reset();

  /* "picked" mark: a procedural 8x8 filled square (no art) -> id 1008, bank 15.
   * index 1 = bright green fill, index 2 = dark outline. */
  {
    uint8_t mtile[32] __attribute__((aligned(4)));
    for (int by = 0; by < 8; by++)
      for (int bx = 0; bx < 8; bx += 2) {
        uint8_t lo = (bx == 0 || by == 0 || by == 7) ? 2 : 1;
        uint8_t hi = (bx + 1 == 7 || by == 0 || by == 7) ? 2 : 1;
        mtile[by * 4 + bx / 2] = (uint8_t)((lo & 0xF) | ((hi & 0xF) << 4));
      }
    upload_tiles(TID_MARK, mtile, 32);
    pal_obj_mem[PB_MARK * 16 + 1] = RGB15(6, 31, 10);   /* bright green */
    pal_obj_mem[PB_MARK * 16 + 2] = RGB15(0, 8, 2);     /* dark outline */
  }

  for (int i = OE_HAND; i < OE_COUNT; i++) hide(i);
  oam_copy(oam_mem, s_shadow, 128);                 /* clear ALL hw OAM             */

  /* Mode-3 BG2 (wallpaper/panel) defaults to priority 0, which would sit IN FRONT of
   * the icon/hand sprites and hide the grid. Drop it to priority 3 so every sprite
   * (hand prio 0 > icons prio 2 > BG2 prio 3) composites above it. */
  REG_BG2CNT = (REG_BG2CNT & ~3) | 3;
  REG_DISPCNT |= DCNT_OBJ | DCNT_OBJ_1D;            /* enable OBJ, 1D tile mapping  */
}

void boxoam_exit(void) {
  REG_DISPCNT &= ~DCNT_OBJ;                          /* OBJ off for every other screen */
  if (s_cache && app_entries_canary_ok())            /* frame 0 back in every slot that shows frame 1 */
    for (int s = 0; s < 30; s++)
      if (s_cache_ok[s] && s_frame_shown[s]) { swap_cache_slot(s); s_frame_shown[s] = 0; }
  s_cache = 0;
  for (int s = 0; s < 30; s++) s_cache_ok[s] = 0;
  REG_BLDCNT = 0;
  REG_BG2CNT &= ~3;                                  /* restore BG2 priority 0       */
  oam_init(s_shadow, 128);
  oam_copy(oam_mem, s_shadow, 128);                  /* clear hardware OAM           */
}

void boxoam_suspend(void) { REG_DISPCNT &= ~DCNT_OBJ; }
void boxoam_resume(void)  { REG_DISPCNT |= DCNT_OBJ | DCNT_OBJ_1D; }

/* A slot whose other pose is cached swaps pose instead of bobbing. */
static inline bool pose_capable(int s) { return s_cache != 0 && s_cache_ok[s] != 0; }

/* (re)place grid slot s's icon sprite at its cell (incl. the current bob offset). */
static void place_grid_slot(int s) {
  assert(s >= 0 && s < 30);
  assert(s_bob == 0 || s_bob == 1);
  int x = GRID_X + (s % COLS) * CELL_W;
  int y = GRID_Y + (s / COLS) * CELL_H + (pose_capable(s) ? 0 : s_bob);
  obj_set_attr(oe(OE_ICON0 + s),
               ATTR0_SQUARE | ATTR0_4BPP | (y & ATTR0_Y_MASK),
               ATTR1_SIZE_32 | (x & ATTR1_X_MASK),
               ATTR2_ID(TID_ICON0 + s * ICON_TILES) | ATTR2_PRIO(2) |
               ATTR2_PALBANK(s_iconbank[s]));
}

/* Icon file offset of box cell c, ROM_MON_OFF_NONE for an empty cell or one without an icon. */
static uint32_t cell_offset(const PkMon* m) {
  assert(m != 0);
  if (!m->species) return ROM_MON_OFF_NONE;
  return romart_icon_offset(m->species, m->isEgg || m->isBadEgg);
}

/* Fetch the 30 icons in ascending FILE-offset order (FatFs seeks forward cheaply; the
 * offsets ping-pong across the image otherwise), each: one read -> VRAM tiles. */
void boxoam_load_box(const PkMon box[30]) {
  assert(box);
  assert(sizeof s_occupied == 30);
  strip_reset();                                     /* a flip starts from an uncovered grid */
  uint32_t key[30]; uint8_t ord[30]; int n = 0;
  for (int s = 0; s < 30; s++) {
    s_occupied[s] = 0; s_cache_ok[s] = 0; s_frame_shown[s] = 0;
    hide(OE_ICON0 + s);
    uint32_t k = cell_offset(&box[s]);
    if (k == ROM_MON_OFF_NONE) continue;
    int j = n++;
    while (j > 0 && key[j - 1] > k) { key[j] = key[j - 1]; ord[j] = ord[j - 1]; j--; }
    key[j] = k; ord[j] = (uint8_t)s;
  }
  for (int i = 0; i < n; i++) {
    int s = ord[i], bank;
    uint16_t sp = (uint16_t)(box[s].species | ((box[s].isEgg || box[s].isBadEgg) ? 0x8000u : 0u));
    if (!put_icon(s, sp, &bank, true)) continue;           /* a failed read: the cell shows its chip */
    s_occupied[s] = 1; s_iconbank[s] = (uint8_t)bank; s_species[s] = sp;
    place_grid_slot(s);
  }
}

/* The idle tick, called right after vsync(): the hand pose, then every pose-capable (cached,
 * uncovered) slot to pose f in one pass. True = the view is pose-capable, so the caller's bob
 * (boxoam_set_bob) only moves the slots that are not. */
/* Probe (build with EXTRA_DEFS=-DPLS_SWAP_PROBE, never shipped): REG_VCOUNT at every return of set_frame and
 * pump. 2026-11-30 on card-rom, Emerald boxes holding 30 icons: returns all in 161..214 (vblank is 160..227). */
#ifdef PLS_SWAP_PROBE
volatile uint8_t pls_probe_vc[256]; volatile uint32_t pls_probe_n;
static void probe_mark(void) {
  if (pls_probe_n < sizeof pls_probe_vc) pls_probe_vc[pls_probe_n++] = (uint8_t)REG_VCOUNT;   /* never shipped; 160..227 fit a byte */
}
#endif
bool boxoam_set_frame(int f) {
  f &= 1;
  s_pose = (uint8_t)f;
  if (s_hand_art) {                                   /* the glove hops 1 px */
    s_hand_bob = f;
    if (s_tip_on) boxoam_cursor_xy(s_tip_x, s_tip_y);
  } else {
    upload_tiles(TID_HAND, f ? hand_oam_bounce_tiles : arrow_cursor_tiles, HAND_OAM_TILES * HAND_OAM_TILE_BYTES);
  }
  if (!s_cache) return false;
  if (!app_entries_canary_ok()) {
    if (!s_cache_logged) { s_cache_logged = true; log_line("box_oam: pose cache canary/scan check failed; pose swap off"); }
    s_cache = 0;
    for (int s = 0; s < 30; s++) s_cache_ok[s] = 0;
    return false;
  }
  bool cap = false, pend = false;
  for (int s = 0; s < 30; s++) {
    if (!s_cache_ok[s] || s_covered[s]) continue;
    cap = true;
    if (s_frame_shown[s] == f) continue;
    if ((s & 1) == 0) { swap_cache_slot(s); s_frame_shown[s] = (uint8_t)f; }   /* even: now */
    else pend = true;                                                           /* odd: next vblank's pump */
  }
  if (pend) s_pend = 1;
#ifdef PLS_SWAP_PROBE
  probe_mark();
#endif
  return cap;
}

/* The deferred half of a pose swap: the odd slots boxoam_set_frame left for the next vblank (15 slots
 * now, 15 next tick, so each return still lands inside vblank). Call it right after vsync() and BEFORE
 * that tick's boxoam_set_frame, so the half it drains was queued by the previous tick. A no-op when
 * nothing is queued, so a caller may run it every tick. It swaps toward the CURRENT pose (s_pose), so a
 * set_frame that ran twice before the pump cannot leave a slot on a stale pose. */
void boxoam_pose_pump(void) {
  if (!s_pend) return;
  s_pend = 0;
  if (!s_cache || !app_entries_canary_ok()) return;      /* set_frame's own check turns the swap off */
  for (int s = 1; s < 30; s += 2) {
    if (!s_cache_ok[s] || s_covered[s] || s_frame_shown[s] == s_pose) continue;
    swap_cache_slot(s); s_frame_shown[s] = s_pose;
  }
#ifdef PLS_SWAP_PROBE
  probe_mark();
#endif
}

void boxoam_set_bob(int dy) {
  if (dy == s_bob) return;
  s_bob = dy;
  for (int s = 0; s < 30; s++) {
    if (!s_occupied[s] || s_covered[s] || pose_capable(s)) continue;
    int y = GRID_Y + (s / COLS) * CELL_H + s_bob;
    obj_set_pos(oe(OE_ICON0 + s), GRID_X + (s % COLS) * CELL_W, y);
  }
}

/* Tip of the cursor sprite in sprite-local pixels: the glove's pointing fingertip is at
 * (13,0); the arrow's point is at (8,4) (see the arrow arrays above). */
static int tip_dx(void) { return s_hand_art ? 13 : 8; }
static int tip_dy(void) { return s_hand_art ? 0 : 4; }

/* Where the tip rests for grid cell `cur`: the glove over the icon's top-centre so it sits
 * ON the mon; the arrow on the name chip's left edge so the chip text stays readable. */
static void grid_tip(int cur, int* tx, int* ty) {
  int x = GRID_X + (cur % COLS) * CELL_W, y = GRID_Y + (cur / COLS) * CELL_H;
  if (s_hand_art) { *tx = x + 16; *ty = y - 2; }
  else            { *tx = x + 5;  *ty = y + 13; }
  if (*ty < WP_Y) *ty = WP_Y;
}

void boxoam_cursor_xy(int tip_x, int tip_y) {
  assert(tip_x > -64 && tip_x < 304);                /* a sane on-screen tip, sprite-wrap safe */
  assert(tip_y > -64 && tip_y < 224);
  s_tip_x = tip_x; s_tip_y = tip_y; s_tip_on = true;
  int hx = tip_x - tip_dx(), hy = tip_y - tip_dy() - s_hand_bob;
  obj_set_attr(oe(OE_HAND),
               ATTR0_SQUARE | ATTR0_4BPP | (hy & ATTR0_Y_MASK),
               ATTR1_SIZE_32 | (hx & ATTR1_X_MASK),
               ATTR2_ID(TID_HAND) | ATTR2_PRIO(0) | ATTR2_PALBANK(PB_HAND));
}

void boxoam_cursor_hide(void) {
  assert(OE_HAND < OE_COUNT);
  s_tip_on = false;
  hide(OE_HAND);
}

void boxoam_cursor(int cur, bool on_title) {
  int tx, ty;
  if (on_title) { tx = WP_X + WP_W / 2 + 2; ty = 14; }
  else grid_tip(cur, &tx, &ty);
  boxoam_cursor_xy(tx, ty);
}

/* Show a small "picked" mark at the bottom-right of each selected cell (the spot the
 * 32x32 icon's transparent padding leaves clear), front-most. Up to OE_MARKN marks. */
void boxoam_marks(const bool picked[30]) {
  int m = 0;
  for (int s = 0; s < 30 && m < OE_MARKN; s++) {
    if (!picked[s]) continue;
    int x = GRID_X + (s % COLS) * CELL_W + 15;
    /* No + s_bob: the mark is a static corner badge -- the 1px idle bob of the icon
     * under it is imperceptible, and tracking it would desync (set_bob re-places only
     * the icon entries, not the marks). */
    int y = GRID_Y + (s / COLS) * CELL_H + 13;
    obj_set_attr(oe(OE_MARK0 + m),
                 ATTR0_SQUARE | ATTR0_4BPP | (y & ATTR0_Y_MASK),
                 ATTR1_SIZE_8 | (x & ATTR1_X_MASK),
                 ATTR2_ID(TID_MARK) | ATTR2_PRIO(0) | ATTR2_PALBANK(PB_MARK));
    m++;
  }
  for (; m < OE_MARKN; m++) hide(OE_MARK0 + m);
}

/* One pick badge as an 8x16 OBJ (2 tiles at OBJ tile `tid`): the bitmap pad of
 * boxview_cell_mark -- black 8x9 box, UI_OK 6x7 fill, one 5x7 digit in black -- built row by
 * row and written with 32-bit stores (a 4bpp row is one word, pixel 0 = low nibble). */
static void badge_tiles(int tid, int digit) {
  assert(digit >= 1 && digit <= 9);
  assert(tid >= 512 && tid + 1 < 1024);
  const unsigned char* gl = &ui_font_bits[((unsigned)('0' + digit) - 32u) * 8u];
  volatile uint32_t* dst = (volatile uint32_t*)((uint8_t*)tile_mem_obj[0] + (uint32_t)tid * 32u);
  for (int py = 0; py < 16; py++) {
    uint32_t w = 0;
    if (py <= 8) {
      for (int px = 0; px < 8; px++) {
        uint32_t idx = (px == 0 || px == 7 || py == 0 || py == 8) ? 2u : 1u;
        int r = py - 1, c = px - 2;
        if (r >= 0 && r < 8 && c >= 0 && c < 8 && ((gl[r] >> c) & 1u)) idx = 2u;
        w |= idx << (px * 4);
      }
    }
    dst[(py >> 3) * 8 + (py & 7)] = w;               /* tile 0 rows 0..7, tile 1 rows 8..15 */
  }
}

/* Pick badges for the trade grid: order[s] 1..8 = cell s's pick number (0 = none). Placed at
 * the same spot as the bitmap pad (cell bottom-right). Priority 0 puts them above the priority-2
 * icons whatever the OAM index. Only a cell that draws an icon OBJ gets one (the others keep
 * the bitmap pad). Hidden with every other OBJ while boxoam_suspend() is in force. */
void boxoam_badges(const uint8_t order[30]) {
  assert(order);
  assert(OE_BADGE0 + OE_BADGEN <= 128);
  pal_obj_mem[PB_BADGE * 16 + 1] = (uint16_t)UI_OK;
  pal_obj_mem[PB_BADGE * 16 + 2] = RGB15(0, 0, 0);
  int m = 0;
  for (int s = 0; s < 30 && m < OE_BADGEN; s++) {
    if (order[s] < 1 || order[s] > 9 || !boxoam_slot_has_icon(s) || s_covered[s]) continue;
    int tid = TID_BADGE + m * 2;
    badge_tiles(tid, order[s]);
    int x = GRID_X + (s % COLS) * CELL_W + (CELL_W - 8);
    int y = GRID_Y + (s / COLS) * CELL_H + (CELL_H - 9);
    obj_set_attr(oe(OE_BADGE0 + m),
                 ATTR0_TALL | ATTR0_4BPP | (y & ATTR0_Y_MASK),
                 ATTR1_SIZE_8 | (x & ATTR1_X_MASK),
                 ATTR2_ID(tid) | ATTR2_PRIO(0) | ATTR2_PALBANK(PB_BADGE));
    m++;
  }
  for (; m < OE_BADGEN; m++) hide(OE_BADGE0 + m);
}

void boxoam_commit(void) {
  oam_copy(oam_mem, s_shadow, OE_COUNT);
}

/* ------- trade-picker additions: icon probe, party-panel strip, bitmap blit -------
 * adapted from PokeDNA source/box_oam.c L1860-2000 (boxoam_slot_blit_bitmap,
 * boxoam_icon_blit_clip, boxoam_strip_open/slot/slot1/close): PokeDNA re-fetches an
 * icon through icon_tiles() on every blit; PokeLinkSim reads the tiles it already
 * uploaded to OBJ VRAM, so a blit costs no ROM or SD read. */

bool boxoam_slot_has_icon(int slot) {
  assert(slot >= -1 && slot < 30);
  if (slot < 0 || slot >= 30) return false;
  return s_bstate[slot] == 1 || (s_bstate[slot] == 0 && s_occupied[slot] != 0);   /* lent party icon or own icon */
}

/* Hide every grid cell the panel [x0,x1) covers; lend one covered cell per grid row to
 * party tiles 1..5 and one extra (the second hit anywhere) to the offset tile. */
void boxoam_strip_open(int x0, int x1) {
  assert(x0 >= 0 && x1 <= 240);
  if (x0 >= x1) return;
  strip_reset();
  for (int s = 0; s < 30; s++) {
    int cx0 = GRID_X + (s % COLS) * CELL_W, cx1 = cx0 + CELL_W;
    if (cx1 <= x0 || cx0 >= x1) continue;
    s_covered[s] = 1; s_cache_ok[s] = 0; s_frame_shown[s] = 0;   /* strip_close re-reads both poses */
    hide(OE_ICON0 + s);
    int row = s / COLS;
    if (s_strip_reuse[row] < 0) s_strip_reuse[row] = (int8_t)s;
    else if (s_strip_extra < 0) s_strip_extra = (int8_t)s;
  }
}

/* Load party mon `p`'s icon into the lent slot `s` (hidden OBJ; shown through the blit). */
static void strip_put(int s, const PkMon* p) {
  assert(s >= -1 && s < 30);                         /* -1 = no slot was lent */
  assert(s < 0 || s_covered[s]);                     /* only a covered cell is lent */
  if (s < 0 || s >= 30) return;
  s_bstate[s] = 2;
  if (!p || !p->species) return;
  int bank;
  uint16_t sp = (uint16_t)(p->species | ((p->isEgg || p->isBadEgg) ? 0x8000u : 0u));
  if (!put_icon(s, sp, &bank, false)) return;
  s_bbank[s] = (uint8_t)bank;
  s_bstate[s] = 1;
}

void boxoam_strip_slot(int row, int x, int y, const PkMon* p) {
  (void)x; (void)y;                          /* the lent OBJ stays hidden; the tile bitmap shows it */
  assert(row >= 0 && row < 5);
  assert(p);
  if (row < 0 || row >= 5) return;
  strip_put(s_strip_reuse[row], p);
}

void boxoam_strip_slot1(int x, int y, const PkMon* p) {
  (void)x; (void)y;
  assert(p);
  assert(s_strip_extra < 30);
  strip_put(s_strip_extra, p);
}

int boxoam_strip_cell(int party_idx) {
  assert(party_idx >= -1 && party_idx <= 5);
  assert(s_strip_extra < 30);
  if (party_idx < 0 || party_idx > 5) return -1;
  int s = (party_idx == 0) ? s_strip_extra : s_strip_reuse[party_idx - 1];
  return (s >= 0 && s_bstate[s] == 1) ? s : -1;
}

void boxoam_strip_close(void) {
  assert(s_strip_extra < 30);
  assert(sizeof s_covered == 30);
  for (int s = 0; s < 30; s++) {
    if (!s_covered[s]) continue;
    s_covered[s] = 0; s_bstate[s] = 0;
    if (s_occupied[s]) upload_slot(s);                 /* a failed re-read clears s_occupied */
    if (s_occupied[s]) place_grid_slot(s);
    else hide(OE_ICON0 + s);
  }
  for (int r = 0; r < 5; r++) s_strip_reuse[r] = -1;
  s_strip_extra = -1;
}

/* "Not chosen" look: luma, dimmed to ~62% (ui_icon32_grey's formula). */
static uint16_t grey_px(uint16_t p) {
  int r = p & 31, g = (p >> 5) & 31, b = (p >> 10) & 31;
  int lum = (r * 77 + g * 150 + b * 29) >> 8;
  lum = (lum * 5) >> 3;
  assert(lum >= 0 && lum <= 31);
  assert(lum <= ((r * 77 + g * 150 + b * 29) >> 8));   /* dimming never brightens */
  return (uint16_t)(lum | (lum << 5) | (lum << 10));
}

/* One 8x8 4bpp tile row-by-row into Mode 3, clipped. */
static void blit_tile(const uint8_t* t, const uint16_t* pal, int ox, int oy,
                      int cx0, int cy0, int cx1, int cy1, bool grey) {
  assert(t && pal);
  assert(cx0 <= cx1 && cy0 <= cy1);
  for (int ry = 0; ry < 8; ry++) {
    int py = oy + ry;
    if (py < cy0 || py >= cy1 || py < 0 || py >= 160) continue;
    for (int rx = 0; rx < 4; rx++) {
      uint8_t byte = t[ry * 4 + rx];
      for (int k = 0; k < 2; k++) {
        uint8_t idx = (uint8_t)((k ? byte >> 4 : byte) & 0xF);
        int px = ox + rx * 2 + k;
        if (!idx || px < cx0 || px >= cx1 || px < 0 || px >= 240) continue;
        uint16_t col = (uint16_t)(pal[idx] & 0x7FFF);
        vid_mem[py * 240 + px] = grey ? grey_px(col) : col;
      }
    }
  }
}

void boxoam_cell_blit(int slot, int x, int y, int cx0, int cy0, int cx1, int cy1, bool grey) {
  assert(cx0 <= cx1 && cy0 <= cy1);
  assert(slot < 30 && s_bstate[slot < 0 ? 0 : slot] <= 2);
  if (slot < 0 || slot >= 30) return;
  bool borrowed = (s_bstate[slot] == 1);
  if (s_bstate[slot] == 2 || (!borrowed && !s_occupied[slot])) return;   /* nothing valid in those tiles */
  const uint8_t* base = (const uint8_t*)tile_mem_obj[0] + (uint32_t)(TID_ICON0 + slot * ICON_TILES) * 32u;
  const uint16_t* pal = &pal_obj_mem[(borrowed ? s_bbank[slot] : s_iconbank[slot]) * 16];
  for (int ty = 0; ty < 4; ty++)
    for (int tx = 0; tx < 4; tx++)
      blit_tile(base + (ty * 4 + tx) * 32, pal, x + tx * 8, y + ty * 8, cx0, cy0, cx1, cy1, grey);
}
