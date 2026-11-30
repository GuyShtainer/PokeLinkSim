#ifndef TLIST_CORE_H
#define TLIST_CORE_H

#include <stdint.h>
#include <stdbool.h>
#include "trade.h"      /* TradeLoc, TradeGame */

/* Pure-C pair list of Trade UI v2 (no tonc, no FatFs; tests/host_tlist_test.c runs it
 * on the PC). Up to TL_MAX pairs; pair i trades side 0's loc[0] for side 1's loc[1].
 * Species are internal Gen-3 ids. All loc equality goes through trade_loc_eq. */

#define TL_MAX 6

typedef struct {
  TradeLoc loc[2];
  uint16_t sp[2];
  uint8_t  lv[2];
} TlPair;

typedef struct {
  uint8_t n;
  TlPair  p[TL_MAX];
} TradeList;

_Static_assert(sizeof(TradeList) <= 128, "TradeList must stay <= 128 B (plan 1b)");

typedef enum { TL_OK = 0, TL_FULL, TL_DUP, TL_EMPTY, TL_RANGE } TlErr;

void  tl_init(TradeList* l);
/* Append `pair`; TL_FULL at 6 rows, TL_DUP when either loc is already on its side. */
TlErr tl_add(TradeList* l, const TlPair* pair);
/* Replace one side of row i; the dup check skips row i itself. */
TlErr tl_set(TradeList* l, int i, int side, const TradeLoc* loc, uint16_t sp, uint8_t lv);
/* Remove row i; later rows move up (renumber). */
TlErr tl_remove(TradeList* l, int i);
/* Row index holding `loc` on `side`, or -1. */
int   tl_find(const TradeList* l, int side, const TradeLoc* loc);
/* Copy the locs of `side` (row order) to out; returns the count. */
int   tl_locs(const TradeList* l, int side, TradeLoc out[TL_MAX]);
/* TL_OK, TL_EMPTY (no rows), TL_RANGE (n > 6) or TL_DUP (a loc twice on a side). */
TlErr tl_valid(const TradeList* l);

/* "1 MAGNEMITE L24 > ZUBAT L11" (list row) and "MAGNEMITE L24 > ZUBAT L11" (confirm);
 * both cut to 30 columns. Out buffers are 32 bytes. */
void  tl_row_label(const TradeList* l, int i, char out[32]);
void  tl_confirm_label(const TradeList* l, int i, char out[32]);

/* S7 evolution notice, species names (never nicknames), each line cut to 30 columns:
 *   l1 "<GIVEN> evolved into <FINAL>!"   l2 "It now lives in <trainer>'s <label> (save N)" */
void  tl_evo_lines(uint16_t given_sp, uint16_t final_sp, const char* trainer,
                   const char* label, int saveno, char l1[31], char l2[31]);

/* S5 guard (plan 1c b): compares the species the dry-run says each save GIVES (file truth) with
 * the list's. Returns the first row whose givenA != sp[0] or givenB != sp[1], or -1 when all n
 * rows agree; n != l->n counts as a mismatch at row 0. A mismatch means a save changed under the
 * list: the confirm screen must abort and clear the list, never trade from it. */
int   tl_given_mismatch(const TradeList* l, const uint16_t givenA[], const uint16_t givenB[], int n);

/* Game label for S1/S2/S5/S7: a case-insensitive filename hint (FIRE/BPRE FireRed,
 * LEAF/BPGE LeafGreen, RUBY/AXVE Ruby, SAPP/AXPE Sapphire, EMER/BPEE Emerald) used only
 * when it agrees with `tgame`; otherwise trade_game_name(tgame). fname may be NULL. */
const char* tl_game_label(uint8_t tgame, const char* fname);

/* The same label as a 4-character list tag: Emer FRed LGrn Ruby Sapp, and FRLG / R/S when the
 * file name gives no hint; "?" for an unknown game. */
const char* tl_game_tag4(uint8_t tgame, const char* fname);

#endif /* TLIST_CORE_H */
