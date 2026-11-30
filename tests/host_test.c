/*
 * Host test for the toolchain-independent logic in gen3_save.c / record_mix.c.
 * Runs on your PC (no devkitARM / no emulator), so you can sanity-check the
 * save-format math before ever touching the cartridge.
 *
 *   cc -I../source -DTP_HOST host_test.c ../source/gen3_save.c ../source/record_mix.c \
 *      ../source/team_prefs.c -o host_test && ./host_test
 *
 * (record_mix.c carries a _Static_assert that sizeof(SecretBase)==160, so a
 *  layout mistake fails at COMPILE time too.)
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gen3_save.h"
#include "record_mix.h"
#include "team_prefs.h"
#include "gen3_mon.h"
#include "gen3_box.h"
#include "trade.h"
#include "data_tables.h"
#include "../lib/ezflashomega/ezfo_fp.h"

/* ===================== EZ-Flash page fingerprint (ezfo_fp.h) =============
 * The SAME code io_ezfo.c walks to find "our" NOR/PSRAM page, run here over heap
 * images so a bug in the fingerprint math is caught on the PC, not on a cart. See
 * ../lib/ezflashomega/ezfo_fp.h and PokeDNA's tests/host_fpwalk_test.c (source of
 * this section). This file's own convention is plain assert(), so failures abort
 * immediately rather than accumulating a fail count. */
static uint32_t fp_xs;
static uint8_t* fp_image(size_t n, uint32_t seed) {
  uint8_t* b = malloc(n);
  assert(b);
  fp_xs = seed;
  for (size_t i = 0; i < n; i++) { fp_xs ^= fp_xs << 13; fp_xs ^= fp_xs >> 17; fp_xs ^= fp_xs << 5; b[i] = (uint8_t)fp_xs; }
  return b;
}

static void fp_check_image(size_t size) {
  uint8_t* img  = fp_image(size, 1u);
  uint8_t* copy = malloc(size);
  assert(copy);
  unsigned long lo = (unsigned long)img, hi = lo + size;
  uint32_t fp[EZFO_FP_WINS];
  unsigned long hi_touched = 0;
  int caught = 0, total = 0;

  ezfo_fp_walk(fp, 1, lo, hi);
  assert(ezfo_fp_walk(fp, 0, lo, hi) == 1);   /* self-compare must MATCH */

  for (int i = 0; i < EZFO_FP_WINS; i++) {
    unsigned long w = ezfo_fp_window(i, lo, hi);
    assert(w >= lo && w + EZFO_FP_BYTES <= hi);
    assert((w & 3ul) == 0);
    if (w + EZFO_FP_BYTES > hi_touched) hi_touched = w + EZFO_FP_BYTES;
    for (int b = 0; b < EZFO_FP_BYTES; b++) {
      size_t off = (size_t)(w - lo) + (size_t)b;
      img[off] ^= 0x01;
      total++;
      if (!ezfo_fp_walk(fp, 0, lo, hi)) caught++;
      img[off] ^= 0x01;
    }
  }
  assert(total == EZFO_FP_WINS * EZFO_FP_BYTES);
  assert(caught == total);                    /* every sampled byte is load-bearing */
  assert(hi_touched - lo == size);            /* last window reaches the image end */
  assert(ezfo_fp_walk(fp, 0, lo, hi) == 1);   /* image intact after the flips */

  for (int j = 0; j < 10; j++) {
    size_t k = size / 10 * (size_t)j;
    memcpy(copy, img, size);
    memset(copy + k, 0xFF, size - k);
    assert(ezfo_fp_walk(fp, 0, (unsigned long)copy, (unsigned long)copy + size) == 0);
  }
  memcpy(copy, img, size);
  memset(copy + size - EZFO_FP_BYTES, 0xFF, EZFO_FP_BYTES);
  assert(ezfo_fp_walk(fp, 0, (unsigned long)copy, (unsigned long)copy + size) == 0);

  free(copy);
  copy = fp_image(size, 2u);
  assert(ezfo_fp_walk(fp, 0, (unsigned long)copy, (unsigned long)copy + size) == 0);
  memcpy(copy, img, 0xC0);
  assert(ezfo_fp_walk(fp, 0, (unsigned long)copy, (unsigned long)copy + size) == 0);
  free(copy);
  free(img);
}

static void test_fpwalk(void) {
  fp_check_image(186324);
  fp_check_image(2 * 1024 * 1024);

  size_t size = 2000;
  uint8_t* img = fp_image(size, 3u);
  unsigned long lo = (unsigned long)img, hi = lo + size;
  uint32_t fp[EZFO_FP_WINS];
  for (int i = 0; i < EZFO_FP_WINS; i++)
    assert(ezfo_fp_window(i, lo, hi) == lo);
  ezfo_fp_walk(fp, 1, lo, hi);
  assert(ezfo_fp_walk(fp, 0, lo, hi) == 1);
  img[0] ^= 0x80;
  assert(ezfo_fp_walk(fp, 0, lo, hi) == 0);
  img[0] ^= 0x80;
  img[1000] ^= 0x80;
  assert(ezfo_fp_walk(fp, 0, lo, hi) == 1);   /* byte 1000 is NOT sampled (documented gap) */
  img[1000] ^= 0x80;
  free(img);
}

/* ===================== record-mix merge tests ============================ */

/* Build one secret base. name is raw bytes (test charset doesn't matter, only
 * byte-equality), EOS-padded. loc==0 means an empty/unused slot. */
static SecretBase mk(uint8_t loc, uint8_t gender, uint16_t tid,
                     const char* name, uint16_t numRecv,
                     uint8_t battled, uint8_t regStatus) {
  SecretBase b;
  memset(&b, 0, sizeof(b));
  for (int i = 0; i < 7; i++) b.trainerName[i] = SB_EOS;
  b.secretBaseId = loc;
  b.trainerId[0] = (uint8_t)(tid & 0xFF);
  b.trainerId[1] = (uint8_t)(tid >> 8);
  if (name) {
    int i = 0;
    for (; name[i] && i < 7; i++) b.trainerName[i] = (uint8_t)name[i];
    for (; i < 7; i++) b.trainerName[i] = SB_EOS;
  }
  b.numSecretBasesReceived = numRecv;
  if (gender) b.flags |= SB_GENDER_BIT;
  if (battled) b.flags |= SB_BATTLED_BIT;
  sb_set_registryStatus(&b, regStatus);
  return b;
}

static int count_used(const SecretBase* arr) {
  int n = 0;
  for (int i = 0; i < G3_SECRET_BASES_COUNT; i++) if (arr[i].secretBaseId) n++;
  return n;
}

/* Find a host slot holding a base from trainer (tid, name); -1 if absent. */
static int find_by_trainer(const SecretBase* arr, uint16_t tid, const char* name) {
  SecretBase key = mk(1, 0, tid, name, 0, 0, 0);
  for (int i = 0; i < G3_SECRET_BASES_COUNT; i++) {
    if (!arr[i].secretBaseId) continue;
    SecretBase cur = arr[i];
    /* compare trainerId + name only */
    int same = 1;
    for (int k = 0; k < 4; k++) if (cur.trainerId[k] != key.trainerId[k]) same = 0;
    for (int k = 0; k < 7; k++) if (cur.trainerName[k] != key.trainerName[k]) same = 0;
    if (same) return i;
  }
  return -1;
}

static PlayerIdentity host_identity(uint8_t gender, uint16_t tid, const char* name) {
  PlayerIdentity id;
  memset(&id, 0, sizeof(id));
  id.gender = gender;
  id.trainerId[0] = (uint8_t)(tid & 0xFF);
  id.trainerId[1] = (uint8_t)(tid >> 8);
  for (int i = 0; i < 7; i++) id.trainerName[i] = SB_EOS;
  if (name) {
    int i = 0;
    for (; name[i] && i < 7; i++) id.trainerName[i] = (uint8_t)name[i];
  }
  return id;
}

static void test_merge(void) {
  /* ---- flag-byte accessors round-trip on the documented bit layout ---- */
  {
    SecretBase b;
    memset(&b, 0, sizeof(b));
    sb_set_toRegister(&b, 1);   assert(sb_toRegister(&b) == 1);
    b.flags = 0;
    b.flags |= SB_GENDER_BIT;     assert(sb_gender(&b) == 1);
    b.flags = 0;
    sb_set_battledToday(&b, 1);  assert(sb_battledToday(&b) == 1);
    sb_set_battledToday(&b, 0);  assert(sb_battledToday(&b) == 0);
    sb_set_registryStatus(&b, SB_REG_NEW);
    assert(sb_registryStatus(&b) == SB_REG_NEW);
    /* setters must not disturb neighbouring fields */
    b.flags = 0;
    b.flags |= SB_GENDER_BIT;
    sb_set_registryStatus(&b, SB_REG_REGISTERED);
    sb_set_toRegister(&b, 1);
    assert(sb_gender(&b) == 1);
    assert(sb_registryStatus(&b) == SB_REG_REGISTERED);
    assert(sb_toRegister(&b) == 1);
    assert(sb_battledToday(&b) == 0);
  }

  PlayerIdentity host = host_identity(0, 1111, "HOST");

  /* ---- basic import + battle refresh + counter bump ---- */
  {
    SecretBase h[20], f[20];
    memset(h, 0, sizeof(h));
    memset(f, 0, sizeof(f));
    /* host's own base at slot 0, location 10, 3 received so far */
    h[0] = mk(10, 0, 1111, "HOST", 3, 0, SB_REG_UNREGISTERED);
    /* friend's own base at slot 0, location 20, already battled today */
    f[0] = mk(20, 1, 2222, "FRND", 0, 1, SB_REG_UNREGISTERED);

    MixStats st;
    assert(recordmix_run(h, &host, G3_VER_EMERALD, f, G3_VER_EMERALD, &st));

    int fi = find_by_trainer(h, 2222, "FRND");
    assert(fi > 0);                                  /* imported into a non-0 slot */
    assert(h[fi].secretBaseId == 20);
    assert(sb_battledToday(&h[fi]) == 0);            /* refreshed: battleable now  */
    assert(h[0].numSecretBasesReceived == 4);        /* counter bumped             */
    assert(st.imported == 1);
    assert(st.refreshed == 1);
    assert(count_used(h) == 2);
  }

  /* ---- the host's own base is never re-imported from the friend's list ---- */
  {
    SecretBase h[20], f[20];
    memset(h, 0, sizeof(h));
    memset(f, 0, sizeof(f));
    h[0] = mk(10, 0, 1111, "HOST", 5, 0, SB_REG_UNREGISTERED);
    f[0] = mk(20, 1, 2222, "FRND", 0, 0, SB_REG_UNREGISTERED);
    /* friend collected a copy of the host's base */
    f[1] = mk(10, 0, 1111, "HOST", 4, 1, SB_REG_UNREGISTERED);

    MixStats st;
    recordmix_run(h, &host, G3_VER_EMERALD, f, G3_VER_EMERALD, &st);

    assert(st.host_base_evicted == true);
    /* host still has exactly one base from itself (slot 0) + friend's own */
    assert(count_used(h) == 2);
    assert(find_by_trainer(h, 2222, "FRND") > 0);
  }

  /* ---- dedup keeps the most-recently-updated copy ---- */
  {
    /* host already has trainer X's base (numRecv=9); friend's copy is older */
    SecretBase h[20], f[20];
    memset(h, 0, sizeof(h));
    memset(f, 0, sizeof(f));
    h[0] = mk(10, 0, 1111, "HOST", 1, 0, SB_REG_UNREGISTERED);
    h[1] = mk(30, 1, 3333, "XTRN", 9, 0, SB_REG_UNREGISTERED);
    f[0] = mk(20, 1, 2222, "FRND", 0, 0, SB_REG_UNREGISTERED);
    f[1] = mk(31, 1, 3333, "XTRN", 4, 1, SB_REG_UNREGISTERED); /* older copy */

    recordmix_run(h, &host, G3_VER_EMERALD, f, G3_VER_EMERALD, NULL);
    int xi = find_by_trainer(h, 3333, "XTRN");
    assert(xi >= 0);
    assert(h[xi].numSecretBasesReceived == 9);  /* kept host's newer copy        */
    assert(h[xi].secretBaseId == 30);           /* friend's older copy discarded */
  }
  {
    /* FIDELITY: re-mix an already-owned base you battled today, host copy wins the
     * dedup (higher numSecretBasesReceived). The real ReceiveSecretBasesData leaves
     * the surviving HOST copy's battledOwnerToday UNCHANGED -- it is only re-enabled
     * on a new RTC day, never by a mix. So the kept copy must STILL read battled=1
     * (guards against re-adding the non-faithful host-wide clear). */
    SecretBase h[20], f[20];
    memset(h, 0, sizeof(h));
    memset(f, 0, sizeof(f));
    h[0] = mk(10, 0, 1111, "HOST", 9, 0, SB_REG_UNREGISTERED);
    h[1] = mk(30, 1, 3333, "XTRN", 9, 1, SB_REG_UNREGISTERED); /* owned, BATTLED today, newer */
    f[0] = mk(20, 1, 2222, "FRND", 0, 0, SB_REG_UNREGISTERED);
    f[1] = mk(31, 1, 3333, "XTRN", 4, 0, SB_REG_UNREGISTERED); /* friend's older copy */

    recordmix_run(h, &host, G3_VER_EMERALD, f, G3_VER_EMERALD, NULL);
    int xi = find_by_trainer(h, 3333, "XTRN");
    assert(xi >= 0);
    assert(h[xi].numSecretBasesReceived == 9);  /* kept the host's newer copy   */
    assert(sb_battledToday(&h[xi]) == 1);       /* flag untouched (real-game faithful) */
  }
  {
    /* reverse: friend's copy is newer -> it replaces the host's */
    SecretBase h[20], f[20];
    memset(h, 0, sizeof(h));
    memset(f, 0, sizeof(f));
    h[0] = mk(10, 0, 1111, "HOST", 1, 0, SB_REG_UNREGISTERED);
    h[1] = mk(30, 1, 3333, "XTRN", 4, 0, SB_REG_UNREGISTERED);
    f[0] = mk(20, 1, 2222, "FRND", 0, 0, SB_REG_UNREGISTERED);
    f[1] = mk(31, 1, 3333, "XTRN", 9, 1, SB_REG_UNREGISTERED); /* newer copy */

    recordmix_run(h, &host, G3_VER_EMERALD, f, G3_VER_EMERALD, NULL);
    int xi = find_by_trainer(h, 3333, "XTRN");
    assert(xi >= 0);
    assert(h[xi].numSecretBasesReceived == 9);  /* friend's newer copy won  */
    assert(sb_battledToday(&h[xi]) == 0);        /* and it's battleable      */
  }

  /* ---- registered bases survive; overflow is reported, never overwrites ---- */
  {
    SecretBase h[20], f[20];
    memset(h, 0, sizeof(h));
    memset(f, 0, sizeof(f));
    h[0] = mk(10, 0, 1111, "HOST", 1, 0, SB_REG_UNREGISTERED);
    /* fill slots 1..19 with REGISTERED bases (cannot be evicted) */
    for (int i = 1; i < 20; i++)
      h[i] = mk((uint8_t)(100 + i), 1, (uint16_t)(4000 + i), "REG", 1, 0, SB_REG_REGISTERED);
    f[0] = mk(60, 1, 2222, "FRND", 0, 0, SB_REG_UNREGISTERED);

    MixStats st;
    recordmix_run(h, &host, G3_VER_EMERALD, f, G3_VER_EMERALD, &st);
    assert(count_used(h) == 20);                 /* still full          */
    assert(find_by_trainer(h, 2222, "FRND") == -1); /* friend didn't fit */
    assert(st.overflow == true);
  }

  /* ---- a friend base at the host's OWN location is not imported ---- */
  {
    SecretBase h[20], f[20];
    memset(h, 0, sizeof(h));
    memset(f, 0, sizeof(f));
    h[0] = mk(10, 0, 1111, "HOST", 1, 0, SB_REG_UNREGISTERED);
    /* friend's own base sits at location 10 (same map spot as host's) */
    f[0] = mk(10, 1, 2222, "FRND", 0, 0, SB_REG_UNREGISTERED);

    recordmix_run(h, &host, G3_VER_EMERALD, f, G3_VER_EMERALD, NULL);
    assert(count_used(h) == 1);                  /* only host's own base remains */
    assert(find_by_trainer(h, 2222, "FRND") == -1);
  }

  /* ---- MULTI-FRIEND (3-4 player) merge: import every friend, bump counter ONCE ---- */
  {
    SecretBase h[20], f1[20], f2[20], f3[20], scratch[20];
    memset(h, 0, sizeof(h));  memset(f1, 0, sizeof(f1));
    memset(f2, 0, sizeof(f2)); memset(f3, 0, sizeof(f3));
    h[0]  = mk(10, 0, 1111, "HOST", 5, 0, SB_REG_UNREGISTERED);
    f1[0] = mk(20, 1, 2222, "FRNDA", 0, 1, SB_REG_UNREGISTERED);  /* battled today */
    f2[0] = mk(30, 0, 3333, "FRNDB", 0, 1, SB_REG_UNREGISTERED);
    f3[0] = mk(40, 1, 4444, "FRNDC", 0, 1, SB_REG_UNREGISTERED);

    const SecretBase* friends[3] = { f1, f2, f3 };
    Gen3Version fvers[3] = { G3_VER_EMERALD, G3_VER_RS, G3_VER_EMERALD };
    MixStats st;
    assert(recordmix_run_multi(h, &host, G3_VER_EMERALD, friends, fvers, 3, scratch, &st));

    /* all three friends' bases imported (host's own + 3 = 4 used) */
    assert(count_used(h) == 4);
    int a = find_by_trainer(h, 2222, "FRNDA");
    int b = find_by_trainer(h, 3333, "FRNDB");
    int c = find_by_trainer(h, 4444, "FRNDC");
    assert(a > 0 && b > 0 && c > 0);
    /* incoming bases arrive battleable (friend-side battledOwnerToday clear) */
    assert(sb_battledToday(&h[a]) == 0 && sb_battledToday(&h[b]) == 0 && sb_battledToday(&h[c]) == 0);
    /* counter bumped exactly ONCE for the whole multi-friend session (5 -> 6) */
    assert(h[0].numSecretBasesReceived == 6);
    assert(st.imported == 3);

    /* friend snapshots must be UNTOUCHED (consumed via scratch, not in place) */
    assert(f1[0].secretBaseId == 20 && f2[0].secretBaseId == 30 && f3[0].secretBaseId == 40);

    /* equivalence: multi with a single friend == recordmix_run with that friend */
    SecretBase ha[20], hb[20], onef[20], sc[20];
    memset(ha, 0, sizeof(ha)); memset(hb, 0, sizeof(hb));
    ha[0] = mk(10, 0, 1111, "HOST", 2, 0, SB_REG_UNREGISTERED);
    hb[0] = mk(10, 0, 1111, "HOST", 2, 0, SB_REG_UNREGISTERED);
    SecretBase fa[20]; memset(fa, 0, sizeof(fa));
    fa[0] = mk(25, 1, 5555, "SOLO", 3, 1, SB_REG_UNREGISTERED);
    memcpy(onef, fa, sizeof(onef));
    recordmix_run(ha, &host, G3_VER_EMERALD, fa, G3_VER_EMERALD, NULL);
    const SecretBase* one[1] = { onef };
    Gen3Version ov[1] = { G3_VER_EMERALD };
    recordmix_run_multi(hb, &host, G3_VER_EMERALD, one, ov, 1, sc, NULL);
    assert(memcmp(ha, hb, sizeof(ha)) == 0);     /* 1-friend multi == single-friend run */
  }

  printf("MERGE TESTS PASSED\n");
}

/* ===================== party-decryption tests =========================== */

static void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t* p, uint32_t v) {
  p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static const char* const SUB_PERMS[24] = {
  "GAEM","GAME","GEAM","GEMA","GMAE","GMEA","AGEM","AGME","AEGM","AEMG","AMGE","AMEG",
  "EGAM","EGMA","EAGM","EAMG","EMGA","EMAG","MGAE","MGEA","MAGE","MAEG","MEGA","MEAG"};

/* Build a 100-byte struct Pokemon at `mon` by the INVERSE of gen3 decryption,
 * so the decoder is checked against an independently-encoded mon. */
static void build_mon(uint8_t* mon, uint32_t pers, uint32_t otid,
                      uint16_t species, uint16_t held, const uint16_t moves[4],
                      const uint8_t evs[6], uint8_t level, int is_egg) {
  memset(mon, 0, 100);
  put32(mon + 0x00, pers);
  put32(mon + 0x04, otid);
  mon[0x13] = is_egg ? 0x04 : 0x00;
  mon[0x54] = level;

  uint8_t plain[48];
  memset(plain, 0, sizeof(plain));
  const char* ord = SUB_PERMS[pers % 24];
  int pg = 0, pa = 0, pe = 0;
  for (int s = 0; s < 4; s++) {
    if (ord[s] == 'G') pg = s;
    if (ord[s] == 'A') pa = s;
    if (ord[s] == 'E') pe = s;
  }
  uint8_t* g = plain + pg * 12;
  uint8_t* a = plain + pa * 12;
  uint8_t* e = plain + pe * 12;
  put16(g + 0, species);
  put16(g + 2, held);
  for (int m = 0; m < 4; m++) put16(a + m * 2, moves[m]);
  for (int k = 0; k < 6; k++) e[k] = evs[k];

  uint16_t sum = 0;
  for (int h = 0; h < 24; h++) sum = (uint16_t)(sum + (plain[h*2] | (plain[h*2+1] << 8)));
  put16(mon + 0x1C, sum);

  uint32_t key = pers ^ otid;
  for (int w = 0; w < 12; w++) {
    uint32_t word = (uint32_t)plain[w*4] | ((uint32_t)plain[w*4+1] << 8) |
                    ((uint32_t)plain[w*4+2] << 16) | ((uint32_t)plain[w*4+3] << 24);
    put32(mon + 0x20 + w * 4, word ^ key);
  }
}

/* In-place mon edits used by trading: friendship reset + trade evolution must
 * keep the record valid (checksum), change only the intended field, and a no-op
 * edit must reproduce identical bytes (encrypt is the exact inverse of decode). */
static void test_mon_edits(void) {
  uint8_t mon[100];
  uint16_t mv[4] = {1, 2, 3, 4};
  uint8_t  ev[6] = {4, 8, 12, 16, 20, 24};

  build_mon(mon, 0x12345678u, 0xAABBCCDDu, 25 /*Pikachu*/, 0, mv, ev, 30, 0);
  PkMon p;
  assert(pk_decode_mon(mon, true, &p) && p.species == 25);
  assert(pk_checksum_ok(mon));
  assert(p.friendship == 0);

  pk_set_friendship(mon, 70);
  assert(pk_checksum_ok(mon));
  assert(pk_decode_mon(mon, true, &p) && p.friendship == 70 && p.species == 25);

  /* no-op edit (same value) must round-trip to identical bytes */
  uint8_t copy[100]; memcpy(copy, mon, 100);
  pk_set_friendship(mon, 70);
  assert(memcmp(mon, copy, 100) == 0);

  /* plain trade evolution: species changes, friendship + held item preserved */
  pk_evolve(mon, 26 /*Raichu*/, 0);
  assert(pk_checksum_ok(mon));
  assert(pk_decode_mon(mon, true, &p) && p.species == 26 && p.friendship == 70);

  /* trade-with-item evolution: species changes AND held item is consumed */
  build_mon(mon, 0x00009999u, 0x11110000u, 117 /*Seadra*/, 200 /*item*/, mv, ev, 40, 0);
  assert(pk_decode_mon(mon, true, &p) && p.heldItem == 200);
  pk_evolve(mon, 230 /*Kingdra*/, 1);
  assert(pk_checksum_ok(mon));
  assert(pk_decode_mon(mon, true, &p) && p.species == 230 && p.heldItem == 0);

  printf("MON EDIT TESTS PASSED\n");
}

/* Trade evolutions (by internal species): plain, item-gated, and none. */
static void test_trade_evos(void) {
  bool consume;
  /* plain trade evolutions (Kanto species: internal == national) */
  assert(trade_evolution(64, 0, &consume) == 65 && !consume);   /* Kadabra->Alakazam */
  assert(trade_evolution(67, 0, &consume) == 68 && !consume);   /* Machoke->Machamp */
  assert(trade_evolution(75, 0, &consume) == 76 && !consume);   /* Graveler->Golem */
  assert(trade_evolution(93, 0, &consume) == 94 && !consume);   /* Haunter->Gengar */

  /* item-gated: evolves only with the right held item, which is consumed */
  assert(trade_evolution(61, 0,   &consume) == 0);              /* Poliwhirl, no item */
  assert(trade_evolution(61, 187, &consume) == 186 && consume); /* +King's Rock->Politoed */
  assert(trade_evolution(117, 201, &consume) == 230 && consume);/* Seadra+Dragon Scale->Kingdra */
  assert(trade_evolution(95, 199, &consume) == 208 && consume); /* Onix+Metal Coat->Steelix */
  assert(trade_evolution(61, 199, &consume) == 0);              /* wrong item -> no evo */

  /* Hoenn-reordered: Clamperl internal 373 + DeepSea items -> Huntail 374/Gorebyss 375 */
  assert(trade_evolution(373, 192, &consume) == 374 && consume);
  assert(trade_evolution(373, 193, &consume) == 375 && consume);

  /* non-evolving species */
  assert(trade_evolution(25, 0, &consume) == 0);               /* Pikachu */
  assert(trade_evolution(65, 0, &consume) == 0);               /* Alakazam (already) */

  assert(species_base_friendship(25) == 70);
  printf("TRADE EVO TESTS PASSED\n");
}

/* End-to-end genuine-trade RECEIVE effects on the real fixtures (all 3 game
 * families). Proves: 4-game detection, the zero-padding precondition, and that
 * after applying receive effects the save STILL fully checksum-validates (the
 * corruption guard) with friendship reset + Pokedex + trade-counter all set. */
static void test_trade_apply(void) {
  static uint8_t buf[G3_SAVE_FILE_SIZE];
  static uint8_t sb1[G3_SAVEBLOCK1_BYTES];
  struct { const char* path; TradeGame g; } fx[] = {
    {"fixtures/POKEMON_EMER_BPEE00.sav", TG_EMERALD},
    {"fixtures/POKEMON_RUBY_AXVE02.sav", TG_RS},
    {"fixtures/POKEMON_FIRE_BPRE01.sav", TG_FRLG},
  };
  int ran = 0;
  for (unsigned k = 0; k < sizeof(fx)/sizeof(fx[0]); k++) {
    FILE* f = fopen(fx[k].path, "rb");
    if (!f) { printf("  (%s absent)\n", fx[k].path); continue; }
    size_t n = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    Gen3SaveInfo info;
    if (!gen3_parse(buf, (uint32_t)n, &info) || !info.sb1_ok) continue;
    int slot = info.slot;
    assert(gen3_read_saveblock1(buf, slot, sb1) == G3_SAVEBLOCK1_BYTES);

    TradeGame g = trade_detect_game(buf, slot, sb1);
    assert(g == fx[k].g);                       /* 4-game detection on a real save */
    TradeLayout L; assert(trade_layout(g, &L));
    assert(trade_sections_safe(buf, slot));     /* zero-padding precondition holds */

    uint32_t key = trade_encryption_key(buf, slot, g);
    #define RD_STAT() ((((uint32_t)sb1[L.gamestats_off + 21*4]) | \
                        ((uint32_t)sb1[L.gamestats_off + 21*4 + 1] << 8) | \
                        ((uint32_t)sb1[L.gamestats_off + 21*4 + 2] << 16) | \
                        ((uint32_t)sb1[L.gamestats_off + 21*4 + 3] << 24)) ^ key)
    PkMon raw0;
    assert(pk_decode_mon(sb1 + L.party_off, true, &raw0));   /* raw party slot 0 */
    uint16_t sp_before = raw0.species;
    uint32_t stat_before = RD_STAT();

    uint16_t final; bool evolved;
    assert(trade_apply_received(buf, slot, g, 0, &final, &evolved));

    /* CORRUPTION GUARD: the whole save must still validate after the writes. */
    assert(gen3_verify_full_checksums(buf, slot, NULL));   /* full sections */
    assert(trade_sections_safe(buf, slot));               /* sections 0 + 4 too */

    assert(gen3_read_saveblock1(buf, slot, sb1) == G3_SAVEBLOCK1_BYTES);
    PkMon after;
    assert(pk_decode_mon(sb1 + L.party_off, true, &after));
    assert(after.friendship == 70);
    assert(after.species == final);
    uint32_t stat_after = RD_STAT();
    assert(stat_after == (stat_before < 0xFFFFFFu ? stat_before + 1 : 0xFFFFFFu));  /* IncrementGameStat cap */
    #undef RD_STAT
    uint16_t nat = pk_national_no(final); assert(nat);
    uint16_t i0 = (uint16_t)(nat - 1);
    assert(sb1[L.seen1_off + (i0 >> 3)] & (1u << (i0 & 7)));   /* SaveBlock1 seen copy */

    printf("  %-34s %-17s slot%d: sp %u->%u%s, friend->70, dex+counter, checksums OK\n",
           fx[k].path, trade_game_name(g), slot, sp_before, final, evolved ? " EVOLVED" : "");
    ran++;
  }
  if (ran) printf("TRADE APPLY TESTS PASSED (%d save(s))\n", ran);
  else     printf("(no fixtures; trade-apply skipped)\n");
}

/* S1 chooser preview: per-game party offsets (FRLG 0x34/0x38 vs RSE 0x234/0x238), egg and bad-egg
 * sentinels, and the same-save path normaliser (case, "//", trailing "/"). */
static void test_trade_preview_and_path(void) {
  assert(trade_path_same("/saves/Emerald.sav", "/saves/Emerald.sav"));
  assert(trade_path_same("/SAVES/Emerald.sav", "/saves/emerald.SAV"));
  assert(trade_path_same("/saves//Emerald.sav", "/saves/Emerald.sav"));
  assert(trade_path_same("/saves/", "/saves"));
  assert(trade_path_same("/SAVES/", "/saves//"));
  assert(!trade_path_same("/saves/Emerald.sav", "/saves/Emerald2.sav"));
  assert(!trade_path_same("/saves/Emerald.sav", "/saves2/Emerald.sav"));
  assert(!trade_path_same("/a/b", "/a/bb"));
  static const char* fx[3] = { "fixtures/POKEMON_EMER_BPEE00.sav", "fixtures/POKEMON_FIRE_BPRE01.sav",
                               "fixtures/POKEMON_RUBY_AXVE02.sav" };
  int ran = 0;
  for (int k = 0; k < 3; k++) {
    static uint8_t b[G3_SAVE_FILE_SIZE], sb[G3_SAVEBLOCK1_BYTES];
    FILE* f = fopen(fx[k], "rb");
    if (!f) continue;
    size_t n = fread(b, 1, sizeof b, f); fclose(f);
    Gen3SaveInfo info;
    if (!gen3_parse(b, (uint32_t)n, &info) || !info.sb1_ok) continue;
    assert(gen3_read_saveblock1(b, info.slot, sb) == G3_SAVEBLOCK1_BYTES);
    TradeGame g = trade_detect_game(b, info.slot, sb);
    PkMon ref[6]; bool frlg = false;
    int cnt = pk_read_party_auto(sb, ref, &frlg);   /* independent route to the party */
    assert((g == TG_FRLG) == frlg);
    uint16_t sp[6]; uint8_t lv[6];
    int got = trade_preview_party(g, sb, sp, lv);
    assert(got == cnt && got >= 1);
    for (int i = 0; i < got; i++) assert(sp[i] == ref[i].species && lv[i] == ref[i].level);
    TradeLayout L; assert(trade_layout(g, &L));
    sb[L.party_off + 19] |= 0x04;                    /* mon 0: egg flag (outside the checksum) */
    assert(trade_preview_party(g, sb, sp, lv) == got && sp[0] == TRADE_PV_EGG);
    sb[L.party_off + 19] |= 0x01;                    /* + bad-egg flag */
    assert(trade_preview_party(g, sb, sp, lv) == got && sp[0] == TRADE_PV_BAD);
    ran++;
  }
  printf("TRADE PREVIEW/PATH TESTS PASSED (%d fixture(s))\n", ran);
}

/* Full cross-game swap (Emerald <-> Ruby) on real saves: extract a mon from each,
 * place the other's into party slot 0, apply genuine receive effects, and confirm
 * BOTH saves still fully validate and the mons actually crossed over. */
/* Regression: an Emerald save whose SaveBlock2 tail (0xF24..0xF2B, Battle Frontier
 * data) is non-zero must still detect as Emerald (it was checked at FRLG's 0xF24). */
static void test_trade_detect_emerald_tail(void) {
  static uint8_t buf[G3_SAVE_FILE_SIZE];
  static uint8_t sb1[G3_SAVEBLOCK1_BYTES];
  FILE* f = fopen("fixtures/POKEMON_EMER_BPEE00.sav", "rb");
  if (!f) { printf("  (emerald fixture absent)\n"); return; }
  size_t n = fread(buf, 1, sizeof(buf), f);
  fclose(f);
  Gen3SaveInfo info;
  assert(gen3_parse(buf, (uint32_t)n, &info) && info.sb1_ok);
  int slot = info.slot;
  assert(gen3_read_saveblock1(buf, slot, sb1) == G3_SAVEBLOCK1_BYTES);
  int s = gen3_find_section(buf, slot, G3_SID_SAVEBLOCK2);
  assert(s >= 0);
  uint8_t* sec = buf + (uint32_t)slot * G3_SLOT_BYTES + (uint32_t)s * G3_SECTOR_SIZE;
  static const uint8_t tail[8] = {0x02, 0x04, 0x00, 0xFC, 0xFC, 0x00, 0x03, 0x00};
  memcpy(sec + 0x0F24, tail, sizeof(tail));          /* bytes seen on a real cart save */
  uint16_t cs = gen3_checksum(sec, 0x0F2C);
  sec[G3_OFF_CHECKSUM] = (uint8_t)cs; sec[G3_OFF_CHECKSUM + 1] = (uint8_t)(cs >> 8);
  assert(!gen3_section_checksum_ok(buf, slot, G3_SID_SAVEBLOCK2, 0x0F24));
  assert(trade_detect_game(buf, slot, sb1) == TG_EMERALD);
  printf("  trade detect: Emerald with a non-zero SaveBlock2 tail OK\n");
}

static void test_trade_swap(void) {
  static uint8_t bufA[G3_SAVE_FILE_SIZE], bufB[G3_SAVE_FILE_SIZE];
  static uint8_t sb1[G3_SAVEBLOCK1_BYTES];
  static uint8_t monA[100], monB[100];
  FILE* fa = fopen("fixtures/POKEMON_EMER_BPEE00.sav", "rb");
  FILE* fb = fopen("fixtures/POKEMON_RUBY_AXVE02.sav", "rb");
  if (!fa || !fb) { if (fa) fclose(fa); if (fb) fclose(fb); printf("  (swap fixtures absent)\n"); return; }
  size_t na = fread(bufA, 1, sizeof(bufA), fa); fclose(fa);
  size_t nb = fread(bufB, 1, sizeof(bufB), fb); fclose(fb);
  Gen3SaveInfo ia, ib;
  assert(gen3_parse(bufA, (uint32_t)na, &ia) && ia.sb1_ok);
  assert(gen3_parse(bufB, (uint32_t)nb, &ib) && ib.sb1_ok);
  int sA = ia.slot, sB = ib.slot;

  assert(gen3_read_saveblock1(bufA, sA, sb1) == G3_SAVEBLOCK1_BYTES);
  TradeGame gA = trade_detect_game(bufA, sA, sb1); TradeLayout LA; assert(trade_layout(gA, &LA));
  memcpy(monA, sb1 + LA.party_off, 100);
  assert(gen3_read_saveblock1(bufB, sB, sb1) == G3_SAVEBLOCK1_BYTES);
  TradeGame gB = trade_detect_game(bufB, sB, sb1); TradeLayout LB; assert(trade_layout(gB, &LB));
  memcpy(monB, sb1 + LB.party_off, 100);
  assert(gA == TG_EMERALD && gB == TG_RS);

  PkMon pA, pB; assert(pk_decode_mon(monA, true, &pA) && pk_decode_mon(monB, true, &pB));
  uint16_t spA = pA.species, spB = pB.species;

  /* A receives B's mon; B receives A's mon. */
  uint16_t fA, fB; bool eA, eB;
  assert(trade_place_mon(bufA, sA, gA, 0, monB) && trade_apply_received(bufA, sA, gA, 0, &fA, &eA));
  assert(trade_place_mon(bufB, sB, gB, 0, monA) && trade_apply_received(bufB, sB, gB, 0, &fB, &eB));

  /* both saves still fully valid (corruption guard) */
  assert(gen3_verify_full_checksums(bufA, sA, NULL) && trade_sections_safe(bufA, sA));
  assert(gen3_verify_full_checksums(bufB, sB, NULL) && trade_sections_safe(bufB, sB));

  /* the mons crossed over, with friendship reset */
  assert(gen3_read_saveblock1(bufA, sA, sb1) == G3_SAVEBLOCK1_BYTES);
  PkMon a0; assert(pk_decode_mon(sb1 + LA.party_off, true, &a0));
  assert(a0.species == fA && a0.friendship == 70);
  assert(gen3_read_saveblock1(bufB, sB, sb1) == G3_SAVEBLOCK1_BYTES);
  PkMon b0; assert(pk_decode_mon(sb1 + LB.party_off, true, &b0));
  assert(b0.species == fB && b0.friendship == 70);

  printf("  Emerald<->Ruby: A %u->%u, B %u->%u; both saves valid\n", spA, fB, spB, fA);
  printf("TRADE SWAP TESTS PASSED\n");
}

/* Trade to/from a PC box on a real fixture. Proves: writing a mon into a box slot
 * (including one whose 80 bytes STRADDLE a PC-storage section boundary) leaves the
 * whole save fully checksum-valid (the corruption guard over PC sections 5..13), the
 * mon reads back, and the box-core -> party tail synthesis matches pk_resolve. */
static void test_trade_box(void) {
  static uint8_t buf[G3_SAVE_FILE_SIZE];
  static uint8_t sb1[G3_SAVEBLOCK1_BYTES];
  static uint8_t give[100], scratch[100];
  const char* path = "fixtures/POKEMON_EMER_BPEE00.sav";
  FILE* f = fopen(path, "rb");
  if (!f) { printf("  (box fixture absent; box-trade skipped)\n"); return; }
  size_t n = fread(buf, 1, sizeof(buf), f); fclose(f);
  Gen3SaveInfo info; assert(gen3_parse(buf, (uint32_t)n, &info) && info.sb1_ok);
  int slot = info.slot;
  assert(gen3_read_saveblock1(buf, slot, sb1) == G3_SAVEBLOCK1_BYTES);
  TradeGame g = trade_detect_game(buf, slot, sb1); TradeLayout L; assert(trade_layout(g, &L));
  memcpy(give, sb1 + L.party_off, 100);          /* a self-contained party mon to give */
  PkMon gp; assert(pk_decode_mon(give, true, &gp));

  /* box 1, slot 19: PC offset 3924, so its 80 bytes straddle sections 5 and 6. */
  TradeLoc bx = { TLOC_BOX, 0, 1, 19 };
  assert(trade_sections_safe_loc(buf, slot, &bx));
  uint16_t fin; bool evo;
  assert(trade_receive_at(buf, slot, g, &bx, give, true, &fin, &evo));
  assert(gen3_verify_full_checksums(buf, slot, NULL));     /* corruption guard */
  assert(trade_sections_safe_loc(buf, slot, &bx));

  uint16_t rsp; bool tail;
  assert(trade_read_core(buf, slot, g, &bx, scratch, &tail, &rsp));
  assert(!tail && rsp == fin);                             /* reads back across 5/6 */

  /* box-core -> PARTY tail synthesis (has_tail=false): the synthesized plaintext
   * tail must equal pk_resolve of the same core (validates the 0x54/0x58.. layout). */
  f = fopen(path, "rb"); assert(f); n = fread(buf, 1, sizeof(buf), f); fclose(f);
  assert(gen3_parse(buf, (uint32_t)n, &info) && info.sb1_ok); slot = info.slot;
  assert(gen3_read_saveblock1(buf, slot, sb1) == G3_SAVEBLOCK1_BYTES);
  memcpy(give, sb1 + L.party_off, 100);
  TradeLoc pl = { TLOC_PARTY, 0, 0, 0 };
  uint16_t f2; bool e2;
  assert(trade_receive_at(buf, slot, g, &pl, give, /*has_tail=*/false, &f2, &e2));
  assert(gen3_verify_full_checksums(buf, slot, NULL));
  assert(gen3_read_saveblock1(buf, slot, sb1) == G3_SAVEBLOCK1_BYTES);
  const uint8_t* rec = sb1 + L.party_off;
  PkMon ap; assert(pk_decode_mon(rec, true, &ap));         /* reads synthesized tail */
  PkMon bp; assert(pk_decode_mon(rec, false, &bp)); pk_resolve(&bp);  /* from the core */
  assert(ap.species == f2 && ap.level == bp.level);
  for (int s = 0; s < 6; s++) assert(ap.stats[s] == bp.stats[s]);

  printf("  box1/slot19 (straddles sec5/6) write+read OK sp%u; box->party tail==pk_resolve Lv%u\n",
         fin, ap.level);
  printf("TRADE BOX TESTS PASSED\n");
}

/* Multi-mon (N-for-N) trade per-side: placing SEVERAL received mons into one save
 * (as sf_trade_multi's per-side loop does) must leave the whole image checksum-valid
 * and land every mon -- validates that repeated trade_receive_at on the SAME sections
 * (the party record + the shared gameStats/Pokedex) compound correctly. */
static void test_trade_multi(void) {
  static uint8_t buf[G3_SAVE_FILE_SIZE];
  static uint8_t sb1[G3_SAVEBLOCK1_BYTES];
  static uint8_t give[100], scratch[100];
  const char* path = "fixtures/POKEMON_EMER_BPEE00.sav";
  FILE* f = fopen(path, "rb");
  if (!f) { printf("  (multi fixture absent; multi-trade skipped)\n"); return; }
  size_t n = fread(buf, 1, sizeof(buf), f); fclose(f);
  Gen3SaveInfo info; assert(gen3_parse(buf, (uint32_t)n, &info) && info.sb1_ok);
  int slot = info.slot;
  assert(gen3_read_saveblock1(buf, slot, sb1) == G3_SAVEBLOCK1_BYTES);
  TradeGame g = trade_detect_game(buf, slot, sb1); TradeLayout L; assert(trade_layout(g, &L));
  memcpy(give, sb1 + L.party_off, 100);           /* a self-contained mon to receive */

  /* receive the mon into TWO party slots in sequence -- both touch the SAME party
   * section AND the shared gameStats/Pokedex sections (the compounding risk). */
  TradeLoc p1 = { TLOC_PARTY, 1, 0, 0 }, p2 = { TLOC_PARTY, 2, 0, 0 };
  uint16_t f1, f2; bool e1, e2;
  assert(trade_sections_safe_loc(buf, slot, &p1));
  assert(trade_receive_at(buf, slot, g, &p1, give, true, &f1, &e1));
  assert(trade_sections_safe_loc(buf, slot, &p2));
  assert(trade_receive_at(buf, slot, g, &p2, give, true, &f2, &e2));

  /* after BOTH placements the whole image is still fully valid (the corruption guard) */
  assert(gen3_verify_full_checksums(buf, slot, NULL) && trade_sections_safe(buf, slot));

  /* both slots hold the received mon, friendship reset */
  assert(gen3_read_saveblock1(buf, slot, sb1) == G3_SAVEBLOCK1_BYTES);
  PkMon m1, m2;
  assert(pk_decode_mon(sb1 + L.party_off + 1 * 100, true, &m1));
  assert(pk_decode_mon(sb1 + L.party_off + 2 * 100, true, &m2));
  assert(m1.species == f1 && m1.friendship == 70);
  assert(m2.species == f2 && m2.friendship == 70);

  printf("  2 mons received into one Emerald save (slots 1,2): both land sp%u/%u, save valid\n", f1, f2);

  /* --- box destinations + a straddling slot, in ONE multi-placement --- */
  f = fopen(path, "rb"); assert(f); n = fread(buf, 1, sizeof(buf), f); fclose(f);
  assert(gen3_parse(buf, (uint32_t)n, &info) && info.sb1_ok); slot = info.slot;
  assert(gen3_read_saveblock1(buf, slot, sb1) == G3_SAVEBLOCK1_BYTES);
  memcpy(give, sb1 + L.party_off, 100);            /* a party-source mon to hand over */
  /* party slot 0 + box1/slot19 (offset 3924 -> straddles PC sections 5/6) + box1/slot5 */
  TradeLoc locs3[3] = { { TLOC_PARTY, 0, 0, 0 }, { TLOC_BOX, 0, 1, 19 }, { TLOC_BOX, 0, 1, 5 } };
  uint16_t lf = 0; bool le;
  for (int i = 0; i < 3; i++) {
    assert(trade_sections_safe_loc(buf, slot, &locs3[i]));
    assert(trade_receive_at(buf, slot, g, &locs3[i], give, true, &lf, &le));  /* box dest ignores the tail */
  }
  assert(gen3_verify_full_checksums(buf, slot, NULL));       /* corruption guard, all 3 placements */
  for (int i = 0; i < 3; i++) assert(trade_sections_safe_loc(buf, slot, &locs3[i]));
  /* both box mons read back (incl. the one straddling sections 5/6) */
  uint16_t rsp; bool rtail;
  assert(trade_read_core(buf, slot, g, &locs3[1], scratch, &rtail, &rsp) && rsp == lf && !rtail);
  assert(trade_read_core(buf, slot, g, &locs3[2], scratch, &rtail, &rsp) && rsp == lf && !rtail);
  printf("  3 mons into one save (party0 + box1/20-straddle + box1/6): all land sp%u, save valid\n", lf);
  printf("TRADE MULTI TESTS PASSED\n");
}

/* Independent ASCII(uppercase/digit)->Gen-3 nickname encoder for test setup. */
static void t_encode_nick(const char* s, uint8_t out[10]) {
  int i = 0;
  for (; i < 10 && s[i]; i++) {
    char c = s[i];
    if (c >= 'A' && c <= 'Z')      out[i] = (uint8_t)(0xBB + (c - 'A'));
    else if (c >= '0' && c <= '9') out[i] = (uint8_t)(0xA1 + (c - '0'));
    else                           out[i] = 0x00;
  }
  for (; i < 10; i++) out[i] = 0xFF;
}
/* Pointer to a SaveBlock1 logical offset inside the physical save (mirrors trade.c). */
static uint8_t* t_sb1_ptr(uint8_t* buf, int slot, uint32_t off) {
  int sec = (int)(off / G3_SECTOR_DATA_SIZE);
  uint32_t within = off % G3_SECTOR_DATA_SIZE;
  int s = gen3_find_section(buf, slot, G3_SID_SAVEBLOCK1_START + sec);
  return buf + (uint32_t)slot * G3_SLOT_BYTES + (uint32_t)s * G3_SECTOR_SIZE + within;
}

/* EMPIRICAL 1-to-1 check for trade EVOLUTION (the user-reported bug + its siblings):
 * trade a non-nicknamed English Kadabra and assert the real-game effects — species
 * evolves to Alakazam, the NICKNAME renames to ALAKAZAM, the party STATS recompute for
 * the new species, friendship=70, BOTH Kadabra and Alakazam land in the Pokedex, and the
 * trade counter bumps. Then trade a CUSTOM-nicknamed Kadabra and assert the nickname is
 * PRESERVED. (Kadabra internal id = national 64; Alakazam = 65; identity for <=251.) */
static void test_trade_evolve_rename(void) {
  static uint8_t buf[G3_SAVE_FILE_SIZE];
  static uint8_t sb1[G3_SAVEBLOCK1_BYTES];
  const char* path = "fixtures/POKEMON_EMER_BPEE00.sav";
  FILE* f = fopen(path, "rb");
  if (!f) { printf("  (evolve-rename fixture absent)\n"); return; }
  size_t n = fread(buf, 1, sizeof(buf), f); fclose(f);
  Gen3SaveInfo info; assert(gen3_parse(buf, (uint32_t)n, &info) && info.sb1_ok);
  int slot = info.slot;
  assert(gen3_read_saveblock1(buf, slot, sb1) == G3_SAVEBLOCK1_BYTES);
  TradeGame g = trade_detect_game(buf, slot, sb1); TradeLayout L; assert(trade_layout(g, &L));

  /* --- CASE 1: default-named Kadabra -> must rename to ALAKAZAM --- */
  uint8_t mon[100], nick[10];
  memcpy(mon, sb1 + L.party_off, 100);
  pk_evolve(mon, 64, false);                 /* set species -> Kadabra (internal 64) */
  t_encode_nick("KADABRA", nick);            /* the DEFAULT nickname of an un-nicknamed Kadabra */
  memcpy(mon + 0x08, nick, 10);
  mon[0x12] = 2;                             /* language = English (else no auto-rename) */
  assert(trade_place_mon(buf, slot, g, 0, mon));

  /* clear the Kadabra(64)+Alakazam(65) dex SEEN bits so we prove the code sets BOTH */
  uint8_t* seen = t_sb1_ptr(buf, slot, L.seen1_off);
  seen[63 >> 3] &= (uint8_t)~(1u << (63 & 7));   /* national 64 -> index 63 */
  seen[64 >> 3] &= (uint8_t)~(1u << (64 & 7));   /* national 65 -> index 64 */

  assert(gen3_read_saveblock1(buf, slot, sb1) == G3_SAVEBLOCK1_BYTES);
  uint32_t key = trade_encryption_key(buf, slot, g);
  #define RDSTAT() ((((uint32_t)sb1[L.gamestats_off+21*4]) | ((uint32_t)sb1[L.gamestats_off+21*4+1]<<8) | \
                     ((uint32_t)sb1[L.gamestats_off+21*4+2]<<16) | ((uint32_t)sb1[L.gamestats_off+21*4+3]<<24)) ^ key)
  uint32_t stat_before = RDSTAT();

  uint16_t final; bool evolved;
  assert(trade_apply_received(buf, slot, g, 0, &final, &evolved));
  assert(evolved && final == 65);                                  /* -> Alakazam */
  assert(gen3_verify_full_checksums(buf, slot, NULL) && trade_sections_safe(buf, slot));

  assert(gen3_read_saveblock1(buf, slot, sb1) == G3_SAVEBLOCK1_BYTES);
  PkMon a; assert(pk_decode_mon(sb1 + L.party_off, true, &a));
  assert(a.species == 65);                                         /* evolved            */
  assert(strcmp(a.nickname, "ALAKAZAM") == 0);                     /* RENAMED (the bug)  */
  assert(a.friendship == 70);                                      /* trade friendship   */
  PkMon box; assert(pk_decode_mon(sb1 + L.party_off, false, &box)); pk_resolve(&box);
  for (int s = 0; s < 6; s++) assert(a.stats[s] == box.stats[s]);  /* stats = new species */
  uint8_t* seen2 = t_sb1_ptr(buf, slot, L.seen1_off);
  assert(seen2[63 >> 3] & (1u << (63 & 7)));                       /* Kadabra registered  */
  assert(seen2[64 >> 3] & (1u << (64 & 7)));                       /* Alakazam registered */
  assert(RDSTAT() == stat_before + 1);                            /* +1 trade counter    */

  /* --- CASE 2: CUSTOM-nicknamed Kadabra -> nickname must be PRESERVED --- */
  memcpy(mon, sb1 + L.party_off, 100);       /* (slot 0 now holds the Alakazam; reuse it) */
  pk_evolve(mon, 64, false);                 /* back to Kadabra */
  t_encode_nick("REX", nick);                /* a custom nickname */
  memcpy(mon + 0x08, nick, 10);
  mon[0x12] = 2;
  assert(trade_place_mon(buf, slot, g, 0, mon));
  uint16_t final2; bool evolved2;
  assert(trade_apply_received(buf, slot, g, 0, &final2, &evolved2));
  assert(evolved2 && final2 == 65);
  assert(gen3_read_saveblock1(buf, slot, sb1) == G3_SAVEBLOCK1_BYTES);
  PkMon c; assert(pk_decode_mon(sb1 + L.party_off, true, &c));
  assert(c.species == 65 && strcmp(c.nickname, "REX") == 0);       /* custom name kept    */
  #undef RDSTAT

  printf("  Kadabra->Alakazam: species+NICKNAME+stats+dex(both)+counter updated; custom nick preserved\n");
  printf("TRADE EVOLVE-RENAME TESTS PASSED\n");
}

static void test_party(void) {
  static uint8_t sb1[G3_SAVEBLOCK1_BYTES];

  /* --- decode round-trip across several substruct orderings + skip rules --- */
  memset(sb1, 0, sizeof(sb1));
  uint32_t pv[4] = {0, 9, 18, 23};          /* GAEM, AEMG, MGAE, MEAG */
  uint16_t sp[4] = {149, 113, 282, 359};
  uint8_t  lv[4] = {100, 50, 62, 46};
  uint8_t  evs[6] = {252, 0, 4, 252, 0, 0}; /* avg = 508/6 = 84 */
  sb1[SB1_OFF_PARTY_COUNT] = 6;
  for (int i = 0; i < 4; i++) {
    uint16_t mv[4] = {(uint16_t)(57 + i), (uint16_t)(19 + i), 200, 63};
    build_mon(sb1 + SB1_OFF_PARTY + i * 100, pv[i], 0x12345678u,
              sp[i], (uint16_t)(100 + i), mv, evs, lv[i], 0);
  }
  /* slot 4: an egg -> skipped; slot 5: species 0 -> skipped */
  uint16_t mvx[4] = {1, 0, 0, 0};
  uint8_t  evx[6] = {0, 0, 0, 0, 0, 0};
  build_mon(sb1 + SB1_OFF_PARTY + 4 * 100, 7, 0xAAAA5555u, 25, 0, mvx, evx, 5, 1);
  build_mon(sb1 + SB1_OFF_PARTY + 5 * 100, 11, 0xBBBB4444u, 0, 0, mvx, evx, 0, 0);

  Gen3LiveParty live;
  assert(gen3_read_live_party(sb1, 0, &live) == 4);
  for (int i = 0; i < 4; i++) {
    assert(live.mon[i].species == sp[i]);
    assert(live.mon[i].level == lv[i]);
    assert(live.mon[i].heldItem == (uint16_t)(100 + i));
    assert(live.mon[i].moves[0] == (uint16_t)(57 + i));
    assert(live.mon[i].moves[3] == 63);
    assert(live.mon[i].avgEV == 84);
    assert(live.mon[i].personality == pv[i]);
  }

  /* --- compaction: an egg in the MIDDLE collapses the gap --- */
  memset(sb1, 0, sizeof(sb1));
  sb1[SB1_OFF_PARTY_COUNT] = 3;
  build_mon(sb1 + SB1_OFF_PARTY + 0 * 100, 0, 1u, 6,   0, mvx, evx, 36, 0); /* keep */
  build_mon(sb1 + SB1_OFF_PARTY + 1 * 100, 5, 2u, 200, 0, mvx, evx, 40, 1); /* egg  */
  build_mon(sb1 + SB1_OFF_PARTY + 2 * 100, 9, 3u, 380, 0, mvx, evx, 44, 0); /* keep */
  assert(gen3_read_live_party(sb1, 0, &live) == 2);
  assert(live.mon[0].species == 6 && live.mon[1].species == 380);

  /* --- omit mask drops the right RAW slots (mask is in slot space) --- */
  /* slots 0,1,2 kept (no egg); omit slots 0 and 2 -> only slot 1 (species 200) */
  memset(sb1, 0, sizeof(sb1));
  sb1[SB1_OFF_PARTY_COUNT] = 3;
  build_mon(sb1 + SB1_OFF_PARTY + 0 * 100, 0, 1u, 6,   0, mvx, evx, 36, 0);
  build_mon(sb1 + SB1_OFF_PARTY + 1 * 100, 5, 2u, 200, 0, mvx, evx, 40, 0);
  build_mon(sb1 + SB1_OFF_PARTY + 2 * 100, 9, 3u, 380, 0, mvx, evx, 44, 0);
  assert(gen3_read_live_party(sb1, (1u << 0) | (1u << 2), &live) == 1);
  assert(live.mon[0].species == 200);
  assert(gen3_read_live_party(sb1, 0x3F, &live) == 0);   /* omit-all -> empty */

  /* --- display read: nickname + stats + original_slot, egg shifts the slot --- */
  memset(sb1, 0, sizeof(sb1));
  sb1[SB1_OFF_PARTY_COUNT] = 3;
  build_mon(sb1 + SB1_OFF_PARTY + 0 * 100, 0, 1u, 6, 0, mvx, evx, 36, 0);
  build_mon(sb1 + SB1_OFF_PARTY + 1 * 100, 5, 2u, 25, 0, mvx, evx, 9, 1); /* egg */
  build_mon(sb1 + SB1_OFF_PARTY + 2 * 100, 9, 3u, 380, 0, mvx, evx, 44, 0);
  /* nickname "ZARD" on slot 2 (A=0xBB) + plaintext maxHP @0x58 */
  {
    uint8_t* m2 = sb1 + SB1_OFF_PARTY + 2 * 100;
    const char* nm = "ZARD";
    for (int k = 0; k < 4; k++) m2[0x08 + k] = (uint8_t)(0xBB + (nm[k] - 'A'));
    m2[0x08 + 4] = 0xFF;
    put16(m2 + 0x58, 281);  /* maxHP */
  }
  Gen3DisplayParty dp;
  assert(gen3_read_live_party_display(sb1, &dp) == 2);
  assert(dp.mon[0].original_slot == 0 && dp.mon[0].species == 6);
  assert(dp.mon[1].original_slot == 2 && dp.mon[1].species == 380);
  assert(dp.mon[1].level == 44 && dp.mon[1].maxHP == 281);
  assert(strcmp(dp.mon[1].nickname, "ZARD") == 0);

  /* --- gen3_rtc_days: date -> days-since-2000 (leap years) --- */
  assert(gen3_rtc_days(2000, 1, 1) == 0);
  assert(gen3_rtc_days(2000, 3, 1) == 60);     /* 2000 is a leap year */
  assert(gen3_rtc_days(2001, 1, 1) == 366);
  assert(gen3_rtc_days(2001, 3, 1) == 366 + 59);   /* 2000 leap; 2001 not */
  assert(gen3_rtc_days(2024, 1, 1) == gen3_rtc_days(2023, 1, 1) + 365);

  /* --- gen3_count_battleable: friend bases (skip own #0), battledOwnerToday --- */
  {
    memset(sb1, 0, sizeof(sb1));
    uint32_t bo = gen3_secret_base_offset(G3_VER_EMERALD);
    sb1[bo + 0 * 160 + 0] = 5;                          /* own base (skipped) */
    sb1[bo + 1 * 160 + 0] = 10; sb1[bo + 1 * 160 + 1] = (1u << 5); /* battled */
    sb1[bo + 2 * 160 + 0] = 11; sb1[bo + 2 * 160 + 1] = 0;         /* battleable */
    sb1[bo + 3 * 160 + 0] = 12; sb1[bo + 3 * 160 + 1] = 0;         /* battleable */
    int total = 0;
    int btl = gen3_count_battleable(sb1, G3_VER_EMERALD, &total);
    assert(total == 3 && btl == 2);
  }

  /* --- sb_set_party_from_live writes compacted + zeroes the tail --- */
  /* rebuild a 2-mon live party (slot 1 egg) for the checks below */
  memset(sb1, 0, sizeof(sb1));
  sb1[SB1_OFF_PARTY_COUNT] = 3;
  build_mon(sb1 + SB1_OFF_PARTY + 0 * 100, 0, 1u, 6,   0, mvx, evx, 36, 0);
  build_mon(sb1 + SB1_OFF_PARTY + 1 * 100, 5, 2u, 200, 0, mvx, evx, 40, 1); /* egg */
  build_mon(sb1 + SB1_OFF_PARTY + 2 * 100, 9, 3u, 380, 0, mvx, evx, 44, 0);
  gen3_read_live_party(sb1, 0, &live);

  SecretBase b;
  memset(&b, 0, sizeof(b));
  for (int i = 0; i < 7; i++) b.trainerName[i] = SB_EOS;
  b.secretBaseId = 5;
  sb_set_party_from_live(&b, &live);
  assert(b.species[0] == 6 && b.levels[0] == 36);
  assert(b.species[1] == 380 && b.levels[1] == 44);
  for (int i = 2; i < 6; i++) { assert(b.species[i] == 0); assert(b.levels[i] == 0); }

  /* --- no-op on an empty base (secretBaseId == 0) --- */
  SecretBase e0;
  memset(&e0, 0, sizeof(e0));
  sb_set_party_from_live(&e0, &live);
  assert(e0.species[0] == 0);

  printf("PARTY DECRYPT TESTS PASSED\n");
}

/* ===================== team-prefs (persistent selection) tests ========== */

static void dp_add(Gen3DisplayParty* dp, uint16_t sp, const char* nick) {
  Gen3DisplayMon* m = &dp->mon[dp->count++];
  m->species = sp;
  strncpy(m->nickname, nick, sizeof(m->nickname) - 1);
  m->nickname[sizeof(m->nickname) - 1] = 0;
}

static void test_team_prefs(void) {
  tp_reset();

  Gen3DisplayParty dpA;
  memset(&dpA, 0, sizeof(dpA));
  dp_add(&dpA, 257, "BLAZE");      /* chosen   */
  dp_add(&dpA, 113, "CHANSEY");    /* omitted  */
  dp_add(&dpA, 334, "ALT");        /* chosen   */
  bool chkA[6] = { true, false, true, false, false, false };
  tp_update(0, "ASH", 12345, 54321, &dpA, chkA);

  /* same trainer + id but a DIFFERENT game must be a distinct entry */
  Gen3DisplayParty dpB;
  memset(&dpB, 0, sizeof(dpB));
  dp_add(&dpB, 6, "ZARD");
  dp_add(&dpB, 149, "DRAG");
  bool chkB[6] = { false, true, false, false, false, false };
  tp_update(1, "ASH", 12345, 54321, &dpB, chkB);

  /* round-trip through JSON */
  static char buf[4096];
  int len = tp_serialize(buf, sizeof buf);
  assert(len > 0 && len < (int)sizeof buf);
  assert(buf[len - 1] == '\n');
  assert(tp_parse(buf, len) == 2);

  const TpTeam* tA = tp_find(0, "ASH", 12345);
  assert(tA && tA->n == 3);
  bool out[6] = { true, true, true, true, true, true };
  tp_apply(tA, &dpA, out);
  assert(out[0] == true && out[1] == false && out[2] == true);

  const TpTeam* tB = tp_find(1, "ASH", 12345);
  assert(tB && tB->n == 2);
  bool outB[6];
  tp_apply(tB, &dpB, outB);
  assert(outB[0] == false && outB[1] == true);

  /* unknown -> NULL; apply(NULL) keeps everything by default */
  assert(tp_find(2, "ASH", 12345) == NULL);
  bool outN[6];
  tp_apply(NULL, &dpA, outN);
  assert(outN[0] && outN[1] && outN[2]);

  /* selection follows the mon (species+nick), not the slot, after a reorder */
  Gen3DisplayParty rp;
  memset(&rp, 0, sizeof(rp));
  dp_add(&rp, 334, "ALT");        /* was chosen  */
  dp_add(&rp, 257, "BLAZE");      /* was chosen  */
  dp_add(&rp, 113, "CHANSEY");    /* was omitted */
  bool outR[6];
  tp_apply(tA, &rp, outR);
  assert(outR[0] == true && outR[1] == true && outR[2] == false);

  /* two identical species+nick map one-to-one (no double match) */
  tp_reset();
  Gen3DisplayParty dup;
  memset(&dup, 0, sizeof(dup));
  dp_add(&dup, 129, "MAGIKARP");
  dp_add(&dup, 129, "MAGIKARP");
  bool cd[6] = { true, false, false, false, false, false };
  tp_update(0, "GARY", 111, 222, &dup, cd);
  bool od[6];
  tp_apply(tp_find(0, "GARY", 111), &dup, od);
  assert(od[0] == true && od[1] == false);

  /* FIFO eviction once the store is full */
  tp_reset();
  Gen3DisplayParty one;
  memset(&one, 0, sizeof(one));
  dp_add(&one, 1, "A");
  bool c1[6] = { true, false, false, false, false, false };
  for (int i = 0; i < TP_MAX_TEAMS + 3; i++)
    tp_update(0, "X", (uint16_t)i, 0, &one, c1);
  assert(tp_find(0, "X", 2) == NULL);                            /* evicted   */
  assert(tp_find(0, "X", 3) != NULL);                            /* survived  */
  assert(tp_find(0, "X", (uint16_t)(TP_MAX_TEAMS + 2)) != NULL); /* newest    */

  /* a malformed blob must not crash and yields no teams */
  assert(tp_parse("{ this is not valid json", 24) == 0);
  assert(tp_parse("", 0) == 0);

  /* ---- PID-based chosen set (party + PC), survives moves ---------------- */
  tp_reset();
  TpMon team[3];
  /* PID 0xC0FFEE11 is > LONG_MAX (2147483647): exercises the unsigned 32-bit
   * serialize/parse path that plain js_num/put_uint would have mangled. */
  team[0] = (TpMon){ .species = 25,  .pid = 0xC0FFEE11u, .chosen = 1 };  /* a party mon */
  team[1] = (TpMon){ .species = 130, .pid = 0x0000ABCDu, .chosen = 1 };  /* a PC-box mon */
  team[2] = (TpMon){ .species = 6,   .pid = 0x12345678u, .chosen = 1 };
  snprintf(team[0].nick, TP_NICK_LEN, "%s", "PIKA");
  snprintf(team[1].nick, TP_NICK_LEN, "%s", "GYA");
  snprintf(team[2].nick, TP_NICK_LEN, "%s", "ZARD");
  tp_set_team(0, "RED", 7777, 8888, team, 3);

  /* round-trip through JSON so the big PID is exercised end-to-end */
  char pbuf[2048];
  int plen = tp_serialize(pbuf, sizeof pbuf);
  assert(tp_parse(pbuf, plen) == 1);
  const TpTeam* tR = tp_find(0, "RED", 7777);
  assert(tR && tR->n == 3);

  /* matched by PID regardless of where the mon now lives (pid_only true = PC scan) */
  assert(tp_team_has(tR, 0xC0FFEE11u, 25,  "PIKA", true));   /* found by PID */
  assert(tp_team_has(tR, 0x0000ABCDu, 130, "GYA",  true));
  assert(tp_team_has(tR, 0x12345678u, 6,   "ZARD", true));
  /* a different PID (mon moved/replaced) is NOT a member, even if species matches */
  assert(!tp_team_has(tR, 0x99999999u, 25, "PIKA", true));
  /* legacy fallback: a PID-less stored entry matches by species+nick only when
   * pid_only is false (party), never when scanning boxes (pid_only true) */
  tp_reset();
  TpMon legacy = (TpMon){ .species = 1, .pid = 0, .chosen = 1 };
  snprintf(legacy.nick, TP_NICK_LEN, "%s", "BULBA");
  tp_set_team(0, "OAK", 1, 2, &legacy, 1);
  const TpTeam* tL = tp_find(0, "OAK", 1);
  assert(tp_team_has(tL, 0xDEADBEEFu, 1, "BULBA", false));   /* party: species+nick ok */
  assert(!tp_team_has(tL, 0xDEADBEEFu, 1, "BULBA", true));   /* box scan: PID-only, no match */

  printf("TEAM PREFS TESTS PASSED\n");
}

/* Fixture-guarded: only runs if the user's real saves are in tests/fixtures/.
 * Proves the bug + fix on real data (run from the tests/ directory). */
static void test_fixtures(void) {
  static uint8_t buf[G3_SAVE_FILE_SIZE];
  static uint8_t sb1[G3_SAVEBLOCK1_BYTES];
  struct { const char* path; Gen3Version ver; int expect_sp0; } fx[] = {
    {"fixtures/POKEMON_RUBY_AXVE02.sav", G3_VER_RS,      149}, /* Dragonite */
    {"fixtures/POKEMON_EMER_BPEE00.sav", G3_VER_EMERALD, -1},
  };
  int ran = 0;
  for (unsigned k = 0; k < sizeof(fx) / sizeof(fx[0]); k++) {
    FILE* f = fopen(fx[k].path, "rb");
    if (!f) { printf("  (fixture %s absent, skipping)\n", fx[k].path); continue; }
    size_t n = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    if (n < (size_t)G3_SLOT_BYTES) { printf("  (fixture %s too small)\n", fx[k].path); continue; }
    ran++;

    Gen3SaveInfo info;
    assert(gen3_parse(buf, (uint32_t)n, &info));
    assert(info.sb1_ok);
    assert(info.version_guess == fx[k].ver);
    assert(gen3_read_saveblock1(buf, info.slot, sb1) == G3_SAVEBLOCK1_BYTES);
    assert(gen3_detect_game(sb1) == fx[k].ver);   /* secret-base presence id */

    uint32_t off = gen3_secret_base_offset(fx[k].ver);
    SecretBase* b0 = (SecretBase*)(sb1 + off);
    uint16_t before0 = b0->species[0];

    Gen3LiveParty live;
    int kept = gen3_read_live_party(sb1, 0, &live);
    printf("  %s [%s]: live kept=%d, live[0]=species %u lvl %u | stale base[0].species[0]=%u\n",
           fx[k].path, (fx[k].ver == G3_VER_RS) ? "RS" : "Emerald",
           kept, live.mon[0].species, live.mon[0].level, before0);

    sb_set_party_from_live(b0, &live);
    for (int i = 0; i < kept && i < 6; i++) {
      assert(b0->species[i] == live.mon[i].species);
      assert(b0->levels[i]  == live.mon[i].level);
    }
    if (fx[k].expect_sp0 >= 0) {
      assert(live.mon[0].species == (uint16_t)fx[k].expect_sp0); /* live has it */
      assert(before0 != (uint16_t)fx[k].expect_sp0);             /* stale lacked it */
      assert(b0->species[0] == (uint16_t)fx[k].expect_sp0);      /* fix restores it */
      printf("  -> PROVEN: stale base lacked species %d; regen restored it.\n", fx[k].expect_sp0);
    }
  }
  /* FireRed/LeafGreen have no secret bases -> must be EXCLUDED (detected UNKNOWN). */
  {
    FILE* f = fopen("fixtures/POKEMON_FIRE_BPRE01.sav", "rb");
    if (f) {
      size_t n = fread(buf, 1, sizeof(buf), f);
      fclose(f);
      Gen3SaveInfo info;
      if (gen3_parse(buf, (uint32_t)n, &info) && info.sb1_ok &&
          gen3_read_saveblock1(buf, info.slot, sb1) == G3_SAVEBLOCK1_BYTES) {
        assert(gen3_detect_game(sb1) == G3_VER_UNKNOWN);
        printf("  FireRed fixture correctly EXCLUDED (no secret bases).\n");
        ran++;
      }
    }
  }

  if (ran) printf("FIXTURE TESTS PASSED (%d save(s))\n", ran);
  else     printf("(no fixtures present; fixture tests skipped)\n");
}

static void test_trade_loc_eq(void) {
  TradeLoc clean = { TLOC_PARTY, 2, 0, 0 };
  TradeLoc junk  = { TLOC_PARTY, 2, 7, 19 };
  TradeLoc other = { TLOC_PARTY, 3, 0, 0 };
  assert(trade_loc_eq(&clean, &junk));      /* party: box/bslot are don't-care */
  assert(!trade_loc_eq(&clean, &other));
  TradeLoc b1 = { TLOC_BOX, 0, 4, 10 };
  TradeLoc b2 = { TLOC_BOX, 9, 4, 10 };     /* pslot is don't-care for a box loc */
  TradeLoc b3 = { TLOC_BOX, 0, 4, 11 };
  TradeLoc b4 = { TLOC_BOX, 0, 5, 10 };
  assert(trade_loc_eq(&b1, &b2));
  assert(!trade_loc_eq(&b1, &b3));
  assert(!trade_loc_eq(&b1, &b4));
  assert(!trade_loc_eq(&clean, &b1));       /* kinds differ */
  printf("trade_loc_eq ok\n");
}

int main(void) {
  test_trade_loc_eq();
  /* --- struct layout --- */
  assert(sizeof(SecretBase) == 160);

  /* --- per-version secret-base offsets (from the decomps) --- */
  assert(gen3_secret_base_offset(G3_VER_EMERALD) == 0x1A9C);
  assert(gen3_secret_base_offset(G3_VER_RS)      == 0x1A08);
  assert(gen3_secret_base_offset(G3_VER_UNKNOWN) == 0);

  /* --- which SaveBlock1 sections the 3200-byte array touches --- */
  int f, l;
  gen3_sb1_touch_sections(G3_VER_EMERALD, &f, &l); assert(f == 2 && l == 3);
  gen3_sb1_touch_sections(G3_VER_RS,      &f, &l); assert(f == 2 && l == 3);

  /* --- checksum matches pokeemerald CalculateChecksum on hand-computed cases --- */
  /* one word = 1 -> (0>>16)+1 = 1 */
  uint8_t d1[4] = {1, 0, 0, 0};
  assert(gen3_checksum(d1, 4) == 1);
  /* 0xFFFFFFFF + 1 = 0 (mod 2^32); fold -> 0 */
  uint8_t d2[8] = {0xFF, 0xFF, 0xFF, 0xFF, 1, 0, 0, 0};
  assert(gen3_checksum(d2, 8) == 0);
  /* 0x0000FFFF + 0x00010000 = 0x0001FFFF; (u16)(1 + 0x1FFFF) = 0 */
  uint8_t d3[8] = {0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00};
  assert(gen3_checksum(d3, 8) == 0x0000);
  /* four words of 0x100 -> 0x400 */
  uint8_t d4[16] = {0x00, 0x01, 0, 0, 0x00, 0x01, 0, 0,
                    0x00, 0x01, 0, 0, 0x00, 0x01, 0, 0};
  assert(gen3_checksum(d4, 16) == 0x0400);
  /* checksum only covers (size/4)*4 bytes; trailing 3 bytes ignored */
  uint8_t d5[7] = {1, 0, 0, 0, 0xAA, 0xBB, 0xCC};
  assert(gen3_checksum(d5, 7) == 1);

  /* --- charset decode spot checks --- */
  assert(gen3_decode_char(0xFF) == 0);    /* terminator */
  assert(gen3_decode_char(0x00) == ' ');
  assert(gen3_decode_char(0xBB) == 'A');
  assert(gen3_decode_char(0xD4) == 'Z');
  assert(gen3_decode_char(0xD5) == 'a');
  assert(gen3_decode_char(0xEE) == 'z');
  assert(gen3_decode_char(0xA1) == '0');
  assert(gen3_decode_char(0xAA) == '9');

  /* --- end-to-end parse on a synthesized minimal save --- */
  static uint8_t save[G3_SAVE_FILE_SIZE];
  memset(save, 0, sizeof(save));
  /* lay out slot 0 sectors 0..13 in order, valid signatures, counter=5 */
  for (int s = 0; s < G3_SECTORS_PER_SLOT; s++) {
    uint8_t* sec = save + (uint32_t)s * G3_SECTOR_SIZE;
    sec[G3_OFF_ID]     = (uint8_t)s;
    sec[G3_OFF_ID + 1] = 0;
    /* signature 0x08012025 little-endian */
    sec[G3_OFF_SIGNATURE + 0] = 0x25;
    sec[G3_OFF_SIGNATURE + 1] = 0x20;
    sec[G3_OFF_SIGNATURE + 2] = 0x01;
    sec[G3_OFF_SIGNATURE + 3] = 0x08;
    /* counter = 5 */
    sec[G3_OFF_COUNTER] = 5;
  }
  /* trainer name "RED" (R=0xCC? no: A=0xBB so R = 0xBB+17 = 0xCC) in section 0 */
  uint8_t* sb2 = save; /* section id 0 sits at sector 0 here */
  sb2[SB2_OFF_PLAYER_NAME + 0] = 0xBB + ('R' - 'A');
  sb2[SB2_OFF_PLAYER_NAME + 1] = 0xD5 + ('e' - 'a');
  sb2[SB2_OFF_PLAYER_NAME + 2] = 0xD5 + ('d' - 'a');
  sb2[SB2_OFF_PLAYER_NAME + 3] = 0xFF;
  sb2[SB2_OFF_GENDER] = 0;
  sb2[SB2_OFF_TRAINER_ID + 0] = 0x39; /* 12345 = 0x3039 */
  sb2[SB2_OFF_TRAINER_ID + 1] = 0x30;

  Gen3SaveInfo info;
  assert(gen3_parse(save, sizeof(save), &info));
  assert(info.valid);
  assert(info.slot == 0);
  assert(info.slot_valid[0] == true);
  assert(strcmp(info.trainer_name, "Red") == 0);
  assert(info.tid_public == 12345);
  assert(info.sections_found == 14);
  assert(info.sb1_ok == true);

  test_fpwalk();
  test_merge();
  test_party();
  test_mon_edits();
  test_trade_evos();
  test_team_prefs();
  test_fixtures();
  test_trade_apply();
  test_trade_detect_emerald_tail();
  test_trade_preview_and_path();
  test_trade_swap();
  test_trade_box();
  test_trade_multi();
  test_trade_evolve_rename();

  printf("ALL HOST ASSERTS PASSED\n");
  return 0;
}
