#ifndef BOX_OAM_H
#define BOX_OAM_H

#include <stdint.h>
#include <stdbool.h>
#include "gen3_mon.h"      /* PkMon */

/*
 * Hardware-OAM layer for the PokeLinkSim PC box picker (a VIEW + PICK port of
 * PokeDNA's box_oam -- the move/rename/item-carry editor parts are dropped).
 *
 * The 6x5 grid of 32x32 box icons and the cursor hand are GBA OBJ sprites; the GPU
 * composites them above the Mode-3 BG2 bitmap (wallpaper / panel / banner / footer)
 * for free every frame, so the idle "bob" is a near-free in-vblank OAM nudge and the
 * 2-frame pose animation is a CPU tile exchange (no DMA). OBJ is enabled only between
 * boxoam_enter()/boxoam_exit(); every other screen stays pure Mode 3.
 *
 * OBJ-VRAM is halved in bitmap modes (only tile ids 512..1023 usable): 30 icons x
 * 16 tiles = 480 (ids 512..991) + the cursor hand = 16 tiles (ids 992..1007).
 */

#define HAND_OAM_TILES 16        /* 32x32 cursor sprite = 16 4bpp tiles (was hand_oam.h) */
#define HAND_OAM_TILE_BYTES 32

void boxoam_enter(void);                       /* enable OBJ, init OAM, upload hand + icon palettes */
void boxoam_exit(void);                        /* disable OBJ, clear OAM (back to pure Mode 3)       */
void boxoam_suspend(void);                     /* OBJ off without touching OAM (wrap a modal/summary)*/
void boxoam_resume(void);
void boxoam_load_box(const PkMon box[30]);     /* upload+lay out the 30 icons (species 0 = empty)    */
void boxoam_set_bob(int dy);                   /* uniform 0/1 px idle bob (call from vblank)         */
bool boxoam_set_frame(int frame);              /* hand pose + every icon to pose 0/1 (call right after vsync); true = pose-capable */
void boxoam_pose_pump(void);                   /* drain the odd slots' queued pose swap: call right after vsync(), before boxoam_set_frame */
void boxoam_cursor(int cur, bool on_title);    /* place/show the cursor hand over cell `cur`         */
void boxoam_marks(const bool picked[30]);      /* show a "picked" mark on each selected cell (<=6)   */
void boxoam_badges(const uint8_t order[30]);   /* trade pick badges (OBJ, above the icons): order[s] 1..8, 0 none */
void boxoam_commit(void);                      /* flush OAM shadow to hardware (once per vblank)     */

/* ---- trade picker additions (adapted from PokeDNA box_oam.c; see box_oam.c) ---- */
bool boxoam_slot_has_icon(int slot);           /* the slot's tiles hold a valid icon (own or lent); else the caller draws a chip */
void boxoam_cursor_xy(int tip_x, int tip_y);   /* place the cursor so its tip points at (x,y)         */
void boxoam_cursor_hide(void);                 /* hide the cursor (tab row)                          */

/* PC party panel: the panel hides every grid column it covers (an OBJ cannot be
 * clipped) and borrows six of those cells' OBJ tile ranges to hold the six party
 * icons. The borrowed OBJ stay hidden; boxoam_cell_blit paints them into the
 * bitmap, clipped to the panel tile. */
void boxoam_strip_open(int x0, int x1);        /* hide columns overlapping [x0,x1)                    */
void boxoam_strip_slot(int row, int x, int y, const PkMon* p);  /* party tile 1..5 (row 0..4); x,y kept for PokeDNA parity (OBJ stays hidden) */
void boxoam_strip_slot1(int x, int y, const PkMon* p);          /* the offset tile (party 0)           */
void boxoam_strip_close(void);                 /* restore the covered cells' own icons                */
int  boxoam_strip_cell(int party_idx);         /* grid slot holding that party icon, -1 none          */

/* Blit grid slot `slot`'s 32x32 icon (its VRAM tiles + palette bank) into the Mode-3
 * bitmap at (x,y), clipped to [cx0,cx1) x [cy0,cy1). grey = the dimmed "not chosen" look. */
void boxoam_cell_blit(int slot, int x, int y, int cx0, int cy0, int cx1, int cy1, bool grey);

#endif /* BOX_OAM_H */
