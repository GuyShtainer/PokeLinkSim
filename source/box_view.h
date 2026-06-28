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

/* The left PKMN DATA panel: owner, the hovered mon's icon, No./name/Lv/gender/item.
 * p NULL/empty -> "(empty)". When `show_team` (the mix picker), also shows the N/6
 * picked count and an (in team)/(out) line, and greys the icon when not picked; when
 * false (the trade single-pick) those are omitted and the icon is always full-colour. */
void boxview_panel(const PkMon* p, const char* owner, int nchosen, bool sel_chosen, bool show_team);

#endif /* BOX_VIEW_H */
