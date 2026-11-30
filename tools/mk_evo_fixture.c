/* mk_evo_fixture - host tool (never shipped): derives the card-evo save pair for the
 * Trade UI v2 chain C4 (a trade evolution on both sides).
 *   cc -O1 -Isource -DTP_HOST tools/mk_evo_fixture.c source/{gen3_save,gen3_mon,gen3_box,trade,data_tables,gen3_names}.c -o /tmp/mk_evo_fixture
 *   mk_evo_fixture EMERALD.sav FIRERED.sav OUT_EMERALD.sav OUT_FIRERED.sav
 * In the ACTIVE slot only (the inactive slot stays untouched and valid) it turns Emerald
 * box1.0 (MAGNEMITE, 81) into Kadabra (64) and FireRed box1.1 (ZUBAT, 41) into Machoke
 * (67): pk_evolve, then pk_evolution_rename (a custom nickname stays; the tool prints
 * it), the held item cleared if it is an Everstone (195), then the checksum of each
 * touched sector is recomputed. Exit 0 only when both outputs were written. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gen3_save.h"
#include "gen3_mon.h"
#include "gen3_box.h"
#include "gen3_names.h"

enum { MAX_SAV = 0x20000, BOX_MON_BYTES = 80, EVERSTONE = 195 };

static uint8_t g_buf[MAX_SAV + 1];
static uint8_t g_sb1[G3_SAVEBLOCK1_BYTES];

/* Logical PokemonStorage offset of one box slot (same layout as trade.c's PC_BOX_MON_OFF). */
static uint32_t box_mon_off(int box, int bslot) {
  return 4u + ((uint32_t)box * G3_IN_BOX + (uint32_t)bslot) * BOX_MON_BYTES;
}

/* Copies BOX_MON_BYTES between `buf` and the PC storage of `slot`, walking the sections
 * (a record can straddle a section boundary), and recomputes each touched sector's
 * checksum when writing. Returns 0 on success. */
static int pc_rw(uint8_t* save, int slot, uint32_t off, uint8_t* buf, int write) {
  assert(save && buf && slot >= 0 && slot < 2);
  uint32_t len = BOX_MON_BYTES;
  for (int guard = 0; len && guard < 3; guard++) {
    uint32_t sec = off / G3_SECTOR_DATA_SIZE, ino = off % G3_SECTOR_DATA_SIZE;
    if (sec >= (uint32_t)(G3_SID_PKMN_STORAGE_END - G3_SID_PKMN_STORAGE_START + 1)) return 1;
    int s = gen3_find_section(save, slot, G3_SID_PKMN_STORAGE_START + (int)sec);
    if (s < 0) return 1;
    uint8_t* sector = save + (uint32_t)slot * G3_SLOT_BYTES + (uint32_t)s * G3_SECTOR_SIZE;
    uint32_t chunk = G3_SECTOR_DATA_SIZE - ino;
    if (chunk > len) chunk = len;
    if (write) {
      memcpy(sector + ino, buf, chunk);
      uint16_t sum = gen3_checksum(sector, G3_SECTOR_DATA_SIZE);
      sector[G3_OFF_CHECKSUM] = (uint8_t)sum;
      sector[G3_OFF_CHECKSUM + 1] = (uint8_t)(sum >> 8);
    } else {
      memcpy(buf, sector + ino, chunk);
    }
    buf += chunk; off += chunk; len -= chunk;
  }
  return len ? 1 : 0;
}

static int load(const char* path, size_t* n) {
  FILE* f = fopen(path, "rb");
  if (!f) { fprintf(stderr, "cannot open %s\n", path); return 1; }
  *n = fread(g_buf, 1, MAX_SAV + 1, f);
  fclose(f);
  if (*n < (size_t)G3_SLOT_BYTES || *n > MAX_SAV) { fprintf(stderr, "%s: bad size %zu\n", path, *n); return 1; }
  return 0;
}

static int evolve_one(const char* in, const char* out, int box, int bslot, uint16_t old_sp, uint16_t new_sp) {
  size_t n;
  assert(in && out && box >= 0 && bslot >= 0 && bslot < G3_IN_BOX);
  if (load(in, &n)) return 1;
  Gen3SaveInfo info;
  if (!gen3_parse_into(g_buf, (uint32_t)n, &info, g_sb1) || !info.sb1_ok) { fprintf(stderr, "%s: parse failed\n", in); return 1; }
  uint8_t rec[BOX_MON_BYTES];
  uint32_t off = box_mon_off(box, bslot);
  /* pc_rw's checksum sums 3968 B per section; the last PC section is shorter, so the
   * record must lie inside sections 5..12 (8 full sections). */
  assert(off + BOX_MON_BYTES <= 8u * 3968u);
  if (pc_rw(g_buf, info.slot, off, rec, 0)) { fprintf(stderr, "%s: PC read failed\n", in); return 1; }
  PkMon before;
  if (!pk_decode_mon(rec, false, &before) || before.species != old_sp) {
    fprintf(stderr, "%s: box%d.%d is species %u, expected %u\n", in, box + 1, bslot, before.species, old_sp);
    return 1;
  }
  int everstone = before.heldItem == EVERSTONE;
  pk_evolve(rec, new_sp, everstone != 0);
  pk_evolution_rename(rec, old_sp, new_sp);
  PkMon after;
  if (!pk_checksum_ok(rec) || !pk_decode_mon(rec, false, &after) || after.species != new_sp) {
    fprintf(stderr, "%s: evolved record invalid\n", in);
    return 1;
  }
  if (pc_rw(g_buf, info.slot, off, rec, 1)) { fprintf(stderr, "%s: PC write failed\n", in); return 1; }
  FILE* f = fopen(out, "wb");
  int wrote = f && fwrite(g_buf, 1, n, f) == n;
  int closed = f && fclose(f) == 0;   /* always closed, even after a short write */
  if (!wrote || !closed) { fprintf(stderr, "cannot write %s\n", out); return 1; }
  char nick[11]; int k = 0;
  for (; k < 10 && rec[8 + k] != 0xFF; k++) nick[k] = gen3_decode_char(rec[8 + k]);
  nick[k] = 0;
  printf("%s: slot %d box%d.%d %s(%u) -> %s(%u), nickname '%s', held %u%s\n",
         out, info.slot, box + 1, bslot, gen3_species_name(old_sp), old_sp, gen3_species_name(new_sp),
         new_sp, nick, before.heldItem, everstone ? " (Everstone cleared)" : "");
  return 0;
}

int main(int argc, char** argv) {
  if (argc != 5) { fprintf(stderr, "usage: mk_evo_fixture EM.sav FR.sav OUT_EM.sav OUT_FR.sav\n"); return 2; }
  if (evolve_one(argv[1], argv[3], 0, 0, 81, 64)) return 1;    /* Magnemite -> Kadabra */
  if (evolve_one(argv[2], argv[4], 0, 1, 41, 67)) return 1;    /* Zubat -> Machoke     */
  return 0;
}
