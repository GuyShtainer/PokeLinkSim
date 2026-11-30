/*
 * Trade UI v2 pair list -- see tlist_core.h. Pure C: <stdint.h>, <string.h>, <assert.h>,
 * trade.h (trade_loc_eq, trade_game_name) and the species-name table only.
 */
#include <assert.h>
#include <string.h>
#include "tlist_core.h"
#include "gen3_names.h"

#define COLS 30

/* ---- tiny bounded string builders (no printf; the device build avoids it) ---- */
static int put_str(char* b, int n, int cap, const char* s) {
  assert(b && s && n >= 0 && n < cap);
  while (*s && n < cap - 1) b[n++] = *s++;
  b[n] = 0;
  return n;
}
static int put_int(char* b, int n, int cap, int v) {
  char t[8]; int k = 0;
  assert(b && n >= 0 && n < cap);
  if (v < 0) v = 0;
  do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v && k < 7);
  while (k && n < cap - 1) b[n++] = t[--k];
  b[n] = 0;
  return n;
}

void tl_init(TradeList* l) {
  assert(l);
  memset(l, 0, sizeof *l);
}

/* Does `loc` already sit on `side` of any row except `skip` (-1 = none)? */
static bool side_has(const TradeList* l, int side, const TradeLoc* loc, int skip) {
  assert(l && loc && (side == 0 || side == 1));
  for (int i = 0; i < l->n && i < TL_MAX; i++)
    if (i != skip && trade_loc_eq(&l->p[i].loc[side], loc)) return true;
  return false;
}

TlErr tl_add(TradeList* l, const TlPair* pair) {
  assert(l && pair);
  if (l->n >= TL_MAX) return TL_FULL;
  if (side_has(l, 0, &pair->loc[0], -1) || side_has(l, 1, &pair->loc[1], -1)) return TL_DUP;
  l->p[l->n++] = *pair;
  return TL_OK;
}

TlErr tl_set(TradeList* l, int i, int side, const TradeLoc* loc, uint16_t sp, uint8_t lv) {
  assert(l && loc);
  if (i < 0 || i >= l->n || (side != 0 && side != 1)) return TL_RANGE;
  if (side_has(l, side, loc, i)) return TL_DUP;
  l->p[i].loc[side] = *loc;
  l->p[i].sp[side] = sp;
  l->p[i].lv[side] = lv;
  return TL_OK;
}

TlErr tl_remove(TradeList* l, int i) {
  assert(l);
  if (i < 0 || i >= l->n) return TL_RANGE;
  for (int k = i; k < l->n - 1; k++) l->p[k] = l->p[k + 1];
  l->n--;
  memset(&l->p[l->n], 0, sizeof l->p[0]);
  return TL_OK;
}

int tl_find(const TradeList* l, int side, const TradeLoc* loc) {
  assert(l && loc && (side == 0 || side == 1));
  for (int i = 0; i < l->n && i < TL_MAX; i++)
    if (trade_loc_eq(&l->p[i].loc[side], loc)) return i;
  return -1;
}

int tl_locs(const TradeList* l, int side, TradeLoc out[TL_MAX]) {
  assert(l && out && (side == 0 || side == 1));
  int n = l->n < TL_MAX ? l->n : TL_MAX;
  for (int i = 0; i < n; i++) out[i] = l->p[i].loc[side];
  return n;
}

TlErr tl_valid(const TradeList* l) {
  assert(l);
  if (l->n == 0) return TL_EMPTY;
  if (l->n > TL_MAX) return TL_RANGE;
  for (int side = 0; side < 2; side++)
    for (int i = 0; i < l->n; i++)
      for (int k = i + 1; k < l->n; k++)
        if (trade_loc_eq(&l->p[i].loc[side], &l->p[k].loc[side])) return TL_DUP;
  return TL_OK;
}

/* "NAME Lxx" */
static int put_mon(char* b, int n, int cap, uint16_t sp, uint8_t lv) {
  n = put_str(b, n, cap, gen3_species_name(sp));
  n = put_str(b, n, cap, " L");
  return put_int(b, n, cap, lv);
}

static void label_body(const TradeList* l, int i, char* b, int n) {
  n = put_mon(b, n, 32, l->p[i].sp[0], l->p[i].lv[0]);
  n = put_str(b, n, 32, " > ");
  (void)put_mon(b, n, 32, l->p[i].sp[1], l->p[i].lv[1]);
  if (strlen(b) > COLS) b[COLS] = 0;
}

void tl_row_label(const TradeList* l, int i, char out[32]) {
  assert(l && out);
  out[0] = 0;
  if (i < 0 || i >= l->n) return;
  int n = put_int(out, 0, 32, i + 1);
  n = put_str(out, n, 32, " ");
  label_body(l, i, out, n);
}

void tl_confirm_label(const TradeList* l, int i, char out[32]) {
  assert(l && out);
  out[0] = 0;
  if (i < 0 || i >= l->n) return;
  label_body(l, i, out, 0);
}

void tl_evo_lines(uint16_t given_sp, uint16_t final_sp, const char* trainer,
                  const char* label, int saveno, char l1[31], char l2[31]) {
  assert(l1 && l2 && trainer && label);
  int n = put_str(l1, 0, 31, gen3_species_name(given_sp));
  n = put_str(l1, n, 31, " evolved into ");
  n = put_str(l1, n, 31, gen3_species_name(final_sp));
  (void)put_str(l1, n, 31, "!");
  n = put_str(l2, 0, 31, "It now lives in ");
  n = put_str(l2, n, 31, trainer);
  n = put_str(l2, n, 31, "'s ");
  n = put_str(l2, n, 31, label);
  n = put_str(l2, n, 31, " (save ");
  n = put_int(l2, n, 31, saveno);
  (void)put_str(l2, n, 31, ")");
}

/* ---- game label ---- */
static char up(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static bool has_ci(const char* s, const char* needle) {   /* needle is upper-case */
  size_t nl = strlen(needle);
  for (size_t i = 0; s[i]; i++) {
    size_t k = 0;
    while (k < nl && s[i + k] && up(s[i + k]) == needle[k]) k++;
    if (k == nl) return true;
  }
  return false;
}

typedef struct { const char* a; const char* b; const char* name; uint8_t game; } Hint;
static const Hint k_hints[] = {
  { "FIRE", "BPRE", "FireRed",   TG_FRLG },
  { "LEAF", "BPGE", "LeafGreen", TG_FRLG },
  { "RUBY", "AXVE", "Ruby",      TG_RS },
  { "SAPP", "AXPE", "Sapphire",  TG_RS },
  { "EMER", "BPEE", "Emerald",   TG_EMERALD },
};

const char* tl_game_label(uint8_t tgame, const char* fname) {
  if (fname) {
    for (unsigned i = 0; i < sizeof k_hints / sizeof k_hints[0]; i++) {
      const Hint* h = &k_hints[i];
      if (!has_ci(fname, h->a) && !has_ci(fname, h->b)) continue;
      if (h->game == tgame) return h->name;
      break;   /* first hint found disagrees: fall back to the save's own game */
    }
  }
  return trade_game_name((TradeGame)tgame);
}
