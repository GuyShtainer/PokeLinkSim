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
 * fallbacks in oam_art_stub.c make every icon empty and the hand blank, and the box
 * view draws a software cursor frame so navigation still reads.
 */
#include <tonc.h>
#include "box_oam.h"
#include "mon_icons_oam.h"
#include "hand_oam.h"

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

static inline OBJ_ATTR* oe(int i) { return &s_shadow[i]; }
static void hide(int i) { obj_hide(oe(i)); }

/* DMA `bytes` from src into OBJ tile id `tid` (charblock-4-relative). */
static void upload_tiles(int tid, const void* src, int bytes) {
  uint16_t* dst = (uint16_t*)((uint8_t*)tile_mem_obj[0] + (uint32_t)tid * 32);
  dma3_cpy(dst, src, bytes);
}

void boxoam_enter(void) {
  oam_init(s_shadow, 128);                          /* clears shadow to hidden      */
  for (int i = 0; i < 30; i++) { s_occupied[i] = 0; s_iconbank[i] = 0; }
  s_bob = 0; s_frame = 0;

  /* shared icon palettes -> banks 0..12 (208 colours) */
  for (int i = 0; i < MON_ICON_OAM_BANKS * MON_ICON_OAM_PALLEN; i++)
    pal_obj_mem[i] = mon_icon_oam_pal[i];
  /* hand palette -> bank 13 */
  for (int i = 0; i < 16; i++)
    pal_obj_mem[PB_HAND * 16 + i] = hand_oam_pal[i];
  /* hand tiles -> id 992 */
  upload_tiles(TID_HAND, hand_oam_cursor_tiles, HAND_OAM_TILES * HAND_OAM_TILE_BYTES);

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
  int x = GRID_X + (s % COLS) * CELL_W;
  int y = GRID_Y + (s / COLS) * CELL_H + s_bob;
  obj_set_attr(oe(OE_ICON0 + s),
               ATTR0_SQUARE | ATTR0_4BPP | (y & ATTR0_Y_MASK),
               ATTR1_SIZE_32 | (x & ATTR1_X_MASK),
               ATTR2_ID(TID_ICON0 + s * MON_ICON_OAM_TILES) | ATTR2_PRIO(2) |
               ATTR2_PALBANK(s_iconbank[s]));
}

void boxoam_load_box(const PkMon box[30]) {
  s_frame = 0;                                       /* a fresh box always shows frame 0 */
  for (int s = 0; s < 30; s++) {
    const uint8_t* tiles; int bank;
    /* form 0: PokeLinkSim's PkMon doesn't track Unown form -> all Unown share one icon */
    if (box[s].species &&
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
    if (!s_occupied[s]) continue;
    const uint8_t* tiles; int bank;
    if (mon_icon_oam_for_form_frame(s_species[s], 0, (uint8_t)frame, &tiles, &bank))
      upload_tiles(TID_ICON0 + s * MON_ICON_OAM_TILES, tiles,
                   MON_ICON_OAM_TILES * MON_ICON_OAM_TILE_BYTES);
  }
}

void boxoam_set_bob(int dy) {
  if (dy == s_bob) return;
  s_bob = dy;
  for (int s = 0; s < 30; s++) {
    if (!s_occupied[s]) continue;
    int y = GRID_Y + (s / COLS) * CELL_H + s_bob;
    obj_set_pos(oe(OE_ICON0 + s), GRID_X + (s % COLS) * CELL_W, y);
  }
}

static void hand_xy(int cur, int* hx, int* hy) {
  /* The glove's pointing fingertip sits at sprite-local (13,0); rest it over the
   * icon's top-centre so the cursor sits ON the mon, not to its left. */
  *hx = GRID_X + (cur % COLS) * CELL_W + 3;
  *hy = GRID_Y + (cur / COLS) * CELL_H - 2;
  if (*hy < WP_Y) *hy = WP_Y;
}

void boxoam_cursor(int cur, bool on_title) {
  int hx, hy;
  if (on_title) { hx = WP_X + WP_W / 2 - 4 - 7; hy = 14; }
  else hand_xy(cur, &hx, &hy);
  obj_set_attr(oe(OE_HAND),
               ATTR0_SQUARE | ATTR0_4BPP | (hy & ATTR0_Y_MASK),
               ATTR1_SIZE_32 | (hx & ATTR1_X_MASK),
               ATTR2_ID(TID_HAND) | ATTR2_PRIO(0) | ATTR2_PALBANK(PB_HAND));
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
