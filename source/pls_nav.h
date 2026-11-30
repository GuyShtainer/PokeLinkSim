#ifndef PLS_NAV_H
#define PLS_NAV_H

#include "gen3_mon.h"

/* get(i, ctx) returns mon i of a list (NULL = skip that slot). */
typedef const PkMon* (*PlsGetFn)(int i, void* ctx);

/* Pure Up/Down step of the summary: from `idx` move `dir` (-1 or +1) to the next slot whose
 * mon is non-NULL and has species != 0. Returns the new index, or `idx` when nothing is
 * further that way (no wrap). Host-compilable (no GBA headers). */
int pls_nav_next(PlsGetFn get, void* ctx, int idx, int count, int dir);

#endif /* PLS_NAV_H */
