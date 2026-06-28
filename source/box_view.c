/*
 * PokeDNA-look box-screen chrome (software Mode-3) for PokeLinkSim -- see box_view.h.
 * Ported from PokeDNA's pdna_box.c rendering (the chrome only; the grid icons + the
 * cursor are hardware OBJ sprites in box_oam.c). The wallpaper has a procedural grass
 * fallback so the art-free build still shows a backdrop.
 */
#include <tonc.h>
#include <stdio.h>
#include <string.h>

#include "box_view.h"
#include "ui.h"
#include "data_tables.h"   /* pk_species_name / pk_item_name / pk_national_no */
#include "mon_icons.h"     /* mon_icon_for (32x32 RGB15, NULL when art-free)  */

/* filled rectangle helper (tonc m3_rect fills [l,r)x[t,b)) */
static void fill_rect(int x, int y, int w, int h, u16 c) { m3_rect(x, y, x + w, y + h, c); }

/* ---- procedural grass wallpaper (the art-free fallback) ---- */
static void draw_leaf(int x, int y, u16 dk, u16 lt) {
  m3_plot(x + 1, y, dk);     m3_plot(x + 2, y, lt);
  m3_plot(x, y + 1, dk);     m3_plot(x + 1, y + 1, lt); m3_plot(x + 2, y + 1, dk);
  m3_plot(x + 1, y + 2, dk);
}
static void draw_grass(int x, int y, int w, int h) {
  const u16 base = RGB15(19, 25, 12), dk = RGB15(13, 19, 6), lt = RGB15(22, 28, 15);
  fill_rect(x, y, w, h, base);
  for (int j = 0; j + 6 < h; j += 12) {
    int off = ((j / 12) & 1) ? 8 : 0;
    for (int i = off; i + 4 < w; i += 16) draw_leaf(x + i + 2, y + j + 3, dk, lt);
  }
}

/* ---- real wallpaper blit (weak: the generated wallpapers.c overrides these) ---- */
const uint16_t* wallpaper_tile_data(int wp, int* ntiles);
const uint16_t* wallpaper_tilemap(int wp);
__attribute__((weak)) const uint16_t* wallpaper_tile_data(int wp, int* n) { (void)wp; if (n) *n = 0; return 0; }
__attribute__((weak)) const uint16_t* wallpaper_tilemap(int wp) { (void)wp; return 0; }

void boxview_wallpaper(int wp) {
  const int x = BV_WP_X, y = BV_WP_Y, w = BV_WP_W, h = BV_WP_H;
  int nt; const uint16_t* tiles = wallpaper_tile_data(wp, &nt);
  const uint16_t* map = wallpaper_tilemap(wp);
  if (!tiles || !map) { draw_grass(x, y, w, h); return; }
  for (int ty = 0; ty < 18; ty++)
    for (int tx = 0; tx < 20; tx++) {
      const uint16_t* t = tiles + (uint32_t)map[ty * 20 + tx] * 64;
      int bx = x + tx * 8, by = y + ty * 8;
      for (int j = 0; j < 8 && by + j < y + h; j++)
        for (int i = 0; i < 8 && bx + i < x + w; i++)
          m3_plot(bx + i, by + j, t[j * 8 + i] & 0x7FFF);
    }
}

/* ---- banner ---- */
static void tri_left(int x, int y, u16 c)  { for (int i = 0; i < 4; i++) for (int j = 3 - i; j <= 3 + i; j++) m3_plot(x + i, y + j, c); }
static void tri_right(int x, int y, u16 c) { for (int i = 0; i < 4; i++) for (int j = 3 - i; j <= 3 + i; j++) m3_plot(x + (3 - i), y + j, c); }

void boxview_banner(const char* name) {
  const int x = BV_WP_X, y = BV_WP_Y, w = BV_WP_W;
  const u16 fill = RGB15(30, 27, 14), hi = RGB15(31, 31, 24), sh = RGB15(24, 15, 2),
            bd = RGB15(14, 9, 0), ink = RGB15(8, 5, 0);
  fill_rect(x, y, w, 14, fill);
  ui_hline(x, y, w, hi);
  ui_hline(x, y + 13, w, sh);
  m3_frame(x, y, x + w - 1, y + 13, bd);
  tri_left(x + 5, y + 4, ink);
  tri_right(x + w - 9, y + 4, ink);
  char nm[20]; ui_truncate(nm, name && name[0] ? name : "BOX", 16);
  int tw = (int)strlen(nm) * 8;
  int tx = x + (w - tw) / 2; if (tx < x + 12) tx = x + 12;
  ui_text(tx, y + 3, ink, nm);
}

/* ---- left PKMN DATA panel ---- */
static void draw_checker(int x, int y, int w, int h, u16 a, u16 b) {
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++)
      m3_plot(x + i, y + j, (((i >> 3) ^ (j >> 3)) & 1) ? a : b);
}
static const char* gender_str(uint8_t g) { return g == 0 ? " M" : g == 1 ? " F" : ""; }

void boxview_panel(const PkMon* p, const char* owner, int nchosen, bool sel_chosen, bool show_team) {
  ui_panel(0, 0, BV_PANEL_W, 160, UI_PANEL, UI_BORDER);

  /* owner (+ N/6 picked count for the mix picker) */
  char hdr[20]; ui_truncate(hdr, owner ? owner : "", 9);
  ui_text(4, 2, UI_TITLE, hdr);
  if (show_team) { char cnt[8]; siprintf(cnt, "%d/6", nchosen); ui_text(4, 12, nchosen ? UI_OK : UI_WARN, cnt); }

  /* checkered "monitor" backdrop behind the icon */
  draw_checker(5, 26, 66, 50, RGB15(23, 23, 25), RGB15(28, 28, 30));
  m3_frame(4, 25, 71, 76, UI_BORDER);
  if (!p || p->species == 0) { ui_text(16, 84, UI_DIM, "(empty)"); return; }

  const u16* icon = mon_icon_for(p->species);
  if (icon) { if (!show_team || sel_chosen) ui_icon32(22, 28, icon); else ui_icon32_grey(22, 28, icon); }

  char buf[40];
  siprintf(buf, "No.%u", (unsigned)pk_national_no(p->species));
  ui_text(4, 80, UI_DIRCLR, buf);
  if (p->isShiny) ui_text(56, 80, UI_WARN, "*");
  char nm[24];
  ui_truncate(nm, p->nickname[0] ? p->nickname : pk_species_name(p->species), 9);
  ui_text(4, 92, sel_chosen ? UI_TEXT : UI_DIM, nm);
  siprintf(buf, "Lv%u%s", (unsigned)p->level, gender_str(p->gender));
  ui_text(4, 104, UI_TEXT, buf);
  char sp[24]; ui_truncate(sp, pk_species_name(p->species), 9);
  ui_text(4, 114, UI_DIM, sp);
  ui_text(4, 128, UI_DIRCLR, "Item");
  char it[24]; ui_truncate(it, p->heldItem ? pk_item_name(p->heldItem) : "-", 9);
  ui_text(4, 138, UI_TEXT, it);
  if (show_team) ui_text(4, 150, sel_chosen ? UI_OK : UI_DIM, sel_chosen ? "(in team)" : "(out)");
}
