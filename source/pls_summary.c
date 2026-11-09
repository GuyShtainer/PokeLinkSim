/*
 * Game-faithful paged Pokemon summary (VIEW-ONLY) for PokeLinkSim. A port of
 * PokeDNA's pdna_summary cards with the edit / portrait-animation / front-sprite /
 * type-icon scaffolding stripped: the portrait is the 32x32 Mode-3 icon (text tag
 * when art-free), types are shown as text, and there is no edit mode. Pure Mode-3
 * (no OBJ); callers with the box OBJ layer up suspend it around this.
 *
 *   cards: 0 INFO  1 SKILLS  2 IVs  3 EVs  4 BATTLE MOVES  5 CONTEST MOVES
 *          6 ORIGIN  7 CONDITION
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
#include "mon_icons.h"     /* mon_icon_for (32x32 RGB15; NULL when art-free) */

#define NCARDS 8

#define C_HDR  UI_TITLE
#define C_KEY  UI_DIRCLR
#define C_VAL  UI_TEXT
#define C_HOT  UI_WARN

/* display order HP/Atk/Def/SpA/SpD/Spe via named constants (PokeLinkSim's enum order
 * is HP,ATK,DEF,SPE,SPA,SPD -- use the constants, never raw indices). */
static const int   DISP[6]   = { PK_HP, PK_ATK, PK_DEF, PK_SPA, PK_SPD, PK_SPE };
static const char* DSHORT[6] = { "HP", "Atk", "Def", "SpA", "SpD", "Spd" };

static void s_vsync(void) { VBlankIntrWait(); key_poll(); }
static void fill_rect(int x, int y, int w, int h, u16 c) { m3_rect(x, y, x + w, y + h, c); }

/* bordered progress bar: `fill` is the filled width in px (0..w). */
static void prog(int x, int y, int w, int h, int fill, u16 col, u16 bg, u16 bd) {
  fill_rect(x, y, w, h, bg);
  if (fill > w) fill = w;
  if (fill > 0) fill_rect(x, y, fill, h, col);
  m3_frame(x, y, x + w, y + h, bd);
}

static u16 gender_col(uint8_t g) { return g == 0 ? RGB15(12, 18, 31) : g == 1 ? RGB15(31, 13, 19) : UI_DIM; }
static const char* gender_sym(uint8_t g) { return g == 0 ? "M" : g == 1 ? "F" : "-"; }

static void draw_dots(int x, int y, int n, int active) {
  for (int i = 0; i < n; i++) {
    int cx = x + i * 7;
    if (i == active) fill_rect(cx, y, 5, 5, C_HDR);
    else { fill_rect(cx, y, 5, 5, UI_PANEL); m3_frame(cx, y, cx + 4, y + 4, UI_BORDER); }
  }
}

static int text_wrap(int x, int y, int cols, u16 ink, const char* s) {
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

/* "FIRE" or "FIRE/FLYING" into out. */
static void type_str(const PkMon* p, char* out, int cap) {
  (void)cap;   /* type names are <=8 chars; "%.10s/%.10s" caps the dual case at 21 */
  uint8_t t1 = pk_species_type1(p->species), t2 = pk_species_type2(p->species);
  if (t1 == t2) siprintf(out, "%.10s", pk_type_name(t1));
  else          siprintf(out, "%.10s/%.10s", pk_type_name(t1), pk_type_name(t2));
}

static void summary_bg(void) {
  for (int b = 0; b < 16; b++)
    fill_rect(0, b * 10, UI_SCR_W, 10, RGB15(6 - b / 5, 11 - b / 3, 22 - b / 2));
}

/* Icon source for the current pls_inspect_icon() call (NULL = the compiled RGB15 table). */
static PlsIconFn s_icon_fn = NULL;
static void*     s_icon_ctx = NULL;

/* shared portrait column (all cards): framed icon, dex no, name, Lv + sex, species,
 * type text, egg/shiny/pokerus tag. */
static void draw_left(const PkMon* p) {
  ui_panel(0, 11, 92, 139, RGB15(4, 7, 16), UI_BORDER);
  m3_frame(11, 13, 80, 78, UI_BORDER);
  for (int yy = 14; yy <= 77; yy++) {
    int t = yy - 14; if (t > 63) t = 63;
    fill_rect(12, yy, 68, 1, RGB15(16 - t * 6 / 63, 22 - t * 6 / 63, 30 - t * 4 / 63));
  }
  assert(p);
  assert(s_icon_fn != NULL || s_icon_ctx == NULL);
  if (s_icon_fn) {
    s_icon_fn(30, 30, s_icon_ctx);               /* caller draws (e.g. from OBJ VRAM, or the text tag) */
  } else {
    const u16* icon = mon_icon_for(p->species);
    if (icon) ui_icon32(30, 30, icon);
    else ui_text(28, 42, UI_DIM, "(no art)");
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
  char ts[24]; type_str(p, ts, sizeof ts); ui_truncate(ts, ts, 11);
  ui_text(6, 124, UI_DIM, ts);

  if (p->isBadEgg)     ui_text(6, 138, UI_WARN, "BAD EGG");
  else if (p->isEgg)   ui_text(6, 138, C_HOT, "EGG");
  else if (p->pokerus) ui_text(6, 138, UI_WARN, "Pokerus");
}

static void card_info(const PkMon* p) {
  int x = 98, y = 28; char b[48];
  ui_text(x, y, C_KEY, "Name"); { char nm[24]; ui_truncate(nm, p->nickname[0] ? p->nickname : "-", 11); ui_text(x + 44, y, C_VAL, nm); } y += 10;
  ui_text(x, y, C_KEY, "OT"); ui_text(x + 44, y, C_VAL, p->otName); y += 9;
  siprintf(b, "TID %05u", (unsigned)(p->otId & 0xFFFF)); ui_text(x, y, UI_DIM, b); y += 11;
  { char ts[24]; type_str(p, ts, sizeof ts); ui_text(x, y, C_KEY, "Type"); ui_text(x + 44, y, C_VAL, ts); } y += 11;
  uint16_t ab = pk_species_ability(p->species, p->abilityNum);
  ui_text(x, y, C_KEY, "Ability"); ui_text(x + 44, y, C_VAL, pk_ability_name(ab)); y += 9;
  y = text_wrap(x + 2, y, 17, UI_DIM, pk_ability_desc(ab)); y += 2;
  ui_text(x, y, C_KEY, "Nature"); ui_text(x + 44, y, C_HOT, pk_nature_name(p->nature)); y += 10;
  ui_text(x, y, C_KEY, "Shiny"); ui_text(x + 44, y, p->isShiny ? UI_OK : C_VAL, p->isShiny ? "Yes" : "No"); y += 11;
  siprintf(b, "Met Lv%u %s", (unsigned)p->metLevel, pk_location_name(p->metLocation));
  { char mb[40]; ui_truncate(mb, b, 17); ui_text(x, y, UI_DIM, mb); }
}

static void card_skills(const PkMon* p) {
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
  if (p->level >= 100) { ui_text(x, y, C_VAL, "At Lv100 (max)"); }
  else {
    uint32_t nxt = pk_exp_for_level(gr, (uint8_t)(p->level + 1));
    siprintf(b, "Lv%u +%lu", (unsigned)(p->level + 1), (unsigned long)(nxt > exp ? nxt - exp : 0));
    ui_text(x, y, C_VAL, b);
  }
}

static void card_spread(const PkMon* p, bool ev) {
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
  int x = 98, y = 28; char b[48];
  int step = contest ? 20 : 24;
  for (int i = 0; i < 4; i++) {
    uint16_t mv = p->moves[i];
    if (mv == 0) { ui_text(x, y, UI_DIM, "-"); y += step; continue; }
    char nm[24]; ui_truncate(nm, pk_move_name(mv), 13);
    ui_text(x, y, C_VAL, nm);
    if (!contest) {
      uint8_t base = pk_move_pp(mv);
      uint8_t maxpp = (uint8_t)(base + base / 5 * ((p->ppBonuses >> (i * 2)) & 3));
      siprintf(b, "%s  PP%u/%u", pk_type_name(pk_move_type(mv)), (unsigned)p->pp[i], (unsigned)maxpp);
      ui_text(x + 6, y + UI_ROW_H, UI_DIM, b);
    } else {
      ui_text(x + 6, y + UI_ROW_H, C_HOT, pk_contest_name(pk_move_contest(mv)));
    }
    y += step;
  }
}

static void card_origin(const PkMon* p) {
  int x = 98, y = 28; char b[48];
  ui_text(x, y, C_KEY, "Ball"); { char bl[24]; ui_truncate(bl, pk_item_name(p->pokeball), 10); ui_text(x + 60, y, C_VAL, bl); } y += 11;
  ui_text(x, y, C_KEY, "Met Lv"); siprintf(b, "%u", (unsigned)p->metLevel); ui_text(x + 60, y, C_VAL, b); y += 11;
  ui_text(x, y, C_KEY, "Loc"); { char lb[24]; ui_truncate(lb, pk_location_name(p->metLocation), 10); ui_text(x + 60, y, C_VAL, lb); } y += 14;
  siprintf(b, "OT %s", p->otName); { char ob[40]; ui_truncate(ob, b, 17); ui_text(x, y, UI_DIM, ob); } y += 9;
  siprintf(b, "TID %05u SID %05u", (unsigned)(p->otId & 0xFFFF), (unsigned)(p->otId >> 16));
  { char tb[40]; ui_truncate(tb, b, 17); ui_text(x, y, UI_DIM, tb); } y += 11;
  if (p->pokerus) ui_text(x, y, UI_WARN, "Pokerus");
}

static void card_condition(const PkMon* p) {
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
  ui_text(x, y, UI_DIM, "Sheen = Pokeblocks fed");
}

static const char* CARD_TITLE[NCARDS] = {
  "POKEMON INFO", "SKILLS", "IVs", "EVs", "BATTLE MOVES", "CONTEST MOVES", "ORIGIN / MET", "CONDITION"
};

static void render_card(const PkMon* p, int card) {
  summary_bg();
  ui_text(4, 2, UI_DIM, "VIEW");
  draw_dots(150, 2, NCARDS, card);
  ui_hline(0, 10, UI_SCR_W, UI_BORDER);
  draw_left(p);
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
  }
  ui_text(2, 152, UI_DIM, "L/R card   B back");
}

void pls_inspect_icon(const PkMon* p, PlsIconFn icon, void* ctx) {
  assert(icon != NULL || ctx == NULL);               /* a context only travels with a callback */
  assert(s_icon_fn == NULL);                         /* not re-entrant */
  if (!p || p->species == 0) return;
  s_icon_fn = icon; s_icon_ctx = ctx;
  int card = 0; bool dirty = true;
  while (1) {
    if (dirty) { render_card(p, card); dirty = false; }
    s_vsync();
    u16 hit = key_hit(KEY_LEFT | KEY_RIGHT | KEY_B | KEY_SELECT);
    if (!hit) continue;
    if (hit & (KEY_B | KEY_SELECT)) { s_icon_fn = NULL; s_icon_ctx = NULL; return; }
    else if (hit & KEY_LEFT)  { card = (card + NCARDS - 1) % NCARDS; dirty = true; }
    else if (hit & KEY_RIGHT) { card = (card + 1) % NCARDS; dirty = true; }
  }
}

void pls_inspect(const PkMon* p) { pls_inspect_icon(p, NULL, NULL); }
