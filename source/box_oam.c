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
 * The mon-icon tiles/palettes (mon_icon_oam_*) and the hand tiles/palette
 * (hand_oam_*) are ripped-art blobs; when absent (clean art-free build) the weak
 * fallbacks in oam_art_stub.c make every icon empty and the cursor is the original arrow
 * below (ported from PokeDNA), so navigation still reads.
 */
#include <tonc.h>
#include <assert.h>
#include "box_oam.h"
#include "mon_icons_oam.h"

/* The local-art build supplies the glove (hand_oam.c, gitignored); the public build has
 * none, so these resolve to NULL and the original arrow below is used. */
extern const uint8_t  hand_oam_cursor_tiles[HAND_OAM_TILES * HAND_OAM_TILE_BYTES] __attribute__((weak));
extern const uint16_t hand_oam_pal[16] __attribute__((weak));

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
#define TID_MARK    1008                /* "picked" mark (1 tile, procedural)    */

/* OBJ palette banks */
#define PB_HAND     13                  /* cursor hand (icon banks use 0..12)    */
#define PB_MARK     15                  /* "picked" mark colour                  */

/* OAM entry assignment */
#define OE_ICON0    0                   /* 0..29 grid icons                       */
#define OE_HAND     30                  /* cursor hand                            */
#define OE_MARK0    31                  /* 31..36 "picked" marks (<=6 picks)      */
#define OE_MARKN    6
#define OE_COUNT    (OE_MARK0 + OE_MARKN)

static OBJ_ATTR s_shadow[128];          /* OAM shadow; flushed in vblank          */
static uint8_t  s_iconbank[30];         /* palette bank per grid slot             */
static uint8_t  s_occupied[30];         /* 1 if slot has an icon                  */
static uint16_t s_species[30];          /* species per slot (for the frame swap)  */
static int      s_frame = 0;            /* current bob frame (0/1) in OBJ VRAM     */
static int      s_bob = 0;              /* current unison Y-bob offset (0/1)      */
static bool     s_hand_art = false;     /* glove art present (else the arrow)     */
static int8_t   s_icons = -1;           /* icon art probe: -1 unknown, 0 no, 1 yes */
static uint8_t  s_covered[30];          /* grid slot hidden by the party panel    */
static uint8_t  s_bstate[30];           /* 0 own, 1 party icon borrowed, 2 borrowed but empty */
static uint8_t  s_bbank[30];            /* palette bank of a borrowed party icon  */
static int8_t   s_strip_reuse[5];       /* grid slot lent to party tile row r (-1 none) */
static int8_t   s_strip_extra = -1;     /* grid slot lent to the offset tile      */

static inline OBJ_ATTR* oe(int i) { return &s_shadow[i]; }
static void hide(int i) { obj_hide(oe(i)); }

/* DMA `bytes` from src into OBJ tile id `tid` (charblock-4-relative). */
static void upload_tiles(int tid, const void* src, int bytes) {
  uint16_t* dst = (uint16_t*)((uint8_t*)tile_mem_obj[0] + (uint32_t)tid * 32);
  dma3_cpy(dst, src, bytes);
}

static void strip_reset(void) {
  assert(sizeof s_covered == 30 && sizeof s_bstate == 30);
  assert(sizeof s_strip_reuse == 5);
  for (int s = 0; s < 30; s++) { s_covered[s] = 0; s_bstate[s] = 0; }
  for (int r = 0; r < 5; r++) s_strip_reuse[r] = -1;
  s_strip_extra = -1;
}

/* Upload grid slot s's OWN mon icon (current bob frame) into its tile range. */
static void upload_slot(int s) {
  assert(s >= 0 && s < 30);
  assert(s_frame == 0 || s_frame == 1);
  const uint8_t* tiles; int bank;
  if (mon_icon_oam_for_form_frame(s_species[s], 0, (uint8_t)s_frame, &tiles, &bank))
    upload_tiles(TID_ICON0 + s * MON_ICON_OAM_TILES, tiles,
                 MON_ICON_OAM_TILES * MON_ICON_OAM_TILE_BYTES);
}

/* ---- the original arrow cursor (artless fallback) -------------------------------
 * ported verbatim from PokeDNA source/art_fallbacks.c L270-308 @ce6b63d4; removed: the weak attribute;
 * renamed: hand_oam_pal -> arrow_cursor_pal, hand_oam_cursor_tiles -> arrow_cursor_tiles */
const uint16_t arrow_cursor_pal[16] = {
  0x0000,          /* slot 0 transparent */
  0x7FFF,          /* 1: white fill      */
  0x0842,          /* 2: near-black line */
};
const uint8_t arrow_cursor_tiles[HAND_OAM_TILES * HAND_OAM_TILE_BYTES] = {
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

void boxoam_enter(void) {
  oam_init(s_shadow, 128);                          /* clears shadow to hidden      */
  for (int i = 0; i < 30; i++) { s_occupied[i] = 0; s_iconbank[i] = 0; }
  s_bob = 0; s_frame = 0;

  /* shared icon palettes -> banks 0..12 (208 colours) */
  for (int i = 0; i < MON_ICON_OAM_BANKS * MON_ICON_OAM_PALLEN; i++)
    pal_obj_mem[i] = mon_icon_oam_pal[i];
  /* cursor: the glove when its art is linked in, else the original arrow. Palette -> bank 13,
   * tiles -> id 992. */
  s_hand_art = ((const void*)hand_oam_cursor_tiles != NULL) && ((const void*)hand_oam_pal != NULL);
  {
    const uint8_t*  ht = s_hand_art ? hand_oam_cursor_tiles : arrow_cursor_tiles;
    const uint16_t* hp = s_hand_art ? hand_oam_pal : arrow_cursor_pal;
    for (int i = 0; i < 16; i++) pal_obj_mem[PB_HAND * 16 + i] = hp[i];
    upload_tiles(TID_HAND, ht, HAND_OAM_TILES * HAND_OAM_TILE_BYTES);
  }
  strip_reset();

  /* "picked" mark: a procedural 8x8 filled square (no art) -> id 1008, bank 15.
   * index 1 = bright green fill, index 2 = dark outline. */
  {
    uint8_t mtile[32];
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
  REG_BLDCNT = 0;
  REG_BG2CNT &= ~3;                                  /* restore BG2 priority 0       */
  oam_init(s_shadow, 128);
  oam_copy(oam_mem, s_shadow, 128);                  /* clear hardware OAM           */
}

void boxoam_suspend(void) { REG_DISPCNT &= ~DCNT_OBJ; }
void boxoam_resume(void)  { REG_DISPCNT |= DCNT_OBJ | DCNT_OBJ_1D; }

/* (re)place grid slot s's icon sprite at its cell (incl. the current bob offset). */
static void place_grid_slot(int s) {
  assert(s >= 0 && s < 30);
  assert(s_bob == 0 || s_bob == 1);
  int x = GRID_X + (s % COLS) * CELL_W;
  int y = GRID_Y + (s / COLS) * CELL_H + s_bob;
  obj_set_attr(oe(OE_ICON0 + s),
               ATTR0_SQUARE | ATTR0_4BPP | (y & ATTR0_Y_MASK),
               ATTR1_SIZE_32 | (x & ATTR1_X_MASK),
               ATTR2_ID(TID_ICON0 + s * MON_ICON_OAM_TILES) | ATTR2_PRIO(2) |
               ATTR2_PALBANK(s_iconbank[s]));
}

void boxoam_load_box(const PkMon box[30]) {
  assert(box);
  assert(sizeof s_occupied == 30);
  s_frame = 0;                                       /* a fresh box always shows frame 0 */
  strip_reset();                                     /* a flip starts from an uncovered grid */
  for (int s = 0; s < 30; s++) {
    const uint8_t* tiles; int bank;
    /* form 0: PokeLinkSim's PkMon doesn't track Unown form -> all Unown share one icon */
    if (box[s].species && !box[s].isEgg && !box[s].isBadEgg &&
        mon_icon_oam_for_form_frame(box[s].species, 0, 0, &tiles, &bank)) {
      upload_tiles(TID_ICON0 + s * MON_ICON_OAM_TILES, tiles,
                   MON_ICON_OAM_TILES * MON_ICON_OAM_TILE_BYTES);
      s_occupied[s] = 1; s_iconbank[s] = (uint8_t)bank;
      s_species[s] = box[s].species;
      place_grid_slot(s);
    } else {
      s_occupied[s] = 0;
      hide(OE_ICON0 + s);
    }
  }
}

/* The Gen-3 box "bob" -- a 2-frame pose swap. DMA the chosen frame's tiles for every
 * occupied icon into the same OBJ VRAM window. Call in the vblank window. */
void boxoam_set_frame(int frame) {
  frame &= 1;
  if (frame == s_frame) return;
  s_frame = frame;
  for (int s = 0; s < 30; s++) {
    if (!s_occupied[s] || s_covered[s]) continue;    /* covered slots may hold party icons */
    upload_slot(s);
  }
}

void boxoam_set_bob(int dy) {
  if (dy == s_bob) return;
  s_bob = dy;
  for (int s = 0; s < 30; s++) {
    if (!s_occupied[s] || s_covered[s]) continue;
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
  int hx = tip_x - tip_dx(), hy = tip_y - tip_dy();
  obj_set_attr(oe(OE_HAND),
               ATTR0_SQUARE | ATTR0_4BPP | (hy & ATTR0_Y_MASK),
               ATTR1_SIZE_32 | (hx & ATTR1_X_MASK),
               ATTR2_ID(TID_HAND) | ATTR2_PRIO(0) | ATTR2_PALBANK(PB_HAND));
}

void boxoam_cursor_hide(void) {
  assert(OE_HAND < OE_COUNT);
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

void boxoam_commit(void) {
  oam_copy(oam_mem, s_shadow, OE_COUNT);
}

/* ------- trade-picker additions: icon probe, party-panel strip, bitmap blit -------
 * adapted from PokeDNA source/box_oam.c L1860-2000 (boxoam_slot_blit_bitmap,
 * boxoam_icon_blit_clip, boxoam_strip_open/slot/slot1/close): PokeDNA re-fetches an
 * icon through icon_tiles() on every blit; PokeLinkSim reads the tiles it already
 * uploaded to OBJ VRAM, so a blit costs no ROM or SD read. */

/* Any icon art at all? (compiled blob or, from L4, a registered ROM.) Probed once. */
bool boxoam_icons_available(void) {
  assert(s_icons >= -1 && s_icons <= 1);
  if (s_icons < 0) {
    const uint8_t* t; int b;
    s_icons = mon_icon_oam_for_form_frame(1, 0, 0, &t, &b) ? 1 : 0;
  }
  return s_icons == 1;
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
    s_covered[s] = 1;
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
  if (!p || !p->species || p->isEgg || p->isBadEgg) return;
  const uint8_t* tiles; int bank;
  if (!mon_icon_oam_for_form_frame(p->species, 0, 0, &tiles, &bank)) return;
  upload_tiles(TID_ICON0 + s * MON_ICON_OAM_TILES, tiles,
               MON_ICON_OAM_TILES * MON_ICON_OAM_TILE_BYTES);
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
    if (s_occupied[s]) { upload_slot(s); place_grid_slot(s); }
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
  const uint8_t* base = (const uint8_t*)tile_mem_obj[0] + (uint32_t)(TID_ICON0 + slot * MON_ICON_OAM_TILES) * 32u;
  const uint16_t* pal = &pal_obj_mem[(borrowed ? s_bbank[slot] : s_iconbank[slot]) * 16];
  for (int ty = 0; ty < 4; ty++)
    for (int tx = 0; tx < 4; tx++)
      blit_tile(base + (ty * 4 + tx) * 32, pal, x + tx * 8, y + ty * 8, cx0, cy0, cx1, cy1, grey);
}
