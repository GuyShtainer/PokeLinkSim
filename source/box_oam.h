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
 * 2-frame pose animation is a DMA tile swap. OBJ is enabled only between
 * boxoam_enter()/boxoam_exit(); every other screen stays pure Mode 3.
 *
 * OBJ-VRAM is halved in bitmap modes (only tile ids 512..1023 usable): 30 icons x
 * 16 tiles = 480 (ids 512..991) + the cursor hand = 16 tiles (ids 992..1007).
 */

void boxoam_enter(void);                       /* enable OBJ, init OAM, upload hand + icon palettes */
void boxoam_exit(void);                        /* disable OBJ, clear OAM (back to pure Mode 3)       */
void boxoam_suspend(void);                     /* OBJ off without touching OAM (wrap a modal/summary)*/
void boxoam_resume(void);
void boxoam_load_box(const PkMon box[30]);     /* upload+lay out the 30 icons (species 0 = empty)    */
void boxoam_set_bob(int dy);                   /* uniform 0/1 px idle bob (call from vblank)         */
void boxoam_set_frame(int frame);              /* swap to bob frame 0/1 (call from vblank)           */
void boxoam_cursor(int cur, bool on_title);    /* place/show the cursor hand over cell `cur`         */
void boxoam_marks(const bool picked[30]);      /* show a "picked" mark on each selected cell (<=6)   */
void boxoam_commit(void);                      /* flush OAM shadow to hardware (once per vblank)     */

#endif /* BOX_OAM_H */
