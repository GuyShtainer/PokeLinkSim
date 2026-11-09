/*
 * The original-PC party panel for the trade picker -- see box_party.h.
 *
 * ADAPTED from PokeDNA @ce6b63d4 (golden rules apply in full here, no verbatim exemption):
 *   pcp_pos / pcp_fill_plate / pcp_draw_slot / pcp_draw_cancel / pcp_draw_panel
 *       <- source/pdna_box.c L3723-3990; colours UI_PCP_* <- source/ui.h L75-109;
 *          geometry PDNA_PCP_* <- source/pdna_layout.h L2190-2278
 *   strip_restore_icons <- pdna_box.c L3922 (here: a clipped blit of the sliver that
 *          sticks out right of the panel)
 * Removed: app_can_edit, snd_deny, party_strip_overlay, the icon-store declare pass.
 * ui_ptext_fit_shadow_tight -> a local tight/shadow loop (the tight face is not ported).
 */
#include <tonc.h>
#include <string.h>
#include <assert.h>
#include "box_party.h"
#include "box_oam.h"
#include "rom_art.h"
#include "box_view.h"
#include "ui.h"
#include "data_tables.h"

/* ---- colours (PokeDNA ui.h L75-109, measured off the retail PC screen) ---- */
#define C_PANEL_OUTER   RGB15(10, 12, 14)
#define C_PANEL_MID     RGB15(17, 21, 22)
#define C_PANEL_HILITE  RGB15( 7, 13, 12)
#define C_PANEL_SHADOW  RGB15( 3,  9,  8)
#define C_FILL_A        RGB15(12, 21, 20)
#define C_FILL_B        RGB15(10, 17, 17)
#define C_TILE_BORDER   RGB15( 8, 10, 11)
#define C_CURSOR        RGB15(31, 14,  6)
#define C_TILE_HI       RGB15(17, 22, 30)
#define C_TILE_MID      RGB15( 6, 14, 30)
#define C_TILE_SHADOW   RGB15( 6, 11, 19)
#define C_CANCEL_BODY   RGB15(21, 26, 30)
#define C_CANCEL_GLYPH  RGB15(31, 31, 31)
#define C_CANCEL_SHADOW RGB15(16, 23, 13)

/* ---- geometry (PokeDNA pdna_layout.h L2190-2278) ---- */
#define PANEL_Y1      159
#define BANNER_Y1      26
#define LB_MID_X0      83
#define LB_MID_X1      84
#define LB_HI_X0       85
#define LB_HI_X1       87
#define RB_SH_X0      170
#define RB_SH_X1      172
#define RB_MID_X0     173
#define RB_MID_X1     174
#define RB_OUTER_X    175
#define BB_SH_Y0      152
#define BB_SH_Y1      154
#define BB_MID_Y0     155
#define BB_MID_Y1     157
#define BB_OUTER_Y0   158
#define FILL_X0        88
#define FILL_X1       169
#define FILL_Y1       151
#define COL_X0        137
#define COL_X1        166
#define COL_Y0          8
#define SLOT_H         24
#define SLOT_VISH      23
#define S1_X0          89
#define S1_X1         118
#define S1_Y0          56
#define S1_Y1          78
#define CANCEL_X0     136
#define CANCEL_X1     167
#define CANCEL_Y0     138
#define CANCEL_Y1     149
#define ICON_DX        (-1)
#define ICON_DY        (-8)
#define OCCLUDE_X1    (BP_PANEL_X1 + 1)

/* Physical bbox (inclusive) of party index idx: 0 = the offset tile, 1..5 = column rows. */
static void tile_pos(int idx, int* x0, int* y0, int* x1, int* y1) {
  assert(idx >= 0 && idx < 6);
  assert(x0 && y0 && x1 && y1);
  if (idx == 0) { *x0 = S1_X0; *x1 = S1_X1; *y0 = S1_Y0; *y1 = S1_Y1; return; }
  *x0 = COL_X0; *x1 = COL_X1;
  *y0 = COL_Y0 + (idx - 1) * SLOT_H;
  *y1 = *y0 + SLOT_VISH - 1;
}

void boxparty_tip(int sel, int* x, int* y) {
  assert(x && y);
  assert(sel >= 0 && sel <= BP_CANCEL);
  if (sel >= BP_CANCEL) { *x = CANCEL_X0 + 6; *y = CANCEL_Y0 + 6; return; }
  int x0, y0, x1, y1;
  tile_pos(sel < 0 ? 0 : sel, &x0, &y0, &x1, &y1);
  *x = x0 + 10; *y = y0 + 14; (void)x1; (void)y1;
}

/* Retail's 3-tone bevelled blue plate (PokeDNA pcp_fill_plate): light top row + left
 * column, mid main fill, darker right column. (x0,y0)-(x1,y1) = the tile's outer box. */
static void fill_plate(int x0, int y0, int x1) {
  assert(x1 > x0 + 2);
  assert(y0 >= 0 && y0 + 21 < 160);
  m3_rect(x0 + 1, y0 + 2,  x1,     y0 + 12, C_TILE_MID);
  m3_rect(x0 + 1, y0 + 12, x1,     y0 + 21, C_TILE_HI);
  m3_line(x0 + 1, y0 + 1,  x1 - 1, y0 + 1,  C_TILE_HI);
  m3_line(x0 + 1, y0 + 21, x1 - 1, y0 + 21, C_TILE_MID);
  m3_plot(x1 - 1, y0 + 1,  C_TILE_MID);
  m3_line(x1 - 1, y0 + 2,  x1 - 1, y0 + 21, C_TILE_SHADOW);
  m3_line(x0 + 1, y0 + 1,  x0 + 1, y0 + 20, C_TILE_HI);
}

/* A party member without an icon: an original name chip (EGG chip for eggs). */
static void tile_chip(int x0, int y0, int x1, const PkMon* p) {
  assert(p && p->species);
  assert(x1 > x0);
  int cw = (x1 - x0 + 1) - 2, cy = y0 + 5;
  if (p->isEgg || p->isBadEgg) ui_name_chip(x0 + 1, cy, cw, 12, 0x2A7A, 0x0000, "EGG");
  else ui_name_chip(x0 + 1, cy, cw, 12, UI_PANEL, UI_TEXT, pk_species_name(p->species));
}

/* The icon from the borrowed slot's VRAM tiles at retail's fixed anchor (-1,-8): 1 px of
 * overflow left/right/bottom, up to 8 px above, bounded only by the panel top. */
static bool tile_icon(int idx, int x0, int y0, int x1, int y1) {
  assert(idx >= 0 && idx < 6);
  assert(x1 > x0 && y1 > y0);
  int cell = boxoam_strip_cell(idx);
  if (cell < 0) return false;
  int cy0 = y0 + ICON_DY; if (cy0 < 0) cy0 = 0;
  boxoam_cell_blit(cell, x0 + ICON_DX, y0 + ICON_DY, x0 + ICON_DX, cy0, x1 + 2, y1 + 2, false);
  return true;
}

static void draw_slot(int idx, const PkMon* p, int order, bool selected) {
  assert(idx >= 0 && idx < 6);
  assert(order >= 0 && order <= 8);
  int x0, y0, x1, y1;
  tile_pos(idx, &x0, &y0, &x1, &y1);
  m3_frame(x0, y0, x1 + 1, y1 + 1, selected ? C_CURSOR : C_TILE_BORDER);
  fill_plate(x0, y0, x1);
  if (!p || p->species == 0) return;                      /* empty position: the plate alone */
  if (!tile_icon(idx, x0, y0, x1, y1)) tile_chip(x0, y0, x1, p);
  if (order > 0) boxview_cell_mark(x1 - 23, y1 - 21, order);   /* pad lands at the tile's bottom-right */
}

/* "CANCEL" at 1 px tighter advance per glyph (36 px -> 30, exactly the pill interior). */
static void draw_tight(int x, int y, u16 ink, const char* s) {
  assert(s);
  assert(x >= 0 && y >= 0);
  char t[2] = { 0, 0 };
  while (*s) {
    t[0] = *s++;
    int w = ui_ptext_w(t);
    ui_ptext(x, y, ink, t);
    x += w - 1;
  }
}

static void draw_cancel(bool selected) {
  m3_rect(CANCEL_X0, CANCEL_Y0, CANCEL_X1 + 1, CANCEL_Y1 + 1, C_CANCEL_BODY);
  m3_frame(CANCEL_X0, CANCEL_Y0, CANCEL_X1 + 1, CANCEL_Y1 + 1, selected ? C_CURSOR : C_CANCEL_BODY);
  const int ys[2] = { CANCEL_Y0, CANCEL_Y1 };
  const int xs[2] = { CANCEL_X0, CANCEL_X1 };
  for (int j = 0; j < 2; j++)                              /* cut the four corners 1 px */
    for (int i = 0; i < 2; i++)
      m3_plot(xs[i], ys[j], (ys[j] & 1) ? C_FILL_B : C_FILL_A);
  draw_tight(CANCEL_X0 + 2, CANCEL_Y0 + 3, C_CANCEL_SHADOW, "CANCEL");
  draw_tight(CANCEL_X0 + 1, CANCEL_Y0 + 2, C_CANCEL_GLYPH, "CANCEL");
}

/* Bevel + teal dither (PokeDNA pcp_draw_panel): highlight band on the left, shadow on the
 * right/bottom; the bottom band is drawn last so it wins the two bottom corners. */
static void draw_panel(void) {
  for (int y = 0; y <= FILL_Y1; y++)
    m3_line(FILL_X0, y, FILL_X1, y, (y & 1) ? C_FILL_B : C_FILL_A);
  m3_rect(BV_PANEL_W, 0, BP_PANEL_X0 + 1, FILL_Y1 + 1, C_PANEL_OUTER);
  m3_rect(LB_MID_X0, 0, LB_MID_X1 + 1, FILL_Y1 + 1, C_PANEL_MID);
  m3_rect(LB_HI_X0,  0, LB_HI_X1 + 1,  FILL_Y1 + 1, C_PANEL_HILITE);
  m3_rect(RB_SH_X0,  BANNER_Y1 + 1, RB_SH_X1 + 1,  FILL_Y1 + 1, C_PANEL_SHADOW);
  m3_rect(RB_MID_X0, BANNER_Y1 + 1, RB_MID_X1 + 1, FILL_Y1 + 1, C_PANEL_MID);
  m3_rect(RB_OUTER_X, BANNER_Y1 + 1, RB_OUTER_X + 1, FILL_Y1 + 1, C_PANEL_OUTER);
  m3_rect(BP_PANEL_X0, BB_SH_Y0,    BP_PANEL_X1 + 1, BB_SH_Y1 + 1,    C_PANEL_SHADOW);
  m3_rect(BP_PANEL_X0, BB_MID_Y0,   BP_PANEL_X1 + 1, BB_MID_Y1 + 1,   C_PANEL_MID);
  m3_rect(BP_PANEL_X0, BB_OUTER_Y0, BP_PANEL_X1 + 1, PANEL_Y1 + 1,    C_PANEL_OUTER);
}

/* Is grid slot s lent to a party tile? (Its VRAM tiles then hold a party icon.) */
static bool slot_lent(int s) {
  assert(s >= 0 && s < BV_COLS * BV_ROWS);
  assert(BV_COLS * BV_ROWS == 30);
  for (int i = 0; i < 6; i++) if (boxoam_strip_cell(i) == s) return true;
  return false;
}

/* The part of a covered column's 32 px icon that sticks out right of the panel (PokeDNA
 * strip_restore_icons): blit only x >= OCCLUDE_X1 from the cell's own VRAM tiles. */
static void restore_sliver(void) {
  for (int s = 0; s < BV_COLS * BV_ROWS; s++) {
    int cx0 = BV_GRID_X + (s % BV_COLS) * BV_CELL_W;
    if (cx0 >= OCCLUDE_X1 || cx0 + 32 <= OCCLUDE_X1 || slot_lent(s)) continue;
    boxoam_cell_blit(s, cx0, BV_GRID_Y + (s / BV_COLS) * BV_CELL_H, OCCLUDE_X1, 0, UI_SCR_W, UI_SCR_H, false);
  }
}

void boxparty_open(const PkMon pty[6]) {
  assert(pty);
  assert(OCCLUDE_X1 > BP_PANEL_X0);
  boxoam_strip_open(BP_PANEL_X0, OCCLUDE_X1);
  /* Load the six icons in ascending ROM-file order: a forward seek continues from the current
   * FAT cluster, a backward one re-walks the chain from the file start (7+ FAT sector reads). */
  uint32_t key[6];
  int ord[6];
  for (int i = 0; i < 6; i++) {
    key[i] = romart_icon_offset(pty[i].species, pty[i].isEgg || pty[i].isBadEgg);
    int j = i;
    while (j > 0 && key[ord[j - 1]] > key[i]) { ord[j] = ord[j - 1]; j--; }
    ord[j] = i;
  }
  for (int k = 0; k < 6; k++) {
    int i = ord[k];
    if (i == 0) boxoam_strip_slot1(0, 0, &pty[0]);
    else        boxoam_strip_slot(i - 1, 0, 0, &pty[i]);
  }
}

void boxparty_close(void) { boxoam_strip_close(); }

void boxparty_draw(const PkMon pty[6], const uint8_t ord[6], int sel) {
  assert(pty && ord);
  assert(sel >= -1 && sel <= BP_CANCEL);
  restore_sliver();
  draw_panel();
  for (int i = 0; i < 6; i++) draw_slot(i, &pty[i], ord[i], sel == i);
  draw_cancel(sel == BP_CANCEL);
}

/* Repaint tile i and, in the column, the tile below it: that tile's icon overhangs 8 px
 * up into tile i, so drawing tile i alone would erase the overhang (full-draw order). */
static void redraw_tile(const PkMon pty[6], const uint8_t ord[6], int i, int sel) {
  assert(i >= 0 && i < 6);
  assert(pty && ord);
  draw_slot(i, &pty[i], ord[i], sel == i);
  if (i >= 1 && i < 5) draw_slot(i + 1, &pty[i + 1], ord[i + 1], sel == i + 1);
}

void boxparty_draw_sel(const PkMon pty[6], const uint8_t ord[6], int old_sel, int new_sel) {
  assert(pty && ord);
  assert(old_sel >= -1 && old_sel <= BP_CANCEL && new_sel >= -1 && new_sel <= BP_CANCEL);
  if (old_sel == new_sel) return;
  for (int k = 0; k < 2; k++) {
    int s = k ? new_sel : old_sel;
    if (s < 0) continue;
    if (s == BP_CANCEL) draw_cancel(new_sel == BP_CANCEL);
    else redraw_tile(pty, ord, s, new_sel);
  }
}
