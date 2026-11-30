#ifndef PLS_SUMMARY_H
#define PLS_SUMMARY_H

#include <stdint.h>
#include <stdbool.h>
#include "gen3_mon.h"
#include "pls_nav.h"   /* PlsGetFn, pls_nav_next */

/* Game-faithful paged Pokemon summary (view-only) -- a port of PokeDNA's pdna_summary
 * cards, view side only. 9 cards (INFO / SKILLS / IVs / EVs / BATTLE MOVES / CONTEST MOVES /
 * ORIGIN / CONDITION / RIBBONS); Left/Right/L/R flip cards, SELECT flips the ROM battle
 * sprite front/back, B exits. Pure Mode-3 (no OBJ) -- callers that have the box OBJ layer up
 * should boxoam_suspend()/resume() around it. */
void pls_inspect(const PkMon* p);

/* Same screen, but the 32x32 fallback portrait (used when there is no ROM sprite) is drawn
 * by `icon(x, y, ctx)` when non-NULL (the PC picker blits it from the box's OBJ VRAM so a
 * card flip costs no SD read); NULL = the compiled-table path. */
typedef void (*PlsIconFn)(int x, int y, void* ctx);
void pls_inspect_icon(const PkMon* p, PlsIconFn icon, void* ctx);

/* Navigable form: get(i, ctx) returns mon i of `count` (NULL = skip that slot). Up/Down move
 * to the previous/next non-NULL mon (no wrap) and the current card stays. get(idx) is called
 * last for the mon on screen when it is entered. */
/* PlsGetFn is declared in pls_nav.h. */
void pls_inspect_nav(PlsGetFn get, void* ctx, int idx, int count, PlsIconFn icon, void* ictx);

/* The ROM battle sprite (64x64 RGB15, bit 15 = opaque) for `p` in the AB_PORTRAIT arena, or NULL
 * (no ROM / egg / no sprite / arena busy). One SD read pass per call: callers cache by mon. The
 * release gives the arena back and forgets the opened ROM table (call at picker entry/exit). */
const uint16_t* pls_portrait_fetch(const PkMon* p, bool back);
void pls_portrait_release(void);

/* Gen-3 origin-game id -> name (verbatim from PokeDNA pdna_edit.c). */
const char* pk_metgame_name(uint8_t g);

#endif /* PLS_SUMMARY_H */
