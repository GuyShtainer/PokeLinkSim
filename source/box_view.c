/*
 * PokeDNA-look box-screen chrome (software Mode-3) for PokeLinkSim -- see box_view.h.
 * Ported from PokeDNA's pdna_box.c rendering (the chrome only; the grid icons + the
 * cursor are hardware OBJ sprites in box_oam.c). The wallpaper has a procedural grass
 * fallback so the art-free build still shows a backdrop.
 */
#include <tonc.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>

#include "box_view.h"
#include "ui.h"
#include "data_tables.h"   /* pk_species_name / pk_item_name / pk_national_no */
#include "box_oam.h"       /* boxoam_cell_blit / boxoam_icons_available */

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

/* The hovered mon's 32x32 icon from its OBJ-VRAM tiles, or the "(no art)" tag. */
static void panel_icon(int icon_slot, int x, int y, bool grey) {
  if (icon_slot >= 0 && boxoam_icons_available())
    boxoam_cell_blit(icon_slot, x, y, 0, 0, UI_SCR_W, UI_SCR_H, grey);
  else
    ui_ptext(x - 6, y + 12, UI_DIM, "(no art)");
}

void boxview_panel(const PkMon* p, int icon_slot, const char* owner, int nchosen, bool sel_chosen,
                   bool show_team) {
  ui_panel(0, 0, BV_PANEL_W, 160, UI_PANEL, UI_BORDER);

  /* owner (+ N/6 picked count for the mix picker) */
  char hdr[20]; ui_truncate(hdr, owner ? owner : "", 9);
  ui_text(4, 2, UI_TITLE, hdr);
  if (show_team) { char cnt[8]; siprintf(cnt, "%d/6", nchosen); ui_text(4, 12, nchosen ? UI_OK : UI_WARN, cnt); }

  /* checkered "monitor" backdrop behind the icon */
  draw_checker(5, 26, 66, 50, RGB15(23, 23, 25), RGB15(28, 28, 30));
  m3_frame(4, 25, 71, 76, UI_BORDER);
  if (!p || p->species == 0) { ui_text(16, 84, UI_DIM, "(empty)"); return; }

  panel_icon(icon_slot, 22, 28, show_team && !sel_chosen);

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

/* ---- trade picker chrome ------------------------------------------------------- */

/* Break point of a pairing label that is too wide for the panel: after "next:" or "for", so
 * the species name (the long part) gets a line of its own. -1 = no break point. */
static int pair_break(const char* s) {
  assert(s);
  for (int i = 1; s[i]; i++) {
    if (s[i] != ' ') continue;
    if (s[i - 1] == ':') return i;
    if (i >= 3 && s[i - 3] == 'f' && s[i - 2] == 'o' && s[i - 1] == 'r') return i;
  }
  return -1;
}

/* The side-1 pairing line at y92; wraps to a second line (y101) when it would not fit. */
static void draw_pair(const char* label) {
  assert(label && label[0]);
  int at = (ui_ptext_w(label) > 68) ? pair_break(label) : -1;
  if (at < 0) { ui_ptext_fit(4, 92, 68, UI_TITLE, label); return; }
  char head[16];
  int n = at < (int)sizeof head - 1 ? at : (int)sizeof head - 1;
  memcpy(head, label, (size_t)n);
  head[n] = 0;
  ui_ptext_fit(4, 92, 68, UI_TITLE, head);
  ui_ptext_fit(4, 101, 68, UI_TITLE, label + at + 1);
}

/* adapted from PokeDNA pdna_box.c draw_tab L378: active reads bright, inactive dim; widths
 * and the label inks are ours (`dim_label` greys a tab whose action is not available yet). */
static void draw_tab(int x, int w, const char* label, bool active, bool dim_label) {
  const u16 fill = active ? RGB15(7, 22, 27) : RGB15(3, 10, 14);
  u16 ink = active ? RGB15(29, 31, 31) : RGB15(12, 20, 24);
  if (dim_label && !active) ink = RGB15(8, 14, 17);
  ui_fill_rect(x, 0, w, 12, fill);
  ui_hline(x, 0, w, active ? RGB15(14, 28, 31) : RGB15(6, 16, 20));
  m3_frame(x, 0, x + w - 1, 11, RGB15(2, 8, 11));
  int tw = (int)strlen(label) * 8;
  int tx = x + (w - tw) / 2; if (tx < x + 2) tx = x + 2;
  ui_text(tx, 2, ink, label);
}

void boxview_tab_done(bool active, const char* done_label, bool ready) {
  draw_tab(169, 71, done_label ? done_label : "DONE", active, !ready);
}

void boxview_tabs(int focus, const char* done_label, bool ready) {
  draw_tab(0, 77, "PKMN DATA", false, false);               /* never focused */
  draw_tab(77, 92, "PARTY", focus == 0, false);
  boxview_tab_done(focus == 1, done_label, ready);
}

void boxview_trade_panel(const PkMon* p, int icon_slot, const char* owner, int order,
                         const char* pair_label) {
  ui_panel(0, 12, BV_PANEL_W, 148, UI_PANEL, UI_BORDER);
  char hdr[20]; ui_truncate(hdr, owner ? owner : "", 12);
  ui_ptext_fit(4, 14, 68, UI_TITLE, hdr);
  draw_checker(5, 24, 66, 34, RGB15(23, 23, 25), RGB15(28, 28, 30));
  m3_frame(4, 23, 71, 59, UI_BORDER);
  if (!p || p->species == 0) { ui_ptext(22, 38, UI_DIM, "(empty)"); return; }
  panel_icon(icon_slot, 22, 25, false);

  bool egg = p->isEgg || p->isBadEgg;
  ui_ptext_fit(4, 60, 68, UI_TEXT, egg ? "EGG" : (p->nickname[0] ? p->nickname : pk_species_name(p->species)));
  char buf[24]; int n = 0;
  buf[n++] = 'L'; buf[n++] = 'v';
  n += siprintf(buf + n, "%u", (unsigned)p->level);
  if (p->gender == 0 || p->gender == 1) { buf[n++] = ' '; buf[n++] = p->gender == 0 ? 'M' : 'F'; }
  if (order > 0) n += siprintf(buf + n, " #%d", order);
  buf[n] = 0;
  ui_ptext_fit(4, 70, 68, order > 0 ? UI_OK : UI_TEXT, buf);
  ui_ptext_fit(4, 80, 68, UI_DIM, p->heldItem ? pk_item_name(p->heldItem) : "-");
  if (pair_label && pair_label[0]) draw_pair(pair_label);
}

/* adapted from PokeDNA pdna_main.c app_mon_menu render L6438-6460 (x138, 100 wide; rows 13 px;
 * head 18; hint line at the bottom); the list is fixed at <= 3 rows so no scrolling. */
#define MENU_X 138
#define MENU_W 100
#define MENU_ROW_H 13
#define MENU_HEAD 18
#define MENU_FOOT 11
#define MENU_PAD 6
#define MENU_ROW_W (MENU_W - MENU_PAD - 2 - 4)

void boxview_menu(const char* title, const char* const rows[], const bool enabled[], int n, int sel) {
  if (n < 1 || n > 6) return;
  int mh = MENU_HEAD + n * MENU_ROW_H + MENU_FOOT;
  int my = (UI_SCR_H - mh) / 2;
  ui_panel(MENU_X, my, MENU_W, mh, UI_PANEL, UI_BORDER);
  ui_ptext_fit(MENU_X + MENU_PAD, my + 4, MENU_ROW_W, UI_TITLE, title ? title : "");
  ui_hline(MENU_X + 2, my + 15, MENU_W - 4, UI_BORDER);
  for (int i = 0; i < n; i++) {
    int y = my + MENU_HEAD + i * MENU_ROW_H;
    bool s = (i == sel);
    if (s) ui_panel(MENU_X + 2, y - 1, MENU_W - 4, 12, UI_SEL, UI_TITLE);
    u16 ink = s ? UI_SELTEXT : (enabled[i] ? UI_TEXT : UI_DIM);
    ui_ptext_fit(MENU_X + MENU_PAD, y + 1, MENU_ROW_W, ink, rows[i]);
  }
  ui_text(MENU_X + MENU_PAD, my + mh - 9, UI_DIM, "A ok B back");
}

/* adapted from PokeDNA pdna_box.c artless_cells L2310-2335: an original name chip per cell
 * (our 5x7 face, our colours) where the icon sprite does not exist. Eggs never have an
 * icon blob, so they always get the EGG chip. */
void boxview_cells_artless(const PkMon box[30]) {
  const bool art = boxoam_icons_available();
  for (int i = 0; i < BV_COLS * BV_ROWS; i++) {
    if (!box[i].species) continue;
    int cx = BV_GRID_X + (i % BV_COLS) * BV_CELL_W, cy = BV_GRID_Y + (i / BV_COLS) * BV_CELL_H;
    if (box[i].isEgg || box[i].isBadEgg)
      ui_name_chip(cx, cy + 5, BV_CELL_W - 2, 12, 0x2A7A, 0x0000, "EGG");
    else if (!art)
      ui_name_chip(cx, cy + 5, BV_CELL_W - 2, 12, UI_PANEL, UI_TEXT, pk_species_name(box[i].species));
  }
}

/* adapted from PokeDNA pdna_box.c era_cell_mark L2478-2488: the pad sits in the cell's
 * bottom-right corner, the one spot no neighbouring 32x32 icon reaches. */
void boxview_cell_mark(int x, int y, int digit) {
  if (digit < 1 || digit > 9) return;
  int cx = x + (BV_CELL_W - 8), cy = y + (BV_CELL_H - 9);
  char s[2] = { (char)('0' + digit), 0 };
  ui_fill_rect(cx, cy, 8, 9, RGB15(0, 0, 0));
  ui_fill_rect(cx + 1, cy + 1, 6, 7, UI_OK);
  ui_ptext(cx + 2, cy + 1, RGB15(0, 0, 0), s);              /* the 5x7 face: rows cy+1..cy+8 */
}
