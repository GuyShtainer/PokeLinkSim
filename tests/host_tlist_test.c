/* Host test of the Trade UI v2 pair list (source/tlist_core.c).
 * cd tests && cc -O1 -I../source -DTP_HOST host_tlist_test.c ../source/tlist_core.c \
 *   ../source/trade.c ../source/gen3_mon.c ../source/data_tables.c ../source/gen3_names.c \
 *   ../source/gen3_save.c ../source/gen3_box.c -o host_tlist && ./host_tlist */
#include <stdio.h>
#include <string.h>
#include "tlist_core.h"

static int g_pass, g_fail;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static TradeLoc bloc(int box, int slot) { TradeLoc q; q.kind = TLOC_BOX; q.pslot = 0; q.box = (uint8_t)box; q.bslot = (uint8_t)slot; return q; }
static TradeLoc ploc(int p) { TradeLoc q; q.kind = TLOC_PARTY; q.pslot = (uint8_t)p; q.box = 0; q.bslot = 0; return q; }
static TlPair pair(TradeLoc a, TradeLoc b) {
  TlPair p; memset(&p, 0, sizeof p);
  p.loc[0] = a; p.loc[1] = b; p.sp[0] = 81; p.sp[1] = 41; p.lv[0] = 24; p.lv[1] = 11;
  return p;
}

static void test_add_full_dup(void) {
  TradeList l; tl_init(&l);
  for (int i = 0; i < 6; i++) { TlPair p = pair(bloc(0, i), bloc(0, i + 10)); CHECK(tl_add(&l, &p) == TL_OK); }
  CHECK(l.n == 6);
  { TlPair p = pair(bloc(1, 0), bloc(1, 0)); CHECK(tl_add(&l, &p) == TL_FULL); }
  tl_init(&l);
  { TlPair p = pair(ploc(0), bloc(0, 1)); CHECK(tl_add(&l, &p) == TL_OK); }
  { TlPair p = pair(bloc(0, 5), bloc(0, 1)); CHECK(tl_add(&l, &p) == TL_DUP); }       /* side 1 dup */
  { TlPair p = pair(bloc(0, 5), bloc(0, 2)); CHECK(tl_add(&l, &p) == TL_OK); }
  { TlPair p = pair(bloc(0, 5), bloc(0, 3)); CHECK(tl_add(&l, &p) == TL_DUP); }       /* side 0 dup */
  { TradeLoc junk = ploc(0); junk.box = 9; junk.bslot = 17;
    TlPair p = pair(junk, bloc(0, 4)); CHECK(tl_add(&l, &p) == TL_DUP); }             /* party, junk box bytes */
  { TradeLoc junk = ploc(0); junk.box = 3;
    CHECK(tl_find(&l, 0, &junk) == 0); }
  CHECK(l.n == 2 && tl_valid(&l) == TL_OK);
  tl_init(&l); CHECK(tl_valid(&l) == TL_EMPTY);
}

/* L1-5: tl_valid is the guard ahead of the save write; it must see a dup written past tl_add. */
static void test_valid_dup(void) {
  TradeList l; tl_init(&l);
  { TlPair p = pair(bloc(0, 0), bloc(0, 1)); tl_add(&l, &p); }
  { TlPair p = pair(bloc(0, 2), bloc(0, 3)); tl_add(&l, &p); }
  CHECK(tl_valid(&l) == TL_OK);
  l.p[1].loc[0] = l.p[0].loc[0];                       /* side-0 duplicate */
  CHECK(tl_valid(&l) == TL_DUP);
  l.p[1].loc[0] = bloc(0, 2);
  l.p[1].loc[1] = l.p[0].loc[1];                       /* side-1 duplicate */
  CHECK(tl_valid(&l) == TL_DUP);
  l.p[1].loc[1] = bloc(0, 3);
  l.p[0].loc[0] = ploc(1); l.p[1].loc[0] = ploc(1);
  l.p[1].loc[0].box = 9; l.p[1].loc[0].bslot = 17;     /* party loc, junk box bytes */
  CHECK(tl_valid(&l) == TL_DUP);
  l.p[1].loc[0] = ploc(2);
  CHECK(tl_valid(&l) == TL_OK);
}

static void test_set_remove(void) {
  TradeList l; tl_init(&l);
  for (int i = 0; i < 4; i++) { TlPair p = pair(bloc(0, i), bloc(1, i)); p.sp[0] = (uint16_t)(100 + i); tl_add(&l, &p); }
  { TradeLoc own = bloc(0, 1); CHECK(tl_set(&l, 1, 0, &own, 101, 5) == TL_OK && l.p[1].lv[0] == 5); }
  { TradeLoc other = bloc(0, 2); CHECK(tl_set(&l, 1, 0, &other, 1, 1) == TL_DUP && l.p[1].lv[0] == 5); }
  { TradeLoc fresh = bloc(0, 9); CHECK(tl_set(&l, 1, 0, &fresh, 77, 9) == TL_OK && l.p[1].sp[0] == 77); }
  { TradeLoc x = bloc(0, 20); CHECK(tl_set(&l, 4, 0, &x, 1, 1) == TL_RANGE && tl_set(&l, 0, 2, &x, 1, 1) == TL_RANGE
                                    && tl_set(&l, -1, 0, &x, 1, 1) == TL_RANGE); }
  CHECK(tl_remove(&l, 1) == TL_OK && l.n == 3);
  CHECK(l.p[1].loc[0].bslot == 2 && l.p[2].loc[0].bslot == 3);          /* renumbered */
  { TradeLoc q = bloc(0, 3); CHECK(tl_find(&l, 0, &q) == 2); q = bloc(1, 3); CHECK(tl_find(&l, 1, &q) == 2 && tl_find(&l, 0, &q) == -1); }
  { TradeLoc out[TL_MAX]; CHECK(tl_locs(&l, 1, out) == 3 && out[0].bslot == 0 && out[1].bslot == 2 && out[2].bslot == 3); }
  CHECK(tl_remove(&l, 3) == TL_RANGE && tl_remove(&l, -1) == TL_RANGE);
  CHECK(tl_remove(&l, 0) == TL_OK && tl_remove(&l, 0) == TL_OK && tl_remove(&l, 0) == TL_OK && l.n == 0);
  CHECK(tl_remove(&l, 0) == TL_RANGE);
  CHECK(sizeof(TradeList) <= 128);
}

static void test_labels(void) {
  TradeList l; tl_init(&l);
  TlPair p = pair(bloc(0, 0), bloc(0, 1));
  p.sp[0] = 81; p.sp[1] = 41;     /* internal ids: Magnemite 81, Zubat 41 */
  tl_add(&l, &p);
  char b[32];
  tl_row_label(&l, 0, b);     CHECK(strcmp(b, "1 MAGNEMITE L24 > ZUBAT L11") == 0);
  tl_confirm_label(&l, 0, b); CHECK(strcmp(b, "MAGNEMITE L24 > ZUBAT L11") == 0);
  /* longest names + level 100 stay within 30 columns */
  p = pair(bloc(0, 2), bloc(0, 3)); p.sp[0] = 404; p.sp[1] = 405; p.lv[0] = 100; p.lv[1] = 100;
  tl_add(&l, &p);
  tl_row_label(&l, 1, b); CHECK(strlen(b) <= 30);
  tl_confirm_label(&l, 1, b); CHECK(strlen(b) <= 30);
  for (int sp = 0; sp < 412; sp++) {
    TradeList m; tl_init(&m);
    TlPair q = pair(bloc(0, 0), bloc(0, 1)); q.sp[0] = (uint16_t)sp; q.sp[1] = (uint16_t)(411 - sp); q.lv[0] = q.lv[1] = 100;
    tl_add(&m, &q); tl_row_label(&m, 0, b);
    if (strlen(b) > 30) { CHECK(strlen(b) <= 30); break; }
  }
  tl_row_label(&l, 9, b); CHECK(b[0] == 0);
  /* L100 case: the level is never cut, whatever the names (L1-1) */
  {
    TradeList m; tl_init(&m);
    TlPair q = pair(bloc(0, 0), bloc(0, 1)); q.sp[0] = 404; q.sp[1] = 405; q.lv[0] = 72; q.lv[1] = 100;
    tl_add(&m, &q); tl_row_label(&m, 0, b);
    CHECK(strlen(b) <= 30); CHECK(strstr(b, " L72 > ") != NULL); CHECK(strcmp(b + strlen(b) - 4, "L100") == 0);
    int bad = 0;
    for (int a = 0; a < 412; a++) for (int c = 0; c < 412; c += 7) {
      TradeList n2; tl_init(&n2);
      TlPair r = pair(bloc(0, 0), bloc(0, 1)); r.sp[0] = (uint16_t)a; r.sp[1] = (uint16_t)c; r.lv[0] = r.lv[1] = 100;
      tl_add(&n2, &r);
      tl_row_label(&n2, 0, b);
      if (strlen(b) > 30 || strstr(b, " L100 > ") == NULL || strcmp(b + strlen(b) - 4, "L100") != 0) bad++;
      tl_confirm_label(&n2, 0, b);
      if (strlen(b) > 30 || strstr(b, " L100 > ") == NULL || strcmp(b + strlen(b) - 4, "L100") != 0) bad++;
    }
    CHECK(bad == 0);
  }
}

static void test_evo(void) {
  char l1[31], l2[31];
  tl_evo_lines(64, 65, "SHOCK", "FireRed", 2, l1, l2);
  CHECK(strcmp(l1, "KADABRA evolved into ALAKAZAM!") == 0);
  CHECK(strcmp(l2, "Save 2: SHOCK's FireRed") == 0);
  tl_evo_lines(64, 65, "GUYA", "Emerald", 1, l1, l2);
  CHECK(strcmp(l2, "Save 1: GUYA's Emerald") == 0);
  tl_evo_lines(64, 65, "ABCDEFG", "FireRed/LeafGreen", 2, l1, l2);
  CHECK(strlen(l2) == 30 && strncmp(l2, "Save 2: ABCDEFG's FireRed", 25) == 0 && strlen(l1) <= 30);
  tl_evo_lines(64, 65, "VERYLONGNAME", "FireRed/LeafGreen", 2, l1, l2);
  CHECK(strncmp(l2, "Save 2: ", 8) == 0 && strlen(l2) <= 30 && strlen(l1) <= 30);
}

static void test_game_label(void) {
  CHECK(strcmp(tl_game_label(TG_FRLG, "FireRed.sav"), "FireRed") == 0);
  CHECK(strcmp(tl_game_label(TG_FRLG, "my_leafgreen.SAV"), "LeafGreen") == 0);
  CHECK(strcmp(tl_game_label(TG_FRLG, "POKEMON_FIRE_BPRE01.sav"), "FireRed") == 0);
  CHECK(strcmp(tl_game_label(TG_FRLG, "x_BPGE_x.sav"), "LeafGreen") == 0);
  CHECK(strcmp(tl_game_label(TG_RS, "Ruby.sav"), "Ruby") == 0);
  CHECK(strcmp(tl_game_label(TG_RS, "axve.sav"), "Ruby") == 0);
  CHECK(strcmp(tl_game_label(TG_RS, "Sapphire.sav"), "Sapphire") == 0);
  CHECK(strcmp(tl_game_label(TG_RS, "AXPE.sav"), "Sapphire") == 0);
  CHECK(strcmp(tl_game_label(TG_EMERALD, "Emerald.sav"), "Emerald") == 0);
  CHECK(strcmp(tl_game_label(TG_EMERALD, "bpee.sav"), "Emerald") == 0);
  CHECK(strcmp(tl_game_label(TG_RS, "FireRed.sav"), "Ruby/Sapphire") == 0);           /* mismatch */
  CHECK(strcmp(tl_game_label(TG_FRLG, "save1.sav"), "FireRed/LeafGreen") == 0);       /* no hint */
  CHECK(strcmp(tl_game_label(TG_EMERALD, NULL), "Emerald") == 0);
  CHECK(strcmp(tl_game_label(TG_UNKNOWN, "Emerald.sav"), "Unknown") == 0);
  CHECK(strcmp(tl_game_tag4(TG_EMERALD, "Emerald.sav"), "Emer") == 0);
  CHECK(strcmp(tl_game_tag4(TG_FRLG, "FireRed.sav"), "FRed") == 0);
  CHECK(strcmp(tl_game_tag4(TG_FRLG, "leafgreen.sav"), "LGrn") == 0);
  CHECK(strcmp(tl_game_tag4(TG_RS, "Ruby.sav"), "Ruby") == 0);
  CHECK(strcmp(tl_game_tag4(TG_RS, "Sapphire.sav"), "Sapp") == 0);
  CHECK(strcmp(tl_game_tag4(TG_FRLG, "Pokemon Emerald (USA) 2.sav"), "FRLG") == 0);   /* hint disagrees */
  CHECK(strcmp(tl_game_tag4(TG_RS, "save1.sav"), "R/S") == 0);
  CHECK(strcmp(tl_game_tag4(TG_UNKNOWN, NULL), "?") == 0);
  CHECK(strcmp(tl_game_tag4(TG_EMERALD, NULL), "Emer") == 0);
}

/* L6: the S5 guard (plan 1c b) */
static void test_given_mismatch(void) {
  TradeList l; tl_init(&l);
  uint16_t ga[TL_MAX], gb[TL_MAX];
  for (int i = 0; i < 3; i++) {
    TlPair p = pair(bloc(0, i), bloc(1, i)); p.sp[0] = (uint16_t)(100 + i); p.sp[1] = (uint16_t)(200 + i);
    tl_add(&l, &p); ga[i] = p.sp[0]; gb[i] = p.sp[1];
  }
  CHECK(tl_given_mismatch(&l, ga, gb, 3) == -1);
  ga[2] ^= 1; CHECK(tl_given_mismatch(&l, ga, gb, 3) == 2);      /* side 0 differs on the last row */
  ga[2] ^= 1; gb[1] ^= 1; CHECK(tl_given_mismatch(&l, ga, gb, 3) == 1);   /* side 1 differs */
  gb[1] ^= 1; ga[0] ^= 8; gb[2] ^= 8; CHECK(tl_given_mismatch(&l, ga, gb, 3) == 0);   /* the first wins */
  ga[0] ^= 8; gb[2] ^= 8;
  CHECK(tl_given_mismatch(&l, ga, gb, 2) == 0 && tl_given_mismatch(&l, ga, gb, 4) == 0);   /* count differs */
  tl_init(&l); CHECK(tl_given_mismatch(&l, ga, gb, 0) == 0);     /* an empty list never passes */
}

int main(void) {
  test_add_full_dup(); test_valid_dup(); test_set_remove(); test_labels(); test_evo(); test_game_label(); test_given_mismatch();
  printf("host_tlist: %d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
