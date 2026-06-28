#ifndef TEAM_PREFS_H
#define TEAM_PREFS_H

#include <stdint.h>
#include <stdbool.h>
#include "gen3_save.h"

/* Persistent memory of which Pokemon a player chose to register into the secret
 * base, so the picker can pre-fill those choices next time instead of making you
 * re-select. Stored on the SD card as JSON, keyed per game type + player name +
 * player ID. The chosen mons may come from the live party OR the PC boxes.
 *
 * Each stored mon carries its PID (personality value): a 32-bit per-Pokemon id
 * that is unique and immutable, so a remembered choice is found again even after
 * the mon is moved between the party and boxes. tp_team_has matches by PID; it
 * falls back to species+nickname only for old PID-less records (which were
 * party-only, so that fallback is restricted to party slots).
 *
 * parse/serialize/find/team_has/set_team are pure (operate on in-memory state and
 * caller buffers) so they can be unit-tested on the host; tp_init/tp_save are
 * thin SD-card wrappers (compiled out when TP_HOST is defined).
 *
 * tp_apply/tp_update remain (party-only, matched by species+nick) for the host
 * tests and legacy callers, but the live picker uses tp_team_has/tp_set_team. */

#define TP_MAX_TEAMS 24
#define TP_MAX_MON   6
#define TP_NICK_LEN  11   /* 10 chars + NUL */
#define TP_TRN_LEN   8    /* 7 chars + NUL  */

typedef struct {
  uint16_t species;
  char     nick[TP_NICK_LEN];
  uint8_t  chosen;        /* 1 = registered into secret base, 0 = omitted */
  uint32_t pid;           /* personality value (unique per mon); 0 = legacy/unknown */
} TpMon;

typedef struct {
  uint8_t  used;
  uint8_t  game;          /* 0 Emerald, 1 Ruby, 2 Sapphire, 3 Ruby/Sapp */
  char     trainer[TP_TRN_LEN];
  uint16_t tid_public;
  uint16_t tid_secret;
  uint8_t  n;
  TpMon    mon[TP_MAX_MON];
} TpTeam;

/* ---- pure (host-testable) ---------------------------------------------- */

void tp_reset(void);                            /* clear the in-memory store */
int  tp_parse(const char* text, int len);       /* load store from JSON, -> #teams */
int  tp_serialize(char* buf, int cap);          /* dump store to JSON, -> length    */

/* Find a saved team for this (game, trainer, public id), or NULL. */
const TpTeam* tp_find(uint8_t game, const char* trainer, uint16_t tid_public);

/* Pre-fill chk[0..dp->count-1] from saved choices (default true = chosen);
 * a mon with no saved record stays chosen. `t` may be NULL (all default). */
void tp_apply(const TpTeam* t, const Gen3DisplayParty* dp, bool chk[6]);

/* Upsert this team's selection (FIFO-evicts the oldest if the store is full). */
void tp_update(uint8_t game, const char* trainer, uint16_t tid_public,
               uint16_t tid_secret, const Gen3DisplayParty* dp, const bool chk[6]);

/* True if the mon (pid / species / nick) is one of this team's CHOSEN entries.
 * Matches by PID when the stored entry has one (so it survives party<->box moves);
 * otherwise (legacy PID-less entry) falls back to species+nick unless `pid_only`.
 * Pass pid_only=true when scanning PC boxes so a legacy party-only record can't
 * spuriously claim a box mon that merely shares a species+nick. NULL team -> false. */
bool tp_team_has(const TpTeam* t, uint32_t pid, uint16_t species, const char* nick, bool pid_only);

/* Upsert this team's CHOSEN set directly from caller-built TpMon entries (each with
 * its PID). Replaces any previous record for this (game, trainer, tid_public).
 * FIFO-evicts the oldest if the store is full. n is clamped to TP_MAX_MON. */
void tp_set_team(uint8_t game, const char* trainer, uint16_t tid_public,
                 uint16_t tid_secret, const TpMon mons[], int n);

/* ---- SD-card backed (GBA only) ----------------------------------------- */

void tp_init(const char* path);    /* load store from a JSON file (clears if absent) */
bool tp_save(const char* path);    /* write store to a JSON file (RTC-stamped)       */

#endif /* TEAM_PREFS_H */
