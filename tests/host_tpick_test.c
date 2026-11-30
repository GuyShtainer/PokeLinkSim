/* Host test of the PC-box trade picker state machine (source/tpick_core.c).
 * cd tests && cc -O1 -I../source -DTP_HOST host_tpick_test.c ../source/tpick_core.c \
 *   ../source/data_tables.c ../source/gen3_names.c -o host_tpick && ./host_tpick */
#include <stdio.h>
#include <string.h>
#include "tpick_core.h"
#include "data_tables.h"

static int g_pass, g_fail;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static const uint16_t SPA[3] = { 277, 280, 283 };   /* internal ids: three starters */

/* Fresh state: a box with mons in cells 0..5 (cell 3 is an egg), party of 3 (slot 2 an egg is set per test). */
static TpState fresh(int side, int required) {
  TpState st;
  tpick_init(&st, side, required, side ? SPA : NULL, side ? required : 0, 2);
  for (int i = 0; i < 6; i++) st.cell_sp[i] = (uint16_t)(300 + i);
  st.egg_mask = 1u << 3;
  for (int i = 0; i < 3; i++) st.party_sp[i] = (uint16_t)(310 + i);
  return st;
}
static uint16_t key(TpState* st, uint16_t hit, uint16_t rep, TpAct* act) { return tpick_key(st, hit, rep, act); }
static uint16_t act_key(TpState* st, uint16_t k, TpAct* a) { return key(st, (uint16_t)(k & ~0xF0u), (uint16_t)(k & 0xF0u), a); }
/* A on cell `c`, then A on row 0 of the menu = pick/unpick it. */
static void pick_cell(TpState* st, int c) {
  TpAct a;
  st->focus = TF_GRID; st->cur = (uint8_t)c;
  act_key(st, TP_KEY_A, &a);                /* open menu */
  act_key(st, TP_KEY_A, &a);                /* row 0 */
}

static void test_edges(void) {
  TpState st = fresh(0, 0); TpAct a;
  uint16_t d = act_key(&st, TP_KEY_LEFT, &a);          /* cell 0, col 0 -> previous box */
  CHECK(a == TA_LOAD_BOX && st.box == 1 && st.cur == 5 && (d & TP_D_GRID));
  st.box = 0; st.cur = 6;
  act_key(&st, TP_KEY_LEFT, &a);
  CHECK(a == TA_LOAD_BOX && st.box == 13 && st.cur == 11);        /* box wraps 0 -> 13, row kept */
  st.box = 13; st.cur = 11;
  act_key(&st, TP_KEY_RIGHT, &a);
  CHECK(a == TA_LOAD_BOX && st.box == 0 && st.cur == 6);          /* right edge wraps 13 -> 0 */
  st.cur = 7;
  act_key(&st, TP_KEY_RIGHT, &a);
  CHECK(a == TA_NONE && st.cur == 8);
  act_key(&st, 0, &a); st.focus = TF_GRID;
  act_key(&st, TP_KEY_R, &a); CHECK(a == TA_LOAD_BOX && st.box == 1);
  act_key(&st, TP_KEY_L, &a); CHECK(a == TA_LOAD_BOX && st.box == 0);
}

static void test_banner_tabs(void) {
  TpState st = fresh(0, 0); TpAct a;
  st.cur = 2;
  act_key(&st, TP_KEY_UP, &a);   CHECK(st.focus == TF_BANNER && st.cur == 2);
  act_key(&st, TP_KEY_RIGHT, &a); CHECK(a == TA_LOAD_BOX && st.focus == TF_BANNER);    /* Left/Right on the banner flip boxes */
  act_key(&st, TP_KEY_UP, &a);   CHECK(st.focus == TF_TABS && st.tab == 0);
  act_key(&st, TP_KEY_RIGHT, &a); CHECK(st.tab == 1);
  act_key(&st, TP_KEY_RIGHT, &a); CHECK(st.tab == 1);
  act_key(&st, TP_KEY_LEFT, &a);  CHECK(st.tab == 0);
  act_key(&st, TP_KEY_LEFT, &a);  CHECK(st.tab == 0);
  act_key(&st, TP_KEY_DOWN, &a);  CHECK(st.focus == TF_BANNER);
  act_key(&st, TP_KEY_DOWN, &a);  CHECK(st.focus == TF_GRID);
  /* L/R work on the tab row too */
  st.focus = TF_TABS; st.tab = 0;
  act_key(&st, TP_KEY_R, &a); CHECK(a == TA_LOAD_BOX);
  /* A on DONE with no pick = the START warning; with a pick = TA_DONE */
  st.focus = TF_TABS; st.tab = 1;
  uint16_t d = act_key(&st, TP_KEY_A, &a);
  CHECK(a == TA_NONE && st.warn && !strcmp(st.warn, "Pick >=1 mon!") && (d & TP_D_FOOTER));
  pick_cell(&st, 0);
  st.focus = TF_TABS; st.tab = 1;
  act_key(&st, TP_KEY_A, &a); CHECK(a == TA_DONE);
  st.focus = TF_TABS; st.tab = 0;
  act_key(&st, TP_KEY_A, &a); CHECK(a == TA_OPEN_PARTY && st.focus == TF_PARTY);
}

static void test_party(void) {
  TpState st = fresh(0, 0); TpAct a;
  st.party_egg_mask = 1u << 2;
  st.focus = TF_TABS; st.tab = 0;
  act_key(&st, TP_KEY_A, &a); CHECK(a == TA_OPEN_PARTY && st.pcur == 0);
  act_key(&st, TP_KEY_DOWN, &a); CHECK(st.pcur == 1);
  act_key(&st, TP_KEY_DOWN, &a); CHECK(st.pcur == 2);       /* the egg tile is reachable (retail draws it) */
  act_key(&st, TP_KEY_DOWN, &a); CHECK(st.pcur == 6);       /* CANCEL after the last mon */
  act_key(&st, TP_KEY_DOWN, &a); CHECK(st.pcur == 6);
  act_key(&st, TP_KEY_UP, &a);   CHECK(st.pcur == 2);
  act_key(&st, TP_KEY_UP, &a);   CHECK(st.pcur == 1);
  act_key(&st, TP_KEY_LEFT, &a); CHECK(st.pcur == 0);       /* offset tile <-> column */
  act_key(&st, TP_KEY_RIGHT, &a); CHECK(st.pcur == 1);
  st.pcur = 2;                                              /* A on the egg tile: refused */
  uint16_t d = act_key(&st, TP_KEY_A, &a);
  CHECK(st.focus == TF_PARTY && st.warn && !strcmp(st.warn, "Eggs can't trade") && (d & TP_D_FOOTER));
  act_key(&st, TP_KEY_SELECT, &a); CHECK(a == TA_NONE);     /* SELECT no-op on an egg */
  st.pcur = 1;
  act_key(&st, TP_KEY_SELECT, &a); CHECK(a == TA_SUMMARY);
  act_key(&st, TP_KEY_A, &a); CHECK(st.focus == TF_MENU && st.under == TF_PARTY);
  act_key(&st, TP_KEY_A, &a);                               /* pick the party mon */
  TradeLoc q; CHECK(tpick_cur_loc(&st, &q) && q.kind == TLOC_PARTY && q.pslot == 1);
  CHECK(st.n == 1 && st.locs[0].kind == TLOC_PARTY && st.locs[0].pslot == 1 && st.sp[0] == 311);
  CHECK(st.focus == TF_PARTY);
  st.pcur = 6;
  act_key(&st, TP_KEY_A, &a); CHECK(a == TA_CLOSE_PARTY && st.focus == TF_TABS);   /* A on CANCEL closes */
  st.focus = TF_PARTY;
  act_key(&st, TP_KEY_B, &a); CHECK(a == TA_CLOSE_PARTY && st.focus == TF_TABS);   /* B closes, not back */
  st.focus = TF_PARTY; st.pcur = 0;
  act_key(&st, TP_KEY_R, &a); CHECK(a == TA_LOAD_BOX);                              /* L/R work in the panel */
}

static void test_picks(void) {
  TpState st = fresh(0, 0); TpAct a;
  st.cell_sp[4] = 304;
  pick_cell(&st, 0); pick_cell(&st, 1); pick_cell(&st, 4);
  CHECK(st.n == 3);
  TradeLoc q = { TLOC_BOX, 0, 2, 1 };
  CHECK(tpick_order(&st, q) == 2);
  /* unpick the middle one via the menu: the order compacts */
  st.focus = TF_GRID; st.cur = 1;
  const char* rows[3]; bool en[3]; char tb[32];
  act_key(&st, TP_KEY_A, &a);
  tpick_menu_rows(&st, rows, en, tb);
  CHECK(!strcmp(rows[0], "UNPICK #2") && !strcmp(rows[1], "SUMMARY") && !strcmp(rows[2], "CANCEL") && en[0]);
  act_key(&st, TP_KEY_A, &a);
  CHECK(st.n == 2 && st.focus == TF_GRID && st.sp[0] == 300 && st.sp[1] == 304);
  TradeLoc q4 = { TLOC_BOX, 0, 2, 4 };
  CHECK(tpick_order(&st, q4) == 2 && tpick_order(&st, q) == 0);
  /* menu on an unpicked cell of side 0 */
  st.cur = 5; st.cell_sp[5] = 305;
  act_key(&st, TP_KEY_A, &a);
  tpick_menu_rows(&st, rows, en, tb);
  CHECK(!strcmp(rows[0], "TRADE") && en[0]);
  /* menu navigation wraps, B closes without picking */
  act_key(&st, TP_KEY_DOWN, &a); CHECK(st.menu_sel == 1);
  act_key(&st, TP_KEY_DOWN, &a); act_key(&st, TP_KEY_DOWN, &a); CHECK(st.menu_sel == 0);
  act_key(&st, TP_KEY_UP, &a);   CHECK(st.menu_sel == 2);
  act_key(&st, TP_KEY_B, &a);    CHECK(st.focus == TF_GRID && st.n == 2 && a == TA_NONE);
  /* SUMMARY row asks for the summary and returns to the grid */
  act_key(&st, TP_KEY_A, &a); act_key(&st, TP_KEY_DOWN, &a); act_key(&st, TP_KEY_A, &a);
  CHECK(a == TA_SUMMARY && st.focus == TF_GRID);
  /* CANCEL row */
  act_key(&st, TP_KEY_A, &a); act_key(&st, TP_KEY_UP, &a); act_key(&st, TP_KEY_A, &a);
  CHECK(a == TA_NONE && st.focus == TF_GRID && st.n == 2);
  /* SELECT = summary shortcut on a tradable cell */
  act_key(&st, TP_KEY_SELECT, &a); CHECK(a == TA_SUMMARY);
}

static void test_max8(void) {
  TpState st = fresh(0, 0); TpAct a;
  for (int i = 0; i < 6; i++) if (i != 3) pick_cell(&st, i);
  st.cell_sp[6] = 306; st.cell_sp[7] = 307; st.cell_sp[8] = 308; st.cell_sp[9] = 309;
  pick_cell(&st, 6); pick_cell(&st, 7); pick_cell(&st, 8);
  CHECK(st.n == 8);
  st.cur = 9; st.focus = TF_GRID;
  const char* rows[3]; bool en[3]; char tb[32];
  act_key(&st, TP_KEY_A, &a);
  tpick_menu_rows(&st, rows, en, tb);
  CHECK(!en[0]);
  act_key(&st, TP_KEY_A, &a);
  CHECK(st.n == 8 && st.warn && !strcmp(st.warn, "Max 8 picked") && st.focus == TF_GRID);
}

static void test_side1(void) {
  TpState st = fresh(1, 2); TpAct a;
  const char* rows[3]; bool en[3]; char tb[32], lab[24];
  /* menu row of the first pick names A's first species with #1 */
  st.cur = 0; st.focus = TF_GRID;
  act_key(&st, TP_KEY_A, &a);
  tpick_menu_rows(&st, rows, en, tb);
  char want[32]; strcpy(want, "TRADE for "); strcat(want, pk_species_name(SPA[0])); strcat(want, " #1");
  CHECK(!strcmp(rows[0], want) && en[0]);
  act_key(&st, TP_KEY_A, &a);                              /* picked #1 */
  /* pairing label: hovered picked mon, then another cell */
  CHECK(tpick_pair_label(&st, lab));
  strcpy(want, "#1 for "); strcat(want, pk_species_name(SPA[0]));
  CHECK(!strcmp(lab, want));
  st.cur = 1;
  CHECK(tpick_pair_label(&st, lab));
  strcpy(want, "next: "); strcat(want, pk_species_name(SPA[1])); strcat(want, " #2");
  CHECK(!strcmp(lab, want));
  act_key(&st, TP_KEY_A, &a);
  tpick_menu_rows(&st, rows, en, tb);
  strcpy(want, "TRADE for "); strcat(want, pk_species_name(SPA[1])); strcat(want, " #2");
  CHECK(!strcmp(rows[0], want));
  act_key(&st, TP_KEY_A, &a);                              /* picked #2: at the count */
  CHECK(st.n == 2);
  st.cur = 2;
  CHECK(!tpick_pair_label(&st, lab));                      /* complete: nothing to pair next */
  act_key(&st, TP_KEY_A, &a);
  tpick_menu_rows(&st, rows, en, tb);
  CHECK(!en[0]);                                           /* TRADE dims */
  act_key(&st, TP_KEY_A, &a);
  CHECK(st.n == 2 && st.warn && !strcmp(st.warn, "Have 2/2 already"));
  /* an already-picked mon still offers UNPICK at the count */
  st.cur = 0;
  act_key(&st, TP_KEY_A, &a);
  tpick_menu_rows(&st, rows, en, tb);
  CHECK(!strcmp(rows[0], "UNPICK #1") && en[0]);
  act_key(&st, TP_KEY_B, &a);
  /* side 0 never has a pairing line */
  TpState s0 = fresh(0, 0);
  CHECK(!tpick_pair_label(&s0, lab));
  /* DONE label forms */
  tpick_done_label(&st, lab); CHECK(!strcmp(lab, "DONE 2/2") && tpick_done_ready(&st));
  tpick_done_label(&s0, lab); CHECK(!strcmp(lab, "DONE 0") && !tpick_done_ready(&s0));
  pick_cell(&s0, 0); tpick_done_label(&s0, lab); CHECK(!strcmp(lab, "DONE 1") && tpick_done_ready(&s0));
}

static void test_refusals_start_cancel(void) {
  TpState st = fresh(0, 0); TpAct a;
  uint16_t d;
  st.cur = 3;                                              /* the egg */
  d = act_key(&st, TP_KEY_A, &a);
  CHECK(st.focus == TF_GRID && st.warn && !strcmp(st.warn, "Eggs can't trade") && d == TP_D_FOOTER);
  d = act_key(&st, TP_KEY_SELECT, &a);
  CHECK(a == TA_NONE && d == TP_D_FOOTER);                 /* the stale warning clears, nothing else */
  st.cur = 20;                                             /* empty cell */
  d = act_key(&st, TP_KEY_A, &a);
  CHECK(st.focus == TF_GRID && !st.warn && d == 0 && a == TA_NONE);
  d = act_key(&st, TP_KEY_SELECT, &a);
  CHECK(a == TA_NONE && d == 0);
  /* START gating */
  d = act_key(&st, TP_KEY_START, &a);
  CHECK(a == TA_NONE && !strcmp(st.warn, "Pick >=1 mon!"));
  TpState s1 = fresh(1, 2);
  pick_cell(&s1, 0);
  act_key(&s1, TP_KEY_START, &a);
  CHECK(a == TA_NONE && !strcmp(s1.warn, "Match the count!"));
  pick_cell(&s1, 1);
  act_key(&s1, TP_KEY_START, &a); CHECK(a == TA_DONE);
  pick_cell(&st, 0);
  act_key(&st, TP_KEY_START, &a); CHECK(a == TA_DONE);
  /* B = cancel from the grid, banner and tabs; B in the menu only closes it */
  st.focus = TF_GRID;   act_key(&st, TP_KEY_B, &a); CHECK(a == TA_CANCEL);
  st.focus = TF_BANNER; act_key(&st, TP_KEY_B, &a); CHECK(a == TA_CANCEL);
  st.focus = TF_TABS;   act_key(&st, TP_KEY_B, &a); CHECK(a == TA_CANCEL);
  st.focus = TF_GRID; st.cur = 1;
  act_key(&st, TP_KEY_A, &a); CHECK(st.focus == TF_MENU);
  act_key(&st, TP_KEY_B, &a); CHECK(a == TA_NONE && st.focus == TF_GRID);
  act_key(&st, TP_KEY_A, &a);
  act_key(&st, TP_KEY_START, &a); CHECK(a == TA_NONE && st.focus == TF_MENU);   /* START/L/R ignored in the menu */
  act_key(&st, TP_KEY_L, &a);     CHECK(a == TA_NONE);
}

static void test_dirty(void) {
  TpState st = fresh(0, 0); TpAct a;
  uint16_t d;
  st.cur = 7;
  d = act_key(&st, TP_KEY_RIGHT, &a); CHECK(d == (TP_D_CURSOR | TP_D_PANEL));   /* grid move */
  d = act_key(&st, TP_KEY_DOWN, &a);  CHECK(d == (TP_D_CURSOR | TP_D_PANEL));
  d = act_key(&st, TP_KEY_LEFT, &a);  CHECK(d == (TP_D_CURSOR | TP_D_PANEL));
  d = act_key(&st, TP_KEY_UP, &a);    CHECK(d == (TP_D_CURSOR | TP_D_PANEL));
  st.cur = 25;
  d = act_key(&st, TP_KEY_DOWN, &a);  CHECK(d == 0 && st.cur == 25);            /* bottom row: no-op key */
  d = act_key(&st, 0, &a);            CHECK(d == 0 && a == TA_NONE);
  d = act_key(&st, TP_KEY_A, &a);     CHECK(d == 0);                            /* A on an empty cell */
  st.cur = 2;
  d = act_key(&st, TP_KEY_A, &a);     CHECK(d == TP_D_MENU);                    /* menu open */
  d = act_key(&st, TP_KEY_DOWN, &a);  CHECK(d == TP_D_MENU);
  d = act_key(&st, TP_KEY_B, &a);     CHECK((d & TP_D_MENU) && (d & TP_D_GRID) && (d & TP_D_PANEL));
  /* a no-op key on the banner/tabs */
  st.focus = TF_BANNER;
  d = act_key(&st, TP_KEY_A, &a);     CHECK(d == 0);
  st.focus = TF_TABS; st.tab = 0;
  d = act_key(&st, TP_KEY_LEFT, &a);  CHECK(d == 0);
  d = act_key(&st, TP_KEY_UP, &a);    CHECK(d == 0);
  /* the key after a warning only clears the footer */
  st.focus = TF_GRID; st.cur = 3;
  act_key(&st, TP_KEY_A, &a);         CHECK(st.warn != NULL);
  st.cur = 25;
  d = act_key(&st, TP_KEY_DOWN, &a);  CHECK(d == TP_D_FOOTER && !st.warn);
}

static TradeLoc bloc(int box, int slot) { TradeLoc q; q.kind = TLOC_BOX; q.pslot = 0; q.box = (uint8_t)box; q.bslot = (uint8_t)slot; return q; }
static TradeLoc ploc(int p) { TradeLoc q; q.kind = TLOC_PARTY; q.pslot = (uint8_t)p; q.box = 0; q.bslot = 0; return q; }
static void fill_single(TpState* st) {
  for (int i = 0; i < 6; i++) st->cell_sp[i] = (uint16_t)(300 + i);
  st->egg_mask = 1u << 3;
  for (int i = 0; i < 3; i++) st->party_sp[i] = (uint16_t)(310 + i);
}

static void test_single(void) {
  TpAct a;
  TradeLoc taken[2] = { bloc(2, 1), ploc(1) };
  uint8_t no[2] = { 1, 2 };
  TpState st;
  tpick_init_single(&st, 1, taken, no, 2, NULL, NULL, 2);
  fill_single(&st);
  CHECK(st.single == 1 && st.box == 2 && st.cur == 0 && st.focus == TF_GRID);
  CHECK(tpick_order(&st, bloc(2, 1)) == 1 && tpick_order(&st, ploc(1)) == 2 && tpick_order(&st, bloc(2, 0)) == 0);
  { TradeLoc junk = ploc(1); junk.box = 9; junk.bslot = 7; CHECK(tpick_order(&st, junk) == 2); }
  /* taken: A warns "In pair N", no menu */
  st.cur = 1;
  act_key(&st, TP_KEY_A, &a);
  CHECK(st.focus == TF_GRID && st.warn && strcmp(st.warn, "In pair 1") == 0 && a == TA_NONE);
  /* egg: refused as before */
  st.cur = 3;
  act_key(&st, TP_KEY_A, &a);
  CHECK(st.focus == TF_GRID && st.warn && strcmp(st.warn, "Eggs can't trade") == 0);
  /* free: menu, TRADE THIS -> DONE with one pick */
  st.cur = 2;
  act_key(&st, TP_KEY_A, &a); CHECK(st.focus == TF_MENU && st.menu_sel == 0);
  { const char* rows[3]; bool en[3]; char tb[32]; tpick_menu_rows(&st, rows, en, tb); CHECK(strcmp(rows[0], "TRADE THIS") == 0 && en[0]); }
  act_key(&st, TP_KEY_A, &a);
  CHECK(a == TA_DONE && st.n == 1 && st.sp[0] == 302 && st.locs[0].kind == TLOC_BOX && st.locs[0].box == 2 && st.locs[0].bslot == 2);
  /* the DONE tab is unreachable and START with nothing picked warns */
  tpick_init_single(&st, 0, NULL, NULL, 0, NULL, NULL, 0); fill_single(&st);
  st.focus = TF_TABS; st.tab = 0;
  act_key(&st, TP_KEY_RIGHT, &a); CHECK(st.tab == 0);
  act_key(&st, TP_KEY_START, &a); CHECK(a == TA_NONE && st.warn);
  CHECK(strcmp(st.warn, "A on a mon to pick") == 0);   /* L1-4 */
  /* B cancels from the grid; B in the menu only closes it */
  tpick_init_single(&st, 0, NULL, NULL, 0, NULL, NULL, 0); fill_single(&st);
  act_key(&st, TP_KEY_B, &a); CHECK(a == TA_CANCEL);
  /* edit: the edited loc is not taken; cursor opens on it (box and cell) */
  { TradeLoc t3[2] = { bloc(5, 4), bloc(5, 6) }; uint8_t n3[2] = { 1, 2 }; TradeLoc ed = bloc(5, 6);
    tpick_init_single(&st, 0, t3, n3, 2, &ed, NULL, 0); fill_single(&st);
    CHECK(st.box == 5 && st.cur == 6 && st.n_taken == 1 && tpick_order(&st, bloc(5, 6)) == 0 && tpick_order(&st, bloc(5, 4)) == 1);
    st.cur = 2; act_key(&st, TP_KEY_A, &a); act_key(&st, TP_KEY_A, &a); CHECK(a == TA_DONE); }
  /* start_loc: box cell, and a party loc opens the party view on it */
  { TradeLoc sl = bloc(7, 29);
    tpick_init_single(&st, 0, NULL, NULL, 0, NULL, &sl, 0);
    CHECK(st.box == 7 && st.cur == 29 && st.focus == TF_GRID); }
  { TradeLoc sl = ploc(2), ed = ploc(2);
    tpick_init_single(&st, 0, NULL, NULL, 0, &ed, &sl, 4); fill_single(&st);
    CHECK(st.focus == TF_PARTY && st.pcur == 2 && st.box == 4);
    act_key(&st, TP_KEY_A, &a); CHECK(st.focus == TF_MENU && st.under == TF_PARTY);
    act_key(&st, TP_KEY_A, &a); CHECK(a == TA_DONE && st.locs[0].kind == TLOC_PARTY && st.locs[0].pslot == 2 && st.sp[0] == 312); }
  /* L1-3: edit_loc wins over start_loc */
  { TradeLoc sl = bloc(7, 29), ed = bloc(2, 3);
    tpick_init_single(&st, 0, NULL, NULL, 0, &ed, &sl, 0);
    CHECK(st.box == 2 && st.cur == 3 && st.focus == TF_GRID); }
  { TradeLoc tp = ploc(1); uint8_t n1 = 3;
    tpick_init_single(&st, 0, &tp, &n1, 1, NULL, NULL, 0); fill_single(&st);
    st.focus = TF_PARTY; st.pcur = 1;
    act_key(&st, TP_KEY_A, &a); CHECK(st.focus == TF_PARTY && st.warn && strcmp(st.warn, "In pair 3") == 0); }
}

int main(void) {
  test_edges(); test_banner_tabs(); test_party(); test_picks(); test_max8(); test_side1();
  test_refusals_start_cancel(); test_dirty(); test_single();
  printf("host_tpick: %d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
