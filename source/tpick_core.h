#ifndef TPICK_CORE_H
#define TPICK_CORE_H

#include <stdint.h>
#include <stdbool.h>
#include "trade.h"      /* TradeLoc */

/* Pure-C state machine of the PC-box trade picker (no tonc, no FatFs, so
 * tests/host_tpick_test.c runs it on the PC). main.c owns loading, drawing and
 * sound; this file owns focus, cursor, picks and the dirty mask.
 *
 * Sides: side 0 = first save (any count >= 1), side 1 = second save (count must
 * equal `required`). Picks are an ordered list (max TP_MAX) that compacts on unpick. */

#define TP_MAX 8

typedef enum { TF_GRID, TF_BANNER, TF_TABS, TF_PARTY, TF_MENU } TpFocus;

typedef struct {
  uint8_t  side, required;          /* 0|1, count side 1 must match               */
  uint8_t  focus, under;            /* TpFocus; `under` = where the menu returns  */
  uint8_t  cur;                     /* grid cell 0..29                            */
  uint8_t  box;                     /* PC box 0..13                               */
  uint8_t  pcur;                    /* party panel: 0..5 tile, 6 = CANCEL         */
  uint8_t  tab;                     /* 0 PARTY, 1 DONE                            */
  uint8_t  menu_sel;                /* 0..2                                       */
  uint8_t  n, prev_n;               /* picks so far / side-0 pick count           */
  TradeLoc locs[TP_MAX];
  uint16_t sp[TP_MAX];              /* species of each pick                       */
  uint16_t prev_sp[TP_MAX];         /* side-0 species (side 1 pairing)            */
  uint16_t cell_sp[30];             /* species per grid cell, 0 = empty           */
  uint16_t party_sp[6];             /* species per party slot, 0 = empty          */
  uint32_t egg_mask;                /* bit i: grid cell i is an egg / bad egg     */
  uint8_t  party_egg_mask;          /* bit i: party slot i is an egg / bad egg    */
  const char* warn;                 /* shown in the footer for one keypress       */
  char     warn_buf[24];            /* backing store for formatted warnings       */
  /* single-pick mode (Trade UI v2 S3): one mon for one side of one pair */
  uint8_t  single;                  /* 1 = single-pick mode                       */
  uint8_t  n_taken;                 /* mons already in the list on this side      */
  TradeLoc taken[TP_MAX];           /* their locs (the edited row's loc excluded)  */
  uint8_t  taken_no[TP_MAX];        /* their 1-based pair numbers                 */
} TpState;

/* GBA REG_KEYINPUT bit values (== tonc's KEY_*; main.c _Static_asserts the match). */
enum { TP_KEY_A = 1, TP_KEY_B = 2, TP_KEY_SELECT = 4, TP_KEY_START = 8, TP_KEY_RIGHT = 16,
       TP_KEY_LEFT = 32, TP_KEY_UP = 64, TP_KEY_DOWN = 128, TP_KEY_R = 256, TP_KEY_L = 512 };

enum { TP_D_CURSOR = 1, TP_D_PANEL = 2, TP_D_GRID = 4, TP_D_PARTY = 8,
       TP_D_TABS = 16, TP_D_MENU = 32, TP_D_FOOTER = 64 };

typedef enum { TA_NONE, TA_LOAD_BOX, TA_OPEN_PARTY, TA_CLOSE_PARTY, TA_SUMMARY,
               TA_DONE, TA_CANCEL } TpAct;

/* Reset for a new side. Leaves the cell flags alone (the loader fills them). */
void tpick_init(TpState* st, int side, int required, const uint16_t* prev_sp, int prev_n,
                int start_box);

/* Single-pick mode: the picker returns after ONE mon (TRADE THIS sets locs[0], n = 1 and
 * gives TA_DONE; the DONE tab is unreachable). `taken` locs (pair numbers `taken_pair_no`)
 * refuse with "In pair N" and show their number via tpick_order. `edit_loc` (may be NULL)
 * is the row being edited: never "taken", and where the cursor starts. `start_loc` (may be
 * NULL) wins over edit_loc for the start; with neither the cursor opens on cell 0 of
 * `cur_box`. A party start loc opens the party view (focus TF_PARTY, pcur on it); a box
 * start loc sets box/cur (the caller loads that box). Cell flags are the loader's. */
void tpick_init_single(TpState* st, int side, const TradeLoc taken[],
                       const uint8_t taken_pair_no[], int n_taken, const TradeLoc* edit_loc,
                       const TradeLoc* start_loc, uint8_t cur_box);

/* One keypress. `hit` = KEY_* edge mask, `rep` = auto-repeat d-pad mask (tonc bit
 * values, see TP_KEY_*).
 * Returns the TP_D_* parts to redraw (0 for a key that changes nothing) and sets
 * *act to what the caller must do. */
uint16_t tpick_key(TpState* st, uint16_t hit, uint16_t rep, TpAct* act);

/* 1-based pick order of `loc`, 0 when not picked; in single mode the pair number of a
 * taken loc. */
int tpick_order(const TpState* st, TradeLoc loc);
/* The TradeLoc the cursor (or the open menu) refers to; false on a tab/banner. */
bool tpick_cur_loc(const TpState* st, TradeLoc* out);
/* The three menu rows (trade/unpick, SUMMARY, CANCEL); returns 3. */
int tpick_menu_rows(const TpState* st, const char* rows[3], bool enabled[3], char trade_buf[32]);
/* Side-1 pairing line for the hovered mon; false when there is none to show. */
bool tpick_pair_label(const TpState* st, char out[24]);
/* "DONE 3" / "DONE 3/5" and whether START would be accepted. */
void tpick_done_label(const TpState* st, char out[16]);
bool tpick_done_ready(const TpState* st);

#endif /* TPICK_CORE_H */
