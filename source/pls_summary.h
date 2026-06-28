#ifndef PLS_SUMMARY_H
#define PLS_SUMMARY_H

#include "gen3_mon.h"

/* Game-faithful paged Pokemon summary (view-only) -- a port of PokeDNA's pdna_summary
 * cards with the edit/animation/front-sprite scaffolding stripped. Shows 8 cards
 * (INFO / SKILLS / IVs / EVs / BATTLE MOVES / CONTEST MOVES / ORIGIN / CONDITION);
 * L/R flips cards, B or SELECT exits. Pure Mode-3 (no OBJ) -- callers that have the
 * box OBJ layer up should boxoam_suspend()/resume() around it. */
void pls_inspect(const PkMon* p);

#endif /* PLS_SUMMARY_H */
