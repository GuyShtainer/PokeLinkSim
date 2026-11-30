/* Host test for source/fuse_core.c (+ rom_map.c's rom_identify, tools/crc32.c as oracle).
 * Output convention: one "CASE <name> PASS|FAIL: <why>" line per case, then "CASES p/t",
 * then (real ROMs) "ROMS n/5" as the LAST line. Exit 1 on any FAIL. Env:
 *   PLS_APP=<built PokeLinkSim-artless.gba>  PLS_ROM_DIR=<dir of the user's own ROMs>
 *   PLS_FUSE_REQUIRE=1  a missing app / ROM dir / ROM is a FAIL, never a SKIP.
 * No ROM byte, size, CRC or count is written in this file: the 16 MiB size is the plan's
 * constant FUSE_ROM_BYTES, everything else is computed from the files at run time. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "fuse_core.h"
#include "fused_rom.h"   /* compiled with -DHOST_FUSE_CART: writable record, buffer as cart window */
#include "crc32.h"

static const uint8_t MAGIC[8] = { 'P','L','S','_','F','U','S','E' };
_Static_assert(FUSE_REC_SIZE == FUSE_REC_BYTES, "the two record-size constants must agree");

const uint8_t* g_host_cart;   /* the cart window fused_rom.c reads (HOST_FUSE_CART) */
static int g_pass, g_total, g_fail;

static void report(const char* name, const char* why) {
  g_total++;
  if (why) { g_fail++; printf("CASE %s FAIL: %s\n", name, why); }
  else     { g_pass++; printf("CASE %s PASS\n", name); }
}
static void check(const char* name, bool ok, const char* why) { report(name, ok ? NULL : why); }

static void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t get32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

/* ---- synthetic images ------------------------------------------------------ */
static void stamp(uint8_t* app, uint32_t len, uint32_t rec_off) {
  memset(app + rec_off + 8, 0, 16);
  uint32_t crc = fuse_app_crc(0, 0, app, len, rec_off);
  put32(app + rec_off + 16, len);
  put32(app + rec_off + 20, crc);
}
static uint8_t* mk_app(uint32_t len, uint32_t rec_off, const char* title12) {
  uint8_t* a = malloc(len);
  if (!a) { perror("malloc"); exit(2); }
  for (uint32_t i = 0; i < len; i++) a[i] = (uint8_t)(i * 7u + (i >> 8));
  memcpy(a + 0xA0, title12, 12);
  memcpy(a + rec_off, MAGIC, 8);
  memset(a + rec_off + 8, 0, 16);
  stamp(a, len, rec_off);
  return a;
}
static const char TITLE[12] = { 'P','o','k','e','L','i','n','k','S','i','m', 0 };
static const char TURBO[12] = { 'P','L','S','T','U','R','B','O', 0, 0, 0, 0 };

static void mk_hdr(uint8_t h[0xC0], const char* title, const char* code, uint8_t ver, uint8_t fixed) {
  memset(h, 0, 0xC0);
  memcpy(h + 0xA0, title, 12); memcpy(h + 0xAC, code, 4); h[0xB2] = fixed; h[0xBC] = ver;
}
static void ok_hdr(uint8_t h[0xC0]) { mk_hdr(h, "POKEMON EMER", "BPEE", 0, 0x96); }

static FcStatus plan_of(uint8_t* app, uint32_t len, uint32_t rec_off, const uint8_t hdr[0xC0],
                        uint32_t rom_len, FusePlan* fp) {
  uint32_t crc = (rec_off >= 0xC0u && rec_off <= len) ? fuse_app_crc(0, 0, app, len, rec_off) : 0u;
  return fuse_plan(MAGIC, len, rec_off, app, app + rec_off, crc, hdr, rom_len, fp);
}

static void t_align(void) {
  uint8_t h[0xC0]; FusePlan fp; ok_hdr(h);
  static const uint32_t lens[3] = { 0x8000u, 0x8001u, 0x81FFu };
  static const char* names[3] = { "align_app_mod0", "align_app_mod1", "align_app_mod511" };
  for (int i = 0; i < 3; i++) {
    uint8_t* a = mk_app(lens[i], 0x1C0, TITLE);
    FcStatus s = plan_of(a, lens[i], 0x1C0, h, FUSE_ROM_BYTES, &fp);
    uint32_t want = (lens[i] + 511u) / 512u * 512u;
    check(names[i], s == FC_OK && fp.rom_off == want && fp.rom_off % 512u == 0 &&
          fp.total == want + FUSE_ROM_BYTES + FUSE_TAIL, "plan wrong");
    free(a);
  }
}

static void t_limit(void) {
  uint8_t h[0xC0]; FusePlan fp; ok_hdr(h);
  uint32_t edge = FUSE_LIMIT - FUSE_ROM_BYTES - FUSE_TAIL;       /* the largest rom_off */
  uint8_t* a = mk_app(edge, 0x1C0, TITLE);
  FcStatus s = plan_of(a, edge, 0x1C0, h, FUSE_ROM_BYTES, &fp);
  check("limit_exact_passes", s == FC_OK && fp.total == FUSE_LIMIT, "total == limit must pass");
  free(a);
  a = mk_app(edge + 1u, 0x1C0, TITLE);
  s = plan_of(a, edge + 1u, 0x1C0, h, FUSE_ROM_BYTES, &fp);
  check("limit_plus1_too_big", s == FC_TOO_BIG, "limit + 1 must be FC_TOO_BIG");
  free(a);
  check("tail_is_0x2400", FUSE_TAIL == 0x2400u && FUSE_ALIGN == 512u && FUSE_LIMIT == 0x01400000u, "layout constants");
}

static void t_spans(void) {
  uint8_t h[0xC0]; FusePlan fp; ok_hdr(h);
  uint8_t* a = mk_app(0x9001, 0x1C0, TITLE);
  FcStatus s = plan_of(a, 0x9001, 0x1C0, h, FUSE_ROM_BYTES, &fp);
  uint32_t pos = 0, n, soff, tail_sum = 0, seen = 0; FuseSrc src, last = FS_APP;
  bool order = true, edges = true, offs = true;
  while ((n = fuse_span(&fp, pos, 32768u, &src, &soff)) != 0) {
    FuseSrc s2; uint32_t o2;
    if (src < last) order = false;
    last = src; seen |= 1u << src;
    if (src == FS_TAIL) tail_sum += n;
    if (src == FS_ROM && soff != pos - fp.rom_off) offs = false;
    if (src == FS_APP && soff != pos) offs = false;
    if (pos + n < fp.total && n < 32768u &&
        (fuse_span(&fp, pos + n, 1u, &s2, &o2) != 1u || s2 == src)) edges = false;   /* a short span ends at an edge */
    pos += n;
  }
  check("span_walk_covers_total", s == FC_OK && pos == fp.total, "walk did not end at total");
  check("span_regions_in_order_all_present", order && seen == 0xFu, "region order or coverage wrong");
  check("span_tail_is_exactly_0x2400", tail_sum == FUSE_TAIL, "tail span sum wrong");
  check("span_edges_and_offsets", edges && offs, "a span crossed an edge or src_off wrong");
  check("span_zero_at_total", fuse_span(&fp, fp.total, 10, &src, &soff) == 0, "must be 0 at total");
  free(a);
}

static void t_straddle(void) {
  static const uint32_t chunks[4] = { 1u, 7u, 512u, 32768u };
  static const char* cn[4] = { "crc_and_patch_chunk_1", "crc_and_patch_chunk_7",
                               "crc_and_patch_chunk_512", "crc_and_patch_chunk_32768" };
  uint8_t h[0xC0]; ok_hdr(h);
  for (int ci = 0; ci < 4; ci++) {
    uint32_t c = chunks[ci];
    uint32_t rec = (c == 1u) ? 0x1C0u : (c == 7u ? 0x1C0u : (c == 512u ? 0x1FCu : 0x7FFCu));
    uint32_t len = 0x9000u; FusePlan fp;
    uint8_t* a = mk_app(len, rec, TITLE);
    uint32_t whole = fuse_app_crc(0, 0, a, len, rec), part = 0;
    for (uint32_t p = 0; p < len; p += c) part = fuse_app_crc(part, p, a + p, (len - p < c) ? len - p : c, rec);
    FcStatus s = plan_of(a, len, rec, h, FUSE_ROM_BYTES, &fp);
    uint8_t* w = malloc(len); uint8_t* q = malloc(len);
    memcpy(w, a, len); memcpy(q, a, len);
    fuse_patch(&fp, 0, w, len);
    for (uint32_t p = 0; p < len; p += c) fuse_patch(&fp, p, q + p, (len - p < c) ? len - p : c);
    bool pat = memcmp(w, q, len) == 0 && get32(w + rec + 8) == fp.rom_off && get32(w + rec + 12) == fp.rom_len
               && get32(w + rec + 16) == len && memcmp(w, a, rec + 8) == 0 && memcmp(w + rec + 16, a + rec + 16, len - rec - 16) == 0;
    check(cn[ci], s == FC_OK && whole == part && pat, "chunked crc/patch differs from whole");
    free(a); free(w); free(q);
  }
}

static void t_refusals(void) {
  uint8_t h[0xC0]; FusePlan fp; ok_hdr(h);
  uint32_t len = 0x8200, rec = 0x1C0;
  uint8_t* a = mk_app(len, rec, TITLE);
  FcStatus s;
  put32(a + rec + 8, 0x40000u);                                   /* already fused */
  s = plan_of(a, len, rec, h, FUSE_ROM_BYTES, &fp);
  check("already_fused", s == FC_ALREADY_FUSED, "want FC_ALREADY_FUSED");
  put32(a + rec + 8, 0); put32(a + rec + 12, 5);
  s = plan_of(a, len, rec, h, FUSE_ROM_BYTES, &fp);
  check("already_fused_size_only", s == FC_ALREADY_FUSED, "size alone must also refuse");
  put32(a + rec + 12, 0);
  free(a);

  a = mk_app(len, rec, TURBO);
  check("turbo_title_refused", plan_of(a, len, rec, h, FUSE_ROM_BYTES, &fp) == FC_BAD_APP, "PLSTURBO must be BAD_APP");
  free(a);

  a = mk_app(len, rec, TITLE);
  a[rec] = 'X';
  check("magic_missing", plan_of(a, len, rec, h, FUSE_ROM_BYTES, &fp) == FC_BAD_APP, "magic missing must be BAD_APP");
  free(a);

  a = mk_app(len, rec, TITLE);
  s = plan_of(a, len, rec + 2u, h, FUSE_ROM_BYTES, &fp);
  check("rec_off_misaligned", s == FC_BAD_APP, "misaligned rec_off must be BAD_APP");
  check("rec_off_inside_header", plan_of(a, len, 0xB8u, h, FUSE_ROM_BYTES, &fp) == FC_BAD_APP, "rec_off < 0xC0");
  check("rec_off_past_end", plan_of(a, len, len - 8u, h, FUSE_ROM_BYTES, &fp) == FC_BAD_APP, "record must fit");

  put32(a + rec + 16, 0); put32(a + rec + 20, 0);                 /* unstamped */
  check("unstamped", plan_of(a, len, rec, h, FUSE_ROM_BYTES, &fp) == FC_BAD_APP, "unstamped must be BAD_APP");
  stamp(a, len, rec);
  put32(a + rec + 20, get32(a + rec + 20) ^ 1u);
  check("stamp_crc_mismatch", plan_of(a, len, rec, h, FUSE_ROM_BYTES, &fp) == FC_BAD_APP, "CRC mismatch must be BAD_APP");
  stamp(a, len, rec);
  a[0x1000] ^= 0x40;                                              /* a byte changed after stamping */
  check("patched_app", plan_of(a, len, rec, h, FUSE_ROM_BYTES, &fp) == FC_BAD_APP, "a changed byte must be BAD_APP");
  a[0x1000] ^= 0x40;
  stamp(a, len, rec);
  put32(a + rec + 16, len + 4u);
  check("stamp_len_mismatch", plan_of(a, len, rec, h, FUSE_ROM_BYTES, &fp) == FC_BAD_APP, "stamped length mismatch");
  free(a);
}

static void t_idents(void) {
  uint8_t h[0xC0]; FusePlan fp;
  uint8_t* a = mk_app(0x8200, 0x1C0, TITLE);
  ok_hdr(h);
  check("rom_retail_ok", plan_of(a, 0x8200, 0x1C0, h, FUSE_ROM_BYTES, &fp) == FC_OK, "retail header must plan OK");
  mk_hdr(h, "POKEMON EMER", "BPEE", 0, 0x00);
  check("rom_not_gba", plan_of(a, 0x8200, 0x1C0, h, FUSE_ROM_BYTES, &fp) == FC_NOT_RETAIL, "0xB2 != 0x96");
  mk_hdr(h, "POKEMON HACK", "BPEE", 0, 0x96);
  check("rom_hack_title", plan_of(a, 0x8200, 0x1C0, h, FUSE_ROM_BYTES, &fp) == FC_NOT_RETAIL, "retitled ROM");
  mk_hdr(h, "POKEMON EMER", "BPEE", 9, 0x96);
  check("rom_unpinned_version", plan_of(a, 0x8200, 0x1C0, h, FUSE_ROM_BYTES, &fp) == FC_NOT_RETAIL, "unpinned version");
  mk_hdr(h, "SOMETHING ELS", "ZZZZ", 0, 0x96);
  check("rom_not_pokemon", plan_of(a, 0x8200, 0x1C0, h, FUSE_ROM_BYTES, &fp) == FC_NOT_RETAIL, "non-Pokemon ROM");
  ok_hdr(h);
  check("rom_15mib_wrong_size", plan_of(a, 0x8200, 0x1C0, h, 15u * 1024u * 1024u, &fp) == FC_WRONG_SIZE, "15 MiB");
  mk_hdr(h, "SOMETHING ELS", "ZZZZ", 0, 0x00);
  check("rom_size_checked_before_ident", plan_of(a, 0x8200, 0x1C0, h, FUSE_ROM_BYTES - 1u, &fp) == FC_WRONG_SIZE,
        "size must be judged before the header");
  free(a);
}

static void t_scan(void) {
  uint8_t buf[64]; FuseScan s; bool found;
  memset(buf, 0xAB, sizeof buf);
  memset(&s, 0, sizeof s);
  check("scan_absent", !fuse_scan(&s, MAGIC, buf, sizeof buf), "false positive");
  memcpy(buf, MAGIC, 8);
  memset(&s, 0, sizeof s);
  check("scan_at_offset_0", fuse_scan(&s, MAGIC, buf, sizeof buf), "magic at offset 0 missed");
  memset(buf, 0xAB, sizeof buf); memcpy(buf + 56, MAGIC, 8);
  memset(&s, 0, sizeof s);
  check("scan_at_last_byte", fuse_scan(&s, MAGIC, buf, 64), "magic ending at the last byte missed");
  memset(buf, 0xAB, sizeof buf); memcpy(buf + 20, MAGIC, 8);
  bool all = true;
  for (uint32_t cut = 1; cut < 64; cut++) {                      /* every chunk edge, incl. inside the magic */
    memset(&s, 0, sizeof s);
    found = fuse_scan(&s, MAGIC, buf, cut) || fuse_scan(&s, MAGIC, buf + cut, 64u - cut);
    if (!found) all = false;
  }
  check("scan_straddles_every_chunk_edge", all, "a split magic was missed");
  memset(&s, 0, sizeof s);
  found = false;
  for (uint32_t i = 0; i < 64; i++) found |= fuse_scan(&s, MAGIC, buf + i, 1);
  check("scan_byte_at_a_time", found, "one-byte feeding missed the magic");
  memset(buf, 0xAB, sizeof buf);
  memcpy(buf + 4, "PLS_FUS", 7); memcpy(buf + 11, MAGIC, 8);    /* a false start right before it */
  memset(&s, 0, sizeof s);
  check("scan_after_false_start", fuse_scan(&s, MAGIC, buf, 64), "false start hid the magic");
  memset(buf, 0xAB, sizeof buf); memcpy(buf + 4, MAGIC, 7);
  memset(&s, 0, sizeof s);
  check("scan_seven_of_eight", !fuse_scan(&s, MAGIC, buf, 64), "7 of 8 bytes must not match");
}

static void t_crc(void) {
  uint8_t* big = malloc(1u << 20);
  if (!big) { perror("malloc"); exit(2); }
  for (uint32_t i = 0; i < (1u << 20); i++) big[i] = (uint8_t)(i * 31u + (i >> 9));
  uint8_t one = 0x5A;
  check("crc32_empty", fuse_crc32(0, big, 0) == crc32_update(0, big, 0), "0 B");
  check("crc32_one_byte", fuse_crc32(0, &one, 1) == crc32_update(0, &one, 1), "1 B");
  check("crc32_1mib", fuse_crc32(0, big, 1u << 20) == crc32_update(0, big, 1u << 20), "1 MiB");
  check("crc32_check_vector", fuse_crc32(0, (const uint8_t*)"123456789", 9) == 0xCBF43926u, "check vector");
  uint32_t c = fuse_crc32(0, big, 1000); c = fuse_crc32(c, big + 1000, (1u << 20) - 1000);
  check("crc32_streaming", c == crc32_update(0, big, 1u << 20), "streamed != whole");
  free(big);
}

/* ---- the real built app (PLS_APP) ------------------------------------------ */
static uint8_t* slurp(const char* path, uint32_t* len) {
  FILE* f = fopen(path, "rb");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
  uint8_t* b = n > 0 ? malloc((size_t)n) : NULL;
  if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
  fclose(f);
  if (b) *len = (uint32_t)n;
  return b;
}
static bool find_magic(const uint8_t* a, uint32_t len, uint32_t* off) {
  int hits = 0;
  for (uint32_t i = 0; i + 8 <= len; i++)
    if (memcmp(a + i, MAGIC, 8) == 0) { hits++; *off = i; }
  return hits == 1;
}
static bool patch_literal(uint8_t* a, uint32_t from, uint32_t to_end, uint32_t lit, uint32_t repl) {
  for (uint32_t i = from; i + 4 <= to_end; i += 4)
    if (get32(a + i) == lit) { put32(a + i, repl); return true; }
  return false;
}
static void t_real_app(const char* path, bool require) {
  uint32_t len = 0, rec = 0; uint8_t h[0xC0]; FusePlan fp;
  uint8_t* a = path ? slurp(path, &len) : NULL;
  if (!a) {
    if (require) { report("real_app_loaded", "PLS_APP missing or unreadable"); return; }
    printf("SKIP real-app cases (PLS_APP unset)\n"); return;
  }
  ok_hdr(h);
  if (!find_magic(a, len, &rec)) { report("real_app_one_record", "record not found exactly once"); free(a); return; }
  report("real_app_one_record", NULL);
  check("real_app_stamped_plans_ok", plan_of(a, len, rec, h, FUSE_ROM_BYTES, &fp) == FC_OK, "built app must be stamped and plan OK");
  uint8_t* b = malloc(len);
  static const char* nm[4] = { "real_app_word0_patched", "real_app_iwram_literal_patched",
                               "real_app_sp_usr_patched", "real_app_all_three_patched" };
  for (int k = 0; k < 4; k++) {
    memcpy(b, a, len);
    bool did = true;
    if (k == 0 || k == 3) put32(b, 0xEA000000u | ((len + 0x10u - 8u) / 4u));
    if (k == 1 || k == 3) did &= patch_literal(b, 0, len, 0x03FFFFFCu, 0x03007FF4u);
    if (k == 2 || k == 3) did &= patch_literal(b, 0, len < 0x200u ? len : 0x200u, 0x03007F00u, 0x03007E80u);
    if (!did) { report(nm[k], "literal to patch not found in the built app"); continue; }
    check(nm[k], plan_of(b, len, rec, h, FUSE_ROM_BYTES, &fp) == FC_BAD_APP, "patched app must be BAD_APP");
  }
  free(b); free(a);
}

/* ---- the user's five ROM headers ------------------------------------------- */

/* ---- fused_rom.c: present / read over a stub cart window --------------------- */
static void set_rec(uint32_t off, uint32_t sz, uint32_t app) {
  g_pls_fuse.offset = off; g_pls_fuse.size = sz; g_pls_fuse.app_len = app;
}
static bool present_with(uint32_t off, uint32_t sz, uint32_t app) { set_rec(off, sz, app); return fused_rom_present(NULL); }

static void t_fused(void) {
  uint32_t edge = FUSE_LIMIT - FUSE_ROM_BYTES - FUSE_TAIL;       /* the largest legal offset */
  uint32_t sz = 0xFFFFu;
  check("fused_unfused_absent", !present_with(0, 0, 0), "zero record must be absent");
  check("fused_valid_present", present_with(0x8200u, FUSE_ROM_BYTES, 0x8000u), "valid record rejected");
  set_rec(0x8200u, FUSE_ROM_BYTES, 0x8000u);
  check("fused_size_out", fused_rom_present(&sz) && sz == FUSE_ROM_BYTES, "size_out not filled");
  check("fused_app_len_zero", !present_with(0x8200u, FUSE_ROM_BYTES, 0u), "app_len 0 must be absent");
  check("fused_offset_zero", !present_with(0u, FUSE_ROM_BYTES, 0x8000u), "offset 0 must be absent");
  check("fused_size_zero", !present_with(0x8200u, 0u, 0x8000u), "size 0 must be absent");
  check("fused_offset_below_app", !present_with(0x7E00u, FUSE_ROM_BYTES, 0x8000u), "offset < app_len");
  check("fused_offset_misaligned", !present_with(0x8201u, FUSE_ROM_BYTES, 0x8000u), "misaligned offset");
  check("fused_size_not_16mib", !present_with(0x8200u, FUSE_ROM_BYTES - 1u, 0x8000u), "size != 16 MiB");
  check("fused_edge_present", present_with(edge, FUSE_ROM_BYTES, 0x8000u), "largest legal offset rejected");
  check("fused_edge_plus_align_absent", !present_with(edge + FUSE_ALIGN, FUSE_ROM_BYTES, 0x8000u), "tail would pass the limit");
  check("fused_offset_huge_absent", !present_with(0xFFFFFE00u, FUSE_ROM_BYTES, 0x8000u), "offset overflow");

  uint32_t off = 0x8200u;
  uint8_t* win = calloc(1, (size_t)off + FUSE_ROM_BYTES + FUSE_TAIL);
  if (!win) { perror("calloc"); exit(2); }
  win[off] = 0xA5; win[off + 1] = 0x5A; win[off + FUSE_ROM_BYTES - 1u] = 0xC3; win[off - 1u] = 0x77;
  g_host_cart = win;
  set_rec(off, FUSE_ROM_BYTES, 0x8000u);
  uint8_t b[4] = { 0x11, 0x11, 0x11, 0x11 };
  check("fused_read_first", fused_rom_read(NULL, 0, b, 2) && b[0] == 0xA5 && b[1] == 0x5A && b[2] == 0x11, "first bytes wrong");
  check("fused_read_last", fused_rom_read(NULL, FUSE_ROM_BYTES - 1u, b, 1) && b[0] == 0xC3, "last byte wrong");
  check("fused_read_zero_len_at_end", fused_rom_read(NULL, FUSE_ROM_BYTES, b, 0), "len 0 at size must succeed");
  check("fused_read_past_end", !fused_rom_read(NULL, FUSE_ROM_BYTES - 1u, b, 2), "len past the end must fail");
  check("fused_read_off_past_size", !fused_rom_read(NULL, FUSE_ROM_BYTES + 1u, b, 0), "off > size must fail");
  check("fused_read_len_huge", !fused_rom_read(NULL, 4u, b, 0xFFFFFFFFu), "huge len must fail");
  check("fused_read_null_dst", !fused_rom_read(NULL, 0, NULL, 1), "NULL dst must fail");
  set_rec(0, 0, 0);
  check("fused_read_unfused", !fused_rom_read(NULL, 0, b, 1), "unfused read must fail");
  g_host_cart = NULL;
  free(win);
}

static int t_roms(const char* dir, bool require) {
  static const char* const names[5] = { "Emerald", "Ruby", "Sapphire", "FireRed", "LeafGreen" };
  int good = 0;
  uint8_t* app = mk_app(0x8200, 0x1C0, TITLE);
  for (int i = 0; i < 5; i++) {
    char path[1024], cn[64]; uint8_t h[0xC0]; FusePlan fp; long sz = -1; bool ok = false;
    snprintf(cn, sizeof cn, "rom_header_%s", names[i]);
    if (dir) {
      snprintf(path, sizeof path, "%s/%s.gba", dir, names[i]);
      FILE* f = fopen(path, "rb");
      if (f && fread(h, 1, 0xC0, f) == 0xC0 && fseek(f, 0, SEEK_END) == 0) { sz = ftell(f); ok = true; }
      if (f) fclose(f);
    }
    if (!ok) {
      if (require) report(cn, "ROM missing or unreadable"); else printf("SKIP %s\n", cn);
      continue;
    }
    FcStatus s = plan_of(app, 0x8200, 0x1C0, h, (uint32_t)sz, &fp);
    if (s == FC_OK && fp.total == fp.rom_off + FUSE_ROM_BYTES + FUSE_TAIL) { good++; report(cn, NULL); }
    else report(cn, "retail header did not plan OK");
  }
  free(app);
  return good;
}

int main(void) {
  const char* app = getenv("PLS_APP");
  const char* dir = getenv("PLS_ROM_DIR");
  const char* rq = getenv("PLS_FUSE_REQUIRE");
  bool require = rq && rq[0] == '1';
  t_align(); t_limit(); t_spans(); t_straddle(); t_refusals(); t_idents(); t_scan(); t_crc(); t_fused();
  t_real_app(app, require);
  int n = t_roms(dir, require);
  printf("CASES %d/%d\n", g_pass, g_total);
  printf("ROMS %d/5\n", n);
  if (g_fail) return 1;
  if (require && n != 5) return 1;
  return 0;
}
