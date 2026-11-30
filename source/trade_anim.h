#ifndef TRADE_ANIM_H
#define TRADE_ANIM_H
#include <stdint.h>
#include <stdbool.h>

/*
 * Trade crossing animation (Trade UI v2, L4; plan section 1g). After the confirm screen the
 * mons given by save A fly left-to-right and the mons given by save B fly right-to-left,
 * one lane per pair (1..6 pairs, so up to 12 movers). Side 0 is "side 1" of the plan (save A,
 * flies right), side 1 is "side 2" (save B, flies left).
 *
 * The path math, the frame counts and the artless orb are pure C (compiled with -DTP_HOST
 * by tests/host_tanim_test.c); tanim_cross itself is GBA-only; it compiles but gc-sections drops it until L6 wires a caller (0 B ROM).
 * No DMA anywhere in this file (memcpy32 only).
 */
#define TANIM_MAX_PAIRS 6
#define TANIM_T_END     256   /* path parameter t runs 0..TANIM_T_END */
#define TANIM_SPR       32    /* sprite edge in px (32x32, 16 tiles)  */

/* Frames the animation takes: 96 normal, 32 while R is held. Progress is counted in 96ths:
 * tanim_advance adds 1 (normal) or 3 (fast) per frame, clamped to TANIM_P_END, and
 * tanim_t_of maps progress to the path parameter t (0..TANIM_T_END). */
#define TANIM_P_END 96
int tanim_frames(bool fast);
int tanim_advance(int p, bool fast);
int tanim_t_of(int p);

/* Lane geometry for n pairs: centre y of lane i, and the half height of the vertical swing
 * the two movers of a pair make when they pass each other (swing bands never overlap). */
int tanim_lane_y(int i, int n);
int tanim_swing(int n);

/* Top-left of the 32x32 sprite of pair i's mover on `side` (0 = save A, 1 = save B) at path
 * parameter t (clamped to 0..TANIM_T_END). Pairs start slightly staggered. Side 0 runs from
 * x = 8 to x = 200, side 1 from 200 to 8; at the middle side 0 is above side 1. */
void tanim_pos(int i, int side, int n, int t, int* x, int* y);

/* The artless orb: a 32x32 4bpp sprite (1D tile order, 16 tiles): filled circle radius 12 in
 * palette index 1 with a 1 px index-2 rim, index 0 outside. */
void tanim_orb_tiles(uint8_t out[512]);
/* Orb palette `set` (0..2, chosen by species % 3): 16 RGB15 entries, bit 15 clear. */
void tanim_orb_pal(int set, uint16_t out[16]);

/* Play the crossing. spA[i] / spB[i] are the internal species each save gives in pair i;
 * art = a retail ROM is registered (icons from romart; a mover whose icon cannot be read
 * falls back to the orb); anim_on false returns at once. PRECONDITIONS: OBJ is off (the
 * caller ran boxoam_exit; asserted) and no other OBJ user is active. It uploads to OBJ tile
 * ids 512 + 16k (k < 2n, memcpy32), enables OBJ, runs, then hides its OAM entries and clears
 * DCNT_OBJ again. It draws species tags into the Mode-3 bitmap under each lane end when it
 * uses the orb, so the caller repaints its screen afterwards. Holding R plays it fast. */
#ifndef TP_HOST
void tanim_cross(const uint16_t spA[], const uint16_t spB[], int n, bool art, bool anim_on);
#endif

#endif /* TRADE_ANIM_H */
