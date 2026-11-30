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
#include "box_oam.h"       /* boxoam_cell_blit */
#include "rom_art.h"
#include "pls_summary.h"  /* pls_portrait_fetch */
#include "artbuf.h"       /* romart_wallpaper_draw */

/* filled rectangle helper (tonc m3_rect fills [l,r)x[t,b)) */
static void fill_rect(int x, int y, int w, int h, u16 c) { m3_rect(x, y, x + w, y + h, c); }

/* Wallpaper clip rectangle [cx0,cx1) x [cy0,cy1): the whole screen except while
 * boxview_backdrop_rect() repaints a small piece of the wallpaper. */
static int s_cx0 = 0, s_cy0 = 0, s_cx1 = 240, s_cy1 = 160;
static void cplot(int x, int y, u16 c) {
  if (x >= s_cx0 && x < s_cx1 && y >= s_cy0 && y < s_cy1) m3_plot(x, y, c);
}
static void cfill(int x, int y, int w, int h, u16 c) {
  assert(w >= 0 && h >= 0);
  int x0 = x > s_cx0 ? x : s_cx0, y0 = y > s_cy0 ? y : s_cy0;
  int x1 = x + w < s_cx1 ? x + w : s_cx1, y1 = y + h < s_cy1 ? y + h : s_cy1;
  if (x0 < x1 && y0 < y1) m3_rect(x0, y0, x1, y1, c);
}

/* ---- procedural grass wallpaper (the art-free fallback) ---- */
static void draw_leaf(int x, int y, u16 dk, u16 lt) {
  cplot(x + 1, y, dk);     cplot(x + 2, y, lt);
  cplot(x, y + 1, dk);     cplot(x + 1, y + 1, lt); cplot(x + 2, y + 1, dk);
  cplot(x + 1, y + 2, dk);
}
static void draw_grass(int x, int y, int w, int h) {
  assert(w > 0 && h > 0);
  assert(s_cx0 < s_cx1 && s_cy0 < s_cy1);
  const u16 base = RGB15(19, 25, 12), dk = RGB15(13, 19, 6), lt = RGB15(22, 28, 15);
  cfill(x, y, w, h, base);
  for (int j = 0; j + 6 < h; j += 12) {
    int off = ((j / 12) & 1) ? 8 : 0;
    for (int i = off; i + 4 < w; i += 16) draw_leaf(x + i + 2, y + j + 3, dk, lt);
  }
}

/* ---- wallpaper: the user's ROM when it pins one, else the grass above ---- */
static void wallpaper_draw(int wp) {
  assert(wp >= 0);
  assert(s_cx0 < s_cx1 && s_cy0 < s_cy1);
  if (romart_wallpaper_draw(wp, s_cx0, s_cy0, s_cx1 - s_cx0, s_cy1 - s_cy0)) return;
  draw_grass(BV_WP_X, BV_WP_Y, BV_WP_W, BV_WP_H);   /* no ROM / Walda id / unpinned revision */
}

void boxview_wallpaper(int wp) { wallpaper_draw(wp); }

/* Repaint the rectangle (x,y,w,h) of the box screen's backdrop: UI_BG, then whatever part of
 * the wallpaper lies under it. Used to erase a footer line without repainting the screen. */
void boxview_backdrop_rect(int wp, int x, int y, int w, int h) {
  assert(wp >= 0);
  assert(w > 0 && h > 0 && x >= 0 && y >= 0 && x + w <= 240 && y + h <= 160);
  ui_fill_rect(x, y, w, h, UI_BG);
  s_cx0 = x; s_cy0 = y; s_cx1 = x + w; s_cy1 = y + h;
  wallpaper_draw(wp);
  s_cx0 = 0; s_cy0 = 0; s_cx1 = 240; s_cy1 = 160;
}

/* ---- banner ---- */
static void tri_left(int x, int y, u16 c)  { for (int i = 0; i < 4; i++) for (int j = 3 - i; j <= 3 + i; j++) m3_plot(x + i, y + j, c); }
static void tri_right(int x, int y, u16 c) { for (int i = 0; i < 4; i++) for (int j = 3 - i; j <= 3 + i; j++) m3_plot(x + (3 - i), y + j, c); }

/* Banner bar; the label is centred in [lx0, lx1) (the whole bar by default). */
static void banner_draw(const char* name, int lx0, int lx1) {
  assert(lx0 < lx1);
  assert(name);
  const int x = BV_WP_X, y = BV_WP_Y, w = BV_WP_W;
  const u16 fill = RGB15(30, 27, 14), hi = RGB15(31, 31, 24), sh = RGB15(24, 15, 2),
            bd = RGB15(14, 9, 0), ink = RGB15(8, 5, 0);
  fill_rect(x, y, w, 14, fill);
  ui_hline(x, y, w, hi);
  ui_hline(x, y + 13, w, sh);
  m3_frame(x, y, x + w - 1, y + 13, bd);
  tri_left(x + 5, y + 4, ink);
  tri_right(x + w - 9, y + 4, ink);
  char nm[20]; ui_truncate(nm, name[0] ? name : "BOX", 16);
  int tw = (int)strlen(nm) * 8;
  int tx = lx0 + (lx1 - lx0 - tw) / 2; if (tx < lx0) tx = lx0;
  ui_text(tx, y + 3, ink, nm);
}

void boxview_banner(const char* name) {
  assert(BV_WP_W > 24);
  assert(BV_WP_X >= 0);
  banner_draw(name ? name : "", BV_WP_X + 12, BV_WP_X + BV_WP_W - 12);
}

/* Party panel open: the panel hides the left part of the bar, so the label sits right of it. */
void boxview_banner_right(const char* name, int x0) {
  assert(x0 >= BV_WP_X && x0 < BV_WP_X + BV_WP_W - 12);
  banner_draw(name ? name : "", x0, BV_WP_X + BV_WP_W - 10);
}

/* ---- left PKMN DATA panel ---- */
static void draw_checker(int x, int y, int w, int h, u16 a, u16 b) {
  assert(w > 0 && h > 0);
  assert(x >= 0 && y >= 0);
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++)
      m3_plot(x + i, y + j, (((i >> 3) ^ (j >> 3)) & 1) ? a : b);
}
static const char* gender_str(uint8_t g) { return g == 0 ? " M" : g == 1 ? " F" : ""; }

/* The hovered mon's 32x32 icon from its OBJ-VRAM tiles, or the "(no art)" tag. */
static void panel_icon(int icon_slot, int x, int y, bool grey) {
  assert(icon_slot >= -1 && icon_slot < BV_COLS * BV_ROWS);
  assert(x >= 0 && y >= 0);
  if (boxoam_slot_has_icon(icon_slot))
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

/* The side-1 pairing line at y0; wraps to a second line (y0+9) when it would not fit. */
static void draw_pair(const char* label, int y0) {
  assert(label && label[0]);
  assert(y0 >= 12 && y0 + 9 <= 152);
  int at = (ui_ptext_w(label) > 68) ? pair_break(label) : -1;
  if (at < 0) { ui_ptext_fit(4, y0, 68, UI_TITLE, label); return; }
  char head[16];
  int n = at < (int)sizeof head - 1 ? at : (int)sizeof head - 1;
  memcpy(head, label, (size_t)n);
  head[n] = 0;
  ui_ptext_fit(4, y0, 68, UI_TITLE, head);
  ui_ptext_fit(4, y0 + 9, 68, UI_TITLE, label + at + 1);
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
  assert(!done_label || strlen(done_label) < 16);    /* tpick_done_label's buffer */
  if (done_label && !done_label[0]) return;          /* "" = no DONE tab (single-pick S3) */
  draw_tab(169, 71, done_label ? done_label : "DONE", active, !ready);
}

void boxview_tabs(int focus, const char* done_label, bool ready) {
  assert(focus >= -1 && focus <= 1);
  assert(!done_label || strlen(done_label) < 16);
  draw_tab(0, 77, "PKMN DATA", false, false);               /* never focused */
  draw_tab(77, 92, "PARTY", focus == 0, false);
  boxview_tab_done(focus == 1, done_label, ready);
}

/* The hovered mon's portrait cache: one ROM read per hover change, never per redraw. The pixels
 * stay in the AB_PORTRAIT arena (held soft, so a wallpaper/prefs take may steal it); the key is what
 * the picture depends on (species, personality, shiny), and artbuf_epoch proves nobody re-took the
 * arena since. Failed fetches are remembered for the same mon so an idle redraw never re-reads. */
static struct { uint32_t pid; uint32_t epoch; uint16_t sp; uint8_t shiny, state; } s_pf;   /* state 0 none,1 ok,2 failed */

static const u16* trade_portrait(const PkMon* p) {
  assert(p != NULL);
  if (p->isEgg || p->isBadEgg || p->species == 0) return NULL;
  uint8_t sh = p->isShiny ? 1 : 0;
  if (s_pf.state && s_pf.pid == p->personality && s_pf.sp == p->species && s_pf.shiny == sh) {
    if (s_pf.state == 2) return NULL;
    const u16* c = (const u16*)(const void*)artbuf_cached(AB_PORTRAIT);
    if (c && artbuf_epoch == s_pf.epoch) return c;
  }
  const u16* spr = pls_portrait_fetch(p, false);
  s_pf.pid = p->personality; s_pf.sp = p->species; s_pf.shiny = sh;
  s_pf.state = spr ? 1 : 2;
  if (spr) { artbuf_soft(AB_PORTRAIT); s_pf.epoch = artbuf_epoch; }
  return spr;
}

void boxview_trade_forget(void) {
  s_pf.state = 0;
  pls_portrait_release();
}

static void blit_portrait(int x, int y, const u16* spr) {
  assert(spr != NULL);
  assert(x >= 0 && y >= 0 && x + 64 <= 240 && y + 64 <= 160);
  for (int j = 0; j < 64; j++)
    for (int i = 0; i < 64; i++) {
      u16 px = spr[j * 64 + i];
      if (px & 0x8000) m3_plot(x + i, y + j, (u16)(px & 0x7FFF));
    }
}

void boxview_trade_panel(const PkMon* p, int icon_slot, const char* owner, int order,
                         const char* pair_label) {
  assert(order >= 0 && order <= 8);
  assert(icon_slot >= -1 && icon_slot < BV_COLS * BV_ROWS);
  const bool has = p && p->species != 0;
  const u16* spr = has ? trade_portrait(p) : NULL;   /* the SD read happens here, before any drawing */
  ui_panel(0, 12, BV_PANEL_W, 148, UI_PANEL, UI_BORDER);
  char hdr[20]; ui_truncate(hdr, owner ? owner : "", 12);
  ui_ptext_fit(4, 14, 68, UI_TITLE, hdr);
  draw_checker(5, 24, 66, 66, RGB15(23, 23, 25), RGB15(28, 28, 30));
  m3_frame(4, 23, 71, 90, UI_BORDER);
  if (!has) { ui_ptext(22, 53, UI_DIM, "(empty)"); return; }
  if (spr) blit_portrait(6, 25, spr);
  else panel_icon(icon_slot, 22, 41, false);

  bool egg = p->isEgg || p->isBadEgg;
  char buf[24]; int n = 0;
  if (!egg) {
    siprintf(buf, "No.%u", (unsigned)pk_national_no(p->species));
    ui_ptext(4, 92, UI_DIRCLR, buf);
    if (p->isShiny) ui_ptext(56, 92, UI_WARN, "*");
  }
  const char* sp = pk_species_name(p->species);
  ui_ptext_fit(4, 102, 68, UI_TEXT, egg ? "EGG" : (p->nickname[0] ? p->nickname : sp));
  buf[n++] = 'L'; buf[n++] = 'v';
  n += siprintf(buf + n, "%u", (unsigned)p->level);
  if (p->gender == 0 || p->gender == 1) { buf[n++] = ' '; buf[n++] = p->gender == 0 ? 'M' : 'F'; }
  if (order > 0) n += siprintf(buf + n, " #%d", order);
  buf[n] = 0;
  ui_ptext_fit(4, 112, 68, order > 0 ? UI_OK : UI_TEXT, buf);
  if (!egg) ui_ptext_fit(4, 122, 68, UI_DIM, sp);
  if (p->heldItem && !egg) ui_ptext_fit(2, 132, 72, UI_TEXT, pk_item_name(p->heldItem));
  else ui_ptext(4, 132, UI_DIM, "-");
  if (pair_label && pair_label[0]) draw_pair(pair_label, 142);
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
  assert(rows && enabled);
  assert(sel >= 0 && sel < 7);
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
 * (our 5x7 face, our colours) where no icon sprite is drawn (no ROM, an unreadable icon). An
 * egg gets the EGG chip, a mon its species chip; a cell with an icon gets nothing. */
void boxview_cells_artless(const PkMon box[30]) {
  assert(box);
  assert(BV_COLS * BV_ROWS == 30);
  for (int i = 0; i < BV_COLS * BV_ROWS; i++) {
    if (!box[i].species) continue;
    int cx = BV_GRID_X + (i % BV_COLS) * BV_CELL_W, cy = BV_GRID_Y + (i / BV_COLS) * BV_CELL_H;
    if (boxoam_slot_has_icon(i)) continue;
    if (box[i].isEgg || box[i].isBadEgg)
      ui_name_chip(cx, cy + 5, BV_CELL_W - 2, 12, 0x2A7A, 0x0000, "EGG");
    else
      ui_name_chip(cx, cy + 5, BV_CELL_W - 2, 12, UI_PANEL, UI_TEXT, pk_species_name(box[i].species));
  }
}

/* adapted from PokeDNA pdna_box.c era_cell_mark L2478-2488: the pad sits in the cell's
 * bottom-right corner, the one spot no neighbouring 32x32 icon reaches. */
void boxview_cell_mark(int x, int y, int digit) {
  assert(x >= 0 && y >= 0);
  assert(digit >= 0 && digit <= 9);
  if (digit < 1 || digit > 9) return;
  int cx = x + (BV_CELL_W - 8), cy = y + (BV_CELL_H - 9);
  char s[2] = { (char)('0' + digit), 0 };
  ui_fill_rect(cx, cy, 8, 9, RGB15(0, 0, 0));
  ui_fill_rect(cx + 1, cy + 1, 6, 7, UI_OK);
  ui_ptext(cx + 2, cy + 1, RGB15(0, 0, 0), s);              /* the 5x7 face: rows cy+1..cy+8 */
}
