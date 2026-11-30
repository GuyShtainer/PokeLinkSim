/* sav_check - host-side Gen-3 save checker (PokeLinkSim lane vsd).
 *   cc -O1 -Isource -DTP_HOST tools/sav_check.c source/{gen3_save,gen3_mon,gen3_box,trade,data_tables,gen3_names}.c -o tools/sav_check
 *   sav_check [--info-hex] FILE.sav
 * Prints: parse info, per-section checksums for both slots, active slot + counter,
 * game, party + 14 boxes as "loc species PID level OT". Exit != 0 on any bad checksum
 * or parse failure (both slots, ids 0..13 once each, true per-game section lengths). Files >128 KiB and unknown flags are rejected. --info-hex prints the raw Gen3SaveInfo bytes (golden compare). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gen3_save.h"
#include "gen3_mon.h"
#include "gen3_box.h"
#include "trade.h"
#include "gen3_names.h"

enum { MAX_SAV = 0x20000 };

static uint8_t g_buf[MAX_SAV + 1];
static uint8_t g_sb1[G3_SAVEBLOCK1_BYTES];
static uint8_t g_pc[G3_PC_BYTES];

static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

/* The real data length of section `id` per game (RS/E/FRLG differ for ids 0 and 4). */
static unsigned section_true_len(TradeGame g, unsigned id) {
  if (id == 0) return g == TG_RS ? 0x890 : g == TG_FRLG ? 0xF24 : 0xF2C;
  if (id == 4) return g == TG_RS ? 0xC40 : g == TG_FRLG ? 0xEE8 : 0xF08;
  if (id == 13) return 0x7D0;
  return G3_SECTOR_DATA_SIZE;
}

/* Checks one slot: signature, id 0..13 exactly once, checksum over the true length. */
static int check_slot(const uint8_t* save, int slot, TradeGame g) {
  int bad = 0;
  unsigned seen = 0;
  for (int idx = 0; idx < G3_SECTORS_PER_SLOT; idx++) {
    const uint8_t* sec = save + (uint32_t)slot * G3_SLOT_BYTES + (uint32_t)idx * G3_SECTOR_SIZE;
    uint32_t sig = (uint32_t)sec[0xFF8] | ((uint32_t)sec[0xFF9] << 8) |
                   ((uint32_t)sec[0xFFA] << 16) | ((uint32_t)sec[0xFFB] << 24);
    unsigned id = rd16(sec + G3_OFF_ID);
    int id_ok = id < 14 && !(seen & (1u << id));
    if (id < 14) seen |= 1u << id;
    unsigned n = id < 14 ? section_true_len(g, id) : 0;
    int sum_ok = id_ok && gen3_checksum(sec, (uint16_t)n) == rd16(sec + G3_OFF_CHECKSUM);
    int ok = (sig == G3_SIGNATURE) && id_ok && sum_ok;
    printf("slot%d sector %2d id %2u sig %s id %s sum %s len %u\n", slot, idx, id,
           sig == G3_SIGNATURE ? "ok" : "BAD", id_ok ? "ok" : "BAD", sum_ok ? "ok" : "BAD", n);
    if (!ok) bad++;
  }
  if (seen != 0x3FFFu) bad++;
  return bad;
}

static int g_badeggs;   /* mons whose checksum failed / bad-egg flag set: any one fails the run */

static void print_mon(const char* loc, const PkMon* m) {
  printf("%s %u %08X L%u %s%s\n", loc, (unsigned)m->species, (unsigned)m->personality,
         (unsigned)m->level, m->otName, m->isBadEgg ? " BADEGG" : "");
  if (m->isBadEgg) g_badeggs++;
}

int main(int argc, char** argv) {
  int info_hex = 0;
  const char* path = NULL;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--info-hex")) info_hex = 1;
    else if (argv[i][0] == '-') { fprintf(stderr, "unknown flag %s\n", argv[i]); return 2; }
    else path = argv[i];
  }
  if (!path) { fprintf(stderr, "usage: sav_check [--info-hex] FILE.sav\n"); return 2; }
  FILE* f = fopen(path, "rb");
  if (!f) { fprintf(stderr, "cannot open %s\n", path); return 2; }
  size_t n = fread(g_buf, 1, MAX_SAV + 1, f);
  int read_err = ferror(f);
  if (fclose(f) != 0 || read_err) { fprintf(stderr, "read error on %s\n", path); return 2; }
  if (n > MAX_SAV) { fprintf(stderr, "%s is larger than %d bytes\n", path, (int)MAX_SAV); return 2; }

  Gen3SaveInfo info;
  bool pok = gen3_parse(g_buf, (uint32_t)n, &info);
  if (info_hex) {
    printf("parse %d\n", pok ? 1 : 0);
    const uint8_t* p = (const uint8_t*)&info;
    for (size_t i = 0; i < sizeof(info); i++) printf("%02x", p[i]);
    printf("\n");
    return 0;
  }
  printf("size %zu parse %d slot %d counters %u %u sb1_ok %d name '%s' tid %u/%u\n", n,
         pok ? 1 : 0, info.slot, (unsigned)info.counter[0], (unsigned)info.counter[1],
         info.sb1_ok ? 1 : 0, info.trainer_name, info.tid_public, info.tid_secret);
  if (!pok || n < (size_t)G3_SLOT_BYTES) return 1;

  if (gen3_read_saveblock1(g_buf, info.slot, g_sb1) != G3_SAVEBLOCK1_BYTES) {
    printf("sb1 read FAILED\n"); return 1;
  }
  TradeGame g = trade_detect_game(g_buf, info.slot, g_sb1);
  printf("game %s\n", trade_game_name(g));
  if (g == TG_UNKNOWN) { printf("game unknown\n"); return 1; }
  int bad = 0;
  for (int s = 0; s < G3_NUM_SLOTS; s++) bad += check_slot(g_buf, s, g);
  printf("bad_sections %d\n", bad);
  TradeLayout L;
  if (!trade_layout(g, &L)) { printf("layout FAILED\n"); return 1; }
  PkMon pm;
  int pcount = g_sb1[L.party_count_off];
  for (int i = 0; i < pcount && i < 6; i++) {
    char loc[16]; snprintf(loc, sizeof loc, "party%d", i);
    if (pk_decode_mon(g_sb1 + L.party_off + i * G3_MON_SIZE, true, &pm)) print_mon(loc, &pm);
    else printf("%s empty\n", loc);
  }
  if (gen3_read_pc_storage(g_buf, info.slot, g_pc) == 0) { printf("pc read FAILED\n"); return 1; }
  PkMon box[30];
  for (int b = 0; b < G3_TOTAL_BOXES; b++) {
    pk_read_box(g_pc, b, box);
    for (int s = 0; s < G3_IN_BOX; s++) {
      if (!box[s].species) continue;
      char loc[16]; snprintf(loc, sizeof loc, "box%d.%d", b + 1, s);
      print_mon(loc, &box[s]);
    }
  }
  printf("badeggs %d\n", g_badeggs);
  return (bad || g_badeggs) ? 1 : 0;
}
