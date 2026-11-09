#ifndef BOX_PARTY_H
#define BOX_PARTY_H

#include <stdint.h>
#include <stdbool.h>
#include "gen3_mon.h"

/* The original-PC party panel for the trade picker (adapted from PokeDNA pdna_box.c
 * pcp_*): a bevelled teal panel over grid columns 0-3 holding six blue tiles (the
 * offset tile + a column of five) and a CANCEL pill. Pure Mode 3 plus the borrowed
 * OBJ-VRAM icons of box_oam.h's strip. Artless: name chips instead of icons. */

#define BP_PANEL_X0   82      /* panel outer bbox, inclusive            */
#define BP_PANEL_X1  175
#define BP_CANCEL     6       /* `sel` value of the CANCEL pill          */

/* Open: hide the covered grid columns and load the six party icons into the lent slots.
 * Call before boxparty_draw. Costs 0 reads (icons come from the compiled blob / L4's ROM). */
void boxparty_open(const PkMon pty[6]);

/* Close: give the covered cells their own icons back. The caller repaints the grid. */
void boxparty_close(void);

/* Draw the panel: `pty[i].species == 0` = empty tile; `ord[i]` = pick order 1..8 (0 none);
 * `sel` = tile 0..5 or BP_CANCEL, highlighted with the cursor border. */
void boxparty_draw(const PkMon pty[6], const uint8_t ord[6], int sel);

/* Move the highlight from `old_sel` to `new_sel` (each -1, a tile or BP_CANCEL) by redrawing
 * only those two tiles / the pill; the rest of the panel is untouched (no strobe). */
void boxparty_draw_sel(const PkMon pty[6], const uint8_t ord[6], int old_sel, int new_sel);

/* Where the cursor tip rests for `sel` (tile or CANCEL). */
void boxparty_tip(int sel, int* x, int* y);

#endif /* BOX_PARTY_H */
