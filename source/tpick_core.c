/*
 * PC-box trade picker state machine -- see tpick_core.h. Pure C: <stdint.h>,
 * <string.h>, <assert.h> and the species-name table only.
 *
 * The focus/cursor model follows PokeDNA's PC screen (box grid, banner, tab row,
 * party panel, cell menu); the pick list, the side-1 pairing label and the dirty
 * mask are this tool's own logic.
 */
#include <assert.h>
#include <string.h>
#include "tpick_core.h"
#include "data_tables.h"   /* pk_species_name */

#define GRID_COLS 6
#define GRID_ROWS 5
#define GRID_CELLS 30
#define BOXES 14
#define PARTY_N 6
#define PARTY_CANCEL 6
#define TAB_PARTY 0
#define TAB_DONE 1
#define MENU_ROWS 3

#define DPAD_MASK (TP_KEY_UP | TP_KEY_DOWN | TP_KEY_LEFT | TP_KEY_RIGHT)

/* ---- tiny string builders (no printf: the device build avoids it) ---- */
static int put_str(char* b, int n, int cap, const char* s) {
  while (*s && n < cap - 1) b[n++] = *s++;
  b[n] = 0;
  return n;
}
static int put_int(char* b, int n, int cap, int v) {
  char t[8]; int k = 0;
  if (v < 0) v = 0;
  do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v && k < 7);
  while (k && n < cap - 1) b[n++] = t[--k];
  b[n] = 0;
  return n;
}

/* ---- cell / party state ---- */
static int cell_state(const TpState* st, int i) {   /* 0 empty, 1 tradable, 2 egg */
  assert(st && i >= 0 && i < GRID_CELLS);
  if (!st->cell_sp[i]) return 0;
  return ((st->egg_mask >> i) & 1u) ? 2 : 1;
}
static int party_state(const TpState* st, int i) {
  assert(st && i >= 0 && i < PARTY_N);
  if (!st->party_sp[i]) return 0;
  return ((st->party_egg_mask >> i) & 1u) ? 2 : 1;
}
/* Next occupied party slot from `from` in direction dir (+1/-1); PARTY_CANCEL when none. */
static int party_step(const TpState* st, int from, int dir) {
  for (int i = from + dir; i >= 0 && i < PARTY_N; i += dir)
    if (party_state(st, i)) return i;
  return PARTY_CANCEL;
}

static TradeLoc loc_grid(const TpState* st) {
  TradeLoc q;
  q.kind = TLOC_BOX; q.pslot = 0; q.box = st->box; q.bslot = st->cur;
  return q;
}
static TradeLoc loc_party(int p) {
  TradeLoc q;
  q.kind = TLOC_PARTY; q.pslot = (uint8_t)p; q.box = 0; q.bslot = 0;
  return q;
}
static bool loc_eq(TradeLoc a, TradeLoc b) { return trade_loc_eq(&a, &b); }
static int find_pick(const TpState* st, TradeLoc q) {
  for (int i = 0; i < st->n; i++) if (loc_eq(st->locs[i], q)) return i;
  return -1;
}

/* Where the cursor (or the open menu) points: 1 = party tile, 0 = grid cell. */
static bool on_party(const TpState* st) {
  return st->focus == TF_PARTY || (st->focus == TF_MENU && st->under == TF_PARTY);
}

void tpick_init(TpState* st, int side, int required, const uint16_t* prev_sp, int prev_n,
                int start_box) {
  assert(st && (side == 0 || side == 1));
  assert(prev_n >= 0 && prev_n <= TP_MAX && start_box >= 0 && start_box < BOXES);
  memset(st, 0, sizeof *st);
  st->side = (uint8_t)side;
  st->required = (uint8_t)required;
  st->focus = st->under = TF_GRID;
  st->box = (uint8_t)start_box;
  st->prev_n = (uint8_t)prev_n;
  for (int i = 0; i < prev_n && prev_sp; i++) st->prev_sp[i] = prev_sp[i];
}

/* Pair number of a taken loc (single mode), 0 when free. */
static int taken_pair(const TpState* st, TradeLoc q) {
  assert(st && st->n_taken <= TP_MAX);
  if (!st->single) return 0;
  for (int i = 0; i < st->n_taken; i++) if (loc_eq(st->taken[i], q)) return st->taken_no[i];
  return 0;
}

void tpick_init_single(TpState* st, int side, const TradeLoc taken[],
                       const uint8_t taken_pair_no[], int n_taken, const TradeLoc* edit_loc,
                       const TradeLoc* start_loc, uint8_t cur_box) {
  assert(st && (side == 0 || side == 1) && cur_box < BOXES);
  assert(n_taken >= 0 && n_taken <= TP_MAX && (n_taken == 0 || (taken && taken_pair_no)));
  tpick_init(st, side, 1, NULL, 0, cur_box);
  st->single = 1;
  for (int i = 0; i < n_taken; i++) {
    if (edit_loc && loc_eq(taken[i], *edit_loc)) continue;
    st->taken[st->n_taken] = taken[i];
    st->taken_no[st->n_taken++] = taken_pair_no[i];
  }
  const TradeLoc* at = edit_loc ? edit_loc : start_loc;   /* S3: changing a pair opens on edit_loc */
  if (!at) return;
  if (at->kind == TLOC_PARTY) {
    st->focus = st->under = TF_PARTY;
    st->pcur = at->pslot < PARTY_N ? at->pslot : 0;
  } else {
    st->box = at->box < BOXES ? at->box : cur_box;
    st->cur = at->bslot < GRID_CELLS ? at->bslot : 0;
  }
}

int tpick_order(const TpState* st, TradeLoc loc) {
  assert(st);
  int t = taken_pair(st, loc);
  return t ? t : find_pick(st, loc) + 1;
}

bool tpick_cur_loc(const TpState* st, TradeLoc* out) {
  assert(st && out);
  if (on_party(st)) {
    if (st->pcur >= PARTY_N) return false;
    *out = loc_party(st->pcur);
    return true;
  }
  if (st->focus == TF_BANNER || st->focus == TF_TABS) return false;
  *out = loc_grid(st);
  return true;
}

bool tpick_done_ready(const TpState* st) {
  assert(st);
  return st->n >= 1 && (st->side == 0 || st->n == st->required);
}

void tpick_done_label(const TpState* st, char out[16]) {
  assert(st && out);
  int n = put_str(out, 0, 16, "DONE ");
  n = put_int(out, n, 16, st->n);
  if (st->side == 1) { n = put_str(out, n, 16, "/"); (void)put_int(out, n, 16, st->required); }
}

/* Is the hovered mon's trade row usable? (not picked yet and a slot is free) */
static bool can_pick_more(const TpState* st) {
  if (st->n >= TP_MAX) return false;
  return st->side == 0 || st->n < st->required;
}

int tpick_menu_rows(const TpState* st, const char* rows[3], bool enabled[3], char trade_buf[32]) {
  assert(st && rows && enabled && trade_buf);
  TradeLoc q = on_party(st) ? loc_party(st->pcur < PARTY_N ? st->pcur : 0) : loc_grid(st);
  int at = find_pick(st, q);
  int n = 0;
  if (at >= 0) {
    n = put_str(trade_buf, 0, 32, "UNPICK #");
    (void)put_int(trade_buf, n, 32, at + 1);
  } else if (st->single) {
    (void)put_str(trade_buf, 0, 32, "TRADE THIS");
  } else if (st->side == 1 && st->n < st->prev_n) {
    n = put_str(trade_buf, 0, 32, "TRADE for ");
    n = put_str(trade_buf, n, 32, pk_species_name(st->prev_sp[st->n]));
    n = put_str(trade_buf, n, 32, " #");
    (void)put_int(trade_buf, n, 32, st->n + 1);
  } else {
    (void)put_str(trade_buf, 0, 32, "TRADE");
  }
  rows[0] = trade_buf; rows[1] = "SUMMARY"; rows[2] = "CANCEL";
  enabled[0] = st->single || (at >= 0) || can_pick_more(st);
  enabled[1] = true; enabled[2] = true;
  return MENU_ROWS;
}

bool tpick_pair_label(const TpState* st, char out[24]) {
  assert(st && out);
  if (st->side != 1 || st->single) return false;
  TradeLoc q;
  int at = -1;
  if (tpick_cur_loc(st, &q)) at = find_pick(st, q);
  int n;
  if (at >= 0 && at < st->prev_n) {
    n = put_str(out, 0, 24, "#");
    n = put_int(out, n, 24, at + 1);
    n = put_str(out, n, 24, " for ");
    (void)put_str(out, n, 24, pk_species_name(st->prev_sp[at]));
    return true;
  }
  if (at < 0 && st->n < st->required && st->n < st->prev_n) {
    n = put_str(out, 0, 24, "next: ");
    n = put_str(out, n, 24, pk_species_name(st->prev_sp[st->n]));
    n = put_str(out, n, 24, " #");
    (void)put_int(out, n, 24, st->n + 1);
    return true;
  }
  return false;
}

/* ---- picks ---- */
static void unpick_at(TpState* st, int at) {
  assert(at >= 0 && at < st->n);
  for (int i = at; i < st->n - 1; i++) { st->locs[i] = st->locs[i + 1]; st->sp[i] = st->sp[i + 1]; }
  st->n--;
}
/* Toggle the pick at `q`; false when it could not be added (list full / side-1 count). */
static bool toggle_pick(TpState* st, TradeLoc q, uint16_t species) {
  int at = find_pick(st, q);
  if (at >= 0) { unpick_at(st, at); return true; }
  if (!can_pick_more(st)) return false;
  st->locs[st->n] = q; st->sp[st->n] = species; st->n++;
  return true;
}

static uint16_t set_warn(TpState* st, const char* text) {
  st->warn = text;
  return TP_D_FOOTER;
}
static uint16_t set_full_warn(TpState* st) {
  int n = 0;
  if (st->side == 1 && st->n >= st->required) {
    n = put_str(st->warn_buf, 0, (int)sizeof st->warn_buf, "Have ");
    n = put_int(st->warn_buf, n, (int)sizeof st->warn_buf, st->n);
    n = put_str(st->warn_buf, n, (int)sizeof st->warn_buf, "/");
    n = put_int(st->warn_buf, n, (int)sizeof st->warn_buf, st->required);
    (void)put_str(st->warn_buf, n, (int)sizeof st->warn_buf, " already");
    return set_warn(st, st->warn_buf);
  }
  return set_warn(st, "Max 8 picked");
}

/* "In pair N" when the hovered loc is already in the list (single mode); else 0. */
static uint16_t warn_taken(TpState* st, TradeLoc q) {
  int t = taken_pair(st, q);
  if (!t) return 0;
  int n = put_str(st->warn_buf, 0, (int)sizeof st->warn_buf, "In pair ");
  (void)put_int(st->warn_buf, n, (int)sizeof st->warn_buf, t);
  return set_warn(st, st->warn_buf);
}

/* ---- key handlers: each returns the dirty mask ---- */
static uint16_t box_step(TpState* st, int dir, TpAct* act) {
  st->box = (uint8_t)((st->box + BOXES + dir) % BOXES);
  *act = TA_LOAD_BOX;
  return (uint16_t)(TP_D_GRID | TP_D_PANEL | TP_D_CURSOR | (st->focus == TF_PARTY ? TP_D_PARTY : 0));
}

static uint16_t try_done(TpState* st, TpAct* act) {
  if (st->n < 1) return set_warn(st, "Pick >=1 mon!");
  if (st->side == 1 && st->n != st->required) return set_warn(st, "Match the count!");
  *act = TA_DONE;
  return 0;
}

/* Keys every non-menu focus shares: B, START, L, R. Returns true when consumed. */
static bool common_keys(TpState* st, uint16_t hit, TpAct* act, uint16_t* dirty) {
  if (hit & TP_KEY_B) { if (st->focus != TF_PARTY) { *act = TA_CANCEL; return true; } return false; }
  if (hit & TP_KEY_START) {
    if (st->single) { *dirty |= set_warn(st, "A on a mon to pick"); return true; }
    *dirty |= try_done(st, act);
    return true;
  }
  if (hit & TP_KEY_L) { *dirty |= box_step(st, -1, act); return true; }
  if (hit & TP_KEY_R) { *dirty |= box_step(st, +1, act); return true; }
  return false;
}

static uint16_t open_menu(TpState* st) {
  st->under = st->focus;
  st->focus = TF_MENU;
  st->menu_sel = 0;
  return TP_D_MENU;
}

static uint16_t key_grid(TpState* st, uint16_t hit, uint16_t mv, TpAct* act) {
  int col = st->cur % GRID_COLS, row = st->cur / GRID_COLS;
  if (hit & TP_KEY_SELECT) { if (cell_state(st, st->cur) == 1) *act = TA_SUMMARY; return 0; }
  if (hit & TP_KEY_A) {
    int s = cell_state(st, st->cur);
    if (s == 2) return set_warn(st, "Eggs can't trade");
    if (s == 1 && taken_pair(st, loc_grid(st))) return warn_taken(st, loc_grid(st));
    return s == 1 ? open_menu(st) : 0;
  }
  if (mv & TP_KEY_LEFT) {
    if (col > 0) { st->cur--; return TP_D_CURSOR | TP_D_PANEL; }
    st->cur = (uint8_t)(row * GRID_COLS + GRID_COLS - 1);
    return box_step(st, -1, act);
  }
  if (mv & TP_KEY_RIGHT) {
    if (col < GRID_COLS - 1) { st->cur++; return TP_D_CURSOR | TP_D_PANEL; }
    st->cur = (uint8_t)(row * GRID_COLS);
    return box_step(st, +1, act);
  }
  if (mv & TP_KEY_UP) {
    if (row > 0) st->cur = (uint8_t)(st->cur - GRID_COLS);
    else st->focus = TF_BANNER;
    return TP_D_CURSOR | (row > 0 ? TP_D_PANEL : 0);
  }
  if ((mv & TP_KEY_DOWN) && row < GRID_ROWS - 1) {
    st->cur = (uint8_t)(st->cur + GRID_COLS);
    return TP_D_CURSOR | TP_D_PANEL;
  }
  return 0;
}

static uint16_t key_banner(TpState* st, uint16_t hit, uint16_t mv, TpAct* act) {
  (void)hit;
  if (mv & TP_KEY_LEFT) return box_step(st, -1, act);
  if (mv & TP_KEY_RIGHT) return box_step(st, +1, act);
  if (mv & TP_KEY_UP) { st->focus = TF_TABS; st->tab = TAB_PARTY; return TP_D_CURSOR | TP_D_TABS; }
  if (mv & TP_KEY_DOWN) { st->focus = TF_GRID; return TP_D_CURSOR; }
  return 0;
}

static uint16_t key_tabs(TpState* st, uint16_t hit, uint16_t mv, TpAct* act) {
  if (hit & TP_KEY_A) {
    if (st->tab == TAB_DONE) return try_done(st, act);
    st->focus = TF_PARTY;
    int first = party_state(st, 0) ? 0 : party_step(st, 0, +1);
    st->pcur = (uint8_t)first;
    *act = TA_OPEN_PARTY;
    return TP_D_PARTY | TP_D_PANEL | TP_D_CURSOR | TP_D_TABS | TP_D_FOOTER;
  }
  if ((mv & TP_KEY_LEFT) && st->tab == TAB_DONE) { st->tab = TAB_PARTY; return TP_D_CURSOR | TP_D_TABS; }
  if ((mv & TP_KEY_RIGHT) && st->tab == TAB_PARTY && !st->single) { st->tab = TAB_DONE; return TP_D_CURSOR | TP_D_TABS; }
  if (mv & TP_KEY_DOWN) { st->focus = TF_BANNER; return TP_D_CURSOR | TP_D_TABS; }
  return 0;
}

static uint16_t close_party(TpState* st, TpAct* act) {
  st->focus = TF_TABS;
  st->tab = TAB_PARTY;
  *act = TA_CLOSE_PARTY;
  return TP_D_GRID | TP_D_PARTY | TP_D_PANEL | TP_D_CURSOR | TP_D_TABS | TP_D_FOOTER;
}

static uint16_t party_move(TpState* st, uint16_t mv) {
  int p = st->pcur, np = p;
  if (mv & TP_KEY_DOWN) np = (p == PARTY_CANCEL) ? p : party_step(st, p, +1);
  else if (mv & TP_KEY_UP) np = (p == PARTY_CANCEL) ? party_step(st, PARTY_N, -1) : party_step(st, p, -1);
  else if ((mv & TP_KEY_RIGHT) && p == 0) np = party_step(st, 0, +1);
  else if ((mv & TP_KEY_LEFT) && p > 0 && p < PARTY_CANCEL) np = party_state(st, 0) ? 0 : p;
  if (np == PARTY_CANCEL && p != PARTY_CANCEL && (mv & (TP_KEY_UP | TP_KEY_LEFT | TP_KEY_RIGHT))) np = p;
  if (np == p) return 0;
  st->pcur = (uint8_t)np;
  return TP_D_PARTY | TP_D_PANEL | TP_D_CURSOR;
}

static uint16_t key_party(TpState* st, uint16_t hit, uint16_t mv, TpAct* act) {
  if (hit & TP_KEY_B) return close_party(st, act);
  if (hit & TP_KEY_A) {
    if (st->pcur == PARTY_CANCEL) return close_party(st, act);
    int s = party_state(st, st->pcur);
    if (s == 2) return set_warn(st, "Eggs can't trade");
    if (s == 1 && taken_pair(st, loc_party(st->pcur))) return warn_taken(st, loc_party(st->pcur));
    return s == 1 ? open_menu(st) : 0;
  }
  if (hit & TP_KEY_SELECT) {
    if (st->pcur < PARTY_N && party_state(st, st->pcur) == 1) *act = TA_SUMMARY;
    return 0;
  }
  return party_move(st, mv);
}

/* Leave the menu back to the focus it came from; everything under it repaints. */
static uint16_t close_menu(TpState* st) {
  st->focus = st->under;
  return (uint16_t)(TP_D_MENU | TP_D_GRID | TP_D_PANEL | TP_D_CURSOR | TP_D_TABS | TP_D_FOOTER |
                    (st->under == TF_PARTY ? TP_D_PARTY : 0));
}

static uint16_t menu_apply(TpState* st, TpAct* act) {
  bool party = (st->under == TF_PARTY);
  TradeLoc q = party ? loc_party(st->pcur) : loc_grid(st);
  uint16_t sp = party ? st->party_sp[st->pcur] : st->cell_sp[st->cur];
  if (st->menu_sel == 0 && st->single) {
    st->locs[0] = q; st->sp[0] = sp; st->n = 1;
    *act = TA_DONE;
    return close_menu(st);
  }
  if (st->menu_sel == 0) {
    if (!toggle_pick(st, q, sp)) { uint16_t d = close_menu(st); return d | set_full_warn(st); }
    return close_menu(st);
  }
  if (st->menu_sel == 1) *act = TA_SUMMARY;
  return close_menu(st);
}

static uint16_t key_menu(TpState* st, uint16_t hit, uint16_t mv, TpAct* act) {
  if (hit & TP_KEY_B) return close_menu(st);
  if (hit & TP_KEY_A) return menu_apply(st, act);
  if (mv & TP_KEY_UP) { st->menu_sel = (uint8_t)((st->menu_sel + MENU_ROWS - 1) % MENU_ROWS); return TP_D_MENU; }
  if (mv & TP_KEY_DOWN) { st->menu_sel = (uint8_t)((st->menu_sel + 1) % MENU_ROWS); return TP_D_MENU; }
  return 0;
}

uint16_t tpick_key(TpState* st, uint16_t hit, uint16_t rep, TpAct* act) {
  assert(st && act);
  *act = TA_NONE;
  uint16_t dirty = 0;
  uint16_t mv = (uint16_t)(rep & DPAD_MASK);
  if (st->warn) { st->warn = NULL; dirty |= TP_D_FOOTER; }
  if (!hit && !mv) return dirty;
  if (st->focus != TF_MENU && common_keys(st, hit, act, &dirty)) return dirty;
  switch (st->focus) {
    case TF_GRID:   return (uint16_t)(dirty | key_grid(st, hit, mv, act));
    case TF_BANNER: return (uint16_t)(dirty | key_banner(st, hit, mv, act));
    case TF_TABS:   return (uint16_t)(dirty | key_tabs(st, hit, mv, act));
    case TF_PARTY:  return (uint16_t)(dirty | key_party(st, hit, mv, act));
    default:        return (uint16_t)(dirty | key_menu(st, hit, mv, act));
  }
}
