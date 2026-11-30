/*
 * Gen-3 trade genuineness data: the trade-evolution table and base-friendship.
 * Pure C (host-testable). Species in the save are INTERNAL Gen-3 indices; the
 * table below is written in NATIONAL dex numbers (readable/verifiable) and
 * converted via pk_national_no (data_tables.c), so it works for both the
 * identity-mapped Kanto/Johto species and the Hoenn-reordered ones (Clamperl).
 */
#include "trade.h"
#include "data_tables.h"   /* pk_national_no */
#include "gen3_save.h"     /* sizes, gen3_find_section/checksum, section ids */
#include "gen3_mon.h"      /* PkMon, pk_decode_mon, pk_read_party_auto, pk_set_friendship, pk_evolve */
#include "gen3_box.h"      /* G3_TOTAL_BOXES, G3_IN_BOX, pk_resolve (box->party tail) */
#include <string.h>
#include <assert.h>

/* Item ids verified against the decomp item table:
 *   King's Rock 187, DeepSeaTooth 192, DeepSeaScale 193,
 *   Metal Coat 199, Dragon Scale 201, Up-Grade 218. */
typedef struct { uint16_t from_nat, item, to_nat; } TradeEvo;

static const TradeEvo k_trade_evos[] = {
  { 64,   0,  65},  /* Kadabra              -> Alakazam */
  { 67,   0,  68},  /* Machoke              -> Machamp  */
  { 75,   0,  76},  /* Graveler             -> Golem    */
  { 93,   0,  94},  /* Haunter              -> Gengar   */
  { 61, 187, 186},  /* Poliwhirl + King's Rock  -> Politoed */
  { 79, 187, 199},  /* Slowpoke  + King's Rock  -> Slowking */
  { 95, 199, 208},  /* Onix      + Metal Coat   -> Steelix  */
  {123, 199, 212},  /* Scyther   + Metal Coat   -> Scizor   */
  {117, 201, 230},  /* Seadra    + Dragon Scale -> Kingdra  */
  {137, 218, 233},  /* Porygon   + Up-Grade     -> Porygon2 */
  {366, 192, 367},  /* Clamperl  + DeepSeaTooth -> Huntail  */
  {366, 193, 368},  /* Clamperl  + DeepSeaScale -> Gorebyss */
};

static uint16_t internal_from_national(uint16_t nat) {
  if (nat == 0) return 0;
  if (nat <= 251) return nat;                          /* Kanto/Johto: identity */
  for (uint16_t i = 1; i <= 411; i++)
    if (pk_national_no(i) == nat) return i;
  return 0;
}

uint16_t trade_evolution(uint16_t species, uint16_t held_item, bool* consume_item) {
  if (consume_item) *consume_item = false;
  uint16_t nat = pk_national_no(species);
  if (nat == 0) return 0;
  for (unsigned i = 0; i < sizeof(k_trade_evos) / sizeof(k_trade_evos[0]); i++) {
    const TradeEvo* t = &k_trade_evos[i];
    if (t->from_nat == nat && (t->item == 0 || t->item == held_item)) {
      if (consume_item) *consume_item = (t->item != 0);
      return internal_from_national(t->to_nat);
    }
  }
  return 0;
}

uint8_t species_base_friendship(uint16_t species) {
  (void)species;
  /* A Gen-3 TRADE resets a received non-egg mon's friendship to a HARDCODED 70 for
   * EVERY species (pokeemerald src/trade.c TradeMons: `friendship = 70`) — it does
   * NOT consult the species' base friendship. Keep this a constant 70; do NOT add a
   * per-species base table (that would DIVERGE from the games). Eggs are never received
   * (trade_read_core rejects them), so the real game's !IS_EGG guard is moot here. */
  return 70;
}

/* ===================== genuine-trade save mutations ===================== */

#define TRADE_MON_SIZE      100
#define GAME_STAT_TRADES    21          /* same index in R/S, Emerald, FRLG */
/* Pokedex lives at SaveBlock2 + 0x18; owned/seen are +0x10/+0x44 within it. */
#define SB2_DEX_OWNED_OFF   (0x18 + 0x10)   /* = 0x28 */
#define SB2_DEX_SEEN_OFF    (0x18 + 0x44)   /* = 0x5C */

bool trade_layout(TradeGame g, TradeLayout* o) {
  switch (g) {
    case TG_RS:      o->party_count_off=0x234; o->party_off=0x238; o->gamestats_off=0x1540; o->seen1_off=0x938; o->seen2_off=0x3A8C; return true;
    case TG_EMERALD: o->party_count_off=0x234; o->party_off=0x238; o->gamestats_off=0x159C; o->seen1_off=0x988; o->seen2_off=0x3B24; return true;
    case TG_FRLG:    o->party_count_off=0x034; o->party_off=0x038; o->gamestats_off=0x1200; o->seen1_off=0x5F8; o->seen2_off=0x3A18; return true;
    default:         return false;
  }
}

const char* trade_game_name(TradeGame g) {
  switch (g) { case TG_RS: return "Ruby/Sapphire"; case TG_EMERALD: return "Emerald";
               case TG_FRLG: return "FireRed/LeafGreen"; default: return "Unknown"; }
}

TradeGame trade_detect_game(const uint8_t* save, int slot, const uint8_t* sb1) {
  bool is_frlg = false;
  PkMon tmp[6];
  pk_read_party_auto(sb1, tmp, &is_frlg);
  if (is_frlg) return TG_FRLG;                                  /* FRLG party @ 0x34 */
  /* RSE: the game checksums SaveBlock2 over sizeof(SaveBlock2): RS 0x890, Emerald
   * 0xF2C (FRLG's is 0xF24 -- NOT Emerald's: a save with Battle Frontier data in
   * 0xF24..0xF2B fails a 0xF24 check and was hidden from the trade picker). */
  if (gen3_section_checksum_ok(save, slot, G3_SID_SAVEBLOCK2, 0x0890)) return TG_RS;
  if (gen3_section_checksum_ok(save, slot, G3_SID_SAVEBLOCK2, 0x0F2C)) return TG_EMERALD;
  return TG_UNKNOWN;
}

/* Pointer into the physical sector backing a SaveBlock1 logical offset. */
static uint8_t* sb1_ptr(uint8_t* save, int slot, uint32_t off) {
  int sec = (int)(off / G3_SECTOR_DATA_SIZE);
  uint32_t within = off % G3_SECTOR_DATA_SIZE;
  int s = gen3_find_section(save, slot, G3_SID_SAVEBLOCK1_START + sec);
  if (s < 0) return 0;
  return save + (uint32_t)slot * G3_SLOT_BYTES + (uint32_t)s * G3_SECTOR_SIZE + within;
}
static uint8_t* sb2_ptr(uint8_t* save, int slot, uint32_t off) {
  int s = gen3_find_section(save, slot, G3_SID_SAVEBLOCK2);
  if (s < 0) return 0;
  return save + (uint32_t)slot * G3_SLOT_BYTES + (uint32_t)s * G3_SECTOR_SIZE + off;
}

uint32_t trade_encryption_key(const uint8_t* save, int slot, TradeGame g) {
  uint32_t off;
  if (g == TG_EMERALD)   off = 0x00AC;   /* SaveBlock2.encryptionKey */
  else if (g == TG_FRLG) off = 0x0F20;
  else                   return 0;       /* Ruby/Sapphire: no security key */
  const uint8_t* p = sb2_ptr((uint8_t*)save, slot, off);
  if (!p) return 0;
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void set_bit(uint8_t* base, uint16_t idx0) {        /* idx0 = national-1 */
  if (base) base[idx0 >> 3] |= (uint8_t)(1u << (idx0 & 7));
}
/* Recompute a touched section's footer checksum over the full 3968 data region.
 * Correct only when the section is zero-padded past its real data — guaranteed by
 * trade_sections_safe(), checked before any edit. */
static void recompute_section(uint8_t* save, int slot, int section_id) {
  int s = gen3_find_section(save, slot, section_id);
  if (s < 0) return;
  uint8_t* sec = save + (uint32_t)slot * G3_SLOT_BYTES + (uint32_t)s * G3_SECTOR_SIZE;
  uint16_t cs = gen3_checksum(sec, G3_SECTOR_DATA_SIZE);
  sec[G3_OFF_CHECKSUM]     = (uint8_t)cs;
  sec[G3_OFF_CHECKSUM + 1] = (uint8_t)(cs >> 8);
}

bool trade_sections_safe(const uint8_t* save, int slot) {
  /* Sections 1,2 are full (always 0xF80); 0 (SaveBlock2) and 4 (last SaveBlock1)
   * are partial — confirm their padding is zero so a recompute-over-3968 matches. */
  static const int ids[] = {0, 1, 2, 4};
  for (unsigned i = 0; i < sizeof(ids)/sizeof(ids[0]); i++)
    if (!gen3_section_checksum_ok(save, slot, ids[i], G3_SECTOR_DATA_SIZE)) return false;
  return true;
}

/* ---- helpers shared by party and PC-box trades --------------------------- */

/* Logical byte offset of one PC-box slot inside reassembled PokemonStorage. */
#define PC_BOX_MON_OFF(box, bslot) \
  (0x0004u + ((uint32_t)(box) * G3_IN_BOX + (uint32_t)(bslot)) * 80u)

static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static void wr16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t* p, uint32_t v) {
  p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* Copy `len` bytes at logical PC-storage offset `off` to/from the raw save. A box
 * record (80 B) can straddle the 3968-byte section boundary, so walk sections 5..13
 * (they're never contiguous in the image). Mirrors main.c's pc_read_range, both
 * directions. Returns false if the range runs past PC storage / a section is
 * missing. */
static bool pc_range(uint8_t* save, int slot, uint32_t off, uint32_t len,
                     uint8_t* buf, bool write) {
  const uint32_t nsec = (uint32_t)(G3_SID_PKMN_STORAGE_END - G3_SID_PKMN_STORAGE_START + 1);
  while (len) {
    uint32_t sec = off / G3_SECTOR_DATA_SIZE;
    uint32_t ino = off % G3_SECTOR_DATA_SIZE;
    if (sec >= nsec) return false;
    int s = gen3_find_section(save, slot, G3_SID_PKMN_STORAGE_START + (int)sec);
    if (s < 0) return false;
    uint8_t* sd = save + (uint32_t)slot * G3_SLOT_BYTES + (uint32_t)s * G3_SECTOR_SIZE + ino;
    uint32_t chunk = G3_SECTOR_DATA_SIZE - ino;
    if (chunk > len) chunk = len;
    if (write) memcpy(sd, buf, chunk); else memcpy(buf, sd, chunk);
    buf += chunk; off += chunk; len -= chunk;
  }
  return true;
}

/* Build a 100-byte party record from an 80-byte box core: copy the core, then write
 * the plaintext battle-stats tail the way the game stores it for a party mon (level
 * + the 6 stats from pk_resolve, full HP, no status, no mail). */
static void build_party_from_core(const uint8_t* core80, uint8_t out100[100]) {
  memcpy(out100, core80, 80);
  memset(out100 + 80, 0, 20);
  PkMon p;
  if (!pk_decode_mon(core80, false, &p)) return;   /* leaves a zero tail */
  pk_resolve(&p);                                   /* computes level + the 6 stats */
  wr32(out100 + 0x50, 0);                /* status: none                       */
  out100[0x54] = p.level;               /* level                              */
  out100[0x55] = 0xFF;                  /* mail: MAIL_NONE                    */
  wr16(out100 + 0x56, p.stats[PK_HP]);  /* current HP = max                   */
  wr16(out100 + 0x58, p.stats[PK_HP]);  /* maxHP                              */
  wr16(out100 + 0x5A, p.stats[PK_ATK]);
  wr16(out100 + 0x5C, p.stats[PK_DEF]);
  wr16(out100 + 0x5E, p.stats[PK_SPE]);
  wr16(out100 + 0x60, p.stats[PK_SPA]);
  wr16(out100 + 0x62, p.stats[PK_SPD]);
}

/* CalculateMonStats on evolution (pokeemerald src/pokemon.c): a party record's stats
 * tail must be recomputed for the NEW species. `rec` already holds the evolved 80-byte
 * core in [0..79] and the PRE-evolution battle-stats tail in [0x54..0x62]. Recompute
 * maxHP + the 5 stats from the evolved species and adjust current HP by the max-HP
 * delta (a fainted mon stays fainted); level is re-derived from EXP (unchanged), and
 * status/mail are preserved. Only for a party destination whose source carried a tail. */
static void recompute_party_tail_on_evolve(uint8_t* rec) {
  uint16_t old_max = rd16(rec + 0x58);
  uint16_t old_cur = rd16(rec + 0x56);
  PkMon np;
  if (!pk_decode_mon(rec, false, &np)) return;   /* decode the evolved core as a box mon */
  pk_resolve(&np);                                /* new-species level + 6 stats            */
  uint16_t new_max = np.stats[PK_HP];
  uint16_t new_cur;
  if (old_cur == 0 && old_max == 0)  new_cur = new_max;                              /* fresh   */
  else if (old_cur != 0)             new_cur = (uint16_t)(old_cur + new_max - old_max); /* +delta (no clamp, per decomp) */
  else                               new_cur = 0;                                    /* fainted */
  rec[0x54] = np.level;                           /* level unchanged (re-derived from EXP)  */
  wr16(rec + 0x56, new_cur);
  wr16(rec + 0x58, new_max);
  wr16(rec + 0x5A, np.stats[PK_ATK]);
  wr16(rec + 0x5C, np.stats[PK_DEF]);
  wr16(rec + 0x5E, np.stats[PK_SPE]);
  wr16(rec + 0x60, np.stats[PK_SPA]);
  wr16(rec + 0x62, np.stats[PK_SPD]);
}

/* Set the receiver Pokedex seen (3 copies) + caught (1) bits for one species. */
static void set_dex_species(uint8_t* save, int slot, const TradeLayout* L, uint16_t species) {
  uint16_t nat = pk_national_no(species);
  if (!nat) return;
  uint16_t i0 = (uint16_t)(nat - 1);
  set_bit(sb2_ptr(save, slot, SB2_DEX_OWNED_OFF), i0);
  set_bit(sb2_ptr(save, slot, SB2_DEX_SEEN_OFF),  i0);
  set_bit(sb1_ptr(save, slot, L->seen1_off), i0);
  set_bit(sb1_ptr(save, slot, L->seen2_off), i0);
}

/* The save-wide genuine effects. Pokedex: the real game registers the RECEIVED species
 * seen+caught on receipt (UpdatePokedexForReceivedMon), and — if it trade-evolves — the
 * evolution scene registers the EVOLVED species too, so BOTH end up flagged. Trade
 * game-stat: +1 capped at 0xFFFFFF (IncrementGameStat); R/S plaintext, Emerald/FRLG
 * XOR'd with the SaveBlock2 key. Does NOT recompute checksums — the caller does that
 * for every touched section after placing the mon. */
static void apply_received_save_effects(uint8_t* save, int slot, TradeGame g,
                                        uint16_t received_species, uint16_t final_species) {
  TradeLayout L;
  if (!trade_layout(g, &L)) return;
  set_dex_species(save, slot, &L, received_species);
  if (final_species != received_species) set_dex_species(save, slot, &L, final_species);
  uint32_t key = trade_encryption_key(save, slot, g);
  uint8_t* gs = sb1_ptr(save, slot, (uint32_t)(L.gamestats_off + GAME_STAT_TRADES * 4));
  if (gs) {
    uint32_t v = ((uint32_t)gs[0] | ((uint32_t)gs[1] << 8) |
                  ((uint32_t)gs[2] << 16) | ((uint32_t)gs[3] << 24)) ^ key;   /* decrypt      */
    if (v < 0xFFFFFFu) v++;                                                    /* cap 0xFFFFFF  */
    v ^= key;                                                                 /* re-encrypt    */
    gs[0] = (uint8_t)v; gs[1] = (uint8_t)(v >> 8); gs[2] = (uint8_t)(v >> 16); gs[3] = (uint8_t)(v >> 24);
  }
}

bool trade_apply_received(uint8_t* save, int slot, TradeGame g, int pslot,
                          uint16_t* out_final_species, bool* out_evolved) {
  TradeLayout L;
  if (!trade_layout(g, &L)) return false;
  if (pslot < 0 || pslot >= 6) return false;

  uint8_t* rec = sb1_ptr(save, slot, (uint32_t)(L.party_off + pslot * TRADE_MON_SIZE));
  if (!rec) return false;

  PkMon p;
  if (!pk_decode_mon(rec, true, &p)) return false;   /* empty/bad slot */

  /* friendship -> 70 (hardcoded on trade) */
  pk_set_friendship(rec, species_base_friendship(p.species));

  /* trade evolution: change species, rename to the new species (EvolutionRenameMon),
   * and recompute the battle-stats tail (CalculateMonStats). */
  bool consume = false, evolved = false;
  uint16_t evo = trade_evolution(p.species, p.heldItem, &consume);
  uint16_t final_species = p.species;
  if (evo) {
    pk_evolve(rec, evo, consume);
    pk_evolution_rename(rec, p.species, evo);
    recompute_party_tail_on_evolve(rec);
    final_species = evo; evolved = true;
  }

  apply_received_save_effects(save, slot, g, p.species, final_species);

  /* recompute every touched section: 0 (dex SB2), 1 (party + seen1), 2 (gameStats),
   * 4 (seen2). party_off/seen1 are in section 1; gameStats in 2; seen2 in 4. */
  recompute_section(save, slot, 0);
  recompute_section(save, slot, 1);
  recompute_section(save, slot, 2);
  recompute_section(save, slot, 4);

  if (out_final_species) *out_final_species = final_species;
  if (out_evolved)       *out_evolved = evolved;
  return true;
}

bool trade_place_mon(uint8_t* save, int slot, TradeGame g, int pslot, const uint8_t* mon100) {
  TradeLayout L;
  if (!trade_layout(g, &L)) return false;
  if (pslot < 0 || pslot >= 6) return false;
  uint8_t* rec = sb1_ptr(save, slot, (uint32_t)(L.party_off + pslot * TRADE_MON_SIZE));
  if (!rec) return false;
  memcpy(rec, mon100, TRADE_MON_SIZE);   /* section checksum recomputed by trade_apply_received */
  return true;
}

/* ===================== party-or-PC-box trade endpoints =================== */

/* The PC-storage section(s) one box slot's 80 bytes land in (1 or 2). */
static void box_sections(const TradeLoc* loc, int* s0, int* s1) {
  uint32_t off = PC_BOX_MON_OFF(loc->box, loc->bslot);
  *s0 = G3_SID_PKMN_STORAGE_START + (int)(off / G3_SECTOR_DATA_SIZE);
  *s1 = G3_SID_PKMN_STORAGE_START + (int)((off + 80u - 1u) / G3_SECTOR_DATA_SIZE);
}

bool trade_sections_safe_loc(const uint8_t* save, int slot, const TradeLoc* loc) {
  if (!trade_sections_safe(save, slot)) return false;   /* the always-touched 0,1,2,4 */
  if (loc->kind == TLOC_BOX) {
    if (loc->box >= G3_TOTAL_BOXES || loc->bslot >= G3_IN_BOX) return false;
    int s0, s1; box_sections(loc, &s0, &s1);
    if (!gen3_section_checksum_ok(save, slot, s0, G3_SECTOR_DATA_SIZE)) return false;
    if (s1 != s0 && !gen3_section_checksum_ok(save, slot, s1, G3_SECTOR_DATA_SIZE)) return false;
  }
  return true;
}

bool trade_read_core(const uint8_t* save, int slot, TradeGame g, const TradeLoc* loc,
                     uint8_t out_rec[100], bool* out_has_tail, uint16_t* out_species) {
  TradeLayout L;
  if (!trade_layout(g, &L)) return false;
  PkMon p;
  if (loc->kind == TLOC_PARTY) {
    if (loc->pslot >= 6) return false;
    const uint8_t* rec = sb1_ptr((uint8_t*)save, slot,
                                 (uint32_t)(L.party_off + loc->pslot * TRADE_MON_SIZE));
    if (!rec) return false;
    if (!pk_decode_mon(rec, true, &p) || p.species == 0 || p.isEgg || p.isBadEgg) return false;
    memcpy(out_rec, rec, TRADE_MON_SIZE);
    if (out_has_tail) *out_has_tail = true;
  } else {
    if (loc->box >= G3_TOTAL_BOXES || loc->bslot >= G3_IN_BOX) return false;
    uint8_t core[80];
    if (!pc_range((uint8_t*)save, slot, PC_BOX_MON_OFF(loc->box, loc->bslot), 80, core, false))
      return false;
    if (!pk_decode_mon(core, false, &p) || p.species == 0 || p.isEgg || p.isBadEgg) return false;
    memcpy(out_rec, core, 80);
    memset(out_rec + 80, 0, TRADE_MON_SIZE - 80);
    if (out_has_tail) *out_has_tail = false;
  }
  if (out_species) *out_species = p.species;
  return true;
}

bool trade_receive_at(uint8_t* save, int slot, TradeGame g, const TradeLoc* loc,
                      const uint8_t foreign[100], bool foreign_has_tail,
                      uint16_t* out_final_species, bool* out_evolved) {
  TradeLayout L;
  if (!trade_layout(g, &L)) return false;

  /* Friendship + trade-evolution act on the mon's own self-contained 80-byte core,
   * so a box record that straddles a section boundary is edited correctly (no
   * in-place edit through a non-contiguous pointer). */
  uint8_t core[80];
  memcpy(core, foreign, 80);
  PkMon p;
  if (!pk_decode_mon(core, false, &p)) return false;
  pk_set_friendship(core, species_base_friendship(p.species));
  bool consume = false, evolved = false;
  uint16_t final_species = p.species;
  uint16_t evo = trade_evolution(p.species, p.heldItem, &consume);
  if (evo) {
    pk_evolve(core, evo, consume);
    pk_evolution_rename(core, p.species, evo);   /* rename to the new species (EvolutionRenameMon) */
    final_species = evo; evolved = true;
  }

  if (loc->kind == TLOC_PARTY) {
    if (loc->pslot >= 6) return false;
    uint8_t* rec = sb1_ptr(save, slot, (uint32_t)(L.party_off + loc->pslot * TRADE_MON_SIZE));
    if (!rec) return false;
    if (foreign_has_tail) {
      /* Party source: keep its verbatim battle-stats tail (byte-identical to the
       * validated party<->party path), with the post-friendship/evo/rename core spliced
       * in (those only touch the first 80 bytes)... */
      memcpy(rec, foreign, TRADE_MON_SIZE);
      memcpy(rec, core, 80);
      /* ...except an EVOLVED mon must recompute its stats for the new species. */
      if (evolved) recompute_party_tail_on_evolve(rec);
    } else {
      uint8_t built[TRADE_MON_SIZE];
      build_party_from_core(core, built);   /* box source -> computed tail (already evolved) */
      memcpy(rec, built, TRADE_MON_SIZE);
    }
  } else {
    if (loc->box >= G3_TOTAL_BOXES || loc->bslot >= G3_IN_BOX) return false;
    if (!pc_range(save, slot, PC_BOX_MON_OFF(loc->box, loc->bslot), 80, core, true))
      return false;   /* write the 80-byte core into the box slot */
  }

  apply_received_save_effects(save, slot, g, p.species, final_species);

  /* recompute every touched section: dex SB2 (0), seen1 (1), gameStats (2),
   * seen2 (4) are always touched; a box destination also rewrote its PC section(s). */
  recompute_section(save, slot, 0);
  recompute_section(save, slot, 1);
  recompute_section(save, slot, 2);
  recompute_section(save, slot, 4);
  if (loc->kind == TLOC_BOX) {
    int s0, s1; box_sections(loc, &s0, &s1);
    recompute_section(save, slot, s0);
    if (s1 != s0) recompute_section(save, slot, s1);
  }

  if (out_final_species) *out_final_species = final_species;
  if (out_evolved)       *out_evolved = evolved;
  return true;
}

bool trade_loc_eq(const TradeLoc* a, const TradeLoc* b) {
  assert(a != NULL);
  assert(b != NULL);
  if (a->kind != b->kind) return false;
  if (a->kind == TLOC_PARTY) return a->pslot == b->pslot;
  return a->box == b->box && a->bslot == b->bslot;
}

int trade_preview_party(TradeGame g, const uint8_t* sb1, uint16_t sp[6], uint8_t lv[6]) {
  assert(sb1 != NULL);
  assert(sp != NULL && lv != NULL);
  TradeLayout L;
  if (!trade_layout(g, &L)) return 0;
  int cnt = sb1[L.party_count_off];
  if (cnt > 6) cnt = 6;
  int n = 0;
  for (int i = 0; i < cnt; i++) {
    PkMon m;
    if (!pk_decode_mon(sb1 + L.party_off + i * 100, true, &m)) continue;
    if (m.isBadEgg)    sp[n] = TRADE_PV_BAD;
    else if (m.isEgg)  sp[n] = TRADE_PV_EGG;
    else if (m.species) sp[n] = m.species;
    else continue;
    lv[n] = m.level;
    n++;
  }
  return n;
}

/* Next path byte, folding case and collapsing "//"; a trailing '/' reads as the end. */
static int path_next(const char** pp) {
  const char* p = *pp;
  while (*p == '/' && (p[1] == '/' || p[1] == 0)) p++;
  int c = (unsigned char)*p;
  if (c) p++;
  *pp = p;
  return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

bool trade_path_same(const char* a, const char* b) {
  assert(a != NULL);
  assert(b != NULL);
  for (;;) {
    int ca = path_next(&a), cb = path_next(&b);
    if (ca != cb) return false;
    if (ca == 0) return true;
  }
}
