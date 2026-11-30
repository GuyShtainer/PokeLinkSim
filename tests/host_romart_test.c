/* Host (PC) test for the pure-C ROM readers: rom_map, rom_lz77, rom_mon, rom_wallpaper,
 * rom_hand. The four PokeDNA tests host_{rommap,rommon,romwallpaper,romhand}_test.c @ce6b63d4
 * are merged here (static names prefixed map_/mon_/wp_/hand_, their main()s turned into
 * functions, hard-coded private ROM paths replaced by $PLS_ROM_DIR), plus synthetic tests that
 * ALWAYS run (no ROM needed): LZ10 decode and fail-closed opens on garbage images.
 *
 * ROMs are the user's own dumps, read-only, never copied or committed; a missing ROM SKIPs.
 *
 *   cd tests && cc -O1 -I../source host_romart_test.c ../source/rom_map.c ../source/rom_lz77.c \
 *     ../source/rom_mon.c ../source/rom_wallpaper.c ../source/rom_hand.c -o host_romart && \
 *     PLS_ROM_DIR=<gba-toolkit>/roms ./host_romart
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include "rom_map.h"
#include "rom_lz77.h"
#include "rom_mon.h"
#include "rom_wallpaper.h"
#include "rom_hand.h"

static int g_total_fail = 0;


/* ======================= ported from host_rommap_test.c ======================= */

static int map_g_fail = 0;
#define map_CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", msg); map_g_fail++; } } while (0)

/* ---- the read callback: plain fread, the host analogue of FatFs ------------ */
static bool map_file_read(void* ctx, uint32_t off, void* dst, uint32_t len) {
  FILE* f = (FILE*)ctx;
  if (fseek(f, (long)off, SEEK_SET) != 0) return false;
  return fread(dst, 1, len, f) == len;
}

static uint32_t map_file_size(FILE* f) {
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  return (uint32_t)(n < 0 ? 0 : n);
}

/* Walk every map in the ROM, checking structural integrity. Returns maps walked. */
static int map_walk_all(RomCtx* c, int* npc_total, int* conn_total, int* biggest, int* oob) {
  int maps = 0;
  *npc_total = *conn_total = *biggest = *oob = 0;
  for (int g = 0; g < c->group_count; g++) {
    int n = rom_maps_in_group(c, g);
    map_CHECK(n > 0, "every group has at least one map");
    for (int m = 0; m < n; m++) {
      RomMapHeader h;
      if (!rom_map_header(c, g, m, &h)) { printf("FAIL: header %d.%d\n", g, m); map_g_fail++; continue; }
      RomLayout l;
      if (!rom_layout(c, h.layout, &l)) { printf("FAIL: layout %d.%d\n", g, m); map_g_fail++; continue; }

      map_CHECK(l.width > 0 && l.height > 0, "layout has positive dimensions");
      map_CHECK(l.width < 1000 && l.height < 1000, "layout dimensions are sane");
      /* The game's own sBackupMapData is 10,240 u16 — no retail map exceeds it. */
      map_CHECK((uint32_t)l.width * (uint32_t)l.height <= 10240u, "map fits the game's map buffer");
      map_CHECK(rom_ptr_ok(c, l.blocks), "blockdata pointer is inside the ROM");
      map_CHECK(rom_ptr_ok(c, l.tileset_primary), "primary tileset pointer is inside the ROM");

      RomTileset ts;
      map_CHECK(rom_tileset(c, l.tileset_primary, &ts), "primary tileset reads");
      map_CHECK(rom_ptr_ok(c, ts.metatiles), "primary metatiles pointer valid");
      /* The FRLG swap lands here: with the wrong field order this is 0/garbage. */
      map_CHECK(rom_ptr_ok(c, ts.attributes), "primary metatile-attributes pointer valid");
      map_CHECK(ts.secondary == 0, "primary tileset is flagged primary");
      if (l.tileset_secondary) {
        RomTileset ts2;
        if (rom_tileset(c, l.tileset_secondary, &ts2)) {
          map_CHECK(rom_ptr_ok(c, ts2.metatiles), "secondary metatiles pointer valid");
          map_CHECK(rom_ptr_ok(c, ts2.attributes), "secondary attributes pointer valid");
        }
      }

      /* first and last blockdata cells must read, and the metatile id must resolve */
      uint16_t cell;
      uint32_t cells = (uint32_t)l.width * (uint32_t)l.height;
      map_CHECK(rom_blocks(c, &l, 0, &cell, 1), "first blockdata cell reads");
      map_CHECK(rom_blocks(c, &l, cells - 1, &cell, 1), "last blockdata cell reads");
      map_CHECK(!rom_blocks(c, &l, cells, &cell, 1), "reading past the blockdata is refused");
      uint16_t mt[8];
      map_CHECK(rom_metatile(c, &l, ROM_CELL_METATILE(cell), mt), "metatile resolves");
      RomMetatileAttr attr;
      map_CHECK(rom_metatile_attr(c, &l, ROM_CELL_METATILE(cell), &attr), "metatile attribute resolves");
      /* Layer type lives in DIFFERENT bits per game (RSE 12-15, FRLG 29-30); a
       * normalised reader must never report an out-of-range type. */
      map_CHECK(attr.layer_type <= ROM_LAYER_SPLIT, "layer type normalised into range");

      RomMapEvents ev;
      if (rom_map_events(c, h.events, &ev)) {
        *npc_total += ev.object_count;
        for (int i = 0; i < ev.object_count; i++) {
          RomObjectEvent oe;
          map_CHECK(rom_object_event(c, &ev, i, &oe), "object event reads");
          /* NOTE: an object event is NOT guaranteed to lie inside its own map.
           * MapEvents tables are SHARED between maps in retail data (11 Emerald maps
           * reuse another map's table), and group 25's 1x1 placeholder maps
           * (secret-base / link rooms) share one table whose NPC sits at (6,4).
           * So the renderer MUST cull object events against the map bounds rather
           * than assume they are in range. All we can assert is that the decoded
           * coordinates are sane s16 map coordinates, not garbage from a misparse. */
          map_CHECK(oe.x > -1000 && oe.x < 1000, "object x is a sane map coordinate");
          map_CHECK(oe.y > -1000 && oe.y < 1000, "object y is a sane map coordinate");
          if (oe.x < 0 || oe.x >= l.width || oe.y < 0 || oe.y >= l.height) (*oob)++;
        }
        for (int i = 0; i < ev.warp_count; i++) {
          RomWarp w;
          map_CHECK(rom_warp(c, &ev, i, &w), "warp reads");
          map_CHECK(w.dest_group < c->group_count || w.dest_group == 0x7F,
                "warp destination group exists");
        }
      }

      int nc = rom_connection_count(c, h.connections);
      *conn_total += nc;
      for (int i = 0; i < nc; i++) {
        RomConnection cn;
        map_CHECK(rom_connection(c, h.connections, i, &cn), "connection reads");
        map_CHECK(cn.group < c->group_count, "connection target group exists");
        map_CHECK(cn.num < rom_maps_in_group(c, cn.group), "connection target map exists");
      }

      if ((int)cells > *biggest) *biggest = (int)cells;
      maps++;
    }
  }
  return maps;
}

static void map_test_rom(const char* path, RomKind expect, int expect_groups,
                     int expect_maps, int expect_group0) {
  FILE* f = fopen(path, "rb");
  if (!f) { printf("(skip: %s not found)\n", path); return; }
  RomCtx c;
  uint32_t sz = map_file_size(f);
  bool ok = rom_open(&c, map_file_read, f, sz);
  if (!ok) {
    printf("FAIL: rom_open rejected %s (size=%u)\n", path, sz);
    map_g_fail++; fclose(f); return;
  }
  printf("\n%s\n  title=\"%s\" code=%s rev=%u -> %s\n",
         path, c.title, c.code, c.version, rom_kind_name(c.kind));
  map_CHECK(c.kind == expect, "identified as the expected game");
  map_CHECK(c.group_count == expect_groups, "group count matches the known build");

  int npcs = 0, conns = 0, biggest = 0, oob = 0;
  int maps = map_walk_all(&c, &npcs, &conns, &biggest, &oob);
  printf("  groups=%u maps=%d (declared %u)  group0=%u  objects=%d (%d outside their map) connections=%d biggest=%d cells\n",
         c.group_count, maps, c.total_maps, c.group_size[0], npcs, oob, conns, biggest);
  map_CHECK(maps == c.total_maps, "walked exactly the derived map count");
  if (expect_maps > 0)   map_CHECK(maps == expect_maps, "total map count matches the decomp");
  if (expect_group0 > 0) map_CHECK(c.group_size[0] == expect_group0, "group 0 size matches the decomp");
  fclose(f);
}



/* ======================= ported from host_rommon_test.c ======================= */

static int mon_fails = 0, mon_checks = 0;
static void mon_chk(const char* rom, const char* what, int cond) {
  mon_checks++;
  if (!cond) { printf("FAIL [%s] %s\n", rom, what); mon_fails++; }
}

/* The reader can inject a cart-bus/EZ-Flash style GARBLE: reads at `g_off` come back
 * with byte 0 flipped by +0x10, which for an icon-table pointer is a DIFFERENT but
 * still perfectly in-bounds address — exactly the failure ptr_ok cannot see.
 * g_every2 garbles only the first read of each back-to-back pair (a glitch that keeps
 * hitting one pass), so the verify can never agree; without it the mon_garble is spent
 * after `g_left` reads and a retry heals. */
typedef struct {
  FILE* f; int reads;
  uint32_t g_off; int g_left; int g_every2; int g_hits;
} mon_FileCtx;
static bool mon_file_read(void* ctx, uint32_t off, void* dst, uint32_t len) {
  mon_FileCtx* fc = (mon_FileCtx*)ctx;
  fc->reads++;                          /* transaction count: what the SD path pays for */
  if (fseek(fc->f, (long)off, SEEK_SET) != 0) return false;
  if (fread(dst, 1, len, fc->f) != len) return false;
  if (fc->g_left > 0 && off == fc->g_off) {
    int hit = fc->g_hits++;
    if (!fc->g_every2 || (hit % 2) == 0) { fc->g_left--; ((uint8_t*)dst)[0] ^= 0x10; }
  }
  return true;
}
static void mon_garble(mon_FileCtx* fc, uint32_t off, int n, int every2) {
  fc->g_off = off; fc->g_left = n; fc->g_every2 = every2; fc->g_hits = 0;
}
static void mon_garble_off(mon_FileCtx* fc) { fc->g_left = 0; fc->g_every2 = 0; fc->g_hits = 0; }

static int mon_blank(const uint8_t* p, int n) {
  for (int i = 0; i < n; i++) if (p[i]) return 0;
  return 1;
}

static void mon_run_rom(const char* path, const char* name, int expect_header) {
  FILE* f = fopen(path, "rb");
  if (!f) { printf("SKIP %s (no %s)\n", name, path); return; }
  fseek(f, 0, SEEK_END); long sz = ftell(f);
  mon_FileCtx fc = { f, 0, 0, 0, 0, 0 };
  RomCtx rc;
  if (!rom_open(&rc, mon_file_read, &fc, (uint32_t)sz)) {
    mon_chk(name, "rom_open accepts the retail dump", 0);
    fclose(f); return;
  }

  RomMon rm;
  int ok = rom_mon_open(&rm, &rc);
  mon_chk(name, expect_header ? "GF header parses" : "mon_fails CLOSED (no GF header)",
      ok == expect_header);
  if (!ok) { fclose(f); return; }

  /* 2) every table entry reads sanely */
  int bad = 0, blanks = 0;
  uint8_t frame[ROM_MON_ICON_BYTES]; uint8_t pal;
  for (uint16_t ts = 0; ts < 440; ts++) {
    uint16_t sp = ts; uint8_t form = 0;
    if (ts >= 413) { sp = 201; form = (uint8_t)(ts - 413 + 1); }   /* Unown B.. */
    if (!rom_mon_icon(&rm, sp, form, 0, frame, &pal)) { bad++; continue; }
    if (mon_blank(frame, sizeof frame)) blanks++;
  }
  mon_chk(name, "all 440 icon entries read", bad == 0);
  mon_chk(name, "no icon frame is mon_blank", blanks == 0);
  if (bad || blanks) printf("  [%s] bad=%d blanks=%d\n", name, bad, blanks);

  /* 3) the 2-frame bob is real data (Pikachu, internal 25) */
  uint8_t f0[ROM_MON_ICON_BYTES], f1[ROM_MON_ICON_BYTES];
  mon_chk(name, "Pikachu frame 0 reads", rom_mon_icon(&rm, 25, 0, 0, f0, 0));
  mon_chk(name, "Pikachu frame 1 reads", rom_mon_icon(&rm, 25, 0, 1, f1, 0));
  mon_chk(name, "the two frames differ", memcmp(f0, f1, sizeof f0) != 0);

  /* 4) Egg + Unown letters */
  mon_chk(name, "the Egg icon (412) reads", rom_mon_icon(&rm, 412, 0, 0, frame, &pal));
  uint8_t ua[ROM_MON_ICON_BYTES], ub[ROM_MON_ICON_BYTES];
  mon_chk(name, "Unown A (species 201) reads", rom_mon_icon(&rm, 201, 0, 0, ua, 0));
  mon_chk(name, "Unown B (form 1) reads",      rom_mon_icon(&rm, 201, 1, 0, ub, 0));
  mon_chk(name, "Unown A != Unown B",          memcmp(ua, ub, sizeof ua) != 0);
  mon_chk(name, "out-of-range form rejected",  !rom_mon_icon(&rm, 201, 28, 0, ua, 0));
  mon_chk(name, "out-of-range species rejected", !rom_mon_icon(&rm, 440, 0, 0, ua, 0));

  /* 5) the three shared palettes */
  for (int p = 0; p < ROM_MON_PALS; p++) {
    uint16_t pd[16];
    char what[40]; snprintf(what, sizeof what, "palette %d reads + non-degenerate", p);
    int r = rom_mon_icon_pal(&rm, p, pd);
    int distinct = 0;
    if (r) for (int i = 1; i < 16; i++) if (pd[i] != pd[0]) { distinct = 1; break; }
    mon_chk(name, what, r && distinct);
  }
  mon_chk(name, "palette 3 rejected", !rom_mon_icon_pal(&rm, 3, 0));

  /* 6) the locate/read SPLIT (box_oam streams icons off the SD, and its double-read
   *    verify used to redo both table lookups per pass — six reads per icon). The split
   *    must produce the SAME bytes and the same palette, and it must cost fewer reads. */
  {
    uint8_t wf[ROM_MON_ICON_BYTES], sf[ROM_MON_ICON_BYTES];
    uint8_t wp = 0xFF;
    fc.reads = 0;
    int w_ok = rom_mon_icon(&rm, 25, 0, 0, wf, &wp);   /* Pikachu, the wrapper */
    int w_reads = fc.reads;

    RomMonLoc loc;
    fc.reads = 0;
    int l_ok = rom_mon_locate(&rm, 25, 0, &loc);
    int l_reads = fc.reads;
    fc.reads = 0;
    int r_ok = rom_mon_icon_at(&rm, &loc, 0, sf);
    int r_reads = fc.reads;

    mon_chk(name, "locate + icon_at both succeed", w_ok && l_ok && r_ok);
    mon_chk(name, "split frame == wrapper frame", memcmp(wf, sf, sizeof wf) == 0);
    mon_chk(name, "located palette == wrapper palette", loc.ok && loc.pal == wp);
    mon_chk(name, "locate costs 2 reads, icon_at costs 1", l_reads == 2 && r_reads == 1);
    mon_chk(name, "one verified icon: 2 reads via the split, not 6",
        l_reads + 2 * r_reads == 4 && 2 * w_reads == 6 && w_reads == l_reads + r_reads);

    /* frame 1 off the SAME location: no further lookups */
    uint8_t s1[ROM_MON_ICON_BYTES];
    fc.reads = 0;
    mon_chk(name, "frame 1 from a cached location", rom_mon_icon_at(&rm, &loc, 1, s1) && fc.reads == 1);
    mon_chk(name, "the two cached frames differ", memcmp(sf, s1, sizeof sf) != 0);

    /* fail-closed contract the box_oam memo relies on */
    RomMonLoc bad_loc;
    mon_chk(name, "out-of-range species leaves ok = 0",
        !rom_mon_locate(&rm, 440, 0, &bad_loc) && !bad_loc.ok);
    mon_chk(name, "out-of-range Unown form leaves ok = 0",
        !rom_mon_locate(&rm, 201, 28, &bad_loc) && !bad_loc.ok);
    mon_chk(name, "icon_at rejects a never-located loc", !rom_mon_icon_at(&rm, &bad_loc, 0, sf));
    mon_chk(name, "icon_at rejects frame 2", !rom_mon_icon_at(&rm, &loc, 2, sf));
  }

  /* 7) the VERIFIED locate. Memoising the location makes the frame's double-read verify
   *    BLIND to a garbled lookup — both of its passes then read the same wrong offset,
   *    agree, and paint another species' icon. So the lookup gets its own double read. */
  {
    RomMonLoc good, loc;
    uint32_t p_off = rm.icons + 25 * 4;              /* Pikachu's icon-table pointer */
    mon_garble_off(&fc);
    mon_chk(name, "clean locate for the mon_garble baseline", rom_mon_locate(&rm, 25, 0, &good));

    /* the exposure itself: one garbled pointer read and the PLAIN locate says yes */
    mon_garble(&fc, p_off, 1, 0);
    int blind = rom_mon_locate(&rm, 25, 0, &loc);
    mon_garble_off(&fc);
    mon_chk(name, "a garbled pointer passes the PLAIN locate (the exposure)",
        blind && loc.ok && loc.tiles != good.tiles);

    /* a glitch that keeps hitting the first pass: never agrees -> fail closed + flagged */
    int unstable = -1;
    mon_garble(&fc, p_off, 99, 1);
    int vr = rom_mon_locate_verified(&rm, 25, 0, &loc, 4, &unstable);
    mon_garble_off(&fc);
    mon_chk(name, "verified locate rejects a lookup it cannot agree on",
        !vr && !loc.ok && unstable == 1);

    /* one-shot glitch: the retry heals it and lands on the TRUE location */
    unstable = -1;
    mon_garble(&fc, p_off, 1, 0);
    vr = rom_mon_locate_verified(&rm, 25, 0, &loc, 4, &unstable);
    mon_garble_off(&fc);
    mon_chk(name, "verified locate heals a transient mon_garble",
        vr && loc.ok && loc.tiles == good.tiles && loc.pal == good.pal && unstable == 0);

    /* the palette byte has the same exposure and the same cover */
    unstable = -1;
    mon_garble(&fc, rm.pal_ids + 25, 99, 1);
    vr = rom_mon_locate_verified(&rm, 25, 0, &loc, 4, &unstable);
    mon_garble_off(&fc);
    mon_chk(name, "verified locate covers the palette byte too",
        !vr && !loc.ok && unstable == 1);

    /* cost: two reads per field and NOT a third visit to either table */
    unstable = -1; fc.reads = 0;
    vr = rom_mon_locate_verified(&rm, 25, 0, &loc, 4, &unstable);
    mon_chk(name, "a clean verified locate costs 4 reads (2 per field)",
        vr && fc.reads == 4 && unstable == 0);
    mon_chk(name, "verified == plain on a clean read",
        loc.tiles == good.tiles && loc.pal == good.pal);

    /* a bounds failure must NOT read as unstable, or a corrupt species id in the save
     * would log on every box load */
    unstable = -1;
    mon_chk(name, "a bounds failure is not flagged unstable",
        !rom_mon_locate_verified(&rm, 440, 0, &loc, 4, &unstable) && unstable == 0);
    /* attempts is clamped up: nobody can ask for an unverified "verified" locate */
    unstable = -1; fc.reads = 0;
    mon_chk(name, "attempts < 2 still verifies",
        rom_mon_locate_verified(&rm, 25, 0, &loc, 0, &unstable) && loc.ok && fc.reads == 4);
  }

  printf("  %s: ok (kind=%s rev=%u)\n", name, rom_kind_name(rc.kind), rc.version);
  fclose(f);
}

/* ---- #293: the Ruby/Sapphire PIN path, positive control + mutants ------------- */
typedef struct { const uint8_t* p; uint32_t n; } mon_MemCtx;
static bool mon_mem_read(void* ctx, uint32_t off, void* dst, uint32_t len) {
  mon_MemCtx* m = (mon_MemCtx*)ctx;
  if (off > m->n || len > m->n - off) return false;
  memcpy(dst, m->p + off, len);
  return true;
}
static int mon_rs_open_img(uint8_t* img, uint32_t n) {
  mon_MemCtx mc = { img, n };
  RomCtx rc; RomMon rm;
  memset(&rc, 0, sizeof rc);
  rc.read = mon_mem_read; rc.ctx = &mc; rc.size = n;
  memcpy(rc.code, img + 0xAC, 4); rc.version = img[0xBC];
  rc.kind = (memcmp(rc.code, "AXVE", 4) == 0) ? ROM_RUBY : ROM_SAPPHIRE;
  return rom_mon_open(&rm, &rc);
}
static void mon_run_rs_pins(const char* path, const char* name, uint32_t icons, uint32_t ids, uint32_t pals) {
  FILE* f = fopen(path, "rb");
  if (!f) { printf("SKIP %s pins (no %s)\n", name, path); return; }
  static uint8_t img[0x1000000];
  size_t n = fread(img, 1, sizeof img, f);
  fclose(f);
  if (n != sizeof img) { printf("SKIP %s pins (short read)\n", name); return; }
  mon_chk(name, "pin path: the retail image opens (positive control)", mon_rs_open_img(img, (uint32_t)n) == 1);
  uint32_t io = icons - ROM_BASE, di = ids - ROM_BASE, po = pals - ROM_BASE;
  uint8_t keep;
  keep = img[io + 300 * 4 + 3]; img[io + 300 * 4 + 3] = 0x00;       /* pointer leaves the ROM space */
  mon_chk(name, "pin path: a wild icon pointer -> mon_fails closed", mon_rs_open_img(img, (uint32_t)n) == 0);
  img[io + 300 * 4 + 3] = keep;
  keep = img[di + 439]; img[di + 439] = 3;
  mon_chk(name, "pin path: a palette id >= 3 -> mon_fails closed", mon_rs_open_img(img, (uint32_t)n) == 0);
  img[di + 439] = keep;
  keep = img[po + 8 * 2 + 4]; img[po + 8 * 2 + 4] ^= 1;
  mon_chk(name, "pin path: a broken palette-tag run -> mon_fails closed", mon_rs_open_img(img, (uint32_t)n) == 0);
  img[po + 8 * 2 + 4] = keep;
  keep = img[0xBC]; img[0xBC] = (uint8_t)(keep ^ 1);
  mon_chk(name, "pin path: an unpinned revision byte -> mon_fails closed", mon_rs_open_img(img, (uint32_t)n) == 0);
  img[0xBC] = keep;
  keep = img[po + 8 * 1 + 3]; img[po + 8 * 1 + 3] = 0x00;            /* palette 1 pointer leaves the ROM */
  mon_chk(name, "pin path: a wild palette pointer -> mon_fails closed", mon_rs_open_img(img, (uint32_t)n) == 0);
  img[po + 8 * 1 + 3] = keep;
  uint8_t k4[4]; memcpy(k4, img + io, 4);
  { uint32_t v = ROM_BASE + (uint32_t)n - 512u;                      /* in the image, but < 1,024 B of room */
    img[io] = (uint8_t)v; img[io + 1] = (uint8_t)(v >> 8); img[io + 2] = (uint8_t)(v >> 16); img[io + 3] = (uint8_t)(v >> 24); }
  mon_chk(name, "pin path: an icon pointer without room for both frames -> mon_fails closed", mon_rs_open_img(img, (uint32_t)n) == 0);
  memcpy(img + io, k4, 4);
  mon_chk(name, "pin path: restored image opens again", mon_rs_open_img(img, (uint32_t)n) == 1);
}



/* ======================= ported from host_romwallpaper_test.c ======================= */

static int wp_fails = 0, wp_checks = 0;
static void wp_chk(const char* rom, const char* what, int cond) {
  wp_checks++;
  if (!cond) { printf("FAIL [%s] %s\n", rom, what); wp_fails++; }
}

typedef struct { FILE* f; long calls; long poff; uint8_t pval; } wp_FileCtx;   /* poff < 0: no patch */
static bool wp_file_read(void* ctx, uint32_t off, void* dst, uint32_t len) {
  wp_FileCtx* fc = (wp_FileCtx*)ctx;
  fc->calls++;
  if (fseek(fc->f, (long)off, SEEK_SET) != 0) return false;
  if (fread(dst, 1, len, fc->f) != len) return false;
  if (fc->poff >= 0 && (uint32_t)fc->poff >= off && (uint32_t)fc->poff < off + len)
    ((uint8_t*)dst)[(uint32_t)fc->poff - off] = fc->pval;     /* test-only byte mutation */
  return true;
}

/* FNV-1a 32 over the composed 160x144 image's little-endian u16 pixels (bit 15 cleared). */
/* #311: R/S goldens from an INDEPENDENT Python decoder (own LZ10, index 0 = UI_BG 0x1041 (review-zr D2; pal[0][0] is
 * Game Freak's transparency KEY, not a colour), raw bank n -> pal bank n); AXVE rev 2 and AXPE rev 1 carry identical wallpaper data. */
static const uint32_t wp_k_rs_golden[ROM_WP_COUNT] = {
  0x166F6459u, 0x999A8CCEu, 0xB8623E7Au, 0x075F13C1u, 0xF76FAD2Eu, 0x67FD2402u, 0x7DD610B2u, 0xAF093EF0u,
  0xDDD32853u, 0x14A4FFFAu, 0x72451F34u, 0x7F3D96AEu, 0x9DE8F2D4u, 0xE521C55Bu, 0x8C81CFB4u, 0x7F126531u,
};
static const uint32_t wp_k_em_golden[ROM_WP_COUNT] = {
  0xFF8FA8AEu, 0xD6199C60u, 0x190381CBu, 0x2C8EEFADu, 0xE6539EF7u, 0x5AF9A66Du, 0x70F2EA42u, 0xAAF78964u,
  0xA1E53319u, 0x899EC365u, 0x856CCDC6u, 0xCB92A806u, 0xC561316Du, 0x3A6F7ED0u, 0x922705A5u, 0x0EE18723u,
};

static uint32_t wp_compose_hash(const RomWallpaper* rw, int wp, const uint8_t* tiles, uint32_t tbytes,
                             const uint16_t* map, const uint16_t pal[ROM_WP_PAL_BANKS][16],
                             int* white_band_px) {
  RomWpBase bs;
  uint32_t h = 0x811C9DC5u;
  int white = 0;
  if (!rom_wallpaper_base(rw, wp, tbytes, &bs)) return 0;
  for (int ty = 0; ty < 18; ty++)
    for (int r = 0; r < 8; r++)
      for (int tx = 0; tx < 20; tx++) {
        uint16_t out[64];
        if (!rom_wallpaper_expand_cell(tiles, tbytes, map[ty * 20 + tx], tx, ty, &bs, pal, out))
          return 0;
        for (int c = 0; c < 8; c++) {
          uint16_t v = (uint16_t)(out[r * 8 + c] & 0x7FFFu);
          h ^= (uint8_t)(v & 0xFFu); h *= 0x01000193u;
          h ^= (uint8_t)(v >> 8);    h *= 0x01000193u;
          if (ty < 3 && (tx < 2 || tx > 17) && v == 0x7FFFu) white++;   /* the 12 blank corner cells */
        }
      }
  if (white_band_px) *white_band_px = white;
  return h;
}

/* Open with one ROM byte mutated (poff/pval) and check the verdict. Proves the pin + the
 * R/S open-time verify refuse a wrong revision / a wrong layout. */
static void wp_open_patched(const char* path, const char* name, long poff, uint8_t pval, int expect_open) {
  FILE* f = fopen(path, "rb");
  if (!f) { printf("SKIP %s (no %s)\n", name, path); return; }
  fseek(f, 0, SEEK_END); long sz = ftell(f);
  wp_FileCtx fc = { f, 0, poff, pval };
  RomCtx rc;
  RomWallpaper rw;
  int opened = rom_open(&rc, wp_file_read, &fc, (uint32_t)sz) && rom_wallpaper_open(&rw, &rc);
  wp_chk(name, expect_open ? "opens" : "refused (fail closed)", opened == expect_open);
  fclose(f);
}

static void wp_run_rom(const char* path, const char* name, int expect_open) {
  FILE* f = fopen(path, "rb");
  if (!f) { printf("SKIP %s (no %s)\n", name, path); return; }
  fseek(f, 0, SEEK_END); long sz = ftell(f);
  wp_FileCtx fc = { f, 0, -1, 0 };
  RomCtx rc;
  if (!rom_open(&rc, wp_file_read, &fc, (uint32_t)sz)) {
    wp_chk(name, "rom_open accepts the retail dump", 0);
    fclose(f); return;
  }

  RomWallpaper rw;
  int ok = rom_wallpaper_open(&rw, &rc);
  wp_chk(name, expect_open ? "wallpaper table pins + self-wp_checks" : "wp_fails CLOSED (unpinned)",
      ok == expect_open);
  if (!ok) { fclose(f); return; }

  static uint8_t tiles_a[ROM_WP_TILES_MAX_BYTES], tiles_b[ROM_WP_TILES_MAX_BYTES];
  static uint16_t map_a[ROM_WP_MAP_ENTRIES], map_b[ROM_WP_MAP_ENTRIES];

  for (int wp = 0; wp < ROM_WP_COUNT; wp++) {
    char tag[48]; snprintf(tag, sizeof tag, "wp %d", wp);

    wp_chk(name, tag, rom_wallpaper_map(&rw, wp, map_a));
    uint32_t tbytes = 0;
    int tok = rom_wallpaper_tiles(&rw, wp, tiles_a, sizeof tiles_a, &tbytes);
    wp_chk(name, tag, tok && tbytes > 0 && (tbytes % 32u) == 0 &&
                   tbytes <= ROM_WP_TILES_MAX_BYTES);

    uint16_t pal[ROM_WP_PAL_BANKS][16];
    wp_chk(name, tag, rom_wallpaper_pal(&rw, wp, pal));

    /* every map entry's tid is inside this wallpaper's own tiles blob, and every
     * one expands without ever reading past tiles_a[0..tbytes) */
    int bad_tid = 0, bad_expand = 0;
    for (int c = 0; c < ROM_WP_MAP_ENTRIES; c++) {
      uint16_t e = map_a[c];
      uint16_t tid = (uint16_t)(e & 0x3FFu);
      int hf = (e >> 10) & 1, vf = (e >> 11) & 1, bank = (e >> 12) & 0xF;
      if (rw.rs && bank >= ROM_WP_PAL_BANKS) { bad_tid++; continue; }   /* R/S bank field in {0,1,2} */
      if ((uint32_t)tid * 32u + 32u > tbytes) { bad_tid++; continue; }
      uint16_t out[64];
      if (!rom_wallpaper_expand_tile(tiles_a, tbytes, tid, hf, vf,
                                     pal[rw.rs ? bank : rom_wallpaper_pal_bank(bank)], out))
        bad_expand++;
    }
    wp_chk(name, tag, bad_tid == 0);
    wp_chk(name, tag, bad_expand == 0);

    /* BACKLOG #294: the composed wallpaper (backdrop + overlay) */
    {
      int white = 0;
      uint32_t h = wp_compose_hash(&rw, wp, tiles_a, tbytes, map_a, pal, &white);
      wp_chk(name, "composes (no refusal)", h != 0);
      if (rc.kind == ROM_EMERALD) {
        char t2[64]; snprintf(t2, sizeof t2, "wp %d composite == compiled wallpapers.c (golden hash)", wp);
        wp_chk(name, t2, h == wp_k_em_golden[wp]);
      } else if (rw.rs) {
        char t2[64]; snprintf(t2, sizeof t2, "wp %d R/S composite == independent oracle (golden hash)", wp);
        wp_chk(name, t2, h == wp_k_rs_golden[wp]);
        /* 3 banks parsed: the R/S palette blob is 96 B, bank 2 is the field/interior bank */
        int any2 = 0; for (int c = 1; c < 16; c++) if (pal[2][c]) any2 = 1;
        wp_chk(name, "R/S pal bank 2 parsed (non-empty)", any2);
        wp_chk(name, "R/S has no backdrop sheet (the map covers the box)",
            rom_wallpaper_base(&rw, wp, tbytes, &(RomWpBase){0}) == 1);
      } else {
        uint16_t tone = pal[ROM_WP_EM_BANKS - 1][1];
        wp_chk(name, "FR/LG flat tone: corner cells not literal white unless the tone is", tone == 0x7FFF || tone == 0 || white == 0);
      }
    }

    /* determinism: a second independent decompress of the SAME wallpaper agrees
     * byte-for-byte -- the property the caller-side verify/retry depends on */
    uint16_t map2[ROM_WP_MAP_ENTRIES];
    wp_chk(name, tag, rom_wallpaper_map(&rw, wp, map2) &&
                   memcmp(map_a, map2, sizeof map_a) == 0);
    uint32_t t2bytes = 0;
    wp_chk(name, tag, rom_wallpaper_tiles(&rw, wp, tiles_b, sizeof tiles_b, &t2bytes) &&
                   t2bytes == tbytes && memcmp(tiles_a, tiles_b, tbytes) == 0);
  }
  (void)map_b;

  {
    RomWpBase bz;
    wp_chk(name, "base: NULL out refused", !rom_wallpaper_base(&rw, 0, 4096, NULL));
    wp_chk(name, "base: wp -1 refused, out zeroed", !rom_wallpaper_base(&rw, -1, 4096, &bz) && bz.cols == 0);
    if (rc.kind == ROM_EMERALD) {
      RomWpBase b0;
      wp_chk(name, "cell_key: base built", rom_wallpaper_base(&rw, 0, 63u * 32u, &b0) && b0.cols == 4 && b0.rows == 2);
      wp_chk(name, "cell_key: phase changes the key (skip cache must not reuse a tile across phases)",
          rom_wallpaper_cell_key(&b0, 0x2037, 0, 0) != rom_wallpaper_cell_key(&b0, 0x2037, 1, 0) &&
          rom_wallpaper_cell_key(&b0, 0x2037, 0, 0) != rom_wallpaper_cell_key(&b0, 0x2037, 0, 1));
      wp_chk(name, "cell_key: same phase, same key; never negative",
          rom_wallpaper_cell_key(&b0, 0x2037, 0, 0) == rom_wallpaper_cell_key(&b0, 0x2037, 4, 2) &&
          rom_wallpaper_cell_key(&b0, 0xFFFF, 3, 1) >= 0);
    }
    if (rc.kind == ROM_EMERALD)
      wp_chk(name, "base: a blob shorter than the sheet refused", !rom_wallpaper_base(&rw, 0, 32u * 7u, &bz));
  }

  /* out-of-range everything is refused, not truncated */
  wp_chk(name, "wp -1 refused", !rom_wallpaper_map(&rw, -1, map_a));
  wp_chk(name, "wp 16 refused", !rom_wallpaper_map(&rw, ROM_WP_COUNT, map_a));
  uint32_t nb = 0;
  wp_chk(name, "small tiles buffer refused, not truncated",
      !rom_wallpaper_tiles(&rw, 0, tiles_a, 4, &nb) && nb == 0);
  {
    uint16_t out[64], pal16[16] = {0};
    wp_chk(name, "tid past the blob refused", !rom_wallpaper_expand_tile(tiles_a, 32, 5, 0, 0,
                                                                      pal16, out));
  }

  fclose(f);
}



/* ======================= ported from host_romhand_test.c ======================= */

static int hand_fails = 0, hand_checks = 0;
static void hand_chk(const char* rom, const char* what, int cond) {
  hand_checks++;
  if (!cond) { printf("FAIL [%s] %s\n", rom, what); hand_fails++; }
}

/* Same hand_garble injector as host_rommon_test.c: reads at `g_off` come back with byte 0
 * flipped by +0x10 -- still perfectly in-bounds, exactly the failure ptr_ok cannot
 * see. g_every2 keeps hitting only the first read of each back-to-back pair (a
 * glitch that never lets the verify agree); without it the hand_garble is spent after
 * `g_left` reads and a retry heals. */
typedef struct {
  FILE* f; int reads;
  uint32_t g_off; int g_left; int g_every2; int g_hits;
} hand_FileCtx;
static bool hand_file_read(void* ctx, uint32_t off, void* dst, uint32_t len) {
  hand_FileCtx* fc = (hand_FileCtx*)ctx;
  fc->reads++;
  if (fseek(fc->f, (long)off, SEEK_SET) != 0) return false;
  if (fread(dst, 1, len, fc->f) != len) return false;
  if (fc->g_left > 0 && off == fc->g_off) {
    int hit = fc->g_hits++;
    if (!fc->g_every2 || (hit % 2) == 0) { fc->g_left--; ((uint8_t*)dst)[0] ^= 0x10; }
  }
  return true;
}
static void hand_garble(hand_FileCtx* fc, uint32_t off, int n, int every2) {
  fc->g_off = off; fc->g_left = n; fc->g_every2 = every2; fc->g_hits = 0;
}
static void hand_garble_off(hand_FileCtx* fc) { fc->g_left = 0; fc->g_every2 = 0; fc->g_hits = 0; }

static int hand_blank(const uint8_t* p, int n) {
  for (int i = 0; i < n; i++) if (p[i]) return 0;
  return 1;
}

/* Emerald's four poses, captured once and compared against every other pinned
 * game's -- the cross-game half of check 3 ("byte-for-byte IDENTICAL across
 * Emerald/FireRed/LeafGreen", rom_hand.h's own provenance claim, not merely
 * self-consistent with a raw re-read of the same file). */
static uint8_t hand_g_emerald_frames[ROM_HAND_FRAMES][ROM_HAND_FRAME_BYTES];
static int hand_g_have_emerald = 0;

static void hand_run_rom(const char* path, const char* name, int expect_pinned) {
  FILE* f = fopen(path, "rb");
  if (!f) { printf("SKIP %s (no %s)\n", name, path); return; }
  fseek(f, 0, SEEK_END); long sz = ftell(f);
  hand_FileCtx fc = { f, 0, 0, 0, 0, 0 };
  RomCtx rc;
  if (!rom_open(&rc, hand_file_read, &fc, (uint32_t)sz)) {
    hand_chk(name, "rom_open accepts the retail dump", 0);
    fclose(f); return;
  }

  RomHand rh;
  int ok = rom_hand_open(&rh, &rc);
  hand_chk(name, expect_pinned ? "pinned revision opens" : "hand_fails CLOSED (unpinned/different glove)",
      ok == expect_pinned);
  if (!ok) { fclose(f); return; }

  /* 2) all four poses read, are non-hand_blank, and pairwise distinct */
  uint8_t frames[ROM_HAND_FRAMES][ROM_HAND_FRAME_BYTES];
  for (uint8_t p = 0; p < ROM_HAND_FRAMES; p++) {
    char what[40]; snprintf(what, sizeof what, "pose %u reads", p);
    hand_chk(name, what, rom_hand_frame(&rh, p, frames[p]));
    snprintf(what, sizeof what, "pose %u is non-hand_blank", p);
    hand_chk(name, what, !hand_blank(frames[p], ROM_HAND_FRAME_BYTES));
  }
  int distinct = 1;
  for (int a = 0; a < ROM_HAND_FRAMES && distinct; a++)
    for (int b = a + 1; b < ROM_HAND_FRAMES; b++)
      if (memcmp(frames[a], frames[b], ROM_HAND_FRAME_BYTES) == 0) { distinct = 0; break; }
  hand_chk(name, "the four poses are pairwise distinct", distinct);

  /* 3) the sheet is byte-identical across games (rom_hand.h's provenance claim) */
  if (!hand_g_have_emerald) {
    for (int p = 0; p < ROM_HAND_FRAMES; p++)
      memcpy(hand_g_emerald_frames[p], frames[p], ROM_HAND_FRAME_BYTES);
    hand_g_have_emerald = 1;
  } else {
    int same = 1;
    for (int p = 0; p < ROM_HAND_FRAMES; p++)
      if (memcmp(hand_g_emerald_frames[p], frames[p], ROM_HAND_FRAME_BYTES) != 0) same = 0;
    hand_chk(name, "sheet is byte-identical to Emerald's (one PNG, three carts)", same);
  }

  /* 4) the palette */
  uint16_t pal[16];
  hand_chk(name, "palette reads", rom_hand_pal(&rh, pal));
  int pal_distinct = 0;
  for (int i = 1; i < 16; i++) if (pal[i] != pal[0]) { pal_distinct = 1; break; }
  hand_chk(name, "palette is non-degenerate", pal_distinct);
  int bit15_clear = 1;
  for (int i = 0; i < 16; i++) if (pal[i] & 0x8000) bit15_clear = 0;
  hand_chk(name, "every palette entry has bit 15 clear", bit15_clear);

  /* 4b) MUST-FIX 1 (2026-08-20 review): the check above never discriminates a wrong
   * palette from a right one -- "non-degenerate" and "bit 15 clear" both pass on the
   * WRONG pinned palette (0x085723DC/0x08E9C3F8/0x08E9C478), which decodes this exact
   * sheet's glove BODY as 0x2D4A dark grey, not the retail white. This is the
   * assertion that actually would have caught it: frame 0 pixel (20,6) is raw 4bpp
   * index 3 on all three pinned games (the sheet is byte-identical, check 3 above --
   * confirmed against Guy's own dumps), and index 3 is the 72-pixel glove BODY. It
   * must decode to WHITE (0x7FFF), matching source/hand_oam.c's compiled
   * hand_oam_pal[3] -- that exact value is snapshotted here (HAND_BODY_WHITE) rather
   * than linking the generated, git-ignored hand_oam.c, so this test still builds on
   * a tree that never ran the art-extraction step. Proven not vacuous: reverting
   * rom_hand.c's k_pins to the old palette addresses turns this line red (pal[3]
   * reads 0x2D4A there), while every check above it still passes. */
  #define HAND_BODY_WHITE 0x7FFF
  {
    int tx = 20 >> 3, ty = 6 >> 3;
    const uint8_t* t = frames[0] + (ty * 4 + tx) * 32 + (6 & 7) * 4;
    uint8_t b = t[(20 & 7) >> 1];
    uint8_t nib = (20 & 1) ? (uint8_t)(b >> 4) : (uint8_t)(b & 0x0F);
    hand_chk(name, "frame-0 pixel (20,6) is raw index 3 (the sheet's own body colour)", nib == 3);
    hand_chk(name, "glove BODY (palette index 3) decodes to white, not grey", pal[3] == HAND_BODY_WHITE);
  }

  /* 5) out-of-range frame rejected */
  uint8_t junk[ROM_HAND_FRAME_BYTES];
  hand_chk(name, "frame 4 (out of range) rejected", !rom_hand_frame(&rh, 4, junk));

  /* 6) the verified read machinery */
  {
    uint8_t good[ROM_HAND_FRAME_BYTES];
    hand_garble_off(&fc);
    hand_chk(name, "clean pose-0 read for the hand_garble baseline", rom_hand_frame(&rh, 0, good));

    /* the exposure: an UNVERIFIED read would show garbled bytes as if real */
    uint8_t once[ROM_HAND_FRAME_BYTES];
    RomHand rh_unverified = rh;
    rom_hand_set_verify(&rh_unverified, 0);
    hand_garble(&fc, rh.sheet - ROM_BASE, 1, 0);
    hand_chk(name, "unverified read accepts a garbled byte (the exposure)",
        rom_hand_frame(&rh_unverified, 0, once) && once[0] != good[0]);
    hand_garble_off(&fc);

    /* one-shot glitch on the verified path: the retry heals it */
    hand_garble(&fc, rh.sheet - ROM_BASE, 1, 0);
    uint8_t healed[ROM_HAND_FRAME_BYTES];
    hand_chk(name, "verified read heals a transient hand_garble",
        rom_hand_frame(&rh, 0, healed) && memcmp(healed, good, sizeof good) == 0);
    hand_garble_off(&fc);

    /* a glitch that keeps hitting the first pass: never agrees -> fail closed */
    hand_garble(&fc, rh.sheet - ROM_BASE, 99, 1);
    hand_chk(name, "verified read hand_fails closed on a glitch it can never agree on",
        !rom_hand_frame(&rh, 0, healed));
    hand_garble_off(&fc);

    /* the palette gets the same cover */
    hand_garble(&fc, rh.pal - ROM_BASE, 99, 1);
    hand_chk(name, "verified palette read hand_fails closed the same way", !rom_hand_pal(&rh, pal));
    hand_garble_off(&fc);
  }

  printf("  %s: ok (kind=%s rev=%u)\n", name, rom_kind_name(rc.kind), rc.version);
  fclose(f);
}



static int map_run(const char* dir) {
  char em[512], rb[512], fr[512];
  snprintf(em, sizeof em, "%s/Emerald.gba", dir);
  snprintf(rb, sizeof rb, "%s/Ruby.gba", dir);
  snprintf(fr, sizeof fr, "%s/FireRed.gba", dir);
  map_test_rom(em, ROM_EMERALD, 34, 518, 57);
  map_test_rom(rb, ROM_RUBY, 34, 394, 54);
  map_test_rom(fr, ROM_FIRERED, 43, 425, 5);
  {   /* wrong size: the same Emerald image, but claimed short or long */
    FILE* f = fopen(em, "rb");
    if (f) {
      RomCtx c;
      map_CHECK(!rom_open(&c, map_file_read, f, 8u * 1024u * 1024u), "a truncated/odd-size image is refused");
      map_CHECK(!rom_open(&c, map_file_read, f, 32u * 1024u * 1024u), "a 32 MB image is refused");
      fclose(f);
    }
  }
  {
    RomCtx c;
    map_CHECK(!rom_open(&c, 0, 0, 16u * 1024u * 1024u), "NULL read callback refused");
    map_CHECK(!rom_open(0, map_file_read, 0, 16u * 1024u * 1024u), "NULL ctx refused");
  }
  /* ---- ground truth: Littleroot Town (Emerald group 0, map 9 per map_groups.json) --- */
  {
    FILE* f = fopen(em, "rb");
    if (f) {
      RomCtx c;
      if (rom_open(&c, map_file_read, f, map_file_size(f))) {
        /* find Littleroot by its layout id (10, 1-based) rather than assuming an index */
        int found = -1;
        for (int m = 0; m < rom_maps_in_group(&c, 0); m++) {
          RomMapHeader h;
          if (rom_map_header(&c, 0, m, &h) && h.layout_id == 10) { found = m; break; }
        }
        map_CHECK(found >= 0, "Littleroot Town (layout id 10) found in group 0");
        if (found >= 0) {
          RomMapHeader h; RomLayout l;
          rom_map_header(&c, 0, found, &h);
          rom_layout(&c, h.layout, &l);
          printf("\nLittleroot: group0 map %d  %ldx%ld blocks  mapsec=%u type=%u\n",
                 found, (long)l.width, (long)l.height, h.mapsec, h.map_type);
          /* Littleroot is 20x20 metatiles (320x320 px) per data/maps/LittlerootTown */
          map_CHECK(l.width == 20 && l.height == 20, "Littleroot is 20x20 blocks");
          map_CHECK(h.mapsec == 0, "Littleroot's MAPSEC is 0 (first region-map entry)");
          /* the layout the header points at must equal gMapLayouts[layout_id - 1] */
          uint8_t p[4];
          map_CHECK(rom_read_at(&c, c.map_layouts + (uint32_t)(h.layout_id - 1) * 4u, p, 4),
                "gMapLayouts entry reads");
          uint32_t via_table = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                               ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
          map_CHECK(via_table == h.layout, "mapLayoutId is 1-based into gMapLayouts");
        }
      }
      fclose(f);
    }
  }

  printf("rom_map test: %d failure(s)\n", map_g_fail);
  return map_g_fail;
}


static int mon_run(const char* dir) {
  char p[512];
  snprintf(p, sizeof p, "%s/Emerald.gba", dir);   mon_run_rom(p, "Emerald",   1);
  snprintf(p, sizeof p, "%s/FireRed.gba", dir);   mon_run_rom(p, "FireRed",   1);
  snprintf(p, sizeof p, "%s/LeafGreen.gba", dir); mon_run_rom(p, "LeafGreen", 1);
  snprintf(p, sizeof p, "%s/Ruby.gba", dir);      mon_run_rom(p, "Ruby",      1);
  snprintf(p, sizeof p, "%s/Sapphire.gba", dir);  mon_run_rom(p, "Sapphire",  1);
  snprintf(p, sizeof p, "%s/Ruby.gba", dir);      mon_run_rs_pins(p, "Ruby",     0x083BBD3Cu, 0x083BC41Cu, 0x083BC5D4u);
  snprintf(p, sizeof p, "%s/Sapphire.gba", dir);  mon_run_rs_pins(p, "Sapphire", 0x083BBD98u, 0x083BC478u, 0x083BC630u);
  printf("rom_mon test: %d checks, %d failure(s)\n", mon_checks, mon_fails);
  return mon_fails;
}


static int wp_run(const char* dir) {
  char p[512];
#define RP(g) (snprintf(p, sizeof p, "%s/%s.gba", dir, g), p)
  wp_run_rom(RP("Emerald"),   "Emerald",   1);
  wp_run_rom(RP("FireRed"),   "FireRed",   1);
  wp_run_rom(RP("LeafGreen"), "LeafGreen", 1);
  wp_run_rom(RP("Ruby"),      "Ruby",      1);
  wp_run_rom(RP("Sapphire"),  "Sapphire",  1);
  wp_open_patched(RP("Ruby"), "Ruby r0 (version byte patched)", 0xBC, 0, 0);
  wp_open_patched(RP("Sapphire"), "Sapphire r0 (version byte patched)", 0xBC, 0, 0);
  wp_open_patched(RP("Ruby"), "Ruby, row 9 tilemap ptr off (layout lie)", 0x3BB104 + 9 * 16 + 8, 0xFF, 0);
  wp_open_patched(RP("Sapphire"), "Sapphire, row 15 tilemap ptr off (layout lie)", 0x3BB160 + 15 * 16 + 8, 0xFF, 0);
  wp_open_patched(RP("Ruby"), "Ruby, unpatched control (same path opens)", 0x7FFFFF, 0, 1);
#undef RP
  printf("rom_wallpaper test: %d checks, %d fails\n", wp_checks, wp_fails);
  return wp_fails;
}


static int hand_run(const char* dir) {
  char p[512];
  snprintf(p, sizeof p, "%s/Emerald.gba", dir);   hand_run_rom(p, "Emerald",   1);
  snprintf(p, sizeof p, "%s/FireRed.gba", dir);   hand_run_rom(p, "FireRed",   1);
  snprintf(p, sizeof p, "%s/LeafGreen.gba", dir); hand_run_rom(p, "LeafGreen", 1);
  snprintf(p, sizeof p, "%s/Ruby.gba", dir);      hand_run_rom(p, "Ruby",      0);
  snprintf(p, sizeof p, "%s/Sapphire.gba", dir);  hand_run_rom(p, "Sapphire",  0);
  printf("rom_hand test: %d checks, %d failure(s)\n", hand_checks, hand_fails);
  return hand_fails;
}

/* ======================= ported from host_romident_test.c (PokeDNA @ce6b63d4) ======================= */
static int ident_checks = 0, ident_fails = 0;
#define ident_CHECK(cond, ...) do { \
    ident_checks++; \
    if (!(cond)) { ident_fails++; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } \
  } while (0)

/* Build a synthetic 0xC0 header: hdr[0xB2] = gba (0x96 unless told otherwise),
 * code at 0xAC (4 bytes), version at 0xBC, title at 0xA0 (12 bytes, space-padded
 * like a real header -- rom_identify() only ever compares the first 12 bytes,
 * never relies on a NUL). */
static void ident_build_hdr(uint8_t hdr[0xC0], const char* title, const char* code,
                       uint8_t version, bool gba_marker) {
  memset(hdr, 0, 0xC0);
  hdr[0xB2] = gba_marker ? 0x96 : 0x00;
  size_t tl = strlen(title); if (tl > 12) tl = 12;
  memcpy(hdr + 0xA0, title, tl);
  size_t cl = strlen(code); if (cl > 4) cl = 4;
  memcpy(hdr + 0xAC, code, cl);
  hdr[0xBC] = version;
}

#define IDENT_MIB16 (16u * 1024u * 1024u)
#define IDENT_MIB32 (32u * 1024u * 1024u)

static int ident_run(const char* dir) {
  uint8_t hdr[0xC0];
  RomKind kind;
  RomIdent id;

  /* rule (b): pinned code+version, correct size, correct title -> RETAIL */
  ident_build_hdr(hdr, "POKEMON EMER", "BPEE", 0, true);
  id = rom_identify(hdr, IDENT_MIB16, &kind);
  ident_CHECK(id == ROM_ID_RETAIL, "retail BPEE r0 @16 MiB got ident=%d, expected RETAIL", id);
  ident_CHECK(kind == ROM_EMERALD, "retail BPEE r0 got kind=%d, expected ROM_EMERALD", kind);

  /* rule (c): pinned code+version, correct size, WRONG title -> HACK, base known */
  ident_build_hdr(hdr, "POKEMON HACK", "BPEE", 0, true);
  id = rom_identify(hdr, IDENT_MIB16, &kind);
  ident_CHECK(id == ROM_ID_HACK, "BPEE r0 titled 'POKEMON HACK' got ident=%d, expected HACK", id);
  ident_CHECK(kind == ROM_EMERALD, "BPEE r0 titled 'POKEMON HACK' got kind=%d, expected ROM_EMERALD "
        "(the impersonated game, per decision 4)", kind);

  /* rule (c): pinned code+version, correct title, WRONG size (32 MiB) -> HACK, base known.
   * This is the case that needed rom_open() to read the header even when size mismatches
   * a retail cart -- rom_identify() itself takes size as a parameter regardless. */
  ident_build_hdr(hdr, "POKEMON EMER", "BPEE", 0, true);
  id = rom_identify(hdr, IDENT_MIB32, &kind);
  ident_CHECK(id == ROM_ID_HACK, "BPEE r0 @32 MiB got ident=%d, expected HACK", id);
  ident_CHECK(kind == ROM_EMERALD, "BPEE r0 @32 MiB got kind=%d, expected ROM_EMERALD", kind);

  /* rule (d): code+version pair NOT on k_versions (BPEE version 9 does not exist),
   * but the title starts "POKEMON" -> HACK, base kind UNKNOWN (ROM_NONE). Decision 4:
   * an unattributable hack must never be guessed into a specific game's slot. */
  ident_build_hdr(hdr, "POKEMON EMER", "BPEE", 9, true);
  id = rom_identify(hdr, IDENT_MIB16, &kind);
  ident_CHECK(id == ROM_ID_HACK, "BPEE version 9 got ident=%d, expected HACK (rule 1d)", id);
  ident_CHECK(kind == ROM_NONE, "BPEE version 9 got kind=%d, expected ROM_NONE (base unknown)", kind);

  /* rule (d): unpinned code, title starts "POKEMON" -> HACK, base kind unknown */
  ident_build_hdr(hdr, "POKEMON XYZ", "ZZZZ", 0, true);
  id = rom_identify(hdr, IDENT_MIB16, &kind);
  ident_CHECK(id == ROM_ID_HACK, "'ZZZZ'+'POKEMON XYZ' got ident=%d, expected HACK", id);
  ident_CHECK(kind == ROM_NONE, "'ZZZZ'+'POKEMON XYZ' got kind=%d, expected ROM_NONE", kind);

  /* Review fix F3: genuine NON-US retail carts hit rule (d) too -- a real (code,
   * version) pair k_versions simply doesn't pin (only the 11 US builds are).
   * kind == ROM_NONE here means "the UI cannot say what this is" (unsupported
   * region/build), NOT "this is a hack" -- app_register_rom() (pdna_main.c) now
   * shows PDNA_ROMOTHER_* instead of PDNA_ROMHACK_* whenever kind == ROM_NONE, so
   * this asserts the ONE signal that banner-selection logic reads. */
  ident_build_hdr(hdr, "POKEMON RUBY", "AXVD", 0, true);  /* Ruby, German */
  id = rom_identify(hdr, IDENT_MIB16, &kind);
  ident_CHECK(id == ROM_ID_HACK, "'AXVD' (Ruby DE) got ident=%d, expected HACK (rule 1d, "
        "genuine non-US retail, NOT a real hack)", id);
  ident_CHECK(kind == ROM_NONE, "'AXVD' (Ruby DE) got kind=%d, expected ROM_NONE -- the UI "
        "must show 'unsupported ROM', never 'ROM HACK'", kind);

  ident_build_hdr(hdr, "POKEMON EMER", "BPEJ", 0, true);  /* Emerald, Japanese */
  id = rom_identify(hdr, IDENT_MIB16, &kind);
  ident_CHECK(id == ROM_ID_HACK, "'BPEJ' (Emerald JP) got ident=%d, expected HACK (rule 1d)", id);
  ident_CHECK(kind == ROM_NONE, "'BPEJ' (Emerald JP) got kind=%d, expected ROM_NONE", kind);

  ident_build_hdr(hdr, "POKEMON EMER", "BPES", 0, true);  /* Emerald, Spanish */
  id = rom_identify(hdr, IDENT_MIB16, &kind);
  ident_CHECK(id == ROM_ID_HACK, "'BPES' (Emerald ES) got ident=%d, expected HACK (rule 1d)", id);
  ident_CHECK(kind == ROM_NONE, "'BPES' (Emerald ES) got kind=%d, expected ROM_NONE", kind);

  /* rule (e): unpinned code, title does NOT start "POKEMON" -> NOT_POKEMON */
  ident_build_hdr(hdr, "TETRIS", "ZZZZ", 0, true);
  id = rom_identify(hdr, IDENT_MIB16, &kind);
  ident_CHECK(id == ROM_ID_NOT_POKEMON, "'ZZZZ'+'TETRIS' got ident=%d, expected NOT_POKEMON", id);
  ident_CHECK(kind == ROM_NONE, "'ZZZZ'+'TETRIS' got kind=%d, expected ROM_NONE", kind);

  /* rule (a): hdr[0xB2] != 0x96 -> NOT_GBA, checked before anything else in the
   * header is trusted (even a header that otherwise looks like retail Emerald). */
  ident_build_hdr(hdr, "POKEMON EMER", "BPEE", 0, false);
  id = rom_identify(hdr, IDENT_MIB16, &kind);
  ident_CHECK(id == ROM_ID_NOT_GBA, "hdr[0xB2]=0 got ident=%d, expected NOT_GBA", id);
  ident_CHECK(kind == ROM_NONE, "hdr[0xB2]=0 got kind=%d, expected ROM_NONE", kind);

  /* base_kind may be passed NULL (rom_open() itself always passes a real pointer,
   * but the contract should not crash a caller that doesn't care). */
  ident_build_hdr(hdr, "POKEMON EMER", "BPEE", 0, true);
  id = rom_identify(hdr, IDENT_MIB16, 0);
  ident_CHECK(id == ROM_ID_RETAIL, "NULL base_kind still classifies RETAIL, got ident=%d", id);

  /* ---- the BLOCKING anti-false-positive proof: all five corpus ROMs -> RETAIL ---- */
  {
    static const char* names[] = { "Emerald", "Ruby", "Sapphire", "FireRed", "LeafGreen" };
    char path[512];
    int seen = 0;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
      snprintf(path, sizeof path, "%s/%s.gba", dir, names[i]);
      FILE* f = fopen(path, "rb");
      if (!f) { printf("SKIP corpus %s (no %s)\n", names[i], path); continue; }
      seen++;
      uint8_t chdr[0xC0];
      size_t got = fread(chdr, 1, sizeof chdr, f);
      fseek(f, 0, SEEK_END);
      long sz = ftell(f);
      fclose(f);
      ident_CHECK(got == sizeof chdr, "%s: short header read (%zu of %zu bytes)",
            names[i], got, sizeof chdr);
      if (got != sizeof chdr) continue;
      RomKind ck; RomIdent cid = rom_identify(chdr, (uint32_t)sz, &ck);
      ident_CHECK(cid == ROM_ID_RETAIL,
            "%s: got ident=%d (%s), expected RETAIL -- a misdetected retail ROM is BLOCKING",
            names[i], cid,
            cid == ROM_ID_HACK ? "HACK" : cid == ROM_ID_NOT_POKEMON ? "NOT_POKEMON" : "NOT_GBA");
    }
    if (seen == 0) printf("SKIP: no corpus ROMs found at %s\n", dir);
  }

  printf("rom_identify test: %d checks, %d failure(s)\n", ident_checks, ident_fails);
  return ident_fails;
}

/* ======================= synthetic tests (always run, no ROM needed) ======================= */
static int syn_fails = 0, syn_checks = 0;
static void syn_chk(const char* what, int cond) {
  syn_checks++;
  if (!cond) { printf("FAIL [synthetic] %s\n", what); syn_fails++; }
}

typedef struct { const uint8_t* p; uint32_t n; } SynMem;
static bool syn_read(void* ctx, uint32_t off, void* dst, uint32_t len) {
  const SynMem* m = (const SynMem*)ctx;
  if (off > m->n || len > m->n - off) return false;
  memcpy(dst, m->p + off, len);
  return true;
}
/* A virtual 16 MiB all-zero image: every in-range read succeeds with zeroes. */
static bool syn_zero_read(void* ctx, uint32_t off, void* dst, uint32_t len) {
  (void)ctx;
  if (off > 0x1000000u || len > 0x1000000u - off) return false;
  memset(dst, 0, len);
  return true;
}

static void syn_lz77(void) {
  /* blob A: 8 literals "ABCDEFGH". blob B: 'A' then a back-reference len 7 disp 1 -> 8 x 'A'. */
  static const uint8_t blob[] = {
    0x10, 8, 0, 0, 0x00, 'A','B','C','D','E','F','G','H',            /* @0  (13 bytes) */
    0x10, 8, 0, 0, 0x40, 'A', 0x40, 0x00,                            /* @13 (8 bytes)  */
    0x11, 8, 0, 0, 0x00, 'A','B','C','D','E','F','G','H',            /* @21 wrong type */
    0x10, 8, 0, 0, 0x40, 'A', 0x40, 0x05,                            /* @34 disp 6 > produced 1 */
    0x10, 8, 0, 0, 0x00, 'A','B','C'                                 /* @42 truncated literals */
  };
  SynMem m = { blob, (uint32_t)sizeof blob };
  RomCtx rc; memset(&rc, 0, sizeof rc);
  rc.read = syn_read; rc.ctx = &m; rc.size = (uint32_t)sizeof blob;
  uint8_t out[16]; uint8_t win[32];
  syn_chk("lz77 size header", mr_lz77_size(&rc, ROM_BASE + 0) == 8);
  syn_chk("lz77 size: wrong type byte -> 0", mr_lz77_size(&rc, ROM_BASE + 21) == 0);
  memset(out, 0, sizeof out);
  syn_chk("lz77 literals decode 8 bytes", mr_lz77(&rc, ROM_BASE + 0, out, sizeof out) == 8 &&
          memcmp(out, "ABCDEFGH", 8) == 0);
  memset(out, 0, sizeof out);
  syn_chk("lz77 back-reference decodes 8 x 'A'", mr_lz77(&rc, ROM_BASE + 13, out, sizeof out) == 8 &&
          memcmp(out, "AAAAAAAA", 8) == 0);
  memset(out, 0, sizeof out);
  syn_chk("lz77 windowed decode == plain decode", mr_lz77_w(&rc, ROM_BASE + 0, out, sizeof out, win, sizeof win) == 8 &&
          memcmp(out, "ABCDEFGH", 8) == 0);
  syn_chk("lz77 dst_cap smaller than the declared size -> 0", mr_lz77(&rc, ROM_BASE + 0, out, 7) == 0);
  syn_chk("lz77 wrong type -> 0", mr_lz77(&rc, ROM_BASE + 21, out, sizeof out) == 0);
  syn_chk("lz77 back-reference before the start -> 0", mr_lz77(&rc, ROM_BASE + 34, out, sizeof out) == 0);
  syn_chk("lz77 truncated stream -> 0", mr_lz77(&rc, ROM_BASE + 42, out, sizeof out) == 0);
  syn_chk("lz77 NULL dst -> 0", mr_lz77(&rc, ROM_BASE + 0, NULL, 16) == 0);
  syn_chk("lz77 address outside the image -> 0", mr_lz77(&rc, ROM_BASE + 0x100000u, out, sizeof out) == 0);
  { RomCtx z; memset(&z, 0, sizeof z); z.read = syn_zero_read; z.size = 0x100; uint8_t b[32];
    syn_chk("rom_read_at: straddling the end refused", !rom_read_at(&z, ROM_BASE + 0xF0, b, 32));
    syn_chk("rom_read_at: at size refused", !rom_read_at(&z, ROM_BASE + 0x100, b, 1)); }
  { static uint8_t img[512]; uint32_t n = 0; memset(img, 0, sizeof img);
    img[n++]=0x10; img[n++]=200; img[n++]=0; img[n++]=0; img[n++]=0x00;
    for (int i = 0; i < 8; i++) img[n++] = 'a';
    img[n++]=0x80; img[n++]=0x0F; img[n++]=0xFF;            /* fast path: disp 4096 > out 8 */
    SynMem fm = { img, sizeof img }; RomCtx r2; memset(&r2, 0, sizeof r2);
    r2.read = syn_read; r2.ctx = &fm; r2.size = sizeof img; static uint8_t o2[256];
    syn_chk("lz77 fast-path back-reference before start -> 0", mr_lz77(&r2, ROM_BASE, o2, sizeof o2) == 0); }
}

static void syn_garbage_opens(void) {
  RomCtx rc;
  RomMon rm; RomWallpaper rw; RomHand rh;
  syn_chk("rom_open: an all-zero 16 MiB image is refused", !rom_open(&rc, syn_zero_read, NULL, 16u * 1024u * 1024u));
  memset(&rc, 0, sizeof rc); memset(&rm, 0, sizeof rm); memset(&rw, 0, sizeof rw); memset(&rh, 0, sizeof rh);
  rc.read = syn_zero_read; rc.size = 16u * 1024u * 1024u; rc.kind = ROM_NONE;
  syn_chk("rom_mon_open: no GF header fails closed", rom_mon_open(&rm, &rc) == 0);
  syn_chk("rom_wallpaper_open: kind NONE fails closed", rom_wallpaper_open(&rw, &rc) == 0);
  syn_chk("rom_hand_open: kind NONE fails closed", rom_hand_open(&rh, &rc) == 0);
  syn_chk("rom_hand_have on a closed handle is 0", rom_hand_have(&rh) == 0);
  syn_chk("rom_mon_open: NULL ctx refused (rm itself must be non-NULL, as in PokeDNA)", rom_mon_open(&rm, NULL) == 0);
  syn_chk("rom_wallpaper_open: NULL args refused", rom_wallpaper_open(NULL, &rc) == 0 && rom_wallpaper_open(&rw, NULL) == 0);
  syn_chk("rom_hand_open: NULL args refused", rom_hand_open(NULL, &rc) == 0 && rom_hand_open(&rh, NULL) == 0);
  syn_chk("rom_open: NULL args refused", !rom_open(NULL, syn_zero_read, NULL, 16u * 1024u * 1024u) && !rom_open(&rc, NULL, NULL, 16u * 1024u * 1024u));
  {   /* a retail-looking header whose revision no pin knows must not open */
    uint8_t hdr[0xC0]; memset(hdr, 0, sizeof hdr);
    memcpy(hdr + 0xA0, "POKEMON EMER", 12); memcpy(hdr + 0xAC, "BPEE", 4); hdr[0xBC] = 0x7F;
    SynMem m = { hdr, (uint32_t)sizeof hdr };
    syn_chk("rom_open: Emerald code with an unknown revision is refused", !rom_open(&rc, syn_read, &m, 16u * 1024u * 1024u));
  }
}

/* ======================= gate summary: one line per ROM ======================= */
static int sum_fails = 0;
static int sum_skips = 0;
static void sum_chk(const char* name, const char* what, int cond) {
  if (!cond) { printf("FAIL [%s] %s\n", name, what); sum_fails++; }
}
typedef struct { FILE* f; } SumFile;
static bool sum_read(void* ctx, uint32_t off, void* dst, uint32_t len) {
  FILE* f = ((SumFile*)ctx)->f;
  if (fseek(f, (long)off, SEEK_SET) != 0) return false;
  return fread(dst, 1, len, f) == len;
}

static void sum_icons(const char* name, const RomMon* rm, int* rows, int* egg, int* pals) {
  static uint32_t off[440]; static uint8_t palid[440]; static uint16_t pl[3][16];
  int bad = 0;
  *rows = 0; *egg = 0; *pals = 0;
  if (!rom_mon_read_tables(rm, off, palid, pl, &bad)) { sum_chk(name, "icon tables read", 0); return; }
  for (int i = 0; i < 440; i++) if (off[i] != ROM_MON_OFF_NONE && palid[i] < 3) (*rows)++;
  *egg = (off[412] != ROM_MON_OFF_NONE && palid[412] < 3);
  for (int p = 0; p < 3; p++) { uint16_t t[16]; if (rom_mon_icon_pal(rm, p, t)) (*pals)++; }
  sum_chk(name, "440 icon rows", *rows == 440 && bad == 0);
  sum_chk(name, "egg row 412", *egg);
  sum_chk(name, "3 icon palettes", *pals == 3);
}

static void sum_wall(const char* name, const RomWallpaper* rw, int* map0, uint32_t* worst) {
  static uint16_t map[ROM_WP_MAP_ENTRIES]; static uint8_t tiles[ROM_WP_TILES_MAX_BYTES];
  *map0 = rom_wallpaper_map(rw, 0, map) ? (int)ROM_WP_MAP_BYTES : 0;
  *worst = 0;
  for (int wp = 0; wp < ROM_WP_COUNT; wp++) {
    uint32_t nb = 0;
    sum_chk(name, "wallpaper tiles decode", rom_wallpaper_tiles(rw, wp, tiles, sizeof tiles, &nb));
    if (nb > *worst) *worst = nb;
  }
  sum_chk(name, "wallpaper row 0 tilemap = 720 B", *map0 == 720);
  sum_chk(name, "worst tile blob <= 4096", *worst <= ROM_WP_TILES_MAX_BYTES);
}

static void sum_rom(const char* dir, const char* name, int expect_hand) {
  char path[512];
  snprintf(path, sizeof path, "%s/%s.gba", dir, name);
  FILE* f = fopen(path, "rb");
  if (!f) { printf("SUMMARY %-9s SKIP (no ROM)\n", name); sum_skips++; return; }
  SumFile sf = { f }; RomCtx rc; RomMon rm; RomWallpaper rw; RomHand rh;
  fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
  if (sz < 0 || !rom_open(&rc, sum_read, &sf, (uint32_t)sz)) {
    sum_chk(name, "rom_open", 0); fclose(f); return;
  }
  int rows = 0, egg = 0, pals = 0, map0 = 0; uint32_t worst = 0;
  memset(&rm, 0, sizeof rm); memset(&rw, 0, sizeof rw); memset(&rh, 0, sizeof rh);
  if (rom_mon_open(&rm, &rc)) sum_icons(name, &rm, &rows, &egg, &pals); else sum_chk(name, "rom_mon_open", 0);
  int wpok = rom_wallpaper_open(&rw, &rc);
  if (wpok) sum_wall(name, &rw, &map0, &worst); else sum_chk(name, "rom_wallpaper_open", 0);
  int hand = rom_hand_open(&rh, &rc);
  sum_chk(name, expect_hand ? "hand opens" : "hand fails closed", hand == expect_hand);
  printf("SUMMARY %-9s kind=%s rev=%u icon_rows=%d egg412=%s pals=%d wp0_map=%dB worst_tile=%uB hand=%s\n",
         name, rom_kind_name(rc.kind), rc.version, rows, egg ? "ok" : "NO", pals, map0, worst,
         hand ? "open" : "fail-closed");
  fclose(f);
}

/* ======================= L2: the one-read two-frame icon (romart_icon_frames) ======================= */
/* rom_art.c itself pulls tonc + FatFs, so the host case checks the pure readers: ONE 1,024 B
 * rc.read at loc.tiles equals rom_mon_icon_at(frame 0) followed by rom_mon_icon_at(frame 1). */
static int two_fails = 0, two_checks = 0;
static void two_rom(const char* dir, const char* name) {
  char path[512];
  snprintf(path, sizeof path, "%s/%s.gba", dir, name);
  FILE* f = fopen(path, "rb");
  if (!f) { printf("TWOFRAME %-9s SKIP (no ROM)\n", name); return; }
  SumFile sf = { f }; RomCtx rc; RomMon rm;
  fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
  memset(&rm, 0, sizeof rm);
  if (sz < 0 || !rom_open(&rc, sum_read, &sf, (uint32_t)sz) || !rom_mon_open(&rm, &rc)) {
    printf("FAIL: %s two-frame: open\n", name); two_fails++; fclose(f); return;
  }
  static const uint16_t sp[5] = { 1, 25, 150, 386, 412 };   /* 412 = the Egg row */
  for (int i = 0; i < 5; i++) {
    RomMonLoc loc;
    if (!rom_mon_locate(&rm, sp[i], 0, &loc)) { printf("FAIL: %s locate %u\n", name, (unsigned)sp[i]); two_fails++; continue; }
    uint8_t one[2 * ROM_MON_ICON_BYTES], a[ROM_MON_ICON_BYTES], b[ROM_MON_ICON_BYTES];
    int ok = rc.read(rc.ctx, loc.tiles, one, 2 * ROM_MON_ICON_BYTES) &&
             rom_mon_icon_at(&rm, &loc, 0, a) && rom_mon_icon_at(&rm, &loc, 1, b) &&
             memcmp(one, a, ROM_MON_ICON_BYTES) == 0 && memcmp(one + ROM_MON_ICON_BYTES, b, ROM_MON_ICON_BYTES) == 0;
    two_checks++;
    if (!ok) { printf("FAIL: %s species %u: one 1024 B read != frame0 + frame1\n", name, (unsigned)sp[i]); two_fails++; }
  }
  fclose(f);
}
static int two_run(const char* dir) {
  two_rom(dir, "Emerald"); two_rom(dir, "FireRed"); two_rom(dir, "LeafGreen");
  two_rom(dir, "Ruby");    two_rom(dir, "Sapphire");
  printf("two-frame: %d checks, %d failure(s)\n", two_checks, two_fails);
  return two_fails;
}

int main(int argc, char** argv) {
  const char* dir = getenv("PLS_ROM_DIR");
  if (argc > 1) dir = argv[1];
  if (!dir) dir = "../../../roms";
  printf("ROM dir: %s\n", dir);
  syn_lz77();
  syn_garbage_opens();
  printf("synthetic: %d checks, %d failure(s)\n", syn_checks, syn_fails);
  g_total_fail += syn_fails;
  g_total_fail += map_run(dir);
  g_total_fail += mon_run(dir);
  g_total_fail += wp_run(dir);
  g_total_fail += hand_run(dir);
  g_total_fail += ident_run(dir);
  sum_rom(dir, "Emerald", 1); sum_rom(dir, "FireRed", 1); sum_rom(dir, "LeafGreen", 1);
  sum_rom(dir, "Ruby", 0);    sum_rom(dir, "Sapphire", 0);
  g_total_fail += sum_fails;
  g_total_fail += two_run(dir);
  if (sum_skips && !getenv("PLS_ALLOW_SKIP")) {
    printf("host_romart: %d of 5 ROMs missing under %s -- the gate needs all five "
           "(PLS_ALLOW_SKIP=1 runs synthetic-only)\n", sum_skips, dir);
    return 2;
  }
  printf(g_total_fail ? "host_romart: %d FAILURE(S)\n" : "OK: host_romart (%d failures)\n", g_total_fail);
  return g_total_fail ? 1 : 0;
}
