#ifndef BOX_VIEW_H
#define BOX_VIEW_H

#include <stdint.h>
#include <stdbool.h>
#include "gen3_mon.h"

/* PokeDNA-look box-screen chrome (the software Mode-3 parts: the left PKMN DATA
 * panel, the wallpaper backdrop, the box-name banner). The 6x5 mon-icon grid and
 * the cursor/marks ON TOP are hardware OBJ sprites (box_oam.h). Pure rendering --
 * no module state -- so the box loop in main.c owns the flow and selection. */

/* Geometry (shared with box_oam.c -- keep in sync). */
#define BV_PANEL_W 76
#define BV_WP_X    78
#define BV_WP_Y    12
#define BV_WP_W    162
#define BV_WP_H    141
#define BV_GRID_X  82
#define BV_GRID_Y  30
#define BV_COLS    6
#define BV_ROWS    5
#define BV_CELL_W  24
#define BV_CELL_H  22

/* Blit the wallpaper for render id `wp` into the grid region, or the procedural
 * grass fallback when no generated wallpaper art is present. */
void boxview_wallpaper(int wp);

/* The tan ◄ box-name ► banner across the top of the grid region. */
void boxview_banner(const char* name);
/* Same bar for an open party panel: the label is centred right of x0 (panel edge). */
void boxview_banner_right(const char* name, int x0);
/* Repaint rect (x,y,w,h) of the backdrop (UI_BG + the wallpaper under it) without a full redraw. */
void boxview_backdrop_rect(int wp, int x, int y, int w, int h);

/* The left PKMN DATA panel: owner, the hovered mon's icon, No./name/Lv/gender/item.
 * p NULL/empty -> "(empty)". When `show_team` (the mix picker), also shows the N/6
 * picked count and an (in team)/(out) line, and greys the icon when not picked; when
 * false (the trade single-pick) those are omitted and the icon is always full-colour. */
void boxview_panel(const PkMon* p, int icon_slot, const char* owner, int nchosen, bool sel_chosen,
                   bool show_team);
/* `icon_slot` = the hovered mon's box_oam grid slot whose OBJ-VRAM tiles are blitted as the
 * 32x32 icon (no ROM/SD read); < 0 (or no icon art) draws "(no art)". */

/* ---- PC-box trade picker chrome (adapted from PokeDNA pdna_box.c) ---- */

/* Top tab row: PKMN DATA 0-76 (never focused) | PARTY 77-168 | DONE 169-239.
 * focus -1 none, 0 PARTY, 1 DONE; `ready` dims the DONE label until START is valid.
 * done_label "" draws no DONE tab at all (the single-pick S3 has none). */
void boxview_tabs(int focus, const char* done_label, bool ready);
/* Just the DONE tab (redrawn after the party panel, which overlaps its left edge). */
void boxview_tab_done(bool active, const char* done_label, bool ready);

/* The trade picker's left panel (owner, checkered portrait box (ROM sprite, else the box icon), No., name,
 * Lv + order, species, held item and,
 * on side 1, the pairing line). p NULL = "(empty)"; order 0 = not picked; pair_label may be NULL. */
void boxview_trade_panel(const PkMon* p, int icon_slot, const char* owner, int order,
                         const char* pair_label);

/* Drop the hovered-portrait cache and give the AB_PORTRAIT arena back (picker entry and exit). */
void boxview_trade_forget(void);

/* The A-menu popup, fixed at x138: title, n rows (dim when !enabled[i]), row `sel` highlighted. */
void boxview_menu(const char* title, const char* const rows[], const bool enabled[], int n, int sel);

/* Artless: an original name chip per occupied cell ("EGG" chip for eggs, always). */
void boxview_cells_artless(const PkMon box[30]);

/* Pick pad (8x9 black, 6x7 green, order digit 1..8) at the bottom-right of the cell whose
 * top-left is (x,y). Bitmap only -- no OBJ tiles. */
void boxview_cell_mark(int x, int y, int digit);

#endif /* BOX_VIEW_H */
