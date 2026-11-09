#ifndef PLS_SUMMARY_H
#define PLS_SUMMARY_H

#include "gen3_mon.h"

/* Game-faithful paged Pokemon summary (view-only) -- a port of PokeDNA's pdna_summary
 * cards with the edit/animation/front-sprite scaffolding stripped. Shows 8 cards
 * (INFO / SKILLS / IVs / EVs / BATTLE MOVES / CONTEST MOVES / ORIGIN / CONDITION);
 * Left/Right flip cards, B or SELECT exits. Pure Mode-3 (no OBJ) -- callers that have the
 * box OBJ layer up should boxoam_suspend()/resume() around it. */
void pls_inspect(const PkMon* p);

/* Same screen, but the portrait icon at (30,30) is drawn by `icon(x, y, ctx)` when
 * non-NULL (the PC picker blits it from the box's OBJ VRAM so a card flip costs no SD
 * read); NULL = today's compiled-table path. Keys: Left/Right flip cards, B or SELECT exits. */
typedef void (*PlsIconFn)(int x, int y, void* ctx);
void pls_inspect_icon(const PkMon* p, PlsIconFn icon, void* ctx);

#endif /* PLS_SUMMARY_H */
