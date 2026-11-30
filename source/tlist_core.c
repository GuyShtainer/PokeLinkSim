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
  assert(n >= 0 && n < cap);
  return n;
}
/* put_str capped at m characters of s. */
static int put_str_n(char* b, int n, int cap, const char* s, int m) {
  assert(b && s && n >= 0 && n < cap && m >= 0);
  while (*s && m > 0 && n < cap - 1) { b[n++] = *s++; m--; }
  b[n] = 0;
  assert(n >= 0 && n < cap);
  return n;
}
static int ndig(int v) {
  int k = 1;
  assert(v >= 0);
  while (v >= 10 && k < 7) { v /= 10; k++; }
  return k;
}
static int put_int(char* b, int n, int cap, int v) {
  char t[8]; int k = 0;
  assert(b && n >= 0 && n < cap);
  if (v < 0) v = 0;
  do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v && k < 7);
  while (k && n < cap - 1) b[n++] = t[--k];
  b[n] = 0;
  assert(n >= 0 && n < cap && k >= 0);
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

/* "NAME Lxx", the name cut to nm chars so the level is never cut. */
static int put_mon(char* b, int n, int cap, uint16_t sp, uint8_t lv, int nm) {
  assert(b && n >= 0 && n < cap && nm >= 0);
  n = put_str_n(b, n, cap, gen3_species_name(sp), nm);
  n = put_str(b, n, cap, " L");
  n = put_int(b, n, cap, lv);
  assert(n < cap);
  return n;
}

/* n = prefix length already in b (the "N " row index). The names share what the fixed
 * parts leave of COLS: a short name gives its spare room to the other; worst case
 * (10-char names + L100 + "9 ") keeps >= 7 each. The level is never cut. */
static void label_body(const TradeList* l, int i, char* b, int n) {
  assert(l && b && i >= 0 && i < l->n && n >= 0 && n < 32);
  int fixed = n + 2 + ndig(l->p[i].lv[0]) + 3 + 2 + ndig(l->p[i].lv[1]);
  int avail = COLS - fixed, half = avail / 2;
  int w0 = (int)strlen(gen3_species_name(l->p[i].sp[0]));
  int w1 = (int)strlen(gen3_species_name(l->p[i].sp[1]));
  int nm0 = half, nm1 = half;
  if (w0 + w1 <= avail) { nm0 = w0; nm1 = w1; }
  else if (w0 <= half) { nm0 = w0; nm1 = avail - w0; }
  else if (w1 <= half) { nm1 = w1; nm0 = avail - w1; }
  if (nm0 < 1) nm0 = 1;
  if (nm1 < 1) nm1 = 1;
  n = put_mon(b, n, 32, l->p[i].sp[0], l->p[i].lv[0], nm0);
  n = put_str(b, n, 32, " > ");
  n = put_mon(b, n, 32, l->p[i].sp[1], l->p[i].lv[1], nm1);
  assert(n <= COLS);
}

void tl_row_label(const TradeList* l, int i, char out[32]) {
  assert(l && out && l->n >= 0 && l->n <= TL_MAX);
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
  /* "Save N: <trainer>'s <label>": trainer kept whole (<= 7), only the game label is cut */
  n = put_str(l2, 0, 31, "Save ");
  n = put_int(l2, n, 31, saveno);
  n = put_str(l2, n, 31, ": ");
  n = put_str_n(l2, n, 31, trainer, 30 - n);
  n = put_str(l2, n, 31, "'s ");
  int room = 30 - n;
  if (room < 0) room = 0;
  (void)put_str_n(l2, n, 31, label, room);
}

int tl_given_mismatch(const TradeList* l, const uint16_t givenA[], const uint16_t givenB[], int n) {
  assert(l && givenA && givenB);
  if (n != l->n || n < 1 || n > TL_MAX) return 0;
  for (int i = 0; i < n; i++)
    if (givenA[i] != l->p[i].sp[0] || givenB[i] != l->p[i].sp[1]) return i;
  return -1;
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

/* 4-column game tag for list rows: tl_game_label's result, shortened. Same tags as the
 * Gen-3 mix list (Emer/Ruby/Sapp/R/S) plus FRed/LGrn/FRLG. Never longer than 4 characters. */
const char* tl_game_tag4(uint8_t tgame, const char* fname) {
  static const struct { const char* label; const char* tag; } k_tags[] = {
    { "Emerald", "Emer" }, { "FireRed", "FRed" }, { "LeafGreen", "LGrn" }, { "Ruby", "Ruby" },
    { "Sapphire", "Sapp" }, { "FireRed/LeafGreen", "FRLG" }, { "Ruby/Sapphire", "R/S" },
  };
  const char* lab = tl_game_label(tgame, fname);
  for (unsigned i = 0; i < sizeof k_tags / sizeof k_tags[0]; i++)
    if (!strcmp(lab, k_tags[i].label)) return k_tags[i].tag;
  return "?";
}
