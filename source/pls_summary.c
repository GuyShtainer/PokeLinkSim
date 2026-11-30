/*
 * Game-faithful paged Pokemon summary (VIEW-ONLY) for PokeLinkSim. A port of
 * PokeDNA's pdna_summary cards, view side only (no edit mode, no reroll row, no Deoxys
 * forme, no GB-origin stamp): 9 cards, previous/next-mon navigation, and the 64x64 battle
 * sprite out of the user's own ROM, animated by species family and flipped front/back with
 * SELECT. Without a ROM (or when the sprite cannot be read) the portrait is the 32x32 icon
 * the caller supplies, exactly as before. Pure Mode-3 (no OBJ); callers with the box OBJ
 * layer up suspend it around this.
 *
 *   cards: 0 INFO  1 SKILLS  2 IVs  3 EVs  4 BATTLE MOVES  5 CONTEST MOVES
 *          6 ORIGIN  7 CONDITION  8 RIBBONS
 */
#include <tonc.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>

#include "pls_summary.h"
#include "ui.h"
#include "gen3_mon.h"
#include "gen3_box.h"      /* pk_resolve (caller already resolves; included for completeness) */
#include "data_tables.h"
#include "art_draw.h"      /* art_icon32: the registered ROM's icon (NULL path) */
#include "artbuf.h"
#include "rom_art.h"
#include "rom_sprite.h"
#include "mon_anim.h"
#include "app_config.h"

#define NCARDS 9
#define INFO_W 138          /* card column: x 98..236 */

#define C_HDR  UI_TITLE
#define C_KEY  UI_DIRCLR
#define C_VAL  UI_TEXT
#define C_HOT  UI_WARN

/* ---- verbatim from PokeDNA @ce6b63d4 (one tools/port_check.sh row each) ------------------ */
#define GC_CATEGORY_COUNT 5   /* gen3_contest.h: Cool/Beauty/Cute/Smart/Tough */
static inline uint8_t gc_ribbon_get(uint32_t ribbons, int category) {   /* 0..4, clamped */
  if (category < 0 || category >= GC_CATEGORY_COUNT) return 0;
  return (uint8_t)((ribbons >> (category * 3)) & 0x7u);
}
/* Gen-3 origin-game id -> name. */
const char* pk_metgame_name(uint8_t g) {
  switch (g) {
    case 1: return "Sapphire"; case 2: return "Ruby";   case 3: return "Emerald";
    case 4: return "FireRed";  case 5: return "LeafGreen"; case 15: return "Colo/XD";
    default: return "?";
  }
}
/* sine LUT scaled to +/-64 over a 16-step period */
static const signed char SIN16[16] = { 0, 24, 45, 59, 64, 59, 45, 24, 0, -24, -45, -59, -64, -59, -45, -24 };
static int isin(int i) { return SIN16[i & 15]; }

#define ENT 24                          /* entrance length (frames); after it, a gentle float */
/* The species' Emerald front-animation family as a procedural pose over frame t:
 * wx/sy = drawn width/height (64 = natural), dx/dy = pixel offset. Plays once, then
 * settles to a uniform idle float — matching the real game's intro-then-static. */
static void portrait_params(int fam, int t, int* wx, int* sy, int* dx, int* dy) {
  *wx = 64; *sy = 64; *dx = 0; *dy = 0;
  if (t >= ENT) { *dy = isin((t - ENT) >> 1) / 32; return; }      /* idle float ~ +/-2 px */
  int dk = (ENT - t) * 64 / ENT;                                   /* decay 64..~2 */
  switch (fam) {
    case 0: { int s = (isin(t * 2 + 12) * 12 * dk) >> 12; *sy = 64 + s; *wx = 64 - s / 2; } break;   /* squish & bounce */
    case 1: { int s = (isin(t * 2 + 12) * 14 * dk) >> 12; *sy = 64 - s; *wx = 64 + s / 2; } break;   /* stretch (tall first) */
    case 2: { *dy = (isin(t * 3) * 5 * dk) >> 12; } break;                                            /* v-shake */
    case 3: { *dx = (isin(t * 3) * 6 * dk) >> 12; } break;                                            /* h-shake */
    case 4: { int g = (dk * 18) >> 6; *wx = 64 - g; *sy = 64 - g; *dx = (isin(t * 3) * 3) >> 6; } break; /* grow + vibrate */
    case 5: { int s = (isin(t * 2) * 14 * dk) >> 12; *wx = 64 - s; *sy = 64 - s; } break;             /* shrink-grow pulse */
    case 6: { *dy = -((dk * 14) >> 6); } break;                                                       /* v-slide (down into place) */
    case 7: { *dx = -((dk * 16) >> 6); } break;                                                       /* h-slide in */
    case 8: { int h = (isin(t * 4) * 10 * dk) >> 12; *dy = -(h < 0 ? -h : h); } break;                /* jumps (hops up) */
    default:{ *dx = (isin(t * 2) * 8 * dk) >> 12; int s = (isin(t * 2 + 4) * 5 * dk) >> 12; *sy = 64 + s; } break; /* wobble (rotate approx) */
  }
}
/* ---- end of the verbatim block ----------------------------------------------------------- */

/* display order HP/Atk/Def/SpA/SpD/Spe via named constants (PokeLinkSim's enum order
 * is HP,ATK,DEF,SPE,SPA,SPD -- use the constants, never raw indices). */
static const int   DISP[6]   = { PK_HP, PK_ATK, PK_DEF, PK_SPA, PK_SPD, PK_SPE };
static const char* DSHORT[6] = { "HP", "Atk", "Def", "SpA", "SpD", "Spd" };

static void s_vsync(void) { VBlankIntrWait(); key_poll(); }
static void fill_rect(int x, int y, int w, int h, u16 c) { m3_rect(x, y, x + w, y + h, c); }

/* bordered progress bar: `fill` is the filled width in px (0..w). */
static void prog(int x, int y, int w, int h, int fill, u16 col, u16 bg, u16 bd) {
  assert(w > 0 && h > 0);
  assert(x >= 0 && y >= 0 && x + w <= UI_SCR_W);
  fill_rect(x, y, w, h, bg);
  if (fill > w) fill = w;
  if (fill > 0) fill_rect(x, y, fill, h, col);
  m3_frame(x, y, x + w, y + h, bd);
}

static u16 gender_col(uint8_t g) { return g == 0 ? RGB15(12, 18, 31) : g == 1 ? RGB15(31, 13, 19) : UI_DIM; }
static const char* gender_sym(uint8_t g) { return g == 0 ? "M" : g == 1 ? "F" : "-"; }

static void draw_dots(int x, int y, int n, int active) {
  assert(n >= 0 && n <= 16);
  assert(x >= 0 && y >= 0);
  for (int i = 0; i < n; i++) {
    int cx = x + i * 7;
    if (i == active) fill_rect(cx, y, 5, 5, C_HDR);
    else { fill_rect(cx, y, 5, 5, UI_PANEL); m3_frame(cx, y, cx + 4, y + 4, UI_BORDER); }
  }
}

static int text_wrap(int x, int y, int cols, u16 ink, const char* s) {
  assert(s != NULL);
  assert(cols > 0 && cols < 63);
  char line[64]; int li = 0;
  while (*s) {
    int wl = 0; const char* w = s;
    while (s[wl] && s[wl] != ' ') wl++;
    int need = (li ? li + 1 : 0) + wl;
    if (need > cols && li) { line[li] = 0; ui_text(x, y, ink, line); y += UI_ROW_H; li = 0; }
    if (li) line[li++] = ' ';
    for (int i = 0; i < wl && li < (int)sizeof(line) - 1; i++) line[li++] = w[i];
    s += wl; while (*s == ' ') s++;
  }
  if (li) { line[li] = 0; ui_text(x, y, ink, line); y += UI_ROW_H; }
  return y;
}

/* ---- type tags: coloured text chips (the species' types, the moves' types) ---- */
#define TYPE_CHIP_W 32   /* one width at every site (PokeDNA's TYPE_ICON_W) */
static void type_chip(int x, int y, uint8_t t) {
  assert(x >= 0 && y >= 0);
  ui_type_chip(x, y, TYPE_CHIP_W, 10, t);
}
/* the species' one or two type chips; first at (x,y) */
static void type_chips(int x, int y, int gap, const PkMon* p) {
  assert(p);
  uint8_t t1 = pk_species_type1(p->species), t2 = pk_species_type2(p->species);
  type_chip(x, y, t1);
  if (t2 != t1) type_chip(x + TYPE_CHIP_W + gap, y, t2);
}

/* Met-location region (PokeDNA gen3_places.c g3_region_of, constants from L39 up): 0 Hoenn
 * 1 Kanto 2 Sevii 3 special marker, -1 for the 214..252 hole (a hacked record). */
static int region_of(uint16_t loc) {
  enum { HOENN_END = 87, KANTO_END = 142, SEVII_END = 196, EX_LO = 197, EX_HI = 212,
         LOC_NONE = 213, LOC_EGG = 253, LOC_FATEFUL = 255 };
  assert(KANTO_END > HOENN_END && SEVII_END > KANTO_END);
  if (loc <= HOENN_END) return 0;
  if (loc <= KANTO_END) return 1;
  if (loc <= SEVII_END) return 2;
  if (loc >= EX_LO && loc <= EX_HI) return 0;
  if (loc == LOC_NONE || (loc >= LOC_EGG && loc <= LOC_FATEFUL)) return 3;
  return -1;
}
static const char* region_name(int r) {
  assert(r >= -1 && r <= 3);
  static const char* const RN[4] = { "Hoenn", "Kanto", "Sevii Isles", "Special" };
  return (r >= 0 && r < 4) ? RN[r] : "?";
}

static void summary_bg(void) {
  assert(16 * 10 == UI_SCR_H);
  for (int b = 0; b < 16; b++)
    fill_rect(0, b * 10, UI_SCR_W, 10, RGB15(6 - b / 5, 11 - b / 3, 22 - b / 2));
}

/* Icon source for the current pls_inspect_nav() call (NULL = art_icon32, the registered ROM). */
static PlsIconFn s_icon_fn = NULL;
static void*     s_icon_ctx = NULL;

/* What the 64x64 portrait window shows this repaint. */
typedef enum { PM_ICON = 0,    /* the 32x32 icon (icon_fn or art_icon32)            */
               PM_SPRITE,      /* the ROM battle sprite, RGB15 in the AB_PORTRAIT arena */
               PM_NOART } PortraitMode;  /* "(no art)": SELECT pressed, no ROM sprite */

/* gradient behind the portrait, row yy in 14..77 */
static u16 portrait_bg(int yy) {
  assert(yy >= 0 && yy < UI_SCR_H);
  int t = yy - 14; if (t > 63) t = 63; if (t < 0) t = 0;
  return RGB15(16 - t * 6 / 63, 22 - t * 6 / 63, 30 - t * 4 / 63);
}

/* shared portrait column (all cards): framed portrait window, dex no, name, Lv + sex,
 * species, type chips, egg/shiny/pokerus tag. */
static void draw_left(const PkMon* p, PortraitMode pm) {
  assert(p);
  assert(s_icon_fn != NULL || s_icon_ctx == NULL);
  ui_panel(0, 11, 92, 139, RGB15(4, 7, 16), UI_BORDER);
  m3_frame(11, 13, 80, 78, UI_BORDER);
  for (int yy = 14; yy <= 77; yy++) fill_rect(12, yy, 68, 1, portrait_bg(yy));
  if (pm == PM_ICON) {
    if (s_icon_fn) s_icon_fn(30, 30, s_icon_ctx);   /* caller draws (e.g. from OBJ VRAM, or the text tag) */
    else if (!art_icon32(30, 30, p->species, p->isEgg || p->isBadEgg, AD_NORMAL))
      ui_ptext(46 - ui_ptext_w("(no art)") / 2, 42, UI_DIM, "(no art)");
  } else if (pm == PM_NOART) {
    ui_ptext(46 - ui_ptext_w("(no art)") / 2, 42, UI_DIM, "(no art)");
  }
  if (p->isShiny) ui_text(70, 16, C_HOT, "*");

  char buf[40];
  ui_hline(4, 81, 84, UI_BORDER);
  siprintf(buf, "#%03u", (unsigned)pk_national_no(p->species));
  ui_text(6, 84, C_KEY, buf);

  char nm[24];
  ui_truncate(nm, p->nickname[0] ? p->nickname : pk_species_name(p->species), 11);
  ui_text(6, 94, C_VAL, nm);
  siprintf(buf, "Lv%u", (unsigned)p->level);
  ui_text(6, 104, C_VAL, buf);
  ui_text(6 + (int)strlen(buf) * 8 + 4, 104, gender_col(p->gender), gender_sym(p->gender));
  char sp[24]; ui_truncate(sp, pk_species_name(p->species), 11);
  ui_text(6, 114, C_KEY, sp);
  type_chips(6, 124, 2, p);

  if (p->isBadEgg)     ui_text(6, 138, UI_WARN, "BAD EGG");
  else if (p->isEgg)   ui_text(6, 138, C_HOT, "EGG");
  else if (p->pokerus) ui_text(6, 138, UI_WARN, "Pokerus");
}

static void card_info(const PkMon* p) {
  assert(p != NULL && p->species != 0);
  int x = 98, y = 28; char b[48];
  if (p->isEgg && !p->isBadEgg) {        /* an egg stores its hatch counter in friendship */
    siprintf(b, "~%u steps to hatch", (unsigned)(p->friendship * 256));
    ui_ptext_fit(x, y, INFO_W, C_HOT, b); y += 9;
    siprintf(b, "%u egg cycle%s left", (unsigned)p->friendship, p->friendship == 1 ? "" : "s");
    ui_ptext_fit(x, y, INFO_W, UI_DIM, b); y += 10;
  }
  ui_text(x, y, C_KEY, "Name"); { char nm[24]; ui_truncate(nm, p->nickname[0] ? p->nickname : "-", 11); ui_text(x + 44, y, C_VAL, nm); } y += 9;
  ui_text(x, y, C_KEY, "OT"); ui_text(x + 44, y, C_VAL, p->otName); y += 9;
  siprintf(b, "TID %05u", (unsigned)(p->otId & 0xFFFF)); ui_text(x, y, UI_DIM, b); y += 9;
  ui_text(x, y, C_KEY, "Type"); type_chips(x + 52, y - 1, 4, p); y += 12;
  uint16_t ab = pk_species_ability(p->species, p->abilityNum);
  ui_text(x, y, C_KEY, "Ability"); ui_ptext_fit(x + 58, y, INFO_W - 58, C_VAL, pk_ability_name(ab)); y += 9;
  if (!p->isEgg) { y = text_wrap(x + 2, y, 17, UI_DIM, pk_ability_desc(ab)); y += 1; }
  ui_text(x, y, C_KEY, "Nature"); ui_text(x + 58, y, C_HOT, pk_nature_name(p->nature)); y += 9;
  ui_text(x, y, C_KEY, "Shiny"); ui_text(x + 44, y, p->isShiny ? UI_OK : C_VAL, p->isShiny ? "Yes" : "No"); y += 10;
  if (y > 142) y = 142;                  /* clamp the position, never skip the row (footer at 152) */
  /* Met level 0 is how Gen 3 records "came out of an egg" (retail prints a hatch sentence). */
  if (p->metLevel == 0 && !p->isEgg) siprintf(b, "Hatched %s", pk_location_name(p->metLocation));
  else                               siprintf(b, "Met Lv%u %s", (unsigned)p->metLevel, pk_location_name(p->metLocation));
  ui_ptext_fit(x, y, INFO_W, UI_DIM, b);
}

static void card_skills(const PkMon* p) {
  assert(p != NULL && p->species != 0);
  int x = 98, y = 28; char b[48];
  ui_text(x, y, C_KEY, "Item"); ui_text(x + 60, y, C_VAL, p->heldItem ? pk_item_name(p->heldItem) : "none"); y += 9;
  ui_text(x, y, C_KEY, "Friend"); siprintf(b, "%u", (unsigned)p->friendship); ui_text(x + 60, y, C_VAL, b); y += 11;
  int bo = pk_nature_boost(p->nature), h = pk_nature_hinder(p->nature);
  for (int i = 0; i < 6; i++) {
    int s = DISP[i];
    u16 col = (s == bo) ? UI_OK : (s == h) ? UI_WARN : C_VAL;
    siprintf(b, "%-3s", DSHORT[i]); ui_text(x, y, C_KEY, b);
    siprintf(b, "%4u", (unsigned)p->stats[s]); ui_text(x + 30, y, col, b);
    siprintf(b, "EV%u", (unsigned)p->evs[s]);  ui_text(x + 74, y, UI_DIM, b);
    y += 10;
  }
  ui_hline(x, y, 138, UI_BORDER); y += 3;
  uint8_t gr = pk_species_growth(p->species);
  uint32_t exp = p->experience;
  siprintf(b, "EXP %lu", (unsigned long)exp); ui_text(x, y, C_KEY, b); y += 9;
  if (p->level >= 100) { ui_text(x, y, C_VAL, "At Lv100 (max)"); return; }
  uint32_t nxt = pk_exp_for_level(gr, (uint8_t)(p->level + 1));
  siprintf(b, "Lv%u +%lu", (unsigned)(p->level + 1), (unsigned long)(nxt > exp ? nxt - exp : 0));
  ui_text(x, y, C_VAL, b); y += 9;
  uint32_t top = pk_exp_for_level(gr, 100);
  siprintf(b, "Lv100 +%lu", (unsigned long)(top > exp ? top - exp : 0));
  ui_text(x, y, UI_DIM, b);
}

static void card_spread(const PkMon* p, bool ev) {
  assert(p != NULL && p->species != 0);
  int x = 98, y = 28; char b[48];
  int total = 0, maxv = ev ? 255 : 31;
  for (int i = 0; i < 6; i++) {
    int s = DISP[i], v = ev ? p->evs[s] : p->ivs[s];
    total += v;
    ui_text(x, y, C_KEY, DSHORT[i]);
    siprintf(b, "%3d", v); ui_text(x + 26, y, C_VAL, b);
    int fill = v * 84 / maxv;
    u16 col = (!ev && v == 31) ? UI_OK : (ev && v >= 252) ? UI_OK : C_HDR;
    prog(x + 54, y + 1, 84, 5, fill, col, UI_PANEL, UI_BORDER);
    y += 13;
  }
  y += 2;
  ui_text(x, y, C_KEY, "TOTAL");
  siprintf(b, "%d / %d", total, ev ? 510 : 186);
  ui_text(x + 44, y, total > (ev ? 510 : 186) ? UI_WARN : C_HOT, b);
}

static void card_moves(const PkMon* p, bool contest) {
  assert(p != NULL && p->species != 0);
  int x = 98, y = 28; char b[48];
  int step = contest ? 20 : 24;
  for (int i = 0; i < 4; i++) {
    uint16_t mv = p->moves[i];
    if (mv == 0) { ui_text(x, y, UI_DIM, "-"); y += step; continue; }
    char nm[24]; ui_truncate(nm, pk_move_name(mv), 13);
    ui_text(x, y, C_VAL, nm);
    if (!contest) {
      uint8_t base = pk_move_pp(mv), ups = (uint8_t)((p->ppBonuses >> (i * 2)) & 3);
      uint8_t maxpp = (uint8_t)(base + base / 5 * ups);
      type_chip(x + 4, y + 9, pk_move_type(mv));
      if (ups) siprintf(b, "PP %u/%u  +%u", (unsigned)p->pp[i], (unsigned)maxpp, (unsigned)ups);
      else     siprintf(b, "PP %u/%u", (unsigned)p->pp[i], (unsigned)maxpp);
      ui_ptext_fit(x + 56, y + 10, 238 - (x + 56), UI_DIM, b);
    } else {
      ui_text(x + 6, y + UI_ROW_H, C_HOT, pk_contest_name(pk_move_contest(mv)));
    }
    y += step;
  }
}

static void card_origin(const PkMon* p) {
  assert(p != NULL && p->species != 0);
  int x = 98, y = 28; char b[48];
  ui_text(x, y, C_KEY, "Ball"); ui_ptext_fit(x + 60, y, INFO_W - 60, C_VAL, pk_item_name(p->pokeball)); y += 10;
  ui_text(x, y, C_KEY, "Met Lv"); siprintf(b, "%u", (unsigned)p->metLevel); ui_text(x + 60, y, C_VAL, b);
  if (p->metLevel == 0 && !p->isEgg) ui_ptext(x + 80, y, UI_OK, "hatched");
  y += 10;
  { int r = region_of(p->metLocation);
    ui_text(x, y, C_KEY, "Region"); ui_ptext_fit(x + 60, y, INFO_W - 60, r < 0 ? UI_WARN : C_VAL, region_name(r)); } y += 10;
  ui_text(x, y, C_KEY, "Loc"); ui_ptext_fit(x + 60, y, INFO_W - 60, C_VAL, pk_location_name(p->metLocation)); y += 10;
  ui_text(x, y, C_KEY, "Origin"); ui_ptext_fit(x + 60, y, INFO_W - 60, C_HOT, pk_metgame_name(p->metGame)); y += 13;
  siprintf(b, "OT %s", p->otName); ui_ptext_fit(x, y, INFO_W, UI_DIM, b); y += 9;
  siprintf(b, "TID %05u", (unsigned)(p->otId & 0xFFFF)); ui_text(x, y, UI_DIM, b); y += 9;
  siprintf(b, "SID %05u", (unsigned)(p->otId >> 16));    ui_text(x, y, UI_DIM, b); y += 10;
  if (p->pokerus) ui_text(x, y, UI_WARN, "Pokerus");
}

static void card_condition(const PkMon* p) {
  assert(p != NULL && p->species != 0);
  static const char* const CTL[6] = { "Cool", "Beauty", "Cute", "Smart", "Tough", "Sheen" };
  int x = 98, y = 28; char b[16];
  for (int i = 0; i < 6; i++) {
    int v = p->contest[i];
    ui_text(x, y, C_KEY, CTL[i]);
    siprintf(b, "%3d", v); ui_text(x + 44, y, C_VAL, b);
    prog(x + 72, y + 1, 64, 5, v * 64 / 255, i == 5 ? C_HOT : C_HDR, UI_PANEL, UI_BORDER);
    y += 13;
  }
  y += 2;
  ui_ptext(x, y, UI_DIM, "Sheen = Pokeblocks fed");
}

/* CONTEST RIBBON card: the highest rank WON per category (not the condition stats). */
static void card_ribbons(const PkMon* p) {
  static const char* const CTL[5] = { "Cool", "Beauty", "Cute", "Smart", "Tough" };
  static const char* const RN[5]  = { "None", "Normal", "Super", "Hyper", "Master" };
  assert(GC_CATEGORY_COUNT == 5);
  assert(p != NULL && p->species != 0);
  int x = 98, y = 28;
  for (int i = 0; i < 5; i++) {
    int v = gc_ribbon_get(p->ribbons, i);
    if (v > 4) v = 4;
    ui_text(x, y, C_KEY, CTL[i]);
    ui_text(x + 60, y, v ? C_VAL : UI_DIM, RN[v]);
    y += 12;
  }
  y += 4;
  ui_text(x, y, UI_DIM, "Highest rank won");
}

static const char* CARD_TITLE[NCARDS] = {
  "POKEMON INFO", "SKILLS", "IVs", "EVs", "BATTLE MOVES", "CONTEST MOVES", "ORIGIN / MET", "CONDITION",
  "RIBBONS"
};

/* One screen's navigation context: mon `idx` of `count`, `multi` = Up/Down are live. */
typedef struct { int idx, count; bool multi; } NavPos;

static void render_card(const PkMon* p, int card, PortraitMode pm, const NavPos* np) {
  assert(p != NULL && np != NULL);
  assert(card >= 0 && card < NCARDS);
  summary_bg();
  if (np->multi) { char nb[24]; siprintf(nb, "VIEW %d/%d", np->idx + 1, np->count); ui_text(4, 2, UI_DIM, nb); }
  else ui_text(4, 2, UI_DIM, "VIEW");
  draw_dots(150, 2, NCARDS, card);
  ui_hline(0, 10, UI_SCR_W, UI_BORDER);
  draw_left(p, pm);
  ui_text(98, 14, C_HDR, CARD_TITLE[card]);
  ui_hline(98, 24, 100, UI_TITLE);
  switch (card) {
    case 0: card_info(p);          break;
    case 1: card_skills(p);        break;
    case 2: card_spread(p, false); break;
    case 3: card_spread(p, true);  break;
    case 4: card_moves(p, false);  break;
    case 5: card_moves(p, true);   break;
    case 6: card_origin(p);        break;
    case 7: card_condition(p);     break;
    default: card_ribbons(p);      break;
  }
  {
    const bool rom = romart_ctx() != NULL;     /* SELECT flips the ROM sprite: no ROM, no hint */
    const char* ft = np->multi ? (rom ? "L/R card   U/D mon   SELECT front/back   B back" : "L/R card   U/D mon   B back")
                               : (rom ? "L/R card   SELECT front/back   B back" : "L/R card   B back");
    ui_ptext(2, 153, UI_DIM, ft);
  }
}

/* ---- the animated 64x64 portrait ---------------------------------------------------------- */
/* Redraw the portrait at pose (wx,sy,dx,dy) iff it changed. Composes each scanline of the
 * frame interior (x 12..79, y 14..77) -- gradient plus the 64x64 sprite squashed to `sy` /
 * widened to `wx`, anchored at the feet (y 78), centred at x 46 -- into a line buffer and
 * writes it to VRAM in one pass with memcpy32 (CPU, never DMA: no DMA in the idle tick).
 * Adapted from PokeDNA pdna_summary.c portrait_redraw (L1093-1160) @ce6b63d4, 64x64 art only. */
static u16 __attribute__((aligned(4))) s_pline[68];
static void portrait_redraw(const u16* spr, bool shiny, int wx, int sy, int dx, int dy, int* lastkey) {
  assert(spr != NULL && lastkey != NULL);
  assert(((uintptr_t)s_pline & 3u) == 0);
  int key = (wx & 0xFF) | ((sy & 0xFF) << 8) | (((dx + 64) & 0xFF) << 16) | (((dy + 64) & 0xFF) << 24);
  if (key == *lastkey) return;
  *lastkey = key;
  int iw = wx < 1 ? 1 : wx, ih = sy < 1 ? 1 : sy;
  int x0 = 46 - iw / 2 + dx, baseline = 78 + dy, top = baseline - ih;
  int16_t sicol[68];                      /* the source column per destination x: built once per redraw */
  for (int i = 0; i < 68; i++) sicol[i] = (int16_t)((12 + i - x0) * ROM_SPRITE_W / iw);
  for (int yy = 14; yy <= 77; yy++) {
    u16 bg = portrait_bg(yy);
    const u16* srow = 0;
    if (yy >= top && yy < baseline) srow = spr + ((yy - top) * ROM_SPRITE_H / ih) * ROM_SPRITE_W;
    for (int i = 0; i < 68; i++) {
      int x = 12 + i; u16 c = bg;
      if (srow && x >= x0 && x < x0 + iw) { u16 px = srow[sicol[i]]; if (px & 0x8000) c = (u16)(px & 0x7FFF); }
      s_pline[i] = c;
    }
    memcpy32(&vid_mem[yy * 240 + 12], s_pline, 68 * 2 / 4);
  }
  if (shiny) ui_text(70, 16, C_HOT, "*");   /* the loop repainted the interior, star included */
}

/* The ROM battle sprite for `p` as RGB15 in the AB_PORTRAIT arena (8,192 B, converted in place,
 * so a front/back flip is a second read). NULL when there is no ROM / no sprite / the arena is
 * busy / the read fails; the caller then falls back to the icon. Costs the SD reads of one
 * rom_sprite_pic (+ its verify pass) and one palette read. */
static RomSprite s_rs;                    /* IWRAM; s_rs.ok = 0 until opened for this visit */
static const u16* portrait_fetch(const PkMon* p, bool back);
const u16* pls_portrait_fetch(const PkMon* p, bool back) { return portrait_fetch(p, back); }
void pls_portrait_release(void) {
  if (artbuf_holder() == AB_PORTRAIT) artbuf_give(AB_PORTRAIT);
  s_rs.ok = 0;                            /* the next visit re-opens against the then-current ROM */
}
static const u16* portrait_fetch(const PkMon* p, bool back) {
  assert(p != NULL);
  assert(ARTBUF_BYTES >= ROM_SPRITE_BUF_BYTES);
  if (p->isEgg || p->isBadEgg || p->species == 0 || p->species > 411) return NULL;
  const RomCtx* rc = romart_ctx();
  if (!rc) return NULL;
  if (!s_rs.ok && !rom_sprite_open(&s_rs, rc)) return NULL;
  uint8_t* buf = artbuf_take(AB_PORTRAIT);
  if (!buf) return NULL;
  uint8_t form = 0;
  if (p->species == ROM_SPRITE_UNOWN) {   /* Unown's letter comes from the personality value */
    uint32_t pv = p->personality;
    form = (uint8_t)((((pv >> 24) & 3u) << 6 | ((pv >> 16) & 3u) << 4 | ((pv >> 8) & 3u) << 2 | (pv & 3u)) % 28u);
  }
  RomSpritePic pic; u16 pal[16];
  if (rom_sprite_pic(&s_rs, back ? ROM_SPRITE_BACK : ROM_SPRITE_FRONT, p->species, form, buf, ARTBUF_BYTES, &pic) &&
      rom_sprite_pal(&s_rs, p->species, form, p->isShiny ? 1 : 0, pal) &&
      rom_sprite_to_rgb15(buf, ARTBUF_BYTES, pic.frame, pal))
    return (const u16*)(const void*)buf;
  artbuf_give(AB_PORTRAIT);
  return NULL;
}

/* ---- the screen -------------------------------------------------------------------------- */
typedef struct { const u16* spr; int anim_t, lastkey; bool back; } Portrait;

/* one idle frame of the portrait animation (pure CPU, 0 SD reads) */
static void portrait_tick(const PkMon* p, Portrait* pt, bool anim) {
  assert(p != NULL && pt != NULL);
  if (!pt->spr || !anim) return;
  int wx, sy, dx, dy;
  portrait_params(mon_anim_family(p->species), pt->anim_t++, &wx, &sy, &dx, &dy);
  portrait_redraw(pt->spr, p->isShiny, wx, sy, dx, dy, &pt->lastkey);
}

static void paint_all(const PkMon* p, int card, Portrait* pt, const NavPos* np) {
  assert(p != NULL && pt != NULL);
  PortraitMode pm = pt->spr ? PM_SPRITE : (pt->back ? PM_NOART : PM_ICON);
  render_card(p, card, pm, np);
  pt->lastkey = -1;                          /* the card repaint erased whatever pose was up */
  if (pt->spr) { int k = -1; portrait_redraw(pt->spr, p->isShiny, 64, 64, 0, 0, &k); pt->lastkey = k; }
}

void pls_inspect_nav(PlsGetFn get, void* ctx, int idx, int count, PlsIconFn icon, void* ictx) {
  assert(icon != NULL || ictx == NULL);               /* a context only travels with a callback */
  assert(s_icon_fn == NULL);                          /* not re-entrant */
  if (!get || count < 1 || idx < 0 || idx >= count) return;
  const PkMon* p = get(idx, ctx);
  if (!p || p->species == 0) return;
  s_icon_fn = icon; s_icon_ctx = ictx; s_rs.ok = 0;
  NavPos np = { idx, count, count > 1 };
  Portrait pt = { NULL, 0, -1, false };
  int card = 0; bool dirty = true, fetch = true;
  for (;;) {
    if (fetch) {
      pt.spr = portrait_fetch(p, pt.back); pt.anim_t = 0; fetch = false;
      if (!pt.spr && artbuf_holder() == AB_PORTRAIT) artbuf_give(AB_PORTRAIT);
    }
    if (dirty) { np.idx = idx; paint_all(p, card, &pt, &np); dirty = false; }
    s_vsync();
    portrait_tick(p, &pt, config_get_anim_enabled() && !p->isEgg);
    u16 hit = key_hit(KEY_LEFT | KEY_RIGHT | KEY_L | KEY_R | KEY_UP | KEY_DOWN | KEY_SELECT | KEY_B);
    if (!hit) continue;
    if (hit & KEY_B) break;                           /* B alone exits (SELECT is front/back) */
    if (hit & (KEY_LEFT | KEY_L))  { card = (card + NCARDS - 1) % NCARDS; dirty = true; }
    if (hit & (KEY_RIGHT | KEY_R)) { card = (card + 1) % NCARDS; dirty = true; }
    if (hit & KEY_SELECT) { pt.back = !pt.back; fetch = true; dirty = true; }
    if (hit & (KEY_UP | KEY_DOWN)) {
      int ni = pls_nav_next(get, ctx, idx, count, (hit & KEY_UP) ? -1 : 1);
      if (ni != idx) { idx = ni; p = get(idx, ctx); pt.back = false; fetch = true; dirty = true; }
    }
  }
  if (artbuf_holder() == AB_PORTRAIT) artbuf_give(AB_PORTRAIT);
  s_icon_fn = NULL; s_icon_ctx = NULL;
}

static const PkMon* one_get(int i, void* ctx) { return i == 0 ? (const PkMon*)ctx : NULL; }

void pls_inspect_icon(const PkMon* p, PlsIconFn icon, void* ctx) {
  assert(icon != NULL || ctx == NULL);
  if (!p || p->species == 0) return;
  pls_inspect_nav(one_get, (void*)p, 0, 1, icon, ctx);
}

void pls_inspect(const PkMon* p) { pls_inspect_icon(p, NULL, NULL); }
