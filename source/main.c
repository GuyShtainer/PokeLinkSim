/*
 * GBA Record Mixer — graphical multi-panel UI.
 *
 * Browse the whole SD card (folders + only valid Ruby/Sapphire/Emerald saves,
 * each tagged with game + last-modified date, newest first). Two bottom panels
 * preview the highlighted save (game, time, trainer, full party, and how many
 * secret bases are battleable now). Pick SAVE 1 then SAVE 2, confirm against a
 * two-panel party summary, choose which Pokemon are registered into the secret
 * base sent to the other game, dry-run, then commit (both saves backed up).
 *
 * Browser keys: UP/DOWN move (hold to repeat); LEFT/RIGHT jump to the first/last
 * row on screen; L/R jump to the very top/bottom; A enter-folder / pick; B up a
 * folder; SELECT self-test the highlighted save; START toggles QUICK MODE (before
 * SAVE 1 is picked) or undoes SAVE 1 (after). The browser reopens the last folder
 * visited (remembered in /pokelinksim.ini).
 *
 * QUICK MODE (red "QUICK" badge, persisted in /pokelinksim.ini): after picking two
 * saves it skips the picker, mixes using each save's saved team preset, and after
 * one RED no-backup confirmation writes both in place (NO backup) and reboots to
 * the EZ-Flash menu. Dangerous by design — there is no undo.
 *
 * Team-picker keys: D-pad move the cursor; A toggle a Pokemon in/out of the
 * secret-base team; SELECT view that Pokemon's stats; START begin the mix; B back.
 * In the stats view the D-pad flips between team members by their grid position
 * (no need to back out first), A toggles the shown mon in/out of the team (the
 * sprite greys out to match the grid); B or SELECT returns to the picker.
 *
 * The merge + live-team regeneration live in record_mix.c / gen3_save.c; the
 * safe write pipeline + bidirectional driver in savefile.c; the bitmap UI in ui.c.
 */

#include <tonc.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <strings.h>      /* strcasecmp */

#include "flashcartio.h"
#ifdef VSD_ENABLE
#include "vsd.h"   /* emulator-only virtual SD (make vsd) */
#endif
#include "ff.h"
#include "gen3_save.h"
#include "savefile.h"
#include "gba_rtc.h"
#include "log.h"
#include "ui.h"
#include "rom_art.h"       /* the registered ROM: icons/wallpapers/glove */
#include "fused_rom.h"      /* the ROM appended to this image (fuse) */
#include "art_draw.h"      /* Mode-3 icons from that ROM */
#include "gen3_names.h"
#include "team_prefs.h"
#include "app_config.h"
#include "gen3_mon.h"     /* PkMon, pk_decode_mon, pk_read_party */
#include "gen3_box.h"     /* G3_IN_BOX, G3_TOTAL_BOXES, pk_resolve */
#include "data_tables.h"  /* pk_nature_name */
#include "sfx.h"          /* PSG jingles (Phase 3) */
#include "box_oam.h"      /* hardware-OBJ box icons + cursor + marks */
#include "box_view.h"     /* PokeDNA-look box chrome (wallpaper/panel/banner) */
#include "tpick_core.h"   /* PC-box trade picker state machine (pure C) */
#include "box_party.h"   /* PC party panel */
#include "pls_summary.h"  /* PokeDNA-look 8-card stats view (view-only) */
#include "tlist_core.h"   /* tl_game_label */
#include "textcut.h"       /* UTF-8 safe head~tail cuts (host-tested) */
#include "trade_anim.h"     /* S6 crossing */
#include "app_borrow.h"
#include "rom_known.h"
#include "fuse_text.h"
#include "fuse_core.h"
#include "fuse_sd.h"

/* All app files live in one folder (created at startup) so the SD root stays tidy.
 * Put PokeLinkSim-artless.gba in /pokelinksim/ too and everything sits together. */
#define APP_DIR     "/pokelinksim"
#define LOG_PATH    APP_DIR "/log.txt"
#define PREFS_PATH  APP_DIR "/teams.json"
#define CONFIG_PATH APP_DIR "/settings.ini"
#define LASTMIX_PATH APP_DIR "/lastmix.txt"   /* save set of the last mix, for the 1-Tap launcher */
#define BR_MAX    128
#define BR_NAME   64
#define PATH_MAX  256
#define MIX_MAX_SAVES 4   /* mix 2..4 saves at once (must match savefile.c SF_MAX_MIX) */

/* ---- layout (pixels) ---------------------------------------------------- */
#define HDR_Y       0
#define LIST_BOX_Y  8
#define LIST_BOX_H  70
#define LROW0_Y     11
#define LROW_H      8
#define LIST_ROWS   8
#define BP_Y        80
#define BP_H        71
#define LP_X        0
#define RP_X        121
#define BP_W        119
#define FOOT_Y      152

typedef struct {
  char        name[BR_NAME];
  bool        is_dir;
  u32         dosdt;            /* (fdate<<16)|ftime */
  Gen3Version ver;
  u8          game;            /* 0 Emerald,1 Ruby,2 Sapphire,3 Ruby/Sapp */
  char        trainer[8];
  u16         tid_public, tid_secret;
  u8          party_n;
  char        pnick[6][9];
  u8          plevel[6];
  u16         pspecies[6];
  u8          bases_total, bases_battleable;
  bool        day_passed;
  u8          tgame;          /* TradeGame (trade-mode browse: RS/E/FRLG)        */
} BrEntry;

static u8      EWRAM_BSS __attribute__((aligned(4))) g_save[G3_SAVE_FILE_SIZE];
static u8      EWRAM_BSS g_sb1[G3_SAVEBLOCK1_BYTES];
static BrEntry EWRAM_BSS g_entries[BR_MAX];
static int     g_nentries = 0;
static uint32_t s_scan_gen = 0;      /* +1 per directory scan: g_entries was rewritten */
static char    EWRAM_BSS g_cwd[PATH_MAX];
static int     g_trade_mode = 0;   /* browse accepts ANY Gen-3 save (incl. FRLG) */

/* ---- small utilities ---------------------------------------------------- */

static char up1(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }

static void copy_trunc(char* dst, const char* src, int cap) {
  int i = 0;
  for (; i < cap - 1 && src[i]; i++) dst[i] = src[i];
  dst[i] = 0;
}

static bool contains_ci(const char* hay, const char* needle) {
  for (; *hay; hay++) {
    const char* a = hay; const char* b = needle;
    while (*b && up1(*a) == up1(*b)) { a++; b++; }
    if (!*b) return true;
  }
  return false;
}

static const char* ver_name(Gen3Version v) {
  switch (v) {
    case G3_VER_EMERALD: return "Emerald";
    case G3_VER_RS:      return "Ruby/Sapphire";
    default:             return "unknown";
  }
}

static const char* game_tag(const BrEntry* e) {
  if (e->is_dir) return "DIR";
  switch (e->game) {
    case 0:  return "Emer";
    case 1:  return "Ruby";
    case 2:  return "Sapp";
    default: return "R/S";
  }
}

static u8 derive_game(const char* name, Gen3Version ver) {
  if (ver == G3_VER_EMERALD) return 0;
  if (contains_ci(name, "RUBY") || contains_ci(name, "AXVE")) return 1;
  if (contains_ci(name, "SAPP") || contains_ci(name, "AXPE")) return 2;
  return 3;
}

static void dos_date(u32 d, int* mo, int* dy) {
  u32 fd = d >> 16; *mo = (int)((fd >> 5) & 0xF); *dy = (int)(fd & 0x1F);
}
static void dos_time(u32 d, int* hh, int* mm) {
  u32 ft = d & 0xFFFF; *hh = (int)((ft >> 11) & 0x1F); *mm = (int)((ft >> 5) & 0x3F);
}

static const char* base_name(const char* path) {
  const char* p = strrchr(path, '/');
  return p ? p + 1 : path;
}

static void vsync(void) { VBlankIntrWait(); key_poll(); }

static u16 wait_keys(u16 mask) {
  u16 hit;
  do { vsync(); hit = key_hit(mask); } while (!hit);
  return hit;
}

static int has_sav_ext(const char* n) {
  unsigned L = (unsigned)strlen(n);
  if (L < 4 || n[L - 4] != '.') return 0;
  return (n[L - 3] == 's' || n[L - 3] == 'S') &&
         (n[L - 2] == 'a' || n[L - 2] == 'A') &&
         (n[L - 1] == 'v' || n[L - 1] == 'V');
}

static int has_gba_ext(const char* n) {
  unsigned L = (unsigned)strlen(n);
  if (L < 4 || n[L - 4] != '.') return 0;
  return (n[L - 3] | 32) == 'g' && (n[L - 2] | 32) == 'b' && (n[L - 1] | 32) == 'a';
}

/* Backup files made by sf_backup are "<save>.bak", and ".bak1".."bak9" when an
 * earlier one exists. Match ".bak" optionally followed by digits, case-insensitive,
 * so the browser can (optionally) show + use them. The transient ".tmp"/".old" swap
 * files never match, so they stay hidden. */
static int has_bak_ext(const char* n) {
  unsigned i = (unsigned)strlen(n);
  while (i > 0 && n[i - 1] >= '0' && n[i - 1] <= '9') i--;   /* strip trailing digits */
  if (i < 4) return 0;
  return n[i - 4] == '.' && (n[i - 3] | 32) == 'b' && (n[i - 2] | 32) == 'a' && (n[i - 1] | 32) == 'k';
}

static bool at_root(void) { return g_cwd[0] == '/' && g_cwd[1] == 0; }

static bool path_join(const char* dir, const char* name, char* out) {
  unsigned dl = (unsigned)strlen(dir), nl = (unsigned)strlen(name);
  if (dl == 1 && dir[0] == '/') {
    if (1 + nl + 1 > PATH_MAX) return false;
    siprintf(out, "/%s", name);
  } else {
    if (dl + 1 + nl + 1 > PATH_MAX) return false;
    siprintf(out, "%s/%s", dir, name);
  }
  return true;
}

static void path_up(void) {
  int l = (int)strlen(g_cwd);
  if (l <= 1) return;
  int i = l - 1;
  while (i > 0 && g_cwd[i] != '/') i--;
  if (i == 0) g_cwd[1] = 0; else g_cwd[i] = 0;
}

static bool dir_exists(const char* path) {
  DIR d;
  if (f_opendir(&d, path) != FR_OK) return false;
  f_closedir(&d);
  return true;
}

/* Remember the current folder so the next launch reopens it (saves usually live
 * in the same place). Best-effort: a failed write just isn't remembered. */
static void persist_cwd(void) {
  config_set_last_dir(g_cwd);
  config_save(CONFIG_PATH);
}

/* Which trade side's file is resident in g_save: 0 = GAME 1, 1 = GAME 2, -1 = unknown. Every
 * writer of g_save (load_path and the sf_trade work buffer) clears it, so it can never name a
 * file that is not there. g_loaded_slot is that save's active slot (valid while the side is). */
static int g_loaded_side = -1;
static int g_loaded_slot = 0;

static u32 load_path(const char* path) {
  FIL f;
  g_loaded_side = -1;                                  /* g_save is about to change owner */
  if (f_open(&f, path, FA_READ) != FR_OK) { log_line("open %s failed", path); return 0; }
  UINT br = 0;
  FRESULT fr = f_read(&f, g_save, sizeof(g_save), &br);
  f_close(&f);
  return (fr == FR_OK) ? (u32)br : 0;
}

static void show_msg(const char* title, const char* body) {
  ui_clear();
  ui_text(6, 70, UI_TITLE, title);
  if (body) ui_text(6, 84, UI_TEXT, body);
}

/* An info box: title y 70, up to 5 lines at y 84 + 12 i (sys8; every string is checked by host_fuse_text). */
static void show_msg_lines(const char* title, const char* const* lines, int n) {
  assert(lines != NULL && n >= 0 && n <= 5);
  ui_clear();
  if (title) ui_text(6, 70, UI_TITLE, title);
  for (int i = 0; i < n && i < 5; i++) ui_text(6, 84 + 12 * i, UI_TEXT, lines[i]);
}

static void halt_msg(const char* msg) {
  log_line("HALT: %s", msg);
  log_flush_to_sd(LOG_PATH);
  ui_clear();
  ui_text(6, 60, UI_WARN, "HALT");
  ui_text(6, 76, UI_TEXT, msg);
  while (1) vsync();
}

/* ===================== browser scan + preview =========================== */

static bool fill_save_preview(BrEntry* e, const char* fname, u32 sz) {
  Gen3SaveInfo info;
  if (sz < (u32)G3_SLOT_BYTES || !gen3_parse_into(g_save, sz, &info, g_sb1) || !info.sb1_ok)
    return false;
  if (gen3_read_saveblock1(g_save, info.slot, g_sb1) != G3_SAVEBLOCK1_BYTES)
    return false;

  if (g_trade_mode) {
    /* Trade accepts ANY recognizable Gen-3 save (incl. FRLG, which has no secret
     * bases). Just enough preview for the list: trainer + a game tag. */
    TradeGame tg = trade_detect_game(g_save, info.slot, g_sb1);
    if (tg == TG_UNKNOWN) return false;
    e->tgame = (u8)tg;
    e->ver = (tg == TG_EMERALD) ? G3_VER_EMERALD : (tg == TG_RS ? G3_VER_RS : G3_VER_UNKNOWN);
    e->game = 0;            /* trade list tags from tgame; derive_game() is RSE-only */
    e->tid_public = info.tid_public;
    e->tid_secret = info.tid_secret;
    copy_trunc(e->trainer, info.trainer_name, sizeof(e->trainer));
    uint8_t plv[6];
    e->party_n = (u8)trade_preview_party(tg, g_sb1, e->pspecies, plv);   /* game-correct offsets */
    for (int i = 0; i < e->party_n; i++) e->plevel[i] = plv[i];
    return true;
  }

  Gen3Version ver = gen3_detect_game(g_sb1);   /* RS / Emerald, else exclude */
  if (ver == G3_VER_UNKNOWN) return false;      /* FRLG / no secret bases -> hide */

  e->ver  = ver;
  e->game = derive_game(fname, ver);
  e->tid_public = info.tid_public;
  e->tid_secret = info.tid_secret;
  copy_trunc(e->trainer, info.trainer_name, sizeof(e->trainer));

  {
    Gen3DisplayParty dp;
    gen3_read_live_party_display(g_sb1, &dp);
    e->party_n = (u8)dp.count;
    for (int i = 0; i < dp.count && i < 6; i++) {
      copy_trunc(e->pnick[i], dp.mon[i].nickname, 9);
      e->plevel[i] = dp.mon[i].level;
      e->pspecies[i] = dp.mon[i].species;
    }
    int total = 0;
    e->bases_battleable = (u8)gen3_count_battleable(g_sb1, ver, &total);
    e->bases_total = (u8)total;
  }

  GbaRtcTime t;
  if (gba_rtc_get(&t)) {
    int s0 = gen3_find_section(g_save, info.slot, G3_SID_SAVEBLOCK2);
    if (s0 >= 0) {
      const u8* sb2 = g_save + (u32)info.slot * G3_SLOT_BYTES + (u32)s0 * G3_SECTOR_SIZE;
      e->day_passed = gen3_day_passed(sb2, gen3_rtc_days(t.year, t.month, t.day));
    }
  }
  return true;
}

typedef enum { BR_SAV, BR_GBA } BrKind;

/* BR_SAV: the Gen-3 save browser (loads + previews each file). BR_GBA: the Art ROM picker's
 * listing -- directories and *.gba names only, no file is opened or read. */
static int browse_scan_kind(BrKind kind) {
  show_msg("Scanning...", g_cwd);
  s_scan_gen++;                                      /* the entries are about to change */

  g_nentries = 0;
  DIR dir; FILINFO fno;
  if (f_opendir(&dir, g_cwd) != FR_OK) { log_line("opendir %s failed", g_cwd); return -1; }

  while (g_nentries < BR_MAX && f_readdir(&dir, &fno) == FR_OK && fno.fname[0]) {
    bool is_dir = (fno.fattrib & AM_DIR) != 0;
    if (kind == BR_GBA) { if (!is_dir && !has_gba_ext(fno.fname)) continue; }
    else if (!is_dir && !has_sav_ext(fno.fname) &&
             !(config_get_show_bak() && has_bak_ext(fno.fname))) continue;

    BrEntry e;
    memset(&e, 0, sizeof(e));
    copy_trunc(e.name, fno.fname, BR_NAME);
    e.is_dir = is_dir;
    e.dosdt  = ((u32)fno.fdate << 16) | fno.ftime;

    if (!is_dir && kind == BR_SAV) {
      char path[PATH_MAX];
      if (!path_join(g_cwd, fno.fname, path)) continue;
      u32 sz = load_path(path);
      if (!sz || !fill_save_preview(&e, fno.fname, sz)) continue;  /* skip non-RSE */
    }
    g_entries[g_nentries++] = e;
  }
  f_closedir(&dir);

  for (int i = 1; i < g_nentries; i++) {           /* newest-first */
    BrEntry tmp = g_entries[i];
    int j = i - 1;
    while (j >= 0 && g_entries[j].dosdt < tmp.dosdt) { g_entries[j + 1] = g_entries[j]; j--; }
    g_entries[j + 1] = tmp;
  }
  log_line("scan %s: %d entries", g_cwd, g_nentries);
  return g_nentries;
}

static int browse_scan(void) { return browse_scan_kind(BR_SAV); }

#ifndef PLS_TURBO
_Static_assert(sizeof(BrEntry) % 4 == 0, "the canary word must land 4-byte aligned in g_entries");
uint8_t* app_entries_tail(uint32_t need) {
  return ab_borrow((uint8_t*)g_entries, (uint32_t)sizeof(BrEntry), (uint32_t)g_nentries, BR_MAX, s_scan_gen, need);
}
bool app_entries_canary_ok(void) { return ab_canary_ok((const uint8_t*)g_entries, s_scan_gen); }
#else
uint8_t* app_entries_tail(uint32_t need) { (void)need; return NULL; }
bool app_entries_canary_ok(void) { return true; }
#endif

static int br_rows(void) { return g_nentries + (at_root() ? 0 : 1); }

static BrEntry* br_entry(int row) {
  int ei = at_root() ? row : row - 1;
  if (!at_root() && row == 0) return NULL;
  if (ei < 0 || ei >= g_nentries) return NULL;
  return &g_entries[ei];
}

/* Species "icon": the registered ROM's art when it has one (rom_art.c), else a short text
 * tag, so Pokemon stay identifiable. PokeLinkSim bundles no sprite art. */
static void draw_mon16(int x, int y, uint16_t species) {
  if (art_icon16(x, y, species, false, AD_NORMAL)) return;
  char t[5]; const char* n = gen3_species_name(species);
  int i = 0; for (; i < 3 && n[i]; i++) t[i] = n[i]; t[i] = 0;
  ui_text(x, y + 4, UI_TEXT, t);
}
static void draw_mon32(int x, int y, uint16_t species, bool grey) {
  if (art_icon32(x, y, species, false, grey ? AD_GREY : AD_NORMAL)) return;
  char t[7]; const char* n = gen3_species_name(species);
  int i = 0; for (; i < 6 && n[i]; i++) t[i] = n[i]; t[i] = 0;
  ui_text(x, y + 12, grey ? UI_DIM : UI_TEXT, t);
}

/* The save panel is expensive with a ROM (six icon reads), so it is drawn only when the shown
 * save changes: the key is (entry address, scan generation) and the list redraws around the
 * panel's rectangle (clear_keep_panel) while it is unchanged. */
static const BrEntry* s_pe = NULL;
static uint32_t s_pgen = 0;
static bool s_pvalid = false;
static bool panel_unchanged(const BrEntry* e) { return s_pvalid && e == s_pe && s_pgen == s_scan_gen; }
/* ui_clear() that leaves the save panel (LP_X..BP_W x BP_Y..BP_H) alone when `keep`. */
static void clear_keep_panel(bool keep) {
  if (!keep) { ui_clear(); s_pvalid = false; return; }
  ui_fill_rect(0, 0, 240, BP_Y, UI_BG);
  ui_fill_rect(LP_X + BP_W, BP_Y, 240 - LP_X - BP_W, BP_H, UI_BG);
  ui_fill_rect(0, BP_Y + BP_H, 240, 160 - BP_Y - BP_H, UI_BG);
}

/* Draw a save summary panel (trainer + game, time + battle status, full party). */
static void render_save_panel(int px, int py, int ph, const BrEntry* e, bool active,
                              const char* empty) {
  if (panel_unchanged(e)) return;                  /* its pixels are still on screen */
  s_pe = e; s_pgen = s_scan_gen; s_pvalid = true;
  ui_panel(px, py, BP_W, ph, UI_PANEL, active ? UI_TITLE : UI_BORDER);
  int x = px + 3, y = py + 3;
  char line[40];

  if (!e || e->is_dir) { ui_text(x, y, UI_DIM, e && e->is_dir ? "(folder)" : empty); return; }

  siprintf(line, "%s %s", e->trainer[0] ? e->trainer : "?", game_tag(e));
  ui_text(x, y, UI_TITLE, line); y += 9;

  int hh, mm; dos_time(e->dosdt, &hh, &mm);
  siprintf(line, "%02d:%02d  btl %d/%d%s", hh, mm, e->bases_battleable, e->bases_total,
           e->day_passed ? " +day" : "");
  ui_text(x, y, (e->bases_battleable > 0 || e->day_passed) ? UI_OK : UI_DIM, line);
  y += 11;

  /* party as a strip of 16x16 icons (level under each) */
  int nshow = e->party_n > 6 ? 6 : e->party_n;
  int ord[6];                                  /* icons read in ascending ROM-file order (one FAT walk) */
  for (int i = 0; i < nshow; i++) {
    uint32_t k = romart_icon_offset(e->pspecies[i], false);
    int j = i;
    while (j > 0 && romart_icon_offset(e->pspecies[ord[j - 1]], false) > k) { ord[j] = ord[j - 1]; j--; }
    ord[j] = i;
  }
  for (int n = 0; n < nshow; n++) {
    int i = ord[n];
    draw_mon16(px + 2 + i * 19, y, e->pspecies[i]);
    siprintf(line, "%d", e->plevel[i]);
    ui_text(px + 2 + i * 19, y + 16, UI_DIM, line);
  }
  if (e->party_n == 0) ui_text(x, y, UI_DIM, "(no team)");

  /* full filename (wrapped across two lines) at the panel bottom, so near-
   * identical save names are distinguishable -- the list rows truncate it. */
  {
    const char* nm = e->name;
    char l1[16], l2[16];
    int a = 0; for (; a < 14 && nm[a]; a++)        l1[a] = nm[a];      l1[a] = 0;
    int b = 0; for (; b < 14 && nm[14 + b]; b++)   l2[b] = nm[14 + b]; l2[b] = 0;
    if (nm[14 + b]) l2[13] = '~';                  /* >28 chars: mark cut-off */
    ui_text(x, py + 52, UI_OK, l1);
    if (l2[0]) ui_text(x, py + 61, UI_OK, l2);
  }
}

/* QUICK MIX is persistent + destructive (no backup, overwrites in place, reboots).
 * Never flip it ON silently: explain it once and require an explicit A. */
static bool quick_enable_confirm(void) {
  ui_clear();
  ui_text(6,  8, UI_DANGER, "ENABLE QUICK MIX?");
  ui_text(6, 28, UI_TEXT,   "Uses each save's saved team");
  ui_text(6, 40, UI_TEXT,   "preset, skips picking, backs");
  ui_text(6, 52, UI_TEXT,   "up each save (.bak), mixes,");
  ui_text(6, 64, UI_WARN,   "then reboots to flashcart.");
  ui_text(6, 90, UI_OK,     "A = enable");
  ui_text(6,102, UI_WARN,   "B = keep it off");
  return (wait_keys(KEY_A | KEY_B) & KEY_A) != 0;
}

/* Confirm before turning OFF backups. Writes are still verified + rename-aside (a
 * save is never deleted), but there's no .bak to roll back a successful-but-unwanted
 * write -- so warn first. */
static bool backup_off_confirm(void) {
  ui_clear();
  ui_text(6,  8, UI_DANGER, "TURN OFF BACKUPS?");
  ui_text(6, 28, UI_TEXT,   "Mix/trade will NOT keep a");
  ui_text(6, 40, UI_TEXT,   ".bak copy. Writes are still");
  ui_text(6, 52, UI_TEXT,   "verified (no save is lost),");
  ui_text(6, 64, UI_WARN,   "but a bad mix has no undo.");
  ui_text(6, 90, UI_WARN,   "A = turn off backups");
  ui_text(6,102, UI_OK,     "B = keep backups on");
  return (wait_keys(KEY_A | KEY_B) & KEY_A) != 0;
}

/* (render_browser + browse_two removed -- superseded by browse_multi, which picks
 *  2-4 saves with its own inline render reusing render_save_panel.) */

static void run_self_test(const BrEntry* e) {
  char path[PATH_MAX];
  if (!e || e->is_dir || !path_join(g_cwd, e->name, path)) return;
  show_msg("Self-test...", base_name(path));
  log_line("=== self-test: %s as %s ===", path, ver_name(e->ver));
  SfStatus st = sf_self_test(path, e->ver, g_save);
  log_line("self-test: %s", st == SF_OK ? "PASS" : sf_status_str(st));
  log_flush_to_sd(LOG_PATH);
  ui_clear();
  ui_text(6, 60, st == SF_OK ? UI_OK : UI_WARN,
          st == SF_OK ? "SELF-TEST PASS" : "SELF-TEST FAIL");
  ui_text(6, 76, UI_TEXT, st == SF_OK ? "(original untouched)" : sf_status_str(st));
  ui_text(6, 100, UI_DIM, "B = back");
  wait_keys(KEY_B);
}

/* Browse + pick two saves; also outputs each chosen entry (for the summaries). */
/* Index of `path` in the picked list, or -1. */
static int multi_find(char paths[][PATH_MAX], int n, const char* path) {
  for (int i = 0; i < n; i++) if (strcmp(paths[i], path) == 0) return i;
  return -1;
}

/* Browse + pick 2..maxn DISTINCT saves to mix (real games mix up to 4 players).
 * A on a save toggles it in/out of the picked set (never the same save twice);
 * A on a folder enters it; START begins once >=2 are picked; SELECT self-tests;
 * B goes up a folder, or at the root returns to the main menu. Outputs
 * paths[]/vers[]/ents[]; returns the count picked (0 = cancelled). */
static int browse_multi(char paths[][PATH_MAX], Gen3Version vers[], BrEntry ents[], int maxn) {
  if (browse_scan() < 0) halt_msg("Cannot read SD root");
  int sel = 0, top = 0, n = 0;
  bool dirty = true;
  s_pvalid = false;                                  /* first paint draws the panel */
  while (1) {
    int rows = br_rows();
    if (rows == 0) sel = 0; else if (sel >= rows) sel = rows - 1;
    if (sel < 0) sel = 0;
    if (sel < top) top = sel;
    if (sel >= top + LIST_ROWS) top = sel - LIST_ROWS + 1;
    if (top < 0) top = 0;

    if (dirty) {
      clear_keep_panel(panel_unchanged(br_entry(sel)));   /* same save: keep its icons, 0 reads */
      char line[48], nbuf[40], hdr[40];
      siprintf(hdr, "MIX: pick saves  %d/%d", n, maxn);
      ui_truncate(line, hdr, 26); ui_text(2, HDR_Y, UI_TITLE, line);
      if (config_get_quick_mode()) ui_text(196, HDR_Y, UI_DANGER, "QUICK");
      ui_panel(0, LIST_BOX_Y, 240, LIST_BOX_H, UI_PANEL, UI_BORDER);
      for (int r = 0; r < LIST_ROWS; r++) {
        int row = top + r;
        if (row >= rows) break;
        int y = LROW0_Y + r * LROW_H;
        BrEntry* e = br_entry(row);
        u16 ink;
        if (!e) { siprintf(line, " [..] up"); ink = UI_WARN; }
        else if (e->is_dir) { ui_truncate(nbuf, e->name, 21); siprintf(line, " %-21s   DIR", nbuf); ink = UI_DIRCLR; }
        else {
          char full[PATH_MAX]; int picked = 0;
          if (path_join(g_cwd, e->name, full)) picked = multi_find(paths, n, full) >= 0;
          int mo, dy; dos_date(e->dosdt, &mo, &dy);
          ui_truncate(nbuf, e->name, 15);
          siprintf(line, "%c%-15s %02d-%02d %s", picked ? '*' : ' ', nbuf, mo, dy, game_tag(e));
          ink = picked ? UI_OK : UI_SAVECLR;
        }
        ui_text_sel(3, y, 234, row == sel, ink, line);
      }
      if (g_nentries == 0) ui_text(40, LROW0_Y + 2 * LROW_H, UI_DIM, "No R/S/E saves here");

      render_save_panel(LP_X, BP_Y, BP_H, br_entry(sel), true, "(folder)");
      ui_panel(RP_X, BP_Y, BP_W, BP_H, UI_PANEL, n >= 2 ? UI_TITLE : UI_BORDER);
      ui_text(RP_X + 3, BP_Y + 3, UI_TITLE, "Picked");
      for (int i = 0; i < n; i++) {
        char nm[14]; ui_truncate(nm, ents[i].trainer[0] ? ents[i].trainer : "?", 12);
        siprintf(line, "%d %s %s", i + 1, nm, game_tag(&ents[i]));
        ui_text(RP_X + 3, BP_Y + 15 + i * 11, UI_OK, line);
      }
      if (n == 0) ui_text(RP_X + 3, BP_Y + 15, UI_DIM, "A = add a save");
      ui_text(2, FOOT_Y, UI_DIM, n >= 2 ? "A +/- START mix SEL test B"
                                        : "A add  START quick on/off  B");
      dirty = false;
    }

    vsync();
    u16 mv  = key_repeat(KEY_UP | KEY_DOWN);
    u16 hit = key_hit(KEY_LEFT | KEY_RIGHT | KEY_L | KEY_R | KEY_A | KEY_B | KEY_SELECT | KEY_START);
    if (!mv && !hit) continue;
    dirty = true;

    if (mv & KEY_DOWN)        { if (rows) sel = (sel + 1) % rows; }
    else if (mv & KEY_UP)     { if (rows) sel = (sel == 0) ? rows - 1 : sel - 1; }
    else if (hit & KEY_RIGHT) { sel += 7; if (sel >= rows) sel = rows - 1; }
    else if (hit & KEY_LEFT)  { sel -= 7; if (sel < 0) sel = 0; }
    else if (hit & KEY_L)     { sel = 0; }
    else if (hit & KEY_R)     { sel = rows ? rows - 1 : 0; }
    else if (hit & KEY_SELECT){ run_self_test(br_entry(sel)); s_pvalid = false; }
    else if (hit & KEY_START) {
      if (n >= 2) return n;                                    /* >=2 picked -> begin the mix */
      else if (config_get_quick_mode()) {                      /* else toggle quick mode (as before) */
        config_set_quick_mode(false); config_save(CONFIG_PATH);
      } else if (quick_enable_confirm()) {                     /* turning ON needs the danger confirm */
        config_set_quick_mode(true); config_save(CONFIG_PATH);
      }
      s_pvalid = false;                                        /* the confirm screen cleared the panel */
    }
    else if (hit & KEY_B)     { if (!at_root()) { path_up(); browse_scan(); sel = 0; top = 0; persist_cwd(); } else return 0; }
    else if (hit & KEY_A) {
      BrEntry* e = br_entry(sel);
      if (!e) { if (!at_root()) { path_up(); browse_scan(); sel = 0; top = 0; persist_cwd(); } }
      else if (e->is_dir) {
        char np[PATH_MAX];
        if (path_join(g_cwd, e->name, np)) { strcpy(g_cwd, np); browse_scan(); sel = 0; top = 0; persist_cwd(); }
      } else {
        char full[PATH_MAX];
        if (!path_join(g_cwd, e->name, full)) continue;
        int at = multi_find(paths, n, full);
        if (at >= 0) {                                  /* already picked -> remove + compact */
          for (int i = at; i < n - 1; i++) { strcpy(paths[i], paths[i + 1]); vers[i] = vers[i + 1]; ents[i] = ents[i + 1]; }
          n--;
        } else if (n < maxn) {                          /* add (distinct) */
          strcpy(paths[n], full); vers[n] = e->ver; ents[n] = *e; n++;
        }
      }
    }
  }
}

/* ===================== party select + stats ============================= */

/* ---- unified party + PC-box team picker (Phase 1) ----------------------------
 * Per save, the user chooses UP TO 6 mons from the live party AND/OR any of the
 * 14 PC boxes, combined, to register into the secret base. PkMon-based so party
 * and box mons share one model; box levels/stats are computed (pk_resolve). */

#define TP_PARTY 0
#define TP_PC    1

typedef struct {
  uint8_t in_use;   /* 1 if this chosen slot holds a mon                       */
  uint8_t src;      /* TP_PARTY or TP_PC                                       */
  uint8_t box;      /* PC box index (src==TP_PC)                              */
  uint8_t slot;     /* party index, or box slot 0..29                          */
  PkMon   mon;      /* full snapshot, so the source needn't stay resident      */
} ChosenMon;

/* Mixer picks BOTH saves on one screen, each registering up to 6 from its own
 * party + PC boxes. Both parties are decoded up front (PkMon snapshots are value
 * copies that survive a g_save reload); only one save's file lives in g_save at a
 * time, reloaded when the user opens the OTHER save's PC box. */
static ChosenMon EWRAM_BSS g_chosen[2][6];             /* [save] -> chosen team */
static int                 g_nchosen[2];
static PkMon    EWRAM_BSS  g_pty[2][6];                 /* both decoded parties  */
static int                 g_npty[2];
static const char*         g_mpath[2];                  /* each save's path      */
static int                 g_mslot[2];                  /* each save's slot      */
static int                 g_loaded;                    /* save now in g_save (-1=none) */
static int                 g_curbox[2];                 /* current PC box per save */
static uint8_t  EWRAM_BSS  g_boxbytes[G3_IN_BOX * 80];  /* one box, raw (2400) */
static PkMon    EWRAM_BSS  g_boxmons[G3_IN_BOX];        /* one decoded box     */
static PkMon    EWRAM_BSS  g_party[6];                  /* trade picker's party */

/* Copy `len` bytes at logical offset `off` of the reassembled PC storage
 * (sections 5..13) straight out of the raw save — no 36 KiB reassembly buffer.
 * A box (2400 B) can straddle the 3968-B section boundary, so walk sections. */
static bool pc_read_range(const uint8_t* save, int slot, uint32_t off, uint32_t len, uint8_t* out) {
  const uint32_t nsec = (uint32_t)(G3_SID_PKMN_STORAGE_END - G3_SID_PKMN_STORAGE_START + 1);
  while (len) {
    uint32_t sec = off / G3_SECTOR_DATA_SIZE;
    uint32_t ino = off % G3_SECTOR_DATA_SIZE;
    if (sec >= nsec) return false;
    int s = gen3_find_section(save, slot, G3_SID_PKMN_STORAGE_START + (int)sec);
    if (s < 0) return false;
    const uint8_t* sd = save + (uint32_t)slot * G3_SLOT_BYTES + (uint32_t)s * G3_SECTOR_SIZE;
    uint32_t chunk = G3_SECTOR_DATA_SIZE - ino;
    if (chunk > len) chunk = len;
    memcpy(out, sd + ino, chunk);
    out += chunk; off += chunk; len -= chunk;
  }
  return true;
}

/* Decode box `box` into g_boxmons (empty slots -> species 0); returns occupancy. */
static int read_box_into(const uint8_t* save, int slot, int box) {
  for (int i = 0; i < G3_IN_BOX; i++) g_boxmons[i].species = 0;
  uint32_t off = 0x0004u + (uint32_t)box * G3_IN_BOX * 80u;  /* PokemonStorage.boxes */
  if (!pc_read_range(save, slot, off, (uint32_t)G3_IN_BOX * 80u, g_boxbytes)) return 0;
  int n = 0;
  for (int i = 0; i < G3_IN_BOX; i++) {
    if (pk_decode_mon(g_boxbytes + (uint32_t)i * 80u, false, &g_boxmons[i])) {
      pk_resolve(&g_boxmons[i]); n++;
    } else {
      g_boxmons[i].species = 0;
    }
  }
  return n;
}

static int chosen_find(int s, uint8_t src, uint8_t box, uint8_t slot) {
  for (int i = 0; i < 6; i++)
    if (g_chosen[s][i].in_use && g_chosen[s][i].src == src && g_chosen[s][i].slot == slot &&
        (src == TP_PARTY || g_chosen[s][i].box == box))
      return i;
  return -1;
}

/* Add/remove a mon from save `s`'s <=6 chosen set. Returns false only on a
 * failed ADD because that save's team is already full. */
static bool chosen_toggle(int s, uint8_t src, uint8_t box, uint8_t slot, const PkMon* m) {
  int idx = chosen_find(s, src, box, slot);
  if (idx >= 0) {                               /* remove + compact */
    for (int i = idx; i < 5; i++) g_chosen[s][i] = g_chosen[s][i + 1];
    g_chosen[s][5].in_use = 0;
    g_nchosen[s]--;
    return true;
  }
  if (g_nchosen[s] >= 6) return false;          /* full */
  ChosenMon* c = &g_chosen[s][g_nchosen[s]++];
  c->in_use = 1; c->src = src; c->box = box; c->slot = slot; c->mon = *m;
  return true;
}

/* Restore remembered PC-box picks by PID: scan every box of the resident save for
 * mons whose personality matches the saved team and add them to save `s`'s chosen
 * set. PID is unique + immutable, so a remembered mon is found wherever it now
 * lives; if it's been released/traded away it simply isn't pre-selected, and the
 * user is free to pick another. Leaves g_boxmons holding the last box scanned
 * (callers that show a box re-read the box they display). */
static void seed_pc_picks(int s, const TpTeam* t) {
  if (!t) return;
  for (int b = 0; b < G3_TOTAL_BOXES && g_nchosen[s] < 6; b++) {
    read_box_into(g_save, g_mslot[s], b);
    for (int sl = 0; sl < G3_IN_BOX && g_nchosen[s] < 6; sl++) {
      PkMon* m = &g_boxmons[sl];
      if (m->species &&
          tp_team_has(t, m->personality, m->species, m->nickname, true /*pid_only*/) &&
          chosen_find(s, TP_PC, (uint8_t)b, (uint8_t)sl) < 0)
        chosen_toggle(s, TP_PC, (uint8_t)b, (uint8_t)sl, m);
    }
  }
}

static void build_choice(int s, SbPartyChoice* out) {
  memset(out, 0, sizeof(*out));
  int n = g_nchosen[s]; if (n > 6) n = 6;
  out->count = (uint8_t)n;
  for (int i = 0; i < n; i++) {
    const PkMon* m = &g_chosen[s][i].mon;
    out->species[i]     = m->species;
    out->heldItems[i]   = m->heldItem;
    out->levels[i]      = m->level;
    out->personality[i] = m->personality;
    out->evs[i]         = (uint8_t)(m->evSum / 6);   /* matches GetAverageEVs */
    for (int k = 0; k < 4; k++) out->moves[i * 4 + k] = m->moves[k];
  }
}

/* (render_mon_stats + team_stats_screen removed -- the stats view is now pls_inspect,
 *  the PokeDNA-look 8-card view-only summary in pls_summary.c. The mix in/out toggle
 *  that team_stats_screen offered is done with A in the grid / party view instead.) */

/* ---- combined two-save register screen (side-by-side) ----------------------
 * Both parties are shown at once (left = save 0, right = save 1). Shoulder L/R
 * opens the PC box of whichever save the cursor is on (its party row + box show
 * below). A toggles a mon in/out of THAT save's team (<=6 each); START commits. */

/* Cell geometry of render_team_side (shared with the focus-frame repaint). */
static int team_cx(int bx, int cell) { return bx + 5 + (cell % 3) * 38; }
static int team_cy(int cell) { return 34 + (cell / 3) * 50; }

/* Move only the focus frame (0 SD reads): erase the old cell's frame, draw the new one's. */
static void team_frame(int bx, int cell, bool on) {
  assert(cell >= 0 && cell < 6);
  int cx = team_cx(bx, cell), cy = team_cy(cell);
  m3_frame(cx - 2, cy - 2, cx + 34, cy + 44, on ? UI_TITLE : UI_PANEL);
}

/* The N/6 count in the panel header. */
static void team_count(int s, int bx) {
  char lab[12];
  ui_fill_rect(bx + BP_W - 26, 19, 24, 8, UI_PANEL);
  siprintf(lab, "%d/6", g_nchosen[s]);
  ui_text(bx + BP_W - 26, 19, g_nchosen[s] ? UI_OK : UI_WARN, lab);
}

/* One party cell: frame, icon (a ROM read) or tag, level. */
static void team_cell(int s, int bx, int cell, int fcell) {
  assert(cell >= 0 && cell < 6);
  char lab[12];
  int cx = team_cx(bx, cell), cy = team_cy(cell);
  if (cell == fcell) m3_frame(cx - 2, cy - 2, cx + 34, cy + 44, UI_TITLE);
  if (cell >= g_npty[s]) return;
  bool ch = chosen_find(s, TP_PARTY, 0, (uint8_t)cell) >= 0;
  draw_mon32(cx, cy, g_pty[s][cell].species, !ch);
  siprintf(lab, "Lv%d", g_pty[s][cell].level);
  ui_text(cx, cy + 34, ch ? UI_TEXT : UI_DIM, lab);
}

/* One save's 3x2 party grid + N/6 count, in a panel. fcell>=0 highlights a cell.
 * only_cell >= 0 repaints just that cell (and the count) over the existing panel. */
static void render_team_side(int s, int bx, const char* owner, int fcell, int only_cell) {
  assert(only_cell >= -1 && only_cell < 6);
  if (only_cell >= 0) {
    int cx = team_cx(bx, only_cell), cy = team_cy(only_cell);
    ui_fill_rect(cx - 2, cy - 2, 37, 47, UI_PANEL);
    team_cell(s, bx, only_cell, fcell);
    team_count(s, bx);
    return;
  }
  ui_panel(bx, 16, BP_W, 128, UI_PANEL, fcell >= 0 ? UI_TITLE : UI_BORDER);
  char hbuf[16];
  ui_truncate(hbuf, owner, 12);
  ui_text(bx + 4, 19, UI_TITLE, hbuf);
  team_count(s, bx);
  for (int cell = 0; cell < 6; cell++) team_cell(s, bx, cell, fcell);
  if (g_npty[s] == 0) ui_text(bx + 4, 36, UI_DIM, "(no party)");
}


/* (render_box_view removed -- the PC box picker is now box_pick_modal, the PokeDNA-look
 *  OBJ-icon box view in box_oam.c + box_view.c.) */

/* Load save `s`, verify it has its own Secret Base, decode its party, default-
 * select the live party. Leaves save `s` resident in g_save. */
static bool setup_save(int s, const BrEntry* e, const char* path, Gen3Version ver) {
  u32 sz = load_path(path);
  Gen3SaveInfo info;
  if (!sz || !gen3_parse_into(g_save, sz, &info, g_sb1) || !info.sb1_ok) {
    show_msg("Cannot read save", base_name(path));
    ui_text(6, 100, UI_DIM, "B = back"); wait_keys(KEY_B);
    return false;
  }
  int slot = info.slot;
  gen3_read_saveblock1(g_save, slot, g_sb1);

  /* The team only registers into the player's OWN secret base (record 0). If they
   * never built one in-game, sb_set_party_from_choice() would silently drop the
   * whole pick (guard on secretBaseId==0) -- refuse up front instead. */
  uint32_t sb_off = gen3_secret_base_offset(ver);
  if (sb_off == 0 || g_sb1[sb_off] == 0) {
    char who[28]; siprintf(who, "%s has no base.", e->trainer);
    show_msg("No Secret Base", who);
    ui_text(6, 96, UI_TEXT, "Build one in-game first.");
    ui_text(6, 116, UI_DIM, "B = back"); wait_keys(KEY_B);
    return false;
  }

  g_mpath[s] = path; g_mslot[s] = slot; g_loaded = s; g_curbox[s] = 0;
  for (int i = 0; i < 6; i++) g_pty[s][i].species = 0;
  g_npty[s] = pk_read_party(g_sb1, false, g_pty[s]);   /* RSE party (not FRLG) */
  for (int i = 0; i < 6; i++) g_chosen[s][i].in_use = 0;
  g_nchosen[s] = 0;

  /* Pre-fill the selection from this player's saved team. With NO saved team the
   * whole party starts selected (first-time behaviour). With a saved team, a mon
   * is pre-selected iff it's in that team -- matched by PID (personality), which is
   * unique and immutable, so the choice is restored even if the mon was moved
   * between the party and the PC. Party slots are seeded here; remembered PC-box
   * picks are found by scanning every box (seed_pc_picks). A remembered mon that's
   * no longer anywhere (released/traded) just isn't pre-selected. */
  const TpTeam* saved = tp_find(e->game, e->trainer, e->tid_public);
  for (int i = 0; i < g_npty[s] && g_nchosen[s] < 6; i++) {
    bool pick = saved ? tp_team_has(saved, g_pty[s][i].personality, g_pty[s][i].species,
                                    g_pty[s][i].nickname, false /*allow legacy species+nick*/)
                      : true;
    if (pick) chosen_toggle(s, TP_PARTY, 0, (uint8_t)i, &g_pty[s][i]);
  }
  seed_pc_picks(s, saved);
  return true;
}

/* Remember save `s`'s CHOSEN team (party AND PC-box picks) so it pre-fills next
 * time and QUICK MODE reflects the real choices. Each mon is stored with its PID
 * (personality) so it's matched back even after being moved between party/boxes. */
static void remember_team_choice(int s, const BrEntry* e) {
  TpMon mons[6];
  int n = 0;
  for (int i = 0; i < g_nchosen[s] && n < 6; i++) {
    const PkMon* m = &g_chosen[s][i].mon;
    mons[n].species = m->species;
    copy_trunc(mons[n].nick, m->nickname, TP_NICK_LEN);
    mons[n].chosen = 1;
    mons[n].pid = m->personality;
    n++;
  }
  tp_set_team(e->game, e->trainer, e->tid_public, e->tid_secret, mons, n);
}

/* Unchoose every mon (party AND PC-box picks) for save `s` in one shot -- so you
 * never have to hunt a PC-picked mon down to cancel it. In-memory only; nothing is
 * written, so re-picking is free. Mirrors setup_save's reset. */
static void chosen_clear(int s) {
  for (int i = 0; i < 6; i++) g_chosen[s][i].in_use = 0;
  g_nchosen[s] = 0;
}

/* Ensure save `s`'s file is the one resident in g_save (needed for PC box reads). */
static void ensure_loaded(int s) {
  if (g_loaded == s) return;
  load_path(g_mpath[s]);     /* reloads g_save; slot already cached in g_mslot[s] */
  g_loaded = s;
}

/* Read the resident save's 14 box-wallpaper ids (PC offset 0x83C2) into wp[14]; 0
 * (Forest) on failure. Only ~14 bytes, so no full 35 KB PC reassembly needed. */
static void read_box_wallpapers(int slot, uint8_t wp[14]) {
  for (int i = 0; i < 14; i++) wp[i] = 0;
  pc_read_range(g_save, slot, 0x83C2u, 14u, wp);
}

/* ---- PokeDNA-look modal PC-box picker (mix multi-select) -----------------------
 * The 6x5 grid of 32x32 mon icons + cursor hand + picked-marks are hardware OBJ
 * sprites (box_oam); the wallpaper / left PKMN-DATA panel / box-name banner are
 * software Mode-3 (box_view). Shares save s's chosen set (g_chosen), so picks made
 * here persist into the party view. D-pad moves the cursor (wraps to the next/prev
 * box at the row edges), A picks/unpicks, SELECT opens the mon's stats, B / L / R
 * returns to the party view. */
static void box_pick_modal(int s, const char* owner) {
  ensure_loaded(s);
  uint8_t wpid[14]; read_box_wallpapers(g_mslot[s], wpid);
  int box = g_curbox[s], cur = 0, bob = 0, frame = 0, tick = 0;
  read_box_into(g_save, g_mslot[s], box);
  boxoam_enter();
  boxoam_load_box(g_boxmons);
  const char* warn = NULL;
  bool rdr_chrome = true, rdr_panel = true, rdr_marks = true;
  while (1) {
    if (rdr_chrome) {
      ui_clear();
      char bn[16]; siprintf(bn, "BOX %d", box + 1);
      boxview_wallpaper(wpid[box]);
      boxview_banner(bn);
      ui_text(BV_WP_X + 2, 152, UI_DIM, "A in/out SEL stat <>box B");
      rdr_chrome = false; rdr_panel = true;
    }
    if (rdr_panel) {
      const PkMon* m = g_boxmons[cur].species ? &g_boxmons[cur] : NULL;
      bool ch = chosen_find(s, TP_PC, (uint8_t)box, (uint8_t)cur) >= 0;
      boxview_panel(m, cur, owner, g_nchosen[s], ch, true /*show_team*/);
      if (warn) ui_text(4, 150, UI_DANGER, warn);          /* overwrite the panel bottom line */
      rdr_panel = false;
    }
    if (rdr_marks) {
      bool pk[30];
      for (int i = 0; i < 30; i++) pk[i] = chosen_find(s, TP_PC, (uint8_t)box, (uint8_t)i) >= 0;
      boxoam_marks(pk);
      rdr_marks = false;
    }
    boxoam_cursor(cur, false);
    vsync(); boxoam_pose_pump(); sfx_tick();
    if (++tick >= 32) { tick = 0; frame ^= 1; bob ^= 1; boxoam_set_frame(frame); boxoam_set_bob(bob); }
    boxoam_commit();
    u16 mv  = key_repeat(KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT);
    u16 hit = key_hit(KEY_A | KEY_B | KEY_SELECT | KEY_L | KEY_R);
    if (!mv && !hit) continue;
    if (warn) { warn = NULL; rdr_panel = true; }            /* clear a stale warning */

    if (hit & (KEY_B | KEY_L | KEY_R)) break;               /* back to the party view */
    else if (hit & KEY_SELECT) {
      if (g_boxmons[cur].species) {
        boxoam_suspend();
        pls_inspect(&g_boxmons[cur]);                       /* PokeDNA-look 8-card stats */
        boxoam_resume();
        rdr_chrome = rdr_marks = true;                      /* stats screen overwrote the bitmap */
      }
    } else if (hit & KEY_A) {
      if (g_boxmons[cur].species) {
        if (!chosen_toggle(s, TP_PC, (uint8_t)box, (uint8_t)cur, &g_boxmons[cur])) warn = "FULL 6!";
        rdr_marks = rdr_panel = true;
      }
    } else {
      int col = cur % 6, row = cur / 6;
      if (mv & KEY_LEFT) {
        if (col > 0) cur--;
        else { box = (box + G3_TOTAL_BOXES - 1) % G3_TOTAL_BOXES; g_curbox[s] = box;
               read_box_into(g_save, g_mslot[s], box); boxoam_load_box(g_boxmons); cur = row * 6 + 5;
               tick = 0; rdr_chrome = rdr_marks = true; }   /* re-sync the bob phase; the pose beat keeps its cadence */
      } else if (mv & KEY_RIGHT) {
        if (col < 5) cur++;
        else { box = (box + 1) % G3_TOTAL_BOXES; g_curbox[s] = box;
               read_box_into(g_save, g_mslot[s], box); boxoam_load_box(g_boxmons); cur = row * 6;
               tick = 0; rdr_chrome = rdr_marks = true; }
      } else if (mv & KEY_UP)   { cur = (row > 0) ? cur - 6 : cur + 24; }
      else if (mv & KEY_DOWN)   { cur = (row < 4) ? cur + 6 : cur - 24; }
      rdr_panel = true;
    }
  }
  boxoam_exit();
  g_curbox[s] = box;
}

/* Pick BOTH saves' teams on one screen. False = user cancelled the whole mix. */
/* (pick_two_teams removed -- superseded by the sequential pick_one_team/pick_n_teams
 *  below, which also covers the 2-save case.) */

/* Single-save register screen for the N-way mixer (one save at a time). Reuses the
 * per-save grid + PC-box views; pre-filled from this save's saved preset (team
 * memory). START confirms (>=1 mon) and remembers the choice; B cancels the whole
 * mix. Returns false on cancel / load failure. */
static bool pick_one_team(const BrEntry* e, const char* path, Gen3Version ver,
                          int which, int total, SbPartyChoice* out) {
  g_loaded = -1;
  if (!setup_save(0, e, path, ver)) return false;
  char owner[20]; siprintf(owner, "%s %s", e->trainer, game_tag(e));
  int gcol = 0, grow = 0;
  const char* warn = NULL;
  /* what to repaint: full (entry, after a sub-screen), focus (a move: two frames, 0 reads),
   * one cell (an A toggle: its icon + the count), the footer line */
  bool rdr_full = true, rdr_foot = true;
  int  rdr_cell = -1, shown = -1;
  while (1) {
    int cell = grow * 3 + (gcol % 3);
    if (rdr_full) {
      ui_clear();
      char hdr[36]; siprintf(hdr, "REGISTER  save %d/%d", which, total);
      ui_text(2, 0, UI_TITLE, hdr);
      ui_text(150, 0, UI_DIM, "up to 6");
      render_team_side(0, 60, owner, cell, -1);
      shown = cell; rdr_full = false; rdr_foot = true; rdr_cell = -1;
    } else {
      if (cell != shown) { team_frame(60, shown, false); team_frame(60, cell, true); shown = cell; }
      if (rdr_cell >= 0) { render_team_side(0, 60, owner, cell, rdr_cell); rdr_cell = -1; }
    }
    if (rdr_foot) {
      ui_fill_rect(0, FOOT_Y, 240, 8, UI_BG);
      ui_text(2, FOOT_Y, warn ? UI_WARN : UI_DIM, warn ? warn : "A pk L PC R clr SEL st START");
      rdr_foot = false;
    }
    vsync();
    u16 mv  = key_repeat(KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT);
    u16 hit = key_hit(KEY_A | KEY_B | KEY_START | KEY_SELECT | KEY_L | KEY_R);
    if (!mv && !hit) continue;
    if (warn) rdr_foot = true;                                /* a stale warning is erased */
    warn = NULL;

    if (hit & KEY_START) {
      if (g_nchosen[0] == 0) { warn = "Pick >=1 mon!"; rdr_foot = true; continue; }
      build_choice(0, out);
      remember_team_choice(0, e);    /* tp_set_team; caller tp_saves after commit */
      return true;
    }
    if (hit & KEY_B) return false;                 /* cancel the whole mix */
    else if (hit & KEY_L) { box_pick_modal(0, owner); rdr_full = true; }   /* PokeDNA-look PC box picker */
    else if (hit & KEY_R) {                                    /* clear ALL picks (party + PC) */
      chosen_clear(0);
      if (config_get_sfx_enabled()) sfx_play(SFX_CANCEL);
      warn = "Cleared all picks"; rdr_full = true;
    }
    else if (hit & KEY_SELECT) {
      if (cell < g_npty[0]) { pls_inspect(&g_pty[0][cell]); rdr_full = true; }   /* PokeDNA-look 8-card stats */
    }
    else if (hit & KEY_A) {
      if (cell < g_npty[0]) {
        if (chosen_toggle(0, TP_PARTY, 0, (uint8_t)cell, &g_pty[0][cell])) rdr_cell = cell;
        else { warn = "Team is full (6)!"; rdr_foot = true; }
      }
    }
    else if (mv & KEY_LEFT)  { if (gcol > 0) gcol--; }
    else if (mv & KEY_RIGHT) { if (gcol < 2) gcol++; }
    else if (mv & (KEY_UP | KEY_DOWN)) grow ^= 1;
  }
}

/* Pick each of the n saves' teams in turn (pre-filled from each save's preset). */
static bool pick_n_teams(BrEntry ents[], char paths[][PATH_MAX], Gen3Version vers[], int n,
                         SbPartyChoice choices[]) {
  for (int i = 0; i < n; i++)
    if (!pick_one_team(&ents[i], paths[i], vers[i], i + 1, n, &choices[i])) return false;
  return true;
}

/* ===================== mix flow ========================================= */

static void result_screen(const char* title, u16 ink, const char* l1, const char* l2) {
  ui_clear();
  ui_text(6, 50, ink, title);
  if (l1) ui_text(6, 70, UI_TEXT, l1);
  if (l2) ui_text(6, 84, UI_TEXT, l2);
  char line[48];
  siprintf(line, "See %s", LOG_PATH);
  ui_text(6, 108, UI_DIM, line);
  ui_text(6, 124, UI_DIM, "B = back");
  wait_keys(KEY_B);
}

/* ---- optional animations + sound (Phase 3) ---------------------------------
 * All of this runs in the normal ROM-mapped, IRQs-on UI loop AROUND the SD write
 * (never during it). Toggleable via settings; hold R to fast-forward. */

static int  anim_fast(void) { return key_is_down(KEY_R) ? 3 : 1; }   /* hold R = speed up */
static void anim_frame(void) { vsync(); sfx_tick(); }

/* Play a jingle for `frames` frames (used after a mix; no visuals). Always a fixed
 * step so R (fast-forward, for visuals) never truncates an audio-only cue. */
static void play_jingle(int id, int frames) {
  sfx_play(id);
  for (int t = 0; t < frames; t++) anim_frame();
  sfx_silence();
}

/* ---- redesigned trade + record-mix animations (procedural, art-free) ------ *
 * Per design/spec/ Animations: trade = two orbs arc past each other, crossover
 * flash + ring + sparks, land swapped; mix = a node per save around a hub,
 * particles converge, burst -> result. Themed by the active palette; honour the
 * Animations toggle and hold-R fast-forward. Abstract orbs (not sprites) so they
 * look identical on the art-free build. */

static void ui_disc(int cx, int cy, int r, u16 c);   /* defined with the menu helpers */

/* 16-point unit circle (x,y * 256) for cheap ring outlines + node placement */
static const int CIRC_X[16] = { 256, 236, 181,  98,   0, -98,-181,-236,-256,-236,-181, -98,   0,  98, 181, 236 };
static const int CIRC_Y[16] = {   0,  98, 181, 236, 256, 236, 181,  98,   0, -98,-181,-236,-256,-236,-181, -98 };

static void ring_poly(int cx, int cy, int r, u16 c) {   /* 16-gon ring of radius r */
  int px = cx + r, py = cy;
  for (int i = 1; i <= 16; i++) {
    int a = i & 15, nx = cx + (CIRC_X[a] * r >> 8), ny = cy + (CIRC_Y[a] * r >> 8);
    m3_line(px, py, nx, ny, c); px = nx; py = ny;
  }
}

static void orb(int cx, int cy, int r, u16 body, u16 core) {   /* glow + body + bright core */
  ui_disc(cx, cy, r + 1, g_theme.line);
  ui_disc(cx, cy, r, body);
  ui_disc(cx, cy, r / 2, core);
}

static void burst_fx(int cx, int cy, int t, u16 ring, u16 inner) {   /* flash -> ring + sparks */
  if (t < 3) { m3_fill(g_theme.text); return; }               /* white flash */
  ui_clear();
  int r = 6 + t * 6;
  ring_poly(cx, cy, r, ring);
  ring_poly(cx, cy, r / 2, inner);
  for (int k = 0; k < 16; k += 2)
    m3_line(cx, cy, cx + (CIRC_X[k] * r >> 8), cy + (CIRC_Y[k] * r >> 8), g_theme.gold);
}

/* Record-mix: `n` save-nodes around a hub, particles stream inward, then a burst.
 * Caller shows the result afterward. n clamped to 2..4. */
static void mix_anim_play(int n) {
  if (n < 2) n = 2; else if (n > 4) n = 4;
  if (!config_get_anim_enabled()) { play_jingle(SFX_SUCCESS, 30); return; }
  const int cx = 120, cy = 84, R = 52;
  int nx[4], ny[4];
  for (int i = 0; i < n; i++) {                            /* spread nodes around hub */
    int a = (i * 16) / n;
    nx[i] = cx + (CIRC_X[a] * R >> 8);
    ny[i] = cy + (CIRC_Y[a] * R >> 8);
  }
  sfx_play(SFX_SUCCESS);
  for (int t = 0; t <= 60; t += anim_fast()) {             /* particles node -> hub */
    ui_clear();
    ui_text(78, 10, UI_TITLE, "MIXING");
    ring_poly(cx, cy, R + 14, g_theme.line);
    for (int i = 0; i < n; i++) {
      orb(nx[i], ny[i], 9, g_theme.accent, g_theme.text);
      for (int p = 0; p < 3; p++) {
        int u = (t * 4 + p * 20) % 60;
        ui_disc(nx[i] + (cx - nx[i]) * u / 60, ny[i] + (cy - ny[i]) * u / 60, 2, g_theme.gold);
      }
    }
    orb(cx, cy, 10, g_theme.ok, g_theme.text);             /* the hub */
    ui_text(2, FOOT_Y, UI_DIM, "hold R = fast");
    anim_frame();
  }
  for (int t = 0; t < 16; t += anim_fast()) { burst_fx(cx, cy, t, g_theme.ok, g_theme.accent); anim_frame(); }
  sfx_silence();
}

/* ---- quick mode: saved teams, one confirm, then reboot to menu ----------------
 * Quick mode skips the interactive picker and the reboots straight to the flashcart;
 * it uses each save's REMEMBERED team exactly as the picker would pre-fill it (party
 * AND PC-box picks, restored by PID via setup_save), so it mixes the same mons you
 * last chose -- not just the live party. Backups follow the "Make backups" setting. */

static bool quick_confirm_multi(const BrEntry ents[], int n) {
  bool bak = config_get_make_backups();
  ui_clear();
  ui_text(6, 4, UI_TITLE, "QUICK MIX");
  char line[48];
  for (int i = 0; i < n && i < MIX_MAX_SAVES; i++) {
    siprintf(line, "%d: %s %s", i + 1, ents[i].trainer, game_tag(&ents[i]));
    ui_text(6, 22 + i * 10, UI_TEXT, line);
  }
  ui_text(6, 72,  UI_DIM,    "Uses each save's saved team.");
  ui_text(6, 92,  UI_WARN,   "Skips picking, mixes all,");
  ui_text(6, 104, bak ? UI_WARN : UI_DANGER, bak ? "backs up each (.bak), then"
                                                 : "NO BACKUP (setting off), then");
  ui_text(6, 116, UI_WARN,   "reboots to the flashcart.");
  ui_text(6, 138, UI_OK,   "A = mix now    B = cancel");
  u16 c = wait_keys(KEY_A | KEY_B);
  return (c & KEY_A) != 0;
}

/* Persist the exact save set of the most recent successful mix so the 1-Tap
 * launcher ROM (PLS_TURBO build) can replay it hands-free. Each save's Pokemon
 * choices already live in teams.json (by identity + PID); here we store only the
 * identity + path + version needed to re-open each save and look its team up.
 * Format: "n=<count>\n" then one "ver|game|tidpub|tidsec|trainer|path" per save. */
static void save_lastmix(const char* const paths[], const Gen3Version vers[],
                         const BrEntry ents[], int n) {
  static char EWRAM_BSS lm[(PATH_MAX + 48) * MIX_MAX_SAVES + 24];
  int o = siprintf(lm, "n=%d\n", n);
  for (int i = 0; i < n; i++)
    o += siprintf(lm + o, "%d|%u|%u|%u|%s|%s\n",
                  (int)vers[i], (unsigned)ents[i].game,
                  (unsigned)ents[i].tid_public, (unsigned)ents[i].tid_secret,
                  ents[i].trainer[0] ? ents[i].trainer : "?", paths[i]);
  FIL f;
  if (f_open(&f, LASTMIX_PATH, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) return;
  UINT bw; f_write(&f, lm, (UINT)o, &bw); f_close(&f);
}

static void quick_mix_flow_multi(const char* paths[], Gen3Version vers[], const BrEntry ents[], int n) {
  if (!quick_confirm_multi(ents, n)) return;
  bool bak = config_get_make_backups();

  /* Resolve each save's remembered team into an explicit base-party choice, exactly
   * as the interactive picker would pre-fill (setup_save restores party + PC picks
   * by PID). build_choice snapshots it, so g_save can be reused as the work buffer. */
  static SbPartyChoice qchoices[MIX_MAX_SAVES];
  const SbPartyChoice* ovrs[MIX_MAX_SAVES];
  static uint8_t omits[MIX_MAX_SAVES];
  show_msg("Quick mixing...", "preparing saved teams...");
  log_line("=== QUICK MIX (%d saves, backup=%d) ===", n, (int)bak);
  for (int i = 0; i < n; i++) {
    if (!setup_save(0, &ents[i], paths[i], vers[i])) {   /* shows its own error screen */
      result_screen("QUICK MIX ABORTED", UI_WARN, "A save could not be prepared.", "Nothing written.");
      return;
    }
    build_choice(0, &qchoices[i]);
    ovrs[i]  = &qchoices[i];
    omits[i] = 0;
    log_line("QUICK SAVE%d: %d mon(s) from saved team", i + 1, (int)qchoices[i].count);
  }

  show_msg("Quick mixing...", bak ? "(backing up first)" : "(no backup)");
  static MixStats qstats[MIX_MAX_SAVES];
  SfStatus cst = sf_mix_multi(paths, vers, omits, ovrs, n, true /*commit*/, bak, g_save, qstats);
  log_line("quick mix: %s", cst == SF_OK ? "OK" : sf_status_str(cst));
  if (cst == SF_OK)
    for (int i = 0; i < n; i++)
      log_line("QUICK SAVE%d: imported %d dup %d host %d/20%s", i + 1,
               qstats[i].imported, qstats[i].duplicates, qstats[i].host_used, qstats[i].overflow ? " (OVERFLOW)" : "");
  log_flush_to_sd(LOG_PATH);
  if (cst != SF_OK) {
    result_screen("QUICK MIX FAILED", UI_DANGER, sf_status_str(cst), bak ? "Backups kept (.bak)." : "No backup made.");
    return;
  }
  save_lastmix(paths, vers, ents, n);   /* remember this set for the 1-Tap launcher */
  ui_clear();
  ui_text(6, 60, UI_OK,   bak ? "MIX COMPLETE (backed up)" : "MIX COMPLETE (no backup)");
  ui_text(6, 78, UI_TEXT, "Rebooting to flashcart...");
  sfx_play(SFX_SUCCESS);
  for (int i = 0; i < 120; i++) { vsync(); sfx_tick(); }   /* ~2s so the message is seen */
  sfx_silence();
  flashcartio_reboot();                     /* no return on Omega/EverDrive */
  /* Only reached if reboot is unsupported (no/unknown cart). */
  result_screen("MIX COMPLETE", UI_OK, bak ? "All saves updated & backed up." : "All saves updated (no .bak).",
                "Reboot-to-menu not supported here.");
}

/* Log a save's identity (path, game, trainer, IDs) so the SD log unambiguously
 * tells the two save files apart. Shared by the mix and trade flows. */
static void log_save_identity(const char* tag, const char* path, const char* game_str,
                              const BrEntry* e) {
  log_line("%s %s | game %s | trainer '%s' | TID %u (sec %u)",
           tag, path, game_str, e->trainer[0] ? e->trainer : "?",
           (unsigned)e->tid_public, (unsigned)e->tid_secret);
}

static void run_mix_flow(void) {
  if (active_flashcart != EZ_FLASH_OMEGA) {     /* mix writes -> Omega-only (rule #4) */
    show_msg("Record Mix is Omega-only", "EverDrive runs read-only.");
    ui_text(6, 100, UI_DIM, "B = back"); wait_keys(KEY_B);
    return;
  }
  static char        paths[MIX_MAX_SAVES][PATH_MAX];
  static Gen3Version vers[MIX_MAX_SAVES];
  static BrEntry     ents[MIX_MAX_SAVES];
  int n = browse_multi(paths, vers, ents, MIX_MAX_SAVES);
  if (n < 2) return;

  log_line("=== RECORD MIX (%s mode, %d saves) ===", config_get_quick_mode() ? "QUICK" : "regular", n);
  for (int i = 0; i < n; i++) {
    char tag[16]; siprintf(tag, "MIX SAVE%d", i + 1);
    log_save_identity(tag, paths[i], game_tag(&ents[i]), &ents[i]);
  }
  for (int i = 0; i < n; i++)
    for (int j = i + 1; j < n; j++)
      if (ents[i].tid_public == ents[j].tid_public && strcmp(ents[i].trainer, ents[j].trainer) == 0)
        log_line("MIX WARNING: SAVE%d & SAVE%d are the SAME trainer -- a base can't mix into "
                 "its own owner, so that pair imports nothing.", i + 1, j + 1);
  log_flush_to_sd(LOG_PATH);

  const char* cpaths[MIX_MAX_SAVES];
  for (int i = 0; i < n; i++) cpaths[i] = paths[i];

  if (config_get_quick_mode()) { quick_mix_flow_multi(cpaths, vers, ents, n); return; }

  /* Per-save sequential team picker (each pre-filled from its saved preset). Each
   * save's choice is remembered (tp_update) as it's confirmed; tp_save'd after a
   * successful commit. The omit masks are unused on the explicit-choice path. */
  static SbPartyChoice choices[MIX_MAX_SAVES];
  if (!pick_n_teams(ents, paths, vers, n, choices)) return;
  const SbPartyChoice* ovrs[MIX_MAX_SAVES];
  static uint8_t omits[MIX_MAX_SAVES];
  for (int i = 0; i < n; i++) { ovrs[i] = &choices[i]; omits[i] = 0; }

  show_msg("Dry-run mixing...", "(nothing written)");
  log_line("=== MIX dry-run (%d saves) ===", n);
  static MixStats stats[MIX_MAX_SAVES];
  SfStatus st = sf_mix_multi(cpaths, vers, omits, ovrs, n, false, true, g_save, stats);
  log_line("mix dry-run: %s", st == SF_OK ? "PASS" : sf_status_str(st));
  if (st == SF_OK)
    for (int i = 0; i < n; i++)
      log_line("MIX SAVE%d<-others: imported %d, dup %d, host %d/20%s", i + 1,
               stats[i].imported, stats[i].duplicates, stats[i].host_used, stats[i].overflow ? " (OVERFLOW)" : "");
  log_flush_to_sd(LOG_PATH);
  if (st != SF_OK) { result_screen("DRY-RUN FAILED", UI_WARN, sf_status_str(st), "Nothing written."); return; }

  ui_clear();
  ui_text(6, 4, UI_TITLE, "DRY-RUN OK (untouched)");
  char line[48];
  for (int i = 0; i < n; i++) {
    char nm[10]; ui_truncate(nm, ents[i].trainer[0] ? ents[i].trainer : "?", 8);
    siprintf(line, "%d %-8s +%d new dup%d %d/20%s", i + 1, nm,
             stats[i].imported, stats[i].duplicates, stats[i].host_used, stats[i].overflow ? " F" : "");
    ui_text(6, 20 + i * 11, UI_TEXT, line);
  }
  bool bak = config_get_make_backups();
  ui_text(6, 20 + n * 11 + 6,  UI_OK,   bak ? "A = COMMIT (writes all, .bak)"
                                            : "A = COMMIT (writes, NO .bak)");
  ui_text(6, 20 + n * 11 + 18, UI_WARN, "B = cancel");
  u16 c = wait_keys(KEY_A | KEY_B);
  if (c & KEY_B) return;

  show_msg("Writing saves...", NULL);
  log_line("=== MIX commit (%d saves, backup=%d) ===", n, (int)bak);
  SfStatus cst = sf_mix_multi(cpaths, vers, omits, ovrs, n, true, bak, g_save, NULL);
  log_line("mix commit: %s", cst == SF_OK ? "OK" : sf_status_str(cst));
  log_flush_to_sd(LOG_PATH);

  if (cst == SF_OK) {
    tp_save(PREFS_PATH);   /* each save's choice was tp_set_team'd in pick_one_team */
    save_lastmix(cpaths, vers, ents, n);   /* remember this set for the 1-Tap launcher */
    mix_anim_play(n);      /* redesigned record-mix animation (was a bare jingle) */
    result_screen("MIX COMPLETE", UI_OK, bak ? "All saves updated & backed up." : "All saves updated (no .bak).",
                  "Load in-game; bases battleable.");
  } else {
    result_screen("COMMIT FAILED", UI_WARN, sf_status_str(cst), bak ? "Backups kept." : "No backup made.");
  }
}

/* ===================== trade flow ====================================== */

static const char* trade_tag(const BrEntry* e) {
  switch ((TradeGame)e->tgame) {
    case TG_RS:      return "R/S";
    case TG_EMERALD: return "Emer";
    case TG_FRLG:    return "FRLG";
    default:         return "?";
  }
}

#define TRADE_LIST_ROWS 13   /* one row reserved for the full-filename line */

/* ---- S1 CHOOSE GAMES: both saves up front, one scan per folder entered (trade-ui-v2 1b) ----
 * The list shows the folder; the two boxes below hold by-value copies of the picked saves, so the
 * two games may sit in different folders. Cursor keys repaint the list rows only (0 SD reads);
 * a box repaints only when its s_s1_dirty flag is set (a fill/clear of that slot, or a rescan). */
static bool s_s1_dirty[2];

typedef struct {
  int         sel, top;
  bool        has[2];
  bool        list_dirty, head_dirty, foot_dirty, border_dirty;
  const char* warn;               /* inline footer warning until the next key, else NULL */
} S1State;

/* One strip cell (3x2 grid, 38 px pitch): the 16x16 icon with a ROM, else the 3-letter tag in the
 * proportional face; the level is left-aligned at x+21. Eggs read EGG, bad eggs "?". */
static void s1_cell(int x, int y, uint16_t sp, uint8_t lv, u16 ink) {
  assert(x >= 0 && y >= 0);
  char t[4];
  bool special = (sp == TRADE_PV_EGG || sp == TRADE_PV_BAD);
  if (special || !art_icon16(x, y, sp, false, AD_NORMAL)) {
    if (sp == TRADE_PV_EGG)      { t[0] = 'E'; t[1] = 'G'; t[2] = 'G'; t[3] = 0; }
    else if (sp == TRADE_PV_BAD) { t[0] = '?'; t[1] = 0; }
    else {
      const char* n = gen3_species_name(sp);
      int i = 0; for (; i < 3 && n[i]; i++) t[i] = n[i];
      t[i] = 0;
    }
    ui_ptext(x, y + 4, ink, t);
  }
  if (sp != TRADE_PV_EGG) {
    char l[6]; siprintf(l, "%d", lv);
    ui_ptext_tight(x + 21, y + 4, UI_DIM, l);   /* left-aligned in a fixed column after the 18 px tag: "100" ends by x+34, and a level reads with ITS tag, not the next */
  }
}

static u16 s1_border(const S1State* st, int sd) {
  return (!st->has[sd] && (sd == 0 || st->has[0])) ? UI_TITLE : UI_BORDER;
}

/* Name cuts that keep the END ("head~tail"): copies such as "... (USA) 1.sav" / "... 2.sav" differ
 * only there, so cutting the tail made two picks look identical. */
static void ptext_fit_mid(int x, int y, int w, u16 ink, const char* s) {
  char b[BR_NAME + 3];
  int n = (int)strlen(s);
  assert(s && w > 0);
  if (ui_ptext_w(s) <= w || n >= BR_NAME) { ui_ptext_fit(x, y, w, ink, s); return; }
  if (tc_mid_fit(b, s, n < 10 ? n : 10, w, ui_ptext_w)) { ui_ptext(x, y, ink, b); return; }
  ui_ptext_fit(x, y, w, ink, s + tc_tail_start(s, n < 10 ? n : 10));
}

/* Monospace twin for the list: `cols` columns, the last 6 kept ("Pokemon ~ 1.sav"). */
static void trunc_mid(char* out, const char* in, int cols) { tc_mid_cols(out, in, cols); }

/* One game box (side = 0 at LP_X, 1 at RP_X). e == NULL: the empty slot. */
static void render_trade_panel(int px, int py, const BrEntry* e, const char* label, u16 border) {
  assert(px == LP_X || px == RP_X);
  assert(py >= BP_Y && py + 70 <= BP_Y + BP_H);
  int side = (px == RP_X) ? 1 : 0;
  char line[40];
  const int mw = BP_W - 6;
  ui_panel(px, py, BP_W, BP_H, UI_PANEL, border);
  if (!e) {
    siprintf(line, "GAME %d: A = pick", side + 1);
    ui_ptext_fit(px + 3, py + 2, mw, UI_DIM, line);
    return;
  }
  siprintf(line, "GAME %d %s %05u", side + 1, e->trainer[0] ? e->trainer : "?", (unsigned)e->tid_public);
  ui_ptext_fit(px + 3, py + 2, mw, UI_TITLE, line);
  ui_ptext_fit(px + 3, py + 11, mw, UI_OK, label);
  int nshow = e->party_n > 6 ? 6 : e->party_n;
  for (int i = 0; i < nshow; i++)
    s1_cell(px + 2 + 38 * (i % 3), py + 21 + 16 * (i / 3), e->pspecies[i], e->plevel[i],
            (i & 1) ? UI_SAVECLR : UI_TEXT);
  if (nshow == 0) ui_ptext_fit(px + 3, py + 22, mw, UI_DIM, "(no team)");
  char l1[19]; int a = 0;                       /* the file name over two lines of 18 */
  for (; a < 18 && e->name[a]; a++) l1[a] = e->name[a];
  l1[a] = 0;
  ui_ptext_fit(px + 3, py + 54, mw, UI_OK, l1);
  if (e->name[a]) ptext_fit_mid(px + 3, py + 62, mw, UI_OK, e->name + a);
}

static void s1_render_list(const S1State* st) {
  assert(st);
  char line[48], nbuf[40];
  int rows = br_rows();
  ui_fill_rect(0, LIST_BOX_Y, 240, BP_Y - LIST_BOX_Y, UI_BG);
  ui_panel(0, LIST_BOX_Y, 240, LIST_BOX_H, UI_PANEL, UI_BORDER);
  for (int r = 0; r < LIST_ROWS; r++) {
    int row = st->top + r;
    if (row >= rows) break;
    BrEntry* e = br_entry(row);
    u16 ink;
    if (!e) { siprintf(line, " [..] up"); ink = UI_WARN; }
    else if (e->is_dir) { ui_truncate(nbuf, e->name, 21); siprintf(line, " %-21s   DIR", nbuf); ink = UI_DIRCLR; }
    else {   /* 1 + 15 + 1 + 7 + 1 + 4 = 29 cols: the name keeps its end, the game is a 4-letter tag */
      trunc_mid(nbuf, e->name, 15);
      siprintf(line, " %-15s %-7s %s", nbuf, e->trainer, tl_game_tag4(e->tgame, e->name));
      ink = UI_SAVECLR;
    }
    ui_text_sel(3, LROW0_Y + r * LROW_H, 234, row == st->sel, ink, line);
  }
  if (g_nentries == 0) ui_text(40, LROW0_Y + 2 * LROW_H, UI_DIM, "No Gen-3 saves here");
}

/* The folder keeps its TAIL ("~" in front when cut), so a deep path still names where you are. */
static void s1_cwd_tail(char* out, int maxw) {
  const char* p = g_cwd;
  assert(out && maxw > 8);
  out[0] = 0;
  if (ui_ptext_w(p) > maxw) {
    char tmp[PATH_MAX + 2];
    int len = (int)strlen(p);
    for (int i = 1; i < len; i++) {              /* bounded by the path length */
      siprintf(tmp, "~%s", p + i);
      if (ui_ptext_w(tmp) <= maxw) { strcpy(out, tmp); return; }
    }
    strcpy(out, "~");
    return;
  }
  strcpy(out, p);
}

/* noinline: its cw[] buffers must not fold into main's frame (every stack chain starts there) */
__attribute__((noinline)) static void s1_render_head(const S1State* st) {
  char cw[PATH_MAX + 2];
  BrEntry* e = br_entry(st->sel);
  ui_fill_rect(0, HDR_Y, 240, LIST_BOX_Y, UI_BG);
  s1_cwd_tail(cw, 62);
  ui_ptext(2, HDR_Y + 1, UI_TITLE, cw);
  /* the highlighted row's FULL name (the list column is cut at 10) */
  ptext_fit_mid(68, HDR_Y + 1, 170, e ? (e->is_dir ? UI_DIRCLR : UI_SAVECLR) : UI_WARN, e ? e->name : "..");
}

static void s1_render(S1State* st, const BrEntry* eA, const BrEntry* eB) {
  assert(st);
  assert(eA && eB);
  if (st->head_dirty) { s1_render_head(st); st->head_dirty = false; }
  if (st->list_dirty) { s1_render_list(st); st->list_dirty = false; }
  for (int sd = 0; sd < 2; sd++) {
    const BrEntry* e = st->has[sd] ? (sd ? eB : eA) : NULL;
    if (s_s1_dirty[sd]) {
      render_trade_panel(sd ? RP_X : LP_X, BP_Y, e, e ? tl_game_label(e->tgame, e->name) : "", s1_border(st, sd));
      s_s1_dirty[sd] = false;
    } else if (st->border_dirty) {   /* only the highlight moved: recolour the frame, 0 SD reads */
      ui_panel_frame(sd ? RP_X : LP_X, BP_Y, BP_W, BP_H, s1_border(st, sd));
    }
  }
  st->border_dirty = false;
  if (st->foot_dirty) {
    ui_fill_rect(0, FOOT_Y, 240, 160 - FOOT_Y, UI_BG);
    if (st->warn) ui_text(2, FOOT_Y, UI_WARN, st->warn);
    else ui_text(2, FOOT_Y, UI_DIM, "A pick  B undo/up  START go");
    st->foot_dirty = false;
  }
}

/* Folder moves: rescan, cursor to row 0, remember the folder, repaint everything (the scan's
 * "Scanning..." message cleared the whole screen, footer included). A failed scan goes back up. */
static void s1_rescan(S1State* st) {
  assert(st);
  if (browse_scan() < 0) {
    path_up();
    (void)browse_scan();           /* the parent was readable a moment ago; a second failure leaves it empty */
    st->warn = "Cannot read folder";
  }
  st->sel = 0; st->top = 0;
  persist_cwd();
  st->list_dirty = st->head_dirty = st->foot_dirty = st->border_dirty = true;
  s_s1_dirty[0] = s_s1_dirty[1] = true;
}

/* A: enter a dir / "..", fill the next free slot, or (both set, on a save row) approve.
 * Returns true when the chooser is approved. */
static bool s1_press_a(S1State* st, char* pathA, BrEntry* eA, char* pathB, BrEntry* eB) {
  assert(st && pathA && pathB);
  assert(eA && eB);
  assert(st->sel >= 0 && (br_rows() == 0 || st->sel < br_rows()));
  BrEntry* e = br_entry(st->sel);
  if (!e) { if (!at_root()) { path_up(); s1_rescan(st); } return false; }
  if (e->is_dir) {
    char np[PATH_MAX];
    if (path_join(g_cwd, e->name, np)) { strcpy(g_cwd, np); s1_rescan(st); }
    return false;
  }
  if (st->has[0] && st->has[1]) return true;
  char full[PATH_MAX];
  if (!path_join(g_cwd, e->name, full)) return false;
  if (st->has[0] && trade_path_same(pathA, full)) { st->warn = "Same save - pick another"; st->foot_dirty = true; return false; }
  int sd = st->has[0] ? 1 : 0;
  strcpy(sd ? pathB : pathA, full);
  *(sd ? eB : eA) = *e;
  st->has[sd] = true;
  s_s1_dirty[sd] = true;                  /* the filled box repaints; the other only moves its highlight */
  st->border_dirty = true;
  return false;
}

/* B: undo GAME 2, else GAME 1, else up a folder; false = exit (root, nothing picked). */
static bool s1_press_b(S1State* st) {
  assert(st);
  assert(st->sel >= 0);
  int sd = st->has[1] ? 1 : (st->has[0] ? 0 : -1);
  if (sd >= 0) { st->has[sd] = false; s_s1_dirty[sd] = true; st->border_dirty = true; return true; }
  if (at_root()) return false;
  path_up(); s1_rescan(st);
  return true;
}

static void s1_move(S1State* st, u16 mv, u16 hit) {
  assert(st);
  int rows = br_rows();
  assert(st->sel >= 0);
  if (!rows) return;
  if (mv & KEY_DOWN)        st->sel = (st->sel + 1) % rows;
  else if (mv & KEY_UP)     st->sel = (st->sel == 0) ? rows - 1 : st->sel - 1;
  else if (hit & KEY_RIGHT) { st->sel += 7; if (st->sel >= rows) st->sel = rows - 1; }
  else if (hit & KEY_LEFT)  { st->sel -= 7; if (st->sel < 0) st->sel = 0; }
  else if (hit & KEY_L)     st->sel = 0;
  else if (hit & KEY_R)     st->sel = rows - 1;
  st->list_dirty = true;
  st->head_dirty = true;
}

/* S1: choose both games. Fills pathA/eA and pathB/eB (by value); false = the user left. `keep`:
 * both slots start filled with what the caller passes in (S2's "back", games kept). */
static bool trade_choose_games(char* pathA, BrEntry* eA, char* pathB, BrEntry* eB, bool keep) {
  assert(pathA && pathB && eA && eB);
  if (browse_scan() < 0) halt_msg("Cannot read SD");
  S1State st = { 0, 0, { keep, keep }, true, true, true, true, NULL };
  ui_clear();
  s_s1_dirty[0] = s_s1_dirty[1] = true;
  while (1) {
    int rows = br_rows();
    if (rows == 0) st.sel = 0; else if (st.sel >= rows) st.sel = rows - 1;
    if (st.sel < st.top) st.top = st.sel;
    if (st.sel >= st.top + LIST_ROWS) st.top = st.sel - LIST_ROWS + 1;
    if (st.top < 0) st.top = 0;
    s1_render(&st, eA, eB);
    vsync();
    u16 mv  = key_repeat(KEY_UP | KEY_DOWN);
    u16 hit = key_hit(KEY_LEFT | KEY_RIGHT | KEY_L | KEY_R | KEY_A | KEY_B | KEY_START);
    if (!mv && !hit) continue;
    if (st.warn) { st.warn = NULL; st.foot_dirty = true; }
    if (hit & KEY_B) { if (!s1_press_b(&st)) return false; }
    else if (hit & KEY_A) { if (s1_press_a(&st, pathA, eA, pathB, eB)) return true; }
    else if (hit & KEY_START) {
      if (st.has[0] && st.has[1]) return true;
      st.warn = "Pick two games first"; st.foot_dirty = true;
    }
    else s1_move(&st, mv, hit);
  }
}

/* ---- multi-mon head-to-head trade: ordered N-for-N picker + flow -------------
 * Build an ORDERED list of mons from each save (party + PC boxes), forcing equal
 * counts so it's a real trade; pair i of A swaps with pair i of B, each keeping its
 * own party/PC position. The second picker shows the A<->B pairing on the left. */


/* ---- PC-box trade picker: PokeDNA-style box grid + party panel -----------------
 * State, focus, picks and the dirty mask live in tpick_core (host-tested); this file
 * loads a save, draws, and turns TA_* actions into side effects. Every key is served
 * from RAM: moving, picking, the A-menu and the party panel read nothing from the SD. */
_Static_assert(TP_KEY_A == KEY_A && TP_KEY_B == KEY_B && TP_KEY_SELECT == KEY_SELECT &&
               TP_KEY_START == KEY_START && TP_KEY_RIGHT == KEY_RIGHT && TP_KEY_LEFT == KEY_LEFT &&
               TP_KEY_UP == KEY_UP && TP_KEY_DOWN == KEY_DOWN && TP_KEY_R == KEY_R &&
               TP_KEY_L == KEY_L, "tpick key bits must equal tonc KEY_*");

typedef struct {
  TpState st;
  uint8_t wp[14];          /* the save's 14 box wallpaper ids         */
  int     slot;            /* save slot in g_save                     */
  bool    party_open;      /* party panel (and its OBJ strip) is up   */
  bool    obj_off;         /* OBJ suspended while the A-menu is up    */
  char    owner[24];       /* "PICK n <trainer>" panel header         */
  bool    party_drawn;     /* the last full repaint had the party panel */
  int8_t  psel_drawn;      /* party highlight on screen: -1 none, 0..5, 6 = CANCEL */
} TpCtx;

static TradeLoc tp_box_loc(const TpState* st, int cell) {
  TradeLoc q;
  q.kind = TLOC_BOX; q.pslot = 0; q.box = st->box; q.bslot = (uint8_t)cell;
  return q;
}
static TradeLoc tp_party_loc(int p) {
  TradeLoc q;
  q.kind = TLOC_PARTY; q.pslot = (uint8_t)p; q.box = 0; q.bslot = 0;
  return q;
}

/* Decode the current box into g_boxmons, mirror species + egg flags into the core, and
 * (re)upload the OBJ icons. An open party panel loses its strip to load_box, so re-open it. */
static void tp_load_box(TpCtx* c) {
  TpState* st = &c->st;
  assert(st->box < G3_TOTAL_BOXES);
  read_box_into(g_save, c->slot, st->box);
  st->egg_mask = 0;
  for (int i = 0; i < G3_IN_BOX; i++) {
    st->cell_sp[i] = g_boxmons[i].species;
    if (g_boxmons[i].species && (g_boxmons[i].isEgg || g_boxmons[i].isBadEgg)) st->egg_mask |= 1u << i;
  }
  boxoam_load_box(g_boxmons);
  if (c->party_open) boxparty_open(g_party);
}

static void tp_fail(const char* what, const char* path) {
  show_msg(what, base_name(path));
  ui_text(6, 100, UI_DIM, "B = back");
  wait_keys(KEY_B);
}

/* The trade flow's two games (by value, set by S1) and the "last pick per side" memory S3 opens on. */
typedef struct {
  char     path[2][PATH_MAX];
  BrEntry  e[2];
  TradeLoc last[2];
  bool     have_last[2];
} TfCtx;
static TfCtx     g_tf;               /* IWRAM .bss: the EWRAM budget is tighter than the IWRAM gap (L5b review M2) */
static TradeList EWRAM_BSS g_tlist;

/* Make side `side`'s save the one resident in g_save/g_sb1 (a 128 KB read only when another file
 * is there). g_loaded_side is set only after the read, the parse and the SaveBlock1 rebuild all
 * succeed; any failure leaves it -1. */
static bool tf_ensure_side(int side) {
  Gen3SaveInfo info;
  assert(side == 0 || side == 1);
  if (g_loaded_side == side) return true;
  u32 sz = load_path(g_tf.path[side]);                 /* clears g_loaded_side */
  if (!sz || !gen3_parse_into(g_save, sz, &info, g_sb1) || !info.sb1_ok) return false;
  if (gen3_read_saveblock1(g_save, info.slot, g_sb1) != G3_SAVEBLOCK1_BYTES) return false;
  g_loaded_slot = info.slot;
  g_loaded_side = side;
  return true;
}

/* Load one side's save for the single-pick picker: party decode (eggs shown but flagged),
 * wallpapers and the PC box it opens on. False (message shown) when the save cannot be read or
 * is unknown. `edit_loc` = the row being changed (NULL when adding). */
static bool tp_load_side(TpCtx* c, int side, const TradeLoc* edit_loc) {
  assert(c && (side == 0 || side == 1));
  if (!tf_ensure_side(side)) { tp_fail("Cannot read save", g_tf.path[side]); return false; }
  c->slot = g_loaded_slot;
  TradeLayout L;
  if (!trade_layout(trade_detect_game(g_save, c->slot, g_sb1), &L)) { tp_fail("Unknown game", g_tf.path[side]); return false; }
  uint8_t cb = 0;
  if (!pc_read_range(g_save, c->slot, 0u, 1u, &cb) || cb >= G3_TOTAL_BOXES) cb = 0;
  TradeLoc taken[TL_MAX]; uint8_t no[TL_MAX];
  int nt = tl_locs(&g_tlist, side, taken);
  for (int i = 0; i < nt; i++) no[i] = (uint8_t)(i + 1);
  tpick_init_single(&c->st, side, taken, no, nt, edit_loc, g_tf.have_last[side] ? &g_tf.last[side] : NULL, cb);
  for (int i = 0; i < 6; i++) {
    bool ok = pk_decode_mon(g_sb1 + L.party_off + i * 100, true, &g_party[i]) && g_party[i].species;
    if (!ok) g_party[i].species = 0;
    c->st.party_sp[i] = g_party[i].species;
    if (ok && (g_party[i].isEgg || g_party[i].isBadEgg)) c->st.party_egg_mask |= (uint8_t)(1u << i);
  }
  read_box_wallpapers(c->slot, c->wp);
  int pairno = edit_loc ? tl_find(&g_tlist, side, edit_loc) + 1 : (int)g_tlist.n + 1;
  siprintf(c->owner, "P%d GAME %d", pairno, side + 1);
  c->party_open = (c->st.focus == TF_PARTY);          /* a party start loc opens the panel */
  c->obj_off = false;
  c->party_drawn = false; c->psel_drawn = -1;
  return true;
}

/* Pick pads (order digit) on the grid cells; the cells under an open party panel are skipped. */
static void tp_pads(const TpCtx* c) {
  assert(c);
  assert(c->st.box < G3_TOTAL_BOXES);
  uint8_t ord[G3_IN_BOX];
  for (int cell = 0; cell < G3_IN_BOX; cell++) {
    int col = cell % BV_COLS, row = cell / BV_COLS;
    ord[cell] = 0;
    if (c->party_open && col <= 3) continue;
    int o = tpick_order(&c->st, tp_box_loc(&c->st, cell));
    if (o > 0 && o <= 8) ord[cell] = (uint8_t)o;
    if (o > 0) boxview_cell_mark(BV_GRID_X + col * BV_CELL_W, BV_GRID_Y + row * BV_CELL_H, o);
  }
  boxoam_badges(ord);                                /* the same picks as OBJs above the ROM icons */
}

static void tp_panel(const TpCtx* c) {
  const TpState* st = &c->st;
  assert(st->cur < G3_IN_BOX);
  assert(st->pcur <= 6);
  const PkMon* m = NULL; int slot = -1, order = 0;
  if (c->party_open) {
    if (st->pcur < 6 && g_party[st->pcur].species) {
      m = &g_party[st->pcur]; slot = boxoam_strip_cell(st->pcur);
      order = tpick_order(st, tp_party_loc(st->pcur));
    }
  } else if (g_boxmons[st->cur].species) {
    m = &g_boxmons[st->cur];
    slot = st->cur;                                       /* an egg's slot holds the ROM Egg icon */
    order = tpick_order(st, tp_box_loc(st, st->cur));
  }
  char pair[24];
  boxview_trade_panel(m, slot, c->owner, order, tpick_pair_label(st, pair) ? pair : NULL);
}

static void tp_menu(const TpCtx* c) {
  const TpState* st = &c->st;
  assert(st->focus == TF_MENU);
  assert(st->menu_sel < 3);
  const char* rows[3]; bool en[3]; char tb[32];
  tpick_menu_rows(st, rows, en, tb);
  uint16_t sp = (st->under == TF_PARTY) ? st->party_sp[st->pcur < 6 ? st->pcur : 0] : st->cell_sp[st->cur];
  boxview_menu(pk_species_name(sp), rows, en, 3, st->menu_sel);
}

static void tp_footer(const TpCtx* c) {
  const TpState* st = &c->st;
  assert(c);
  assert(st->box < G3_TOTAL_BOXES);
  if (st->warn) {
    if (c->party_open) ui_ptext_fit(4, 150, 70, UI_WARN, st->warn);
    else ui_text(80, 152, UI_WARN, st->warn);
  } else if (c->party_open) {
    ui_text(178, 152, UI_DIM, "B:close");
  } else {
    ui_text(80, 152, UI_DIM, c->st.single ? "A:menu SEL:sum" : "A:menu SEL:sum ST:ok");   /* single mode has no START */
  }
}

/* Everything: backdrop, banner, tabs, grid, pads, party panel, left panel, footer, menu. */
static void tp_full(TpCtx* c) {
  const TpState* st = &c->st;
  assert(c && st->box < G3_TOTAL_BOXES);
  assert(st->n <= TP_MAX);
  char bn[16], dl[16];
  siprintf(bn, "BOX %d", st->box + 1);
  tpick_done_label(st, dl);
  if (st->single) dl[0] = 0;                         /* no DONE tab in single-pick */
  bool ready = tpick_done_ready(st);
  ui_clear();
  tp_panel(c);   /* 509 F1: before the wallpaper, so the wallpaper's arena take comes last; it clips to x>=78 */
  boxview_wallpaper(c->wp[st->box]);
  if (c->party_open) boxview_banner_right(bn, BP_PANEL_X1 + 1);   /* the panel hides the bar's left part */
  else boxview_banner(bn);
  boxview_tabs(st->focus == TF_TABS ? st->tab : -1, dl, ready);
  boxview_cells_artless(g_boxmons);                  /* name chips when artless; eggs always */
  tp_pads(c);
  if (c->party_open) {
    uint8_t ord[6];
    for (int i = 0; i < 6; i++) ord[i] = (uint8_t)tpick_order(st, tp_party_loc(i));
    bool on = (st->focus == TF_PARTY) || (st->focus == TF_MENU && st->under == TF_PARTY);
    c->psel_drawn = (int8_t)(on ? st->pcur : -1);
    boxparty_draw(g_party, ord, c->psel_drawn);
    boxview_tab_done(false, dl, ready);
  }
  c->party_drawn = c->party_open;
  tp_footer(c);
  if (st->focus == TF_MENU) tp_menu(c);
}

static void tp_cursor(const TpCtx* c) {
  const TpState* st = &c->st;
  assert(c);
  assert(st->focus <= TF_MENU);
  int x, y;
  switch (st->focus) {
    case TF_GRID:   boxoam_cursor(st->cur, false); break;
    case TF_BANNER: boxoam_cursor(0, true); break;
    case TF_PARTY:  boxparty_tip(st->pcur, &x, &y); boxoam_cursor_xy(x, y); break;
    default:        boxoam_cursor_hide(); break;      /* tabs and menu: the highlight is the cursor */
  }
}

/* TP_D_TABS: the tab row only. An open party panel hides the PARTY tab, so only DONE shows. */
static void tp_tabs(const TpCtx* c) {
  const TpState* st = &c->st;
  assert(c);
  assert(st->tab <= 1);
  char dl[16];
  tpick_done_label(st, dl);
  if (st->single) dl[0] = 0;                         /* no DONE tab in single-pick */
  bool ready = tpick_done_ready(st);
  if (c->party_open) boxview_tab_done(false, dl, ready);
  else boxview_tabs(st->focus == TF_TABS ? st->tab : -1, dl, ready);
}

/* TP_D_PARTY: move the highlight, redrawing only the old and the new tile / pill. */
static void tp_party_sel(TpCtx* c) {
  const TpState* st = &c->st;
  assert(c && c->party_open);
  assert(st->pcur <= BP_CANCEL);
  uint8_t ord[6];
  for (int i = 0; i < 6; i++) ord[i] = (uint8_t)tpick_order(st, tp_party_loc(i));
  bool on = (st->focus == TF_PARTY) || (st->focus == TF_MENU && st->under == TF_PARTY);
  int now = on ? st->pcur : -1;
  boxparty_draw_sel(g_party, ord, c->psel_drawn, now);
  c->psel_drawn = (int8_t)now;
}

/* TP_D_FOOTER: erase the footer line (wallpaper + backdrop; with the party panel open the
 * warning lives in the left panel, which is repainted unless the caller just did) and redraw. */
static void tp_footer_redraw(const TpCtx* c, bool repaint_panel) {
  assert(c);
  assert(c->st.box < G3_TOTAL_BOXES);
  int x = c->party_open ? BP_PANEL_X1 + 1 : 80;
  boxview_backdrop_rect(c->wp[c->st.box], x, 150, 240 - x, 10);
  if (c->party_open && repaint_panel) tp_panel(c);
  tp_footer(c);
}

/* Redraw what `dirty` names. Only the grid (or a panel open/close) repaints the screen; the
 * party move, tabs, footer, left panel and menu each repaint just their own pixels. */
static void tp_render(TpCtx* c, uint16_t dirty) {
  assert(c);
  if ((dirty & TP_D_GRID) || c->party_open != c->party_drawn) tp_full(c);
  else {
    if (dirty & TP_D_TABS) tp_tabs(c);
    if ((dirty & TP_D_PARTY) && c->party_open) tp_party_sel(c);
    if (dirty & TP_D_PANEL) tp_panel(c);
    if (dirty & TP_D_FOOTER) tp_footer_redraw(c, !(dirty & TP_D_PANEL));
    if ((dirty & TP_D_MENU) && c->st.focus == TF_MENU) tp_menu(c);
  }
  bool want_off = (c->st.focus == TF_MENU);
  if (want_off && !c->obj_off) boxoam_suspend();
  else if (!want_off && c->obj_off) boxoam_resume();
  c->obj_off = want_off;
  tp_cursor(c);
}

/* S4 from S3: the summary walks the cells of the view on screen (30 box cells, or the 6 party
 * slots). `last` is the mon on screen: get() records it only for a real mon, so a probe that
 * finds nothing (Down at the last mon) cannot move it, and the icon callback never needs the index. */
typedef struct { bool party; int last; } S3Sum;

static const PkMon* s3_sum_get(int i, void* vctx) {
  S3Sum* s = (S3Sum*)vctx;
  const PkMon* m;
  assert(s);
  if (i < 0 || i >= (s->party ? 6 : G3_IN_BOX)) return NULL;
  m = s->party ? &g_party[i] : &g_boxmons[i];
  if (m->species) s->last = i;
  return m;
}

/* The summary screen's icon: the mon's OBJ-VRAM tiles (an egg's holds the ROM Egg icon), or the
 * "(no art)" note when there is none. */
static void tp_icon_cb(int x, int y, void* ctx) {
  const S3Sum* s = (const S3Sum*)ctx;
  int slot = s->party ? boxoam_strip_cell(s->last) : s->last;
  if (boxoam_slot_has_icon(slot)) boxoam_cell_blit(slot, x, y, 0, 0, UI_SCR_W, UI_SCR_H, false);
  else ui_ptext(46 - ui_ptext_w("(no art)") / 2, 42, UI_DIM, "(no art)");   /* centred in the 12..79 portrait box */
}

static void tp_summary(const TpCtx* c) {
  assert(c);
  assert(c->st.cur < G3_IN_BOX);
  TradeLoc q;
  if (!tpick_cur_loc(&c->st, &q)) return;
  S3Sum s = { q.kind == TLOC_PARTY, q.kind == TLOC_PARTY ? q.pslot : q.bslot };
  boxoam_suspend();
  pls_inspect_nav(s3_sum_get, &s, s.last, s.party ? 6 : G3_IN_BOX, tp_icon_cb, &s);
  boxoam_resume();
}

/* Run an action the core asked for. Returns extra dirty bits; *done = 1 picked, 2 cancelled. */
static uint16_t tp_dispatch(TpCtx* c, TpAct act, int* done) {
  assert(c && done);
  assert((int)act <= TA_CANCEL);
  switch (act) {
    case TA_LOAD_BOX:    tp_load_box(c); break;
    case TA_OPEN_PARTY:  c->party_open = true; boxparty_open(g_party); break;
    case TA_CLOSE_PARTY: boxparty_close(); c->party_open = false; break;
    case TA_SUMMARY:     tp_summary(c); return TP_D_GRID;     /* the summary overwrote the bitmap */
    case TA_DONE:        *done = 1; break;
    case TA_CANCEL:      *done = 2; break;
    default:             break;
  }
  return 0;
}

/* S3: pick ONE mon for one side of one pair over the PC boxes + party panel (single mode, see
 * tpick_core.h). `edit_loc` = the row's current mon when changing a pair, else NULL. Fills the
 * loc, species and level; false = backed out (nothing changed). Every grid key is served from RAM. */
static bool trade_pick_one(int side, const TradeLoc* edit_loc, TradeLoc* out_loc, uint16_t* out_sp,
                           uint8_t* out_lv) {
  TpCtx c;
  assert(out_loc && out_sp && out_lv);
  if (!tp_load_side(&c, side, edit_loc)) return false;
  boxoam_enter();
  boxview_trade_forget();
  tp_load_box(&c);
  int done = 0, tick = 0, frame = 0, bob = 0;
  tp_render(&c, TP_D_GRID);
  while (!done) {
    boxoam_commit();
    vsync(); boxoam_pose_pump(); sfx_tick();
    if (++tick >= 32) { tick = 0; frame ^= 1; bob ^= 1; boxoam_set_frame(frame); boxoam_set_bob(bob); }
    u16 mv  = key_repeat(KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT);
    u16 hit = key_hit(KEY_A | KEY_B | KEY_SELECT | KEY_START | KEY_L | KEY_R);
    if (!hit && !mv) continue;                       /* a warning lasts until the next key */
    TpAct act;
    uint16_t dirty = tpick_key(&c.st, hit, mv, &act);
    dirty |= tp_dispatch(&c, act, &done);
    if (dirty) { tp_render(&c, dirty); if (act == TA_LOAD_BOX) { tick = 0; } }
  }
  boxoam_exit();
  boxview_trade_forget();
  if (done != 1 || c.st.n != 1) return false;
  *out_loc = c.st.locs[0];
  *out_sp = c.st.sp[0];
  *out_lv = (out_loc->kind == TLOC_PARTY) ? g_party[out_loc->pslot].level : g_boxmons[out_loc->bslot].level;
  return true;
}

/* ---- S2: the trade list (builder hub) ---------------------------------------
 * Up to 6 pairs in g_tlist; every key is served from RAM (the rows hold species + level), the
 * pickers (S3) and the summary (S4) reload one save only when the side changes. START runs the
 * dry-run through trade_core_call; a failure stays here with the status on the footer line. */
#define TB_ROW_Y0  14
#define TB_ROW_H   14
#define TB_PLATE_Y 120
#define TB_GO      1
#define TB_BACK    0

static TradeResult s_tr[TL_MAX];                     /* the dry-run's result, read by the confirm */

/* The ONE place a g_save-as-work-buffer trade call is made (the awk gate in tui_gate.sh checks
 * it): sf_trade_multi leaves the spliced image of GAME 2 in g_save, so the owner is cleared. */
static SfStatus trade_core_call(bool commit, TradeResult* tr) {
  TradeLoc la[TL_MAX], lb[TL_MAX];
  int n = tl_locs(&g_tlist, 0, la);
  int nb = tl_locs(&g_tlist, 1, lb);
  assert(tr && n <= TL_MAX);
  if (n < 1 || n != nb) return SF_ERR_LAYOUT;            /* an empty or lopsided list never reaches a save */
  SfStatus st = sf_trade_multi(g_tf.path[0], la, g_tf.path[1], lb, n, commit, config_get_make_backups(), g_save, tr);
  g_loaded_side = -1;
  return st;
}

/* The footer text for a failed trade call (SF_ERR_SAME: the same file under two spellings). */
static const char* trade_status_text(SfStatus st) {
  return st == SF_ERR_SAME ? "Both games are one save file" : sf_status_str(st);
}

/* A mon's 16 px icon with a ROM, else a 3-letter tag. */
static void tb_mon(int x, int y, uint16_t sp) {
  if (art_icon16(x, y - 1, sp, false, AD_NORMAL)) return;
  char t[4]; const char* n = gen3_species_name(sp);
  int i = 0; for (; i < 3 && n[i]; i++) t[i] = n[i];
  t[i] = 0;
  ui_ptext(x, y + 3, UI_DIM, t);
}

static void tb_marker(int row, bool on) {
  int y = TB_ROW_Y0 + row * TB_ROW_H;
  assert(row >= 0 && row <= TL_MAX);
  ui_fill_rect(0, y, 8, TB_ROW_H, UI_BG);
  if (on) ui_text(0, y + 3, UI_TITLE, ">");
}

static void tb_side(int x, int y, uint16_t sp, uint8_t lv) {
  char b[24];
  tb_mon(x, y, sp);
  siprintf(b, "%s L%d", gen3_species_name(sp), (int)lv);
  ui_ptext_fit(x + 22, y + 3, 76, UI_TEXT, b);
}

/* Header, rows, "+ ADD PAIR" and the two game plates (the only part that draws icons). */
static void tb_render_list(int cur) {
  char b[40];
  assert(cur >= 0 && cur <= TL_MAX);
  ui_clear();
  siprintf(b, "TRADE LIST %d/%d", (int)g_tlist.n, TL_MAX);
  ui_ptext(2, 3, UI_TITLE, b);
  siprintf(b, "%s <-> %s", tl_game_label(g_tf.e[0].tgame, g_tf.e[0].name), tl_game_label(g_tf.e[1].tgame, g_tf.e[1].name));
  ui_ptext_fit(90, 3, 148, UI_OK, b);
  for (int i = 0; i < g_tlist.n; i++) {
    int y = TB_ROW_Y0 + i * TB_ROW_H;
    siprintf(b, "%d", i + 1);
    ui_ptext(9, y + 3, UI_DIM, b);
    tb_side(18, y, g_tlist.p[i].sp[0], g_tlist.p[i].lv[0]);
    ui_ptext(118, y + 3, UI_DIM, "<>");
    tb_side(134, y, g_tlist.p[i].sp[1], g_tlist.p[i].lv[1]);
  }
  if (g_tlist.n < TL_MAX) ui_ptext(18, TB_ROW_Y0 + g_tlist.n * TB_ROW_H + 3, UI_OK, "+ ADD PAIR");
  for (int sd = 0; sd < 2; sd++) {
    const BrEntry* e = &g_tf.e[sd];
    siprintf(b, "%.8s %s %d", e->trainer, tl_game_label(e->tgame, e->name), (int)g_tlist.n);
    ui_panel(sd ? 122 : 2, TB_PLATE_Y, 116, 16, UI_PANEL, UI_BORDER);
    ui_ptext_fit((sd ? 122 : 2) + 4, TB_PLATE_Y + 4, 108, UI_TEXT, b);
  }
  tb_marker(cur, true);
}

static void tb_footer(const char* warn) {
  ui_fill_rect(0, FOOT_Y, 240, 160 - FOOT_Y, UI_BG);
  if (warn) ui_ptext_fit(2, FOOT_Y + 1, 236, UI_WARN, warn);   /* proportional: "Save changed - rebuild the list" is wider than 30 8 px columns */
  else ui_text(2, FOOT_Y, UI_DIM, "A open  START confirm  B back");
}

/* Reload the picked side if needed and show pair `row`'s mon on `side`, Up/Down over the list order. */
typedef struct { int side, last; TradeLayout L; } TbSum;

static const PkMon* tb_sum_get(int i, void* vctx) {
  TbSum* s = (TbSum*)vctx;
  const PkMon* m;
  assert(s && (s->side == 0 || s->side == 1));
  if (i < 0 || i >= g_tlist.n) return NULL;
  TradeLoc q = g_tlist.p[i].loc[s->side];
  if (q.kind == TLOC_PARTY) {
    if (q.pslot >= 6) return NULL;
    if (!pk_decode_mon(g_sb1 + s->L.party_off + q.pslot * 100, true, &g_party[q.pslot])) g_party[q.pslot].species = 0;
    m = &g_party[q.pslot];
  } else {
    if (q.box >= G3_TOTAL_BOXES || q.bslot >= G3_IN_BOX) return NULL;
    read_box_into(g_save, g_loaded_slot, q.box);
    m = &g_boxmons[q.bslot];
  }
  if (m->species) s->last = i;
  return m;
}

static const char* tb_summary(int row, int side) {
  TbSum s;
  assert(row >= 0 && row < g_tlist.n);
  s.side = side; s.last = row;
  if (!tf_ensure_side(side)) return "Cannot read save";
  if (!trade_layout(trade_detect_game(g_save, g_loaded_slot, g_sb1), &s.L)) return "Unknown game";
  pls_inspect_nav(tb_sum_get, &s, row, g_tlist.n, NULL, NULL);
  return NULL;
}

/* A on a pair: the row menu. Returns a footer warning or NULL; *changed when the list was edited. */
static const char* const tb_menu_items[6] = {
  "Change GAME 1 mon", "Change GAME 2 mon", "Summary GAME 1 mon", "Summary GAME 2 mon", "Remove pair", "Back" };

static int tb_menu_pick(void) {
  int sel = 0;
  ui_panel(38, 22, 164, 88, UI_PANEL, UI_BORDER);
  for (;;) {
    for (int i = 0; i < 6; i++) ui_text_sel(44, 28 + i * 13, 152, i == sel, UI_TEXT, tb_menu_items[i]);
    vsync();
    u16 mv = key_repeat(KEY_UP | KEY_DOWN);
    u16 hit = key_hit(KEY_A | KEY_B);
    if (hit & KEY_B) return 5;
    if (hit & KEY_A) return sel;
    if (mv & KEY_DOWN) sel = (sel + 1) % 6;
    else if (mv & KEY_UP) sel = (sel + 5) % 6;
  }
}

/* A change: re-pick one side of row `row`. */
static const char* tb_change(int row, int side) {
  TradeLoc loc; uint16_t sp; uint8_t lv;
  TradeLoc old = g_tlist.p[row].loc[side];
  assert(row >= 0 && row < g_tlist.n);
  if (!trade_pick_one(side, &old, &loc, &sp, &lv)) return NULL;
  if (tl_set(&g_tlist, row, side, &loc, sp, lv) != TL_OK) return "That mon is already in the list";
  g_tf.last[side] = loc; g_tf.have_last[side] = true;
  return NULL;
}

/* Returns the cursor row to keep, or sets *warn. */
static int tb_row_menu(int row, const char** warn) {
  int it = tb_menu_pick();
  *warn = NULL;
  if (it <= 1) *warn = tb_change(row, it);
  else if (it <= 3) *warn = tb_summary(row, it - 2);
  else if (it == 4) { (void)tl_remove(&g_tlist, row); if (row > g_tlist.n) row = g_tlist.n; }
  return row;
}

/* A on "+ ADD PAIR": GAME 1 then GAME 2; B in either drops the half pair. */
static const char* tb_add_pair(void) {
  TlPair p;
  memset(&p, 0, sizeof p);
  for (int sd = 0; sd < 2; sd++)
    if (!trade_pick_one(sd, NULL, &p.loc[sd], &p.sp[sd], &p.lv[sd])) return NULL;
  if (tl_add(&g_tlist, &p) != TL_OK) return "That mon is already in the list";
  for (int sd = 0; sd < 2; sd++) { g_tf.last[sd] = p.loc[sd]; g_tf.have_last[sd] = true; }
  return NULL;
}

/* START: the dry-run (nothing is written). Failure keeps the list and says why on the footer. */
static const char* tb_start(void) {
  if (g_tlist.n < 1) return "Add a pair first";
  log_line("=== TRADE (%d-for-%d) ===", (int)g_tlist.n, (int)g_tlist.n);
  log_save_identity("TRADE SAVE1", g_tf.path[0], trade_tag(&g_tf.e[0]), &g_tf.e[0]);
  log_save_identity("TRADE SAVE2", g_tf.path[1], trade_tag(&g_tf.e[1]), &g_tf.e[1]);
  show_msg("Checking trade...", "(nothing written)");
  SfStatus st = trade_core_call(false, s_tr);
  if (st != SF_OK) log_line("trade dry-run failed: %s", sf_status_str(st));
  log_flush_to_sd(LOG_PATH);
  return st == SF_OK ? NULL : trade_status_text(st);
}

static bool tb_discard(void) {
  ui_panel(40, 50, 160, 40, UI_PANEL, UI_WARN);
  ui_text(52, 58, UI_WARN, "Discard list?");
  ui_text(52, 72, UI_DIM, "A yes / B no");
  return (wait_keys(KEY_A | KEY_B) & KEY_A) != 0;
}

/* S2. TB_GO = dry-run passed (s_tr holds it); TB_BACK = back to S1 (the list is empty).
 * cur0 >= 0 starts the cursor there (S5's EDIT: row 0); warn0 shows on the footer until the next key. */
static int trade_builder(int cur0, const char* warn0) {
  int cur = g_tlist.n < TL_MAX ? g_tlist.n : TL_MAX - 1;
  const char* warn = warn0;
  bool full = true;
  assert(g_tlist.n <= TL_MAX);
  if (cur0 >= 0 && cur0 <= cur) cur = cur0;          /* S5's EDIT: row 0; fresh entry: "+ ADD PAIR" */
  for (;;) {
    int rows = g_tlist.n + (g_tlist.n < TL_MAX ? 1 : 0);
    if (cur >= rows) cur = rows - 1;
    if (full) { tb_render_list(cur); tb_footer(warn); full = false; }
    vsync();
    u16 mv = key_repeat(KEY_UP | KEY_DOWN);
    u16 hit = key_hit(KEY_A | KEY_B | KEY_START);
    if (!mv && !hit) continue;
    if (warn) { warn = NULL; tb_footer(NULL); }
    int old = cur;
    if (mv & KEY_DOWN) cur = (cur + 1) % rows;
    else if (mv & KEY_UP) cur = (cur + rows - 1) % rows;
    if (cur != old) { tb_marker(old, false); tb_marker(cur, true); }
    if (hit & KEY_A) {
      if (cur >= g_tlist.n) {
        warn = tb_add_pair();
        cur = g_tlist.n < TL_MAX ? g_tlist.n : TL_MAX - 1;     /* back on "+ ADD PAIR" (row 5 at 6/6) */
      } else cur = tb_row_menu(cur, &warn);
      full = true;
    } else if (hit & KEY_START) {
      warn = tb_start();
      if (!warn) return TB_GO;
      cur = 0; full = true;
    } else if (hit & KEY_B) {
      if (g_tlist.n == 0) return TB_BACK;
      if (tb_discard()) { tl_init(&g_tlist); return TB_BACK; }
      full = true;
    }
  }
}

/* ---- S5: confirm -------------------------------------------------------------
 * Built from the dry-run's tr[] (file truth: what each save really gives and what it ends up
 * holding), never from the list. If a save changed under the list the species disagree and the
 * screen aborts to S2 with the list cleared (plan 1c b): no commit is ever possible from a
 * mismatched list. Nothing is written before APPROVE; only the log. */
enum { S5_APPROVE = 0, S5_EDIT, S5_CANCEL, S5_STALE };
#define S5_ROW_Y0  27
#define S5_ROW_H   12
#define S5_BTN_Y   128
#define S5_MSG_STALE "Save changed - rebuild the list"

static const char* const s5_btn_label[3] = { "EDIT", "CANCEL", "APPROVE" };

/* One pair, from the dry-run: "1 VOLTORB L25 >FRed | ZUBAT* L11 >Emer" (a * marks the mon that
 * evolves in the save that receives it). Levels come from the list; they are not in tr[]. */
static void s5_row(int i, const TradeResult* r) {
  char b[64];
  const char* tagB = tl_game_tag4(g_tf.e[1].tgame, g_tf.e[1].name);   /* save 1's mon lands in save 2 */
  const char* tagA = tl_game_tag4(g_tf.e[0].tgame, g_tf.e[0].name);
  assert(i >= 0 && i < g_tlist.n && r);
  siprintf(b, "%d %s%s L%d >%s | %s%s L%d >%s", i + 1,
           gen3_species_name(r->givenA), r->b_evolved ? "*" : "", (int)g_tlist.p[i].lv[0], tagB,
           gen3_species_name(r->givenB), r->a_evolved ? "*" : "", (int)g_tlist.p[i].lv[1], tagA);
  ui_ptext_fit(4, S5_ROW_Y0 + i * S5_ROW_H, 232, UI_TEXT, b);
}

static void s5_buttons(int sel) {
  assert(sel >= 0 && sel < 3);
  for (int k = 0; k < 3; k++) {
    int x = 6 + k * 81, w = 66;
    ui_panel(x, S5_BTN_Y, w, 15, k == sel ? UI_PANEL : UI_BG, k == sel ? UI_TITLE : UI_BORDER);
    ui_text(x + (w - (int)strlen(s5_btn_label[k]) * 8) / 2, S5_BTN_Y + 4, k == sel ? UI_TITLE : UI_DIM, s5_btn_label[k]);
  }
}

static void s5_render(const TradeResult tr[], int n, int sel) {
  char b[64];
  bool evoA = false, evoB = false;
  assert(n >= 1 && n <= TL_MAX);
  ui_clear();
  siprintf(b, "CONFIRM TRADE  %d pair%s", n, n == 1 ? "" : "s");
  ui_ptext(4, 3, UI_TITLE, b);
  siprintf(b, "%.8s %s (1) <-> %.8s %s (2)", g_tf.e[0].trainer, tl_game_label(g_tf.e[0].tgame, g_tf.e[0].name),
           g_tf.e[1].trainer, tl_game_label(g_tf.e[1].tgame, g_tf.e[1].name));
  ui_ptext_fit(4, 14, 232, UI_OK, b);
  for (int i = 0; i < n; i++) {
    s5_row(i, &tr[i]);
    evoA = evoA || tr[i].a_evolved;
    evoB = evoB || tr[i].b_evolved;
  }
  int y = S5_ROW_Y0 + n * S5_ROW_H + 2;
  if (evoB) {
    siprintf(b, "* evolves in %s", tl_game_label(g_tf.e[1].tgame, g_tf.e[1].name));
    ui_ptext(4, y, UI_TITLE, b); y += 10;
  }
  if (evoA) {
    siprintf(b, "* evolves in %s", tl_game_label(g_tf.e[0].tgame, g_tf.e[0].name));
    ui_ptext(4, y, UI_TITLE, b);
  }
  s5_buttons(sel);
  ui_ptext(4, 148, UI_DIM, "LEFT/RIGHT choose   A select   B edit list");
}

static bool s5_cancel_ask(void) {
  ui_panel(32, 46, 176, 48, UI_PANEL, UI_WARN);
  ui_text(46, 54, UI_WARN, "Cancel trade?");
  ui_text(46, 68, UI_TEXT, "Nothing was written.");
  ui_text(46, 80, UI_DIM, "A yes / B no");
  return (wait_keys(KEY_A | KEY_B) & KEY_A) != 0;
}

/* S5 key loop. Returns S5_APPROVE / S5_EDIT / S5_CANCEL; B = EDIT. */
static int s5_loop(const TradeResult tr[], int n) {
  int sel = 2;                                       /* starts on APPROVE (decided) */
  s5_render(tr, n, sel);
  for (;;) {
    vsync();
    u16 mv = key_repeat(KEY_LEFT | KEY_RIGHT);
    u16 hit = key_hit(KEY_A | KEY_B);
    if (mv & KEY_RIGHT) { if (sel < 2) { sel++; s5_buttons(sel); } }
    else if (mv & KEY_LEFT) { if (sel > 0) { sel--; s5_buttons(sel); } }
    if (hit & KEY_B) return S5_EDIT;
    if (!(hit & KEY_A)) continue;
    if (sel == 0) return S5_EDIT;
    if (sel == 2) return S5_APPROVE;
    if (s5_cancel_ask()) return S5_CANCEL;
    s5_render(tr, n, sel);                           /* B: back to S5 */
  }
}

/* Returns an S5_* code; S5_STALE sets *warn and clears the list. */
static int trade_confirm(const char** warn) {
  uint16_t ga[TL_MAX], gb[TL_MAX];
  int n = g_tlist.n;
  assert(warn && n >= 1 && n <= TL_MAX);
  for (int i = 0; i < n; i++) { ga[i] = s_tr[i].givenA; gb[i] = s_tr[i].givenB; }
  int bad = tl_given_mismatch(&g_tlist, ga, gb, n);
  if (bad >= 0) {
    log_line("trade confirm: save changed, pair %d list %u/%u file %u/%u - list cleared", bad + 1,
             (unsigned)g_tlist.p[bad].sp[0], (unsigned)g_tlist.p[bad].sp[1], (unsigned)ga[bad], (unsigned)gb[bad]);
    log_flush_to_sd(LOG_PATH);
    tl_init(&g_tlist);
    *warn = S5_MSG_STALE;
    return S5_STALE;
  }
  int r = s5_loop(s_tr, n);
  if (r == S5_CANCEL) { log_line("trade cancelled at confirm"); log_flush_to_sd(LOG_PATH); }
  return r;
}

/* S1 -> S2 -> S5 until the user approves (true) or leaves (false). S5's EDIT and the stale-list
 * abort return to S2 (list kept, cursor row 0 / list cleared); S2's B returns to S1. */
static bool trade_until_approved(void) {
  bool keep = false;
  for (;;) {
    if (!trade_choose_games(g_tf.path[0], &g_tf.e[0], g_tf.path[1], &g_tf.e[1], keep)) return false;
    keep = true;
    memset(&g_tf.have_last, 0, sizeof g_tf.have_last);   /* a new game choice: the pickers open on the current box */
    int cur = -1;
    const char* warn = NULL;
    while (trade_builder(cur, warn) == TB_GO) {
      int r = trade_confirm(&warn);
      if (r == S5_APPROVE) return true;
      if (r == S5_CANCEL) return false;
      cur = 0;                                       /* EDIT or STALE: S2 on row 0 */
      if (r != S5_STALE) warn = NULL;
    }
  }
}

/* ---- S6: crossing; S7: evolution notices; S8: result ---------------------------- */

static void trade_cross(const TradeResult tr[], int n) {
  uint16_t a[TL_MAX], b[TL_MAX];
  bool on = config_get_anim_enabled();
  assert(n >= 1 && n <= TL_MAX);
  for (int i = 0; i < n; i++) { a[i] = tr[i].givenA; b[i] = tr[i].givenB; }
  ui_clear();
  ui_text(84, 10, UI_TITLE, "TRADING");
  ui_text(2, FOOT_Y, UI_DIM, "hold R = fast");
  if (!on) { play_jingle(SFX_TRADE, 30); return; }
  sfx_play(SFX_TRADE);
  tanim_cross(a, b, n, romart_status() == RA_OK, true);   /* OBJ is off: every picker exit ran boxoam_exit */
  sfx_silence();
}

/* One mon's 32 px icon (ROM) or its name chip (artless), in a 64 x 28 slot at (x,y). */
static void s7_mon(int x, int y, uint16_t sp) {
  if (art_icon32(x + 16, y, sp, false, AD_NORMAL)) return;
  ui_name_chip(x, y + 2, 64, 24, UI_PANEL, UI_TEXT, gen3_species_name(sp));
}

static int s7_count(const TradeResult tr[], int n) {
  int k = 0;
  for (int i = 0; i < n; i++) k += (tr[i].a_evolved ? 1 : 0) + (tr[i].b_evolved ? 1 : 0);
  return k;
}

static void s7_screen(uint16_t given, uint16_t fin, int saveno, int idx, int total) {
  char l1[31], l2[31], b[24];
  const BrEntry* e = &g_tf.e[saveno - 1];
  assert(saveno == 1 || saveno == 2);
  tl_evo_lines(given, fin, e->trainer, tl_game_label(e->tgame, e->name), saveno, l1, l2);
  ui_clear();
  ui_text(6, 8, UI_TITLE, "EVOLUTION");
  s7_mon(20, 36, given);
  ui_text(108, 46, UI_TEXT, "->");
  s7_mon(156, 36, fin);
  ui_ptext_fit(4, 84, 232, UI_TEXT, l1);
  ui_ptext_fit(4, 98, 232, UI_DIM, l2);
  siprintf(b, "A next (%d/%d)", idx, total);
  ui_text(2, FOOT_Y, UI_DIM, b);
  (void)wait_keys(KEY_A);
}

/* One screen per evolved mon, A's gift first: save A's mon lives (evolved) in save 2, save B's in save 1. */
static void trade_evo_notices(const TradeResult tr[], int n) {
  int total = s7_count(tr, n), k = 0;
  assert(n >= 1 && n <= TL_MAX);
  for (int i = 0; i < n; i++) {
    if (tr[i].b_evolved) s7_screen(tr[i].givenA, tr[i].b_recv_final, 2, ++k, total);
    if (tr[i].a_evolved) s7_screen(tr[i].givenB, tr[i].a_recv_final, 1, ++k, total);
  }
  assert(k == total);
}

/* S8: every pair, then the .bak line (only when a .bak was written for both saves). */
static void trade_result_ok(const TradeResult tr[], int n, uint32_t baks) {
  char b[48];
  assert(n >= 1 && n <= TL_MAX);
  ui_clear();
  ui_text(6, 4, UI_OK, "TRADE COMPLETE");
  for (int i = 0; i < n; i++) {
    siprintf(b, "%d %s <> %s", i + 1, gen3_species_name(tr[i].givenA), gen3_species_name(tr[i].givenB));
    ui_ptext_fit(8, 20 + i * 11, 224, UI_TEXT, b);
  }
  ui_ptext(8, 20 + n * 11 + 4, UI_DIM, baks >= 2 ? ".bak made for both saves" : "Both saves updated");
  ui_ptext(8, 20 + n * 11 + 15, UI_DIM, "Genuine: friendship, dex, evolution.");
  siprintf(b, "See %s", LOG_PATH);
  ui_text(6, 124, UI_DIM, b);
  ui_text(6, 138, UI_DIM, "A = menu");
  (void)wait_keys(KEY_A | KEY_B);
}

static void run_trade_flow(void) {
  if (active_flashcart != EZ_FLASH_OMEGA) {
    show_msg("Trade is Omega-only", "EverDrive runs read-only.");
    ui_text(6, 100, UI_DIM, "B = back"); wait_keys(KEY_B);
    return;
  }
  g_loaded_side = -1;
  tl_init(&g_tlist);
  memset(&g_tf.have_last, 0, sizeof g_tf.have_last);
  g_trade_mode = 1;
  bool go = trade_until_approved();
  g_trade_mode = 0;
  if (!go) { play_jingle(SFX_CANCEL, 18); return; }
  int n = g_tlist.n;
  trade_cross(s_tr, n);
  show_msg("Trading (writing both)...", NULL);
  uint32_t baks0 = g_sf_bak_made;
  SfStatus st = trade_core_call(true, s_tr);
  uint32_t baks = g_sf_bak_made - baks0;
  log_line("trade multi commit: %s", st == SF_OK ? "OK" : sf_status_str(st));
  log_flush_to_sd(LOG_PATH);
  if (st == SF_OK) {
    play_jingle(SFX_SUCCESS, 30);                    /* the "Trading..." screen is still up */
    trade_evo_notices(s_tr, n);
    trade_result_ok(s_tr, n, baks);
  } else {
    result_screen("TRADE FAILED", UI_WARN, trade_status_text(st),
                  baks >= 2 ? "Backups kept." : baks == 1 ? "1 of 2 .bak made; see log" : (config_get_make_backups() ? "No changes written." : "Backups are off."));
  }
}

/* ===================== main ============================================= */

/* ===================== themed UI: shared chrome + menu ==================== *
 * Redesign per design/spec/: app bar + hint bar, procedural 16px menu glyphs,
 * per-style card selection, and the 3 main-menu layouts (List / D-Pad / 4-Box).
 * Colour/chrome come from the active Palette+Style (ui.h); these helpers only
 * lay out against the 240x160 grid. */

/* filled disc (used by the Record-Mix glyph) */
static void ui_disc(int cx, int cy, int r, u16 c) {
  for (int dy = -r; dy <= r; dy++)
    for (int dx = -r; dx <= r; dx++)
      if (dx * dx + dy * dy <= r * r) m3_plot(cx + dx, cy + dy, c);
}

/* small 4px chevron arrow: dir 0 up / 1 down / 2 left / 3 right */
static void ui_arrow(int cx, int cy, int dir, u16 c) {
  for (int k = 0; k < 4; k++) switch (dir) {
    case 0: m3_plot(cx - k, cy + k, c); m3_plot(cx + k, cy + k, c); break;
    case 1: m3_plot(cx - k, cy - k, c); m3_plot(cx + k, cy - k, c); break;
    case 2: m3_plot(cx + k, cy - k, c); m3_plot(cx + k, cy + k, c); break;
    default:m3_plot(cx - k, cy - k, c); m3_plot(cx - k, cy + k, c); break;
  }
}

/* procedural glyph for menu item `idx`, drawn in a 16x16 box at (x,y) in colour c.
 * Placeholder art (real 16px icons come in a later pass): 0 record disc, 1 trade
 * arrows, 2 settings bars, 3 power. */
static void menu_glyph(int idx, int x, int y, u16 c) {
  switch (idx) {
    case 0: ui_disc(x + 8, y + 8, 5, c); break;
    case 1:
      m3_line(x + 3, y + 5, x + 12, y + 5, c); m3_line(x + 12, y + 5, x + 9, y + 2, c);
      m3_line(x + 12, y + 5, x + 9, y + 8, c);
      m3_line(x + 4, y + 11, x + 13, y + 11, c); m3_line(x + 4, y + 11, x + 7, y + 8, c);
      m3_line(x + 4, y + 11, x + 7, y + 14, c);
      break;
    case 2:
      m3_line(x + 3, y + 4, x + 13, y + 4, c);
      m3_line(x + 3, y + 8, x + 13, y + 8, c);
      m3_line(x + 3, y + 12, x + 13, y + 12, c);
      break;
    default:
      m3_frame(x + 3, y + 6, x + 13, y + 14, c);
      m3_line(x + 8, y + 2, x + 8, y + 8, c);
      break;
  }
}

/* accent "key chip" (e.g. the A / B glyph in the hint bar) — style-independent */
static void key_chip(int x, int y, const char* k) {
  int w = (int)strlen(k) * 8 + 3;
  m3_rect(x, y, x + w, y + 11, g_theme.accent);
  ui_text(x + 2, y + 1, g_theme.bg, k);
}

/* top app bar (title left, dim tag right) + bottom hint bar (left/right labels) */
static void ui_app_bar(const char* title, const char* tag) {
  u16 tcol = (g_style == ST_TERMINAL || g_style == ST_LCD) ? g_theme.accent : g_theme.text;
  ui_panel(0, 0, 240, 13, g_theme.panel2, g_theme.border);
  ui_text(5, 3, tcol, title);
  if (tag) ui_text(235 - (int)strlen(tag) * 8, 3, g_theme.dim, tag);
}
static void ui_hint_bar(const char* left, const char* right) {
  ui_panel(0, 147, 240, 13, g_theme.panel2, g_theme.border);
  if (left)  ui_text(6, 150, g_theme.dim, left);
  if (right) ui_text(235 - (int)strlen(right) * 8, 150, g_theme.dim, right);
}

/* ink for a value/label drawn on top of a selected row bar (matches ui_text_sel) */
static u16 sel_bar_ink(void) {
  switch (g_style) {
    case ST_TERMINAL: case ST_LCD: return g_theme.bg;
    case ST_CARTRIDGE:             return g_theme.accent;
    default:                       return g_theme.selText;
  }
}

/* resolve the fill / text / glyph colours for a (possibly selected) menu card */
static void card_colors(bool sel, u16* fill, u16* text, u16* glyph, u16* desc) {
  if (!sel) { *fill = g_theme.panel; *text = g_theme.text; *glyph = g_theme.accent; *desc = g_theme.dim; return; }
  switch (g_style) {
    case ST_CARTRIDGE:             *fill = g_theme.gold;   *text = g_theme.bg; *glyph = g_theme.accent; *desc = g_theme.bg; break;
    case ST_TERMINAL: case ST_LCD: *fill = g_theme.accent; *text = g_theme.bg; *glyph = g_theme.accent; *desc = g_theme.bg; break;
    default:                       *fill = g_theme.sel;    *text = g_theme.text; *glyph = g_theme.bg;   *desc = g_theme.dim; break;
  }
}

static void render_menu_list(int sel, const char* const* names, const char* const* descs) {
  for (int i = 0; i < 4; i++) {
    int y = 17 + i * 28; bool s = (i == sel);
    u16 fill, tcol, gcol, dcol; card_colors(s, &fill, &tcol, &gcol, &dcol);
    u16 boxfill = !s ? g_theme.panel2 : (g_style == ST_POCKET ? g_theme.accent : g_theme.bg);
    ui_panel(5, y, 230, 26, fill, g_theme.line);
    ui_panel(11, y + 5, 16, 16, boxfill, g_theme.line);
    menu_glyph(i, 11, y + 5, gcol);
    ui_text(33, y + 5, tcol, names[i]);
    ui_text(33, y + 15, dcol, descs[i]);
    if (s) { ui_text(224, y + 9, tcol, ">"); ui_cursor(5, y, 230, 26); }
  }
}

static void render_menu_quad(int sel, const char* const* names, const char* const* qdesc) {
  for (int i = 0; i < 4; i++) {
    int col = i % 2, row = i / 2, cx = 9 + col * 116, cy = 20 + row * 54;
    bool s = (i == sel);
    u16 fill, tcol, gcol, dcol; card_colors(s, &fill, &tcol, &gcol, &dcol);
    ui_panel(cx, cy, 110, 48, fill, g_theme.line);
    menu_glyph(i, cx + 47, cy + 5, gcol);
    ui_text(cx + (110 - (int)strlen(names[i]) * 8) / 2, cy + 26, tcol, names[i]);
    ui_text(cx + (110 - (int)strlen(qdesc[i]) * 8) / 2, cy + 36, dcol, qdesc[i]);
    if (s) ui_cursor(cx, cy, 110, 48);
  }
}

static void render_menu_dpad(int sel, const char* const* names) {
  static const int px[4] = { 14, 146, 80, 80 };
  static const int py[4] = { 60, 60, 22, 104 };
  static const int pw[4] = { 80, 80, 80, 80 };
  static const int ph[4] = { 38, 38, 34, 34 };
  for (int i = 0; i < 4; i++) {
    bool s = (i == sel);
    u16 fill, tcol, gcol, dcol; card_colors(s, &fill, &tcol, &gcol, &dcol);
    ui_panel(px[i], py[i], pw[i], ph[i], fill, g_theme.line);
    menu_glyph(i, px[i] + pw[i] / 2 - 8, py[i] + 4, gcol);
    ui_text(px[i] + (pw[i] - (int)strlen(names[i]) * 8) / 2, py[i] + ph[i] - 11, tcol, names[i]);
    if (s) ui_cursor(px[i], py[i], pw[i], ph[i]);
  }
  ui_panel(112, 72, 16, 16, g_theme.panel, g_theme.accent);   /* compass hub */
  ui_arrow(120, 68, 0, g_theme.dim); ui_arrow(120, 92, 1, g_theme.dim);
  ui_arrow(104, 80, 2, g_theme.dim); ui_arrow(136, 80, 3, g_theme.dim);
}

/* ===================== fuse glue (pls-903, F3b) ============================== *
 * The on-cart fuser (Omega only) needs a 96 KiB scratch: it borrows g_save (no new EWRAM). The
 * running image is read straight from the cart window in normal mode, never inside an SD op. */
#define CART_BASE 0x08000000u
extern const u8 __rom_end__[];
static FATFS*  s_fs = NULL;              /* set right after the stock main's f_mount */
static int8_t  s_fuse_ok = -1;           /* fuse_app_ok cache for the whole boot: -1 unknown, 0 bad, 1 ok */
static u32     s_fuse_crc = 0;           /* the CRC fuse_app_ok computed over [0, app_len) */
static volatile uint16_t s_fuse_refused; /* 0, or FT_BOX_RENAME/CANT + 1: the case-5/6 box fuse_locate showed */
static volatile uint32_t s_fuse_uvold;   /* 0 none, 1 Unverified drew "Old file may be gone.", 2 drew the plain line */
static volatile uint16_t s_fuse_done;    /* 0 idle, 1 running, 2 finished: the emulator chains wait on it */
static volatile uint16_t s_exact_res;    /* emulator witness: 0 none, else 1 + ExactRes of the last check */
static FuseResult s_fuse_res;            /* the last fuse result (E2 peeks it by symbol) */

/* g_save lent to the fuse screens. g_loaded / g_loaded_side / s_pvalid name its old owner: clear them. */
uint8_t* app_borrow_save(uint32_t* cap) {
#ifdef PLS_TURBO
  if (cap) *cap = 0;
  return NULL;
#else
  assert(cap != NULL);
  g_loaded = -1; g_loaded_side = -1; s_pvalid = false;
  *cap = (uint32_t)sizeof g_save;
  return g_save;
#endif
}

/* FuseAppFn: bytes [off, off+len) of this running image (bounds-checked memcpy from the cart window). */
static bool app_bytes(uint32_t off, void* dst, uint32_t len) {
  uint32_t al = g_pls_fuse.app_len;
  assert(dst != NULL && al != 0);
  if (!dst || len == 0 || off > al || len > al - off) return false;
  memcpy(dst, (const void*)(CART_BASE + off), len);
  return true;
}

/* Is the running image the stamped one (no add-on patch, no cheat)? Computed once per boot, normal
 * mode, about 0.15 s: fuse_app_crc straight over the cart window. Also checks app_len == __rom_end__. */
static bool fuse_app_ok(void) {
  if (s_fuse_ok >= 0) return s_fuse_ok == 1;
  uint32_t len = g_pls_fuse.app_len, rec = (uint32_t)&g_pls_fuse - CART_BASE, crc = 0;
  assert(len != 0 && (len & 3u) == 0);
  bool ok = len == ((uint32_t)__rom_end__ - CART_BASE);
  for (uint32_t pos = 0; ok && pos < len; pos += 4096u) {
    uint32_t n = len - pos < 4096u ? len - pos : 4096u;
    crc = fuse_app_crc(crc, pos, (const uint8_t*)(CART_BASE + pos), n, rec);
  }
  s_fuse_crc = crc;
  s_fuse_ok = (ok && crc == g_pls_fuse.app_crc) ? 1 : 0;
  log_line("fuse: running image %s", s_fuse_ok ? "matches its stamp" : "does NOT match its stamp");
  return s_fuse_ok == 1;
}

/* Settings: two new axes (Style/Palette) + Menu Layout + existing toggles.
 * LEFT/RIGHT change a value, UP/DOWN move, B saves + returns. Persisted to
 * /pokelinksim/settings.ini. Style & Palette apply live so you see them here. */
/* ---- Settings -> Art ROM: pick a retail .gba the app reads icons/wallpapers/glove from ----
 * Browses with the shared g_cwd/g_entries but never persists the cwd (the save browser's
 * last_dir must be untouched) and restores g_cwd on every exit. */
static void render_rom_list(int sel, int top, const char* title, const char* foot) {
  char line[48], nbuf[40], hdr[40];
  ui_clear();
  siprintf(line, "%s  %s", title, g_cwd);
  ui_truncate(hdr, line, 29);
  ui_text(2, HDR_Y, UI_TITLE, hdr);
  ui_panel(0, 12, 240, 134, UI_PANEL, UI_BORDER);
  int rows = br_rows();
  for (int r = 0; r < TRADE_LIST_ROWS; r++) {
    int row = top + r;
    if (row >= rows) break;
    BrEntry* e = br_entry(row);
    u16 ink = UI_SAVECLR;
    if (!e) { siprintf(line, "[..] up"); ink = UI_WARN; }
    else if (e->is_dir) { ui_truncate(nbuf, e->name, 24); siprintf(line, "%-24s  DIR", nbuf); ink = UI_DIRCLR; }
    else { ui_truncate(nbuf, e->name, 29); siprintf(line, "%s", nbuf); }
    ui_text_sel(3, 15 + r * 9, 234, row == sel, ink, line);
  }
  if (rows == 0) ui_text(40, 60, UI_DIM, "No .gba files here");
  ui_text(2, FOOT_Y, UI_DIM, foot);
}

static void art_rom_start_dir(void) {      /* the current ROM's folder, else the card root */
  char p[PATH_MAX];
  g_cwd[0] = '/'; g_cwd[1] = 0;
  if (!config_get_art_rom(p, sizeof(p))) return;
  int i = (int)strlen(p);
  while (i > 0 && p[i - 1] != '/') i--;
  if (i > 1) { p[i - 1] = 0; if (dir_exists(p)) strcpy(g_cwd, p); }
}

/* F3c (9b-6): the Art ROM / fuse game must be an exact known dump. One pass over the open ROM file in
 * 32 KiB chunks into the borrowed g_save (no new EWRAM), CRC32 with fuse_crc32, rom_known_match decides.
 * Screens are drawn only between chunks (the OS-mode rule); romart_read_raw is the same SD read the art
 * and the fuse copy loop use. EX_READ = the read failed or no scratch (caller shows its own failure). */
typedef enum { EX_YES, EX_NO, EX_READ } ExactRes;
static ExactRes exact_done(ExactRes r) { s_exact_res = (uint16_t)(1u + (unsigned)r); return r; }
#define EXACT_CHUNK 0x8000u
static void exact_progress(const char* title, uint32_t done) {
  char l[FT_LINE_MAX];
  ui_clear(); ui_app_bar(title, NULL);
  ui_text(6, 18, UI_DIM, ft_checking_game);
  ft_line_progress(l, done, FUSE_ROM_BYTES);
  ui_text(6, 30, UI_TEXT, l);
}
static ExactRes rom_exact(const char* title) {
  uint32_t cap = 0, crc = 0;
  uint8_t* buf = app_borrow_save(&cap);
  char code[4];
  uint8_t rev = 0;
  if (buf == NULL || cap < EXACT_CHUNK) return exact_done(EX_READ);
  if (romart_size() != FUSE_ROM_BYTES) return exact_done(EX_NO);
  for (uint32_t off = 0; off < FUSE_ROM_BYTES; off += EXACT_CHUNK) {
    if ((off & 0x7FFFFu) == 0) exact_progress(title, off);        /* every 512 KiB, between chunks */
    if (!romart_read_raw(off, buf, EXACT_CHUNK)) return exact_done(EX_READ);
    if (off == 0) { memcpy(code, buf + 0xAC, 4); rev = buf[0xBC]; }
    crc = fuse_crc32_fast(crc, buf, EXACT_CHUNK);
  }
  bool known = rom_known_match(code, rev, crc);
  log_line("exact check: %s", known ? "known" : "not known");
  return exact_done(known ? EX_YES : EX_NO);
}
static void not_exact_box(void) {
  const FtBox* b = &ft_box[FT_BOX_NOT_EXACT];
  show_msg_lines(b->title, b->lines, b->n);
  ui_hint_bar(NULL, ft_hint_back_r);
  (void)wait_keys(KEY_B);
}

static bool art_rom_try(const char* path) {  /* register path; on failure reopen the previous ROM */
  if (romart_open(path)) {
    ExactRes ex = rom_exact("Settings");
    if (ex == EX_YES) {
      config_set_art_rom(path);
      config_save(CONFIG_PATH);
      return true;
    }
    log_line("art rom not an exact dump: %s", path);
    if (ex == EX_NO) not_exact_box();
    else { show_msg("Couldn't read", "that file."); ui_text(6, 100, UI_DIM, "B = back"); wait_keys(KEY_B); }
    char prev[PATH_MAX];
    if (config_get_art_rom(prev, sizeof(prev))) (void)romart_open(prev);
    else romart_close();
    return false;
  }
  log_line("art rom rejected: %s", path);
  show_msg("Not a supported", "Pokemon ROM");
  ui_text(6, 100, UI_DIM, "B = back"); wait_keys(KEY_B);
  char prev[PATH_MAX];
  if (config_get_art_rom(prev, sizeof(prev))) (void)romart_open(prev);   /* prior ROM was valid; a failure leaves the label at missing */
  else romart_close();                                                   /* nothing registered: label stays none */
  return false;
}

/* The .gba picker loop (was pick_art_rom's body). Starts in `start` (NULL: the current Art ROM's folder).
 * `accept(path)` judges a picked file: true ends the picker with PG_PICK (path in out), false keeps it open
 * (accept shows its own message). allow_clear: SELECT ends it with PG_CLEAR. B at the root ends it with PG_NONE.
 * Restores g_cwd and clears the panel cache on every exit. */
typedef enum { PG_NONE, PG_PICK, PG_CLEAR } PickRes;
static PickRes pick_gba(char out[PATH_MAX], const char* title, const char* foot, bool allow_clear, const char* start,
                        bool (*accept)(const char* path)) {
  char saved[PATH_MAX];
  PickRes res = PG_NONE;
  assert(out != NULL && title != NULL && foot != NULL && accept != NULL);
  strcpy(saved, g_cwd);
  if (start) strcpy(g_cwd, start); else art_rom_start_dir();
  if (browse_scan_kind(BR_GBA) < 0) { strcpy(g_cwd, saved); return PG_NONE; }
  int sel = 0, top = 0;
  bool dirty = true, done = false;
  while (!done) {
    int rows = br_rows();
    if (rows == 0) sel = 0; else if (sel >= rows) sel = rows - 1;
    if (sel < top) top = sel;
    if (sel >= top + TRADE_LIST_ROWS) top = sel - TRADE_LIST_ROWS + 1;
    if (top < 0) top = 0;
    if (dirty) { render_rom_list(sel, top, title, foot); dirty = false; }
    vsync();
    u16 mv  = key_repeat(KEY_UP | KEY_DOWN);
    u16 hit = key_hit(KEY_LEFT | KEY_RIGHT | KEY_L | KEY_R | KEY_A | KEY_B | KEY_SELECT);
    if (!mv && !hit) continue;
    dirty = true;
    if (mv & KEY_DOWN)       { if (rows) sel = (sel + 1) % rows; }
    else if (mv & KEY_UP)    { if (rows) sel = (sel == 0) ? rows - 1 : sel - 1; }
    else if (hit & KEY_RIGHT){ sel += 7; if (sel >= rows) sel = rows - 1; }
    else if (hit & KEY_LEFT) { sel -= 7; if (sel < 0) sel = 0; }
    else if (hit & KEY_L)    { sel = 0; }
    else if (hit & KEY_R)    { sel = rows ? rows - 1 : 0; }
    else if (hit & KEY_SELECT) {
      if (allow_clear) { res = PG_CLEAR; done = true; }
    } else if (hit & KEY_B) {
      if (!at_root()) { path_up(); browse_scan_kind(BR_GBA); sel = 0; top = 0; }
      else done = true;
    } else if (hit & KEY_A) {
      BrEntry* e = br_entry(sel);
      char np[PATH_MAX];
      if (!e) { if (!at_root()) { path_up(); browse_scan_kind(BR_GBA); sel = 0; top = 0; } }
      else if (!path_join(g_cwd, e->name, np)) { /* too long: ignore */ }
      else if (e->is_dir) { strcpy(g_cwd, np); browse_scan_kind(BR_GBA); sel = 0; top = 0; }
      else if (accept(np)) { strcpy(out, np); res = PG_PICK; done = true; }
    }
  }
  strcpy(g_cwd, saved);
  s_pvalid = false;                                 /* g_entries was repurposed */
  return res;
}

static void pick_art_rom(void) {
  char picked[PATH_MAX];
  if (pick_gba(picked, "Art ROM (.gba)", "A pick  B up/back  SEL none", true, NULL, art_rom_try) == PG_CLEAR) {
    romart_close(); config_set_art_rom(""); config_save(CONFIG_PATH);
  }
}

/* Art source at boot (fuse): a fused image reads its art from the appended ROM; if that ROM is unusable, or the
 * image is not fused, today's SD path with the configured Art ROM. Called once, after config_load. */
static bool s_img_fused = false;       /* fused_rom_present(NULL), read once; Settings rows read this */
static void art_attach(void) {
  s_img_fused = fused_rom_present(NULL);
  if (s_img_fused) {
    if (romart_open_fused()) { log_line("art: fused %s", romart_label()); return; }
    log_line("art: fused ROM unusable, trying SD");
  }
  char ar[PATH_MAX];
  if (config_get_art_rom(ar, sizeof(ar)) && !romart_open(ar))
    log_line("art rom %s: not usable, running artless", ar);
}

/* ---- Settings Fuse row (pls-903): the row's state, its info boxes, the entry to the flow ---- */
static void fuse_flow(void);

static FtRow fuse_row_state(void) {
  if (s_img_fused)                       return FT_ROW_FUSED;
  if (active_flashcart != EZ_FLASH_OMEGA) return FT_ROW_OMEGA;
  if (romart_status() != RA_OK)          return FT_ROW_NEEDS_ART;
  if (g_pls_fuse.app_len == 0)           return FT_ROW_UNSTAMPED;
  return fuse_app_ok() ? FT_ROW_READY : FT_ROW_CLEAN;
}

/* Draw an info box and wait: B closes it; with a_ok, A closes it too. Returns the key that did. */
static u16 box_wait(FtBoxId id, const char* game, bool a_ok) {
  const FtBox* b = &ft_box[id];
  const char* lines[5];
  char l0[FT_LINE_MAX];
  assert(id < FT_BOX_N && b->n <= 5);
  for (int i = 0; i < b->n && i < 5; i++) lines[i] = b->lines[i];
  if (id == FT_BOX_ALREADY) { ft_line_already(l0, game); lines[0] = l0; }
  show_msg_lines(b->title, lines, b->n);
  ui_hint_bar(a_ok ? ft_hint_ok_l : NULL, ft_hint_back_r);
  return wait_keys((u16)(a_ok ? (KEY_A | KEY_B) : KEY_B));
}

/* A on the Fuse row. Rows with a hint only (Needs Art ROM, Unstamped build) do nothing. */
static void fuse_row_a(void) {
  switch (fuse_row_state()) {
    case FT_ROW_FUSED: { const char* g = romart_game(); box_wait(FT_BOX_ALREADY, g[0] ? g : "a game", false); break; }
    case FT_ROW_OMEGA: box_wait(FT_BOX_OMEGA, NULL, false); break;
    case FT_ROW_CLEAN: box_wait(FT_BOX_CLEAN, NULL, false); break;
    case FT_ROW_READY: fuse_flow(); break;
    default: break;
  }
}

/* ---- locate the running artless file and the output path (plan section 2, "Where the output goes") ---- */
#define FUSE_BUF_OFF 0x18000u          /* g_save: [0, 96 KiB) is the engine's scratch, the rest holds this */
#define FUSE_TMP     APP_DIR "/fuse.tmp"
#define FUSE_PAT     "/PATCH/PokeLinkSim.pat"
typedef struct {
  FIL      fil;                      /* shared-chain test before deleting the old output */
  FILINFO  fi;
  char     app_path[PATH_MAX];       /* the proven running artless file */
  char     rom_path[PATH_MAX];       /* the configured Art ROM, for the "From" line */
  char     out[PATH_MAX];            /* <folder>/PokeLinkSim.gba */
  char     folder[PATH_MAX];         /* <folder>/ for the screens */
  uint8_t  app_hdr[0xC0], rom_hdr[0xC0], rec_now[24];
} FuseBuf;
_Static_assert(FUSE_RUN_SCRATCH <= FUSE_BUF_OFF, "the engine scratch fits below the fuse buffers");
_Static_assert(FUSE_BUF_OFF + sizeof(FuseBuf) <= G3_SAVE_FILE_SIZE, "FuseBuf fits in the borrowed g_save");

static const FuseApp* s_loc_fa;        /* the picker's accept callback needs it */

static bool accept_app(const char* path) {          /* picker: does this file prove to be the running app? */
  assert(s_loc_fa != NULL && path != NULL);
  if (fuse_sd_is_app(s_loc_fa, path)) return true;
  log_line("fuse: %s is not the running file", path);
  (void)box_wait(FT_BOX_NOT_APP, NULL, true);
  return false;
}

/* <folder of app>/PokeLinkSim.gba; false when it does not fit. */
static bool fuse_out_path(FuseBuf* b) {
  const char* sl = strrchr(b->app_path, '/');
  assert(sl != NULL);
  if (!sl) return false;
  size_t n = (size_t)(sl - b->app_path) + 1u;
  if (n + strlen(FT_OUT_NAME) + 1u > sizeof b->out) return false;
  memcpy(b->folder, b->app_path, n); b->folder[n] = 0;
  memcpy(b->out, b->folder, n); strcpy(b->out + n, FT_OUT_NAME);
  return true;
}

/* Hint, else the "Which file did you start?" picker; then the output path and cases 5 and 6.
 * true: b->app_path / out / folder are set and *old says an old fused output sits there. */
static bool fuse_locate(const FuseApp* fa, FuseBuf* b, bool* old) {
  assert(fa != NULL && b != NULL && old != NULL);
  s_loc_fa = fa;
  s_fuse_refused = 0;
  if (fuse_sd_find_hint(fa, b->app_path) != FU_OK) {
    if (box_wait(FT_BOX_WHICH, NULL, true) & KEY_B) return false;
    if (pick_gba(b->app_path, ft_pick_title, ft_foot_pick, false, dir_exists(APP_DIR) ? APP_DIR : "/", accept_app) != PG_PICK)
      return false;
  }
  if (!fuse_out_path(b)) { (void)box_wait(FT_BOX_CANT, NULL, false); return false; }
  *old = false;
  if (!fuse_sd_out_ok(b->out, b->app_path, old)) {
    FtBoxId box = strcasecmp(b->out, b->app_path) == 0 ? FT_BOX_RENAME : FT_BOX_CANT;
    s_fuse_refused = (uint16_t)(box + 1);
    log_line("fuse: refused %s (box %d)", b->out, (int)box);
    (void)box_wait(box, NULL, false);
    return false;
  }
  log_line("fuse: app %s -> out %s (old=%d)", b->app_path, b->out, (int)*old);
  return true;
}

/* ---- Screen 1: Confirm ---- */
typedef enum { SL_BLANK, SL_REPLACE, SL_SHORT, SL_NEEDS } FuseSlot;

static void fuse_body(int i, u16 ink, const char* t) { ui_text(6, 18 + 12 * i, ink, t); }

/* The free-space slot of the Confirm screen (lines 6-7). *free_kib and *short_b are filled. */
static FuseSlot fuse_slot(FuseBuf* b, const FusePlan* pl, bool old, uint32_t* free_kib, uint32_t* short_b) {
  uint32_t k2 = 0, oldsz = 0;
  assert(pl != NULL && free_kib != NULL && short_b != NULL);
  *short_b = 0;
  if (fuse_sd_free(s_fs, pl->total, free_kib) == FU_OK) return old ? SL_REPLACE : SL_BLANK;
  if (!old) return SL_NEEDS;
  if (f_stat(b->out, &b->fi) == FR_OK) oldsz = (uint32_t)b->fi.fsize;
  if (fuse_sd_free(s_fs, pl->total > oldsz ? pl->total - oldsz : 0u, &k2) != FU_OK) return SL_NEEDS;
  *short_b = pl->total > *free_kib * 1024u ? pl->total - *free_kib * 1024u : 0u;
  return SL_SHORT;
}

static void fuse_draw_confirm(const FuseBuf* b, const FusePlan* pl, FuseSlot sl, uint32_t free_kib, uint32_t short_b) {
  char l[FT_LINE_MAX], code[5];
  assert(b != NULL && pl != NULL);
  memcpy(code, b->rom_hdr + 0xAC, 4); code[4] = 0;
  ui_clear();
  ui_app_bar(ft_title_fuse, NULL);
  ft_line_game(l, romart_game(), code, b->rom_hdr[0xBC]);   fuse_body(0, UI_TEXT, l);
  ft_line_from(l, b->rom_path);                fuse_body(1, UI_TEXT, l);
  fuse_body(2, UI_TEXT, ft_makes);
  ft_line_folder(l, b->folder);                              fuse_body(3, UI_TEXT, l);
  ft_line_size(l, pl->total);                                fuse_body(4, UI_TEXT, l);
  ft_line_free(l, free_kib);                                 fuse_body(5, UI_TEXT, l);
  if (sl == SL_REPLACE) { fuse_body(6, UI_DIM, ft_replaces_1); fuse_body(7, UI_DIM, ft_replaces_2); }
  if (sl == SL_SHORT) { ft_line_short(l, short_b); fuse_body(6, UI_WARN, l); fuse_body(7, UI_WARN, ft_delete_old_a); }
  if (sl == SL_NEEDS) { ft_line_need(l, pl->total); fuse_body(6, UI_WARN, l); }
  fuse_body(8, UI_DIM, ft_keep_1); fuse_body(9, UI_DIM, ft_keep_2); fuse_body(10, UI_DIM, ft_keep_3);
  if (sl == SL_SHORT)      ui_hint_bar(ft_hint_delete_l, ft_hint_back_r);
  else if (sl == SL_NEEDS) ui_hint_bar(NULL, ft_hint_back_r);
  else                     ui_hint_bar(ft_hint_fuse_l, ft_hint_back_r);
}

/* Body lines of a FtBox (title NULL) under the app bar, from line `first`. */
static void fuse_body_lines(const FtBox* bx, int first) {
  assert(bx != NULL && first >= 0 && first + bx->n <= 11);
  for (int i = 0; i < bx->n; i++) fuse_body(first + i, UI_TEXT, bx->lines[i]);
}

/* "Delete the old file?" A = unlink it after step 1's shared-chain test. true = the old file is gone. */
static bool fuse_delete_old(FuseBuf* b) {
  FuStatus sc;
  assert(b != NULL);
  ui_clear(); ui_app_bar(ft_title_fuse, NULL);
  fuse_body(0, UI_TEXT, ft_delete_q);
  ui_hint_bar(ft_hint_delete_l, ft_hint_back_r);
  if (!(wait_keys(KEY_A | KEY_B) & KEY_A)) return false;
  sc = fuse_sd_shared_chain(&b->fil, FUSE_TMP, b->out);
  if (sc == FU_SHARED_CHAIN) {
    ui_clear(); ui_app_bar(ft_title_fuse, NULL);
    fuse_body_lines(&ft_body[FT_BODY_SHARED], 0);
    ui_hint_bar(NULL, ft_hint_back_r);
    (void)wait_keys(KEY_B);
    return false;
  }
  return sc == FU_OK && f_unlink(b->out) == FR_OK;
}

/* Screen 1 driver. true = go on and fuse. */
static bool fuse_confirm(FuseBuf* b, const FusePlan* pl, bool old) {
  uint32_t free_kib = 0, short_b = 0;
  assert(b != NULL && pl != NULL);
  for (int guard = 0; guard < 8; guard++) {
    ui_clear(); ui_app_bar(ft_title_fuse, NULL); fuse_body(0, UI_DIM, ft_checking_card);
    FuseSlot sl = fuse_slot(b, pl, old, &free_kib, &short_b);
    fuse_draw_confirm(b, pl, sl, free_kib, short_b);
    u16 k = wait_keys(KEY_A | KEY_B);
    if (k & KEY_B) return false;
    if (sl == SL_NEEDS) continue;
    if (sl != SL_SHORT) return true;
    if (fuse_delete_old(b)) old = false;          /* the slot is recomputed without the old file */
  }
  return false;
}

/* ---- Screen 2: progress. TM2 (1024 prescaler) cascades into TM3: seconds = ticks >> 14. ---- */
typedef struct { int phase; uint32_t last, total; const char* game; bool stopped; bool b_off; } FuseTick;

static void fuse_clock_start(void) {
  REG_TM2CNT = 0; REG_TM3CNT = 0; REG_TM2D = 0; REG_TM3D = 0;
  REG_TM3CNT = TM_ENABLE | TM_CASCADE;
  REG_TM2CNT = TM_ENABLE | TM_FREQ_1024;
}
static void fuse_clock_stop(void) { REG_TM2CNT = 0; REG_TM3CNT = 0; }
static uint32_t fuse_clock_secs(void) {
  uint32_t hi = REG_TM3D, lo = REG_TM2D;
  uint32_t hi2 = REG_TM3D;
  if (hi2 != hi) { hi = hi2; lo = REG_TM2D; }
  return ((hi << 16) | lo) >> 14;
}

static void fuse_draw_progress(const FuseTick* t, uint32_t done) {
  char l[FT_LINE_MAX], c[8];
  uint32_t w = t->total ? (uint32_t)(((uint64_t)done * 224u) / t->total) : 0u;
  assert(t->phase >= 0 && t->phase < 4);
  if (w > 224u) w = 224u;
  ui_clear(); ui_app_bar(ft_title_fuse, NULL);
  fuse_body(0, UI_TEXT, ft_phase[t->phase]);
  m3_rect(6, 40, 6 + 225, 51, g_theme.line);
  m3_rect(7, 41, 7 + (int)w, 50, g_theme.accent);
  if (t->phase == FUSE_PH_FINISH) fuse_body(4, UI_TEXT, ft_rereading);
  else { ft_line_progress(l, done, t->total); fuse_body(4, UI_TEXT, l); }
  fmt_clock(fuse_clock_secs(), c);
  fuse_body(5, UI_DIM, c);
  ui_hint_bar(NULL, t->phase == FUSE_PH_FINISH ? NULL : ft_hint_stop_r);
}

/* Cancel box: A stop (returns false = cancel the run), B go on. */
static bool fuse_ask_stop(const FuseTick* t, uint32_t done) {
  const FtBox* bx = &ft_box[FT_BOX_STOP];
  const char* lines[5];
  assert(bx->n <= 5);
  for (int i = 0; i < bx->n; i++) lines[i] = bx->lines[i];
  show_msg_lines(bx->title, lines, bx->n);
  ui_hint_bar(ft_hint_stop_l, ft_hint_goon_r);
  if (wait_keys(KEY_A | KEY_B) & KEY_A) return false;
  fuse_draw_progress(t, done);
  return true;
}

static bool fuse_tick(int phase, uint32_t done, uint32_t total, void* ctx) {
  FuseTick* t = (FuseTick*)ctx;
  assert(t != NULL);
  bool redraw = (phase != t->phase) || done == total || done - t->last >= 65536u || done < t->last;
  t->phase = phase; t->total = total;
  key_poll();                                     /* between chunks only: B is read held, not as an edge */
  if (phase == FUSE_PH_FINISH || !key_is_down(KEY_B)) t->b_off = false;   /* the swap is done: no stop */
  else if (!t->b_off) {
    if (!fuse_ask_stop(t, done)) { t->stopped = true; return false; }
    t->b_off = true;                              /* "go on": ask again only after B was let go */
  }
  if (redraw) { t->last = done; fuse_draw_progress(t, done); }
  return true;
}

/* The engine's step 7 reopen: the configured Art ROM again (the remount dropped the open file). */
static bool fuse_reopen(void* ctx) {
  char ar[PATH_MAX];
  (void)ctx;
  romart_close();
  return config_get_art_rom(ar, sizeof(ar)) && romart_open(ar) && romart_status() == RA_OK;
}
static bool fuse_rom_rd(void* ctx, uint32_t off, void* dst, uint32_t len) {
  (void)ctx;
  return romart_read_raw(off, dst, len);
}

/* ---- plan: the app header, the record bytes, the ROM header ---- */
typedef enum { FP_OK, FP_NOT_ROM, FP_CLEAN, FP_OTHER } FuseProbe;

static FuseProbe fuse_prepare(FuseBuf* b, FusePlan* pl) {
  FcStatus fc;
  assert(b != NULL && pl != NULL);
  if (!app_bytes(0, b->app_hdr, sizeof b->app_hdr)) return FP_OTHER;
  memcpy(b->rec_now, (const void*)&g_pls_fuse, sizeof b->rec_now);
  if (!romart_read_raw(0, b->rom_hdr, sizeof b->rom_hdr)) return FP_NOT_ROM;
  fc = fuse_plan((const uint8_t*)(const void*)g_pls_fuse.magic, g_pls_fuse.app_len,
                 (uint32_t)&g_pls_fuse - CART_BASE, b->app_hdr, b->rec_now, s_fuse_crc,
                 b->rom_hdr, romart_size(), pl);
  log_line("fuse: plan fc=%d", (int)fc);
  if (fc == FC_OK) return FP_OK;
  if (fc == FC_NOT_RETAIL || fc == FC_WRONG_SIZE) return FP_NOT_ROM;
  return fc == FC_BAD_APP ? FP_CLEAN : FP_OTHER;
}

/* ---- Screen 3: result. Every outcome writes one log line first. ---- */
static void fuse_draw_ok(const FuseBuf* b, const FuseResult* r) {
  char l[FT_LINE_MAX];
  fuse_body(0, UI_TEXT, ft_ok_1);
  ft_line_crc(l, r->crc32);        fuse_body(1, UI_TEXT, l);
  fuse_body(2, UI_TEXT, ft_ok_2);  fuse_body(3, UI_TEXT, ft_ok_3);
  ft_line_outpath(l, b->folder);   fuse_body(4, UI_TEXT, l);
  fuse_body(5, UI_TEXT, ft_ok_keep);
  if (!r->pat_cleared) fuse_body(6, UI_WARN, ft_ok_cache);
}

static void fuse_draw_unverified(const FuseResult* r, bool old) {
  const FtBox* bx = &ft_body[FT_BODY_UNVERIFIED];
  char l[FT_LINE_MAX];
  assert(bx->n == 4);
  fuse_body(0, UI_TEXT, bx->lines[0]);
  const char* l1 = old ? ft_uv_old_gone : bx->lines[1];
  s_fuse_uvold = (l1 == ft_uv_old_gone) ? 1u : 2u;
  fuse_body(1, old ? UI_WARN : UI_TEXT, l1);
  fuse_body(2, UI_TEXT, bx->lines[2]);
  fuse_body(3, UI_TEXT, bx->lines[3]);
  if (r->why == UV_SAMPLE) ft_line_resample(l, r->fail_at);
  else snprintf(l, sizeof l, "%s", ft_uv_why[r->why <= UV_SAMPLE ? r->why : 0]);
  fuse_body(5, UI_WARN, l);
}

/* A failure that left the card alone: one reason line (or two), then "Nothing else ... changed". */
static void fuse_draw_fail(const FuseResult* r) {
  char l[FT_LINE_MAX];
  int row = 1;
  switch (r->st) {
    case FU_IO:        ft_line_write_failed(l, r->fail_at); fuse_body(0, UI_WARN, l); break;
    case FU_VERIFY:    ft_line_check_failed(l, r->fail_at); fuse_body(0, UI_WARN, l); break;
    case FU_FRAGMENTED:
      fuse_body(0, UI_WARN, ft_frag_1);
      ft_line_pieces(l, r->runs); fuse_body(1, UI_WARN, l); row = 2; break;
    case FU_NO_SPACE:  fuse_body(0, UI_WARN, ft_no_space); break;
    case FU_CANCELLED: fuse_body(0, UI_WARN, ft_stopped); break;
    default:           fuse_body(0, UI_WARN, ft_cant_fuse); break;
  }
  fuse_body_lines(&ft_body[FT_BODY_NOTHING], row);
}

static void fuse_result_screen(const FuseBuf* b, const FuseResult* r, bool old) {
  assert(b != NULL && r != NULL);
  ui_clear(); ui_app_bar(ft_title_fuse, NULL);
  switch (r->st) {
    case FU_OK:          fuse_draw_ok(b, r); break;
    case FU_UNVERIFIED:  fuse_draw_unverified(r, old); break;
    case FU_SHARED_CHAIN: fuse_body_lines(&ft_body[FT_BODY_SHARED], 0); break;
    case FU_SWAP:
      fuse_body(0, UI_WARN, FUSE_SWAP_LINE1); fuse_body(1, UI_TEXT, FUSE_SWAP_LINE2);
      fuse_body(2, UI_TEXT, FUSE_SWAP_LINE3); fuse_body(3, UI_TEXT, FUSE_SWAP_LINE4); break;
    default:             fuse_draw_fail(r); break;
  }
  if (r->st == FU_OK) ui_hint_bar(ft_hint_exit_l, ft_hint_back_r);
  else ui_hint_bar(NULL, ft_hint_back_r);
  for (;;) {
    u16 k = wait_keys(KEY_A | KEY_B);
    if ((k & KEY_A) && r->st == FU_OK) flashcartio_reboot();   /* no return on Omega/EverDrive */
    if (k & KEY_B) return;
  }
}

/* Run the engine with the Screen-2 callbacks. */
static FuStatus fuse_run(FuseBuf* b, const FusePlan* pl, uint8_t* scratch, FuseResult* r) {
  FuseTick t = { FUSE_PH_PREPARE, 0, pl->total, romart_game(), false, false };
  FuseJob job = { pl, app_bytes, fuse_rom_rd, NULL, s_fs, fuse_reopen, NULL, b->app_path,
                  FUSE_TMP, b->out, FUSE_PAT, scratch, FUSE_BUF_OFF, fuse_tick, &t };
  FuStatus st;
  assert(pl != NULL && r != NULL);
  fuse_clock_start();
  fuse_draw_progress(&t, 0);
  s_fuse_done = 1;
  st = fuse_sd_run(&job, r);
  s_fuse_done = 2;
  fuse_clock_stop();
  log_line("fuse: %s %s st=%d runs=%u crc=%08X at=%u why=%d t=%us", t.game, b->out, (int)st,
           (unsigned)r->runs, (unsigned)r->crc32, (unsigned)r->fail_at, (int)r->why,
           (unsigned)fuse_clock_secs());
  (void)log_flush_to_sd(LOG_PATH);
  return st;
}

/* The pick of Settings > Fuse > A on the ready row. */
static void fuse_flow(void) {
  uint32_t cap = 0;
  uint8_t* buf = app_borrow_save(&cap);
  FusePlan pl;
  bool old = false;
  assert(s_fs != NULL);
  if (!s_fs || !buf || cap < FUSE_BUF_OFF + sizeof(FuseBuf)) return;
  FuseApp fa = { g_pls_fuse.app_len, g_pls_fuse.app_crc, (uint32_t)&g_pls_fuse - CART_BASE, buf, FUSE_BUF_OFF };
  FuseBuf* b = (FuseBuf*)(void*)(buf + FUSE_BUF_OFF);
  if (!config_get_art_rom(b->rom_path, sizeof b->rom_path)) b->rom_path[0] = 0;
  if (fuse_locate(&fa, b, &old)) {
    FuseProbe pr = fuse_prepare(b, &pl);
    if (pr == FP_NOT_ROM) { show_msg("Not a supported", "Pokemon ROM"); ui_hint_bar(NULL, ft_hint_back_r); (void)wait_keys(KEY_B); }
    else if (pr == FP_CLEAN) (void)box_wait(FT_BOX_CLEAN, NULL, false);
    else if (pr == FP_OTHER) { FuseResult r = { FU_PLAN, 0, false, 0, 0, 0 }; fuse_result_screen(b, &r, false); }
    else {
      ExactRes ex = rom_exact(ft_title_fuse); /* F3c: whole-file CRC32 against the table, before Confirm */
      if (ex == EX_NO) not_exact_box();
      else if (ex == EX_READ) { FuseResult r = { FU_PLAN, 0, false, 0, 0, 0 }; fuse_result_screen(b, &r, false); }
      else if (fuse_confirm(b, &pl, old)) {
        (void)fuse_run(b, &pl, buf, &s_fuse_res);
        fuse_result_screen(b, &s_fuse_res, old);
      }
    }
  }
  if (romart_status() != RA_OK) art_attach();     /* the engine's remount can drop the open Art ROM */
}


static void app_settings(void) {
  static const char* labels[12] = { "Style", "Palette", "Menu Layout", "Animations",
                                    "Sound", "Backups", "Quick Mix", "Show .bak",
                                    "1-Tap backup", "Art ROM", "Fuse", "About" };
  int sel = 0; bool dirty = true;
  while (1) {
    if (dirty) {
      ui_clear();
      char tag[40];
      siprintf(tag, "%s/%s", ui_style_name(g_style), ui_palette_name(g_palette));
      ui_app_bar("Settings", tag);
      char val[48];
      FtRow frow = fuse_row_state();
      for (int i = 0; i < 12; i++) {
        int y = 17 + i * 11; bool s = (i == sel);
        switch (i) {
          case 0: siprintf(val, "< %s >", ui_style_name(g_style)); break;
          case 1: siprintf(val, "< %s >", ui_palette_name(g_palette)); break;
          case 2: siprintf(val, "< %s >", ui_menu_layout_name((MenuLayout)config_get_menu_layout())); break;
          case 3: siprintf(val, "< %s >", config_get_anim_enabled() ? "On" : "Off"); break;
          case 4: siprintf(val, "< %s >", config_get_sfx_enabled() ? "On" : "Off"); break;
          case 5: siprintf(val, "< %s >", config_get_make_backups() ? "On" : "Off"); break;
          case 6: siprintf(val, "< %s >", config_get_quick_mode() ? "On" : "Off"); break;
          case 7: siprintf(val, "< %s >", config_get_show_bak() ? "On" : "Off"); break;
          case 8: siprintf(val, "< %s >", config_get_turbo_backup() ? "On" : "Off"); break;
          case 9: if (!s_img_fused) siprintf(val, "%s", romart_label());
                  else if (romart_is_fused()) siprintf(val, "Built in: %s", romart_game());
                  else siprintf(val, "Built in: unusable");
                  break;
          case 10: siprintf(val, "%s", ft_row[frow].value ? ft_row[frow].value : romart_game()); break;
          default: siprintf(val, "v0.9"); break;
        }
        u16 link = (i == 5 && !config_get_make_backups()) ? g_theme.warn : g_theme.text;
        ui_text_sel(6, y, 228, s, link, labels[i]);
        ui_text(232 - (int)strlen(val) * 8, y, s ? sel_bar_ink() : g_theme.accent, val);
      }
      if (sel == 10) ui_hint_bar(ft_row[frow].left, ft_row[frow].right);
      else if (s_img_fused && sel == 9) ui_hint_bar("A info", "B back");
      else ui_hint_bar("<> change  A pick ROM", "B back");
      ui_overlay();
      dirty = false;
    }
    vsync(); sfx_tick();
    u16 mv  = key_repeat(KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT);
    u16 hit = key_hit(KEY_B | KEY_A | KEY_SELECT);
    if (!mv && !hit) continue;
    dirty = true;
    if (hit & KEY_B) { config_save(CONFIG_PATH); return; }
    if (sel == 9 && s_img_fused && (hit & (KEY_A | KEY_SELECT))) {   /* fused image: art is built in, no picker, no clear */
      if (hit & KEY_A) {
        if (romart_is_fused()) {
          char body[40]; siprintf(body, "%s is fused in.", romart_game());
          show_msg("Art is built in", body);
        } else show_msg("Built-in game unreadable", "Using the Art ROM instead.");
        ui_text(6, 100, UI_DIM, "B = back"); wait_keys(KEY_B);
      }
      continue;
    }
    if (sel == 10 && (hit & KEY_A)) { fuse_row_a(); continue; }   /* only A is the Fuse row's; UP/DOWN must still leave it */
    if (sel == 9 && (hit & KEY_A)) { pick_art_rom(); continue; }
    if (sel == 9 && (hit & KEY_SELECT)) { romart_close(); config_set_art_rom(""); continue; }
    int d = (mv & KEY_RIGHT) ? 1 : (mv & KEY_LEFT) ? -1 : 0;
    if (d) {
      switch (sel) {
        case 0: config_set_style((config_get_style() + d + ST_COUNT) % ST_COUNT);
                ui_set_style((Style)config_get_style()); break;
        case 1: config_set_theme((config_get_theme() + d + PAL_COUNT) % PAL_COUNT);
                ui_set_palette((Palette)config_get_theme()); break;
        case 2: config_set_menu_layout((config_get_menu_layout() + d + ML_COUNT) % ML_COUNT); break;
        case 3: config_set_anim_enabled(!config_get_anim_enabled()); break;
        case 4: config_set_sfx_enabled(!config_get_sfx_enabled());
                if (config_get_sfx_enabled()) sfx_play(SFX_BLIP); else sfx_silence(); break;
        case 5:
          if (config_get_make_backups()) { if (backup_off_confirm()) config_set_make_backups(false); }
          else config_set_make_backups(true);
          break;
        case 6:
          if (config_get_quick_mode()) config_set_quick_mode(false);
          else if (quick_enable_confirm()) config_set_quick_mode(true);
          break;
        case 7: config_set_show_bak(!config_get_show_bak()); break;
        case 8: config_set_turbo_backup(!config_get_turbo_backup()); break;
        default: break;
      }
    }
    else if (mv & KEY_UP)   sel = (sel + 11) % 12;
    else if (mv & KEY_DOWN) sel = (sel + 1) % 12;
  }
}

/* Top menu: 4 items (Record Mix / Trade / Settings / EZ-Flash) in one of three
 * persisted layouts (List / D-Pad / 4-Box), themed by the active Palette+Style.
 * Returns 0 = mix, 1 = trade; Settings and EZ-Flash are handled in-loop. */
static int app_menu(void) {
  static const char* names[4] = { "Record Mix", "Trade", "Settings", "EZ-Flash" };
  static const char* descs[4] = { "Merge secret-base teams", "1-for-1 Pokemon swap",
                                  "Styles - palettes - options", "Return to flashcart menu" };
  static const char* qdesc[4] = { "Merge teams", "Swap 1v1", "Themes", "To flashcart" };
  MenuLayout ml = (MenuLayout)config_get_menu_layout();
  static int sel = 0;   /* remembered across returns so D-Pad/4-Box reopen where you left off */
  bool dirty = true;
  while (1) {
    if (dirty) {
      ui_clear();
      ui_app_bar("PokeLinkSim", active_flashcart == EZ_FLASH_OMEGA ? "Omega DE" : "EverDrive");
      if      (ml == ML_LIST) render_menu_list(sel, names, descs);
      else if (ml == ML_DPAD) render_menu_dpad(sel, names);
      else                    render_menu_quad(sel, names, qdesc);
      /* hint bar: A-chip "open" left, cart R/W status right */
      ui_panel(0, 147, 240, 13, g_theme.panel2, g_theme.border);
      key_chip(5, 149, "A");
      ui_text(20, 150, g_theme.dim, "open");
      const char* rw = (active_flashcart == EZ_FLASH_OMEGA) ? "read + write" : "read-only";
      ui_text(235 - (int)strlen(rw) * 8, 150, g_theme.dim, rw);
      ui_overlay();
      dirty = false;
    }
    vsync(); sfx_tick();
    u16 mv  = key_repeat(KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT);
    u16 hit = key_hit(KEY_A);
    if (!mv && !hit) continue;
    dirty = true;
    if (hit & KEY_A) {
      if (sel == 2) { app_settings(); ml = (MenuLayout)config_get_menu_layout(); continue; }
      if (sel == 3) {                            /* exit to the flashcart loader */
        show_msg("Rebooting...", "Returning to flashcart menu.");
        for (int i = 0; i < 30; i++) vsync();
        flashcartio_reboot();                    /* no return on Omega/EverDrive */
        show_msg("Reboot unsupported", "Power-cycle to exit.");
        ui_text(6, 110, UI_DIM, "B = back"); wait_keys(KEY_B);
        continue;
      }
      return sel;                       /* 0 = mix, 1 = trade */
    }
    /* navigation is layout-specific */
    if (ml == ML_LIST) {
      if      (mv & KEY_UP)   sel = (sel + 3) % 4;
      else if (mv & KEY_DOWN) sel = (sel + 1) % 4;
    } else if (ml == ML_QUAD) {
      int row = sel / 2, col = sel % 2;
      if (mv & KEY_UP)    row = 0;
      if (mv & KEY_DOWN)  row = 1;
      if (mv & KEY_LEFT)  col = 0;
      if (mv & KEY_RIGHT) col = 1;
      sel = row * 2 + col;
    } else { /* ML_DPAD: a direction selects that item directly */
      if      (mv & KEY_UP)    sel = 2;
      else if (mv & KEY_DOWN)  sel = 3;
      else if (mv & KEY_LEFT)  sel = 0;
      else if (mv & KEY_RIGHT) sel = 1;
    }
  }
}

/* UI preview (emulator only): fake an Omega so the themed menu shows read+write,
 * then loop the menu + settings so every Style/Palette/Layout can be exercised in
 * mGBA. Record Mix / Trade need real SD, so they show a notice instead. */
static void __attribute__((unused)) ui_preview_loop(void) {
  active_flashcart = EZ_FLASH_OMEGA;
  log_line("== UI PREVIEW MODE (running under mGBA; no flashcart/SD) ==");
  while (1) {
    int r = app_menu();          /* Settings + EZ-Flash are handled inside app_menu */
    if (r == 0) {                /* Record Mix -> demo the record-mix animation */
      mix_anim_play(3);
      result_screen("MIX COMPLETE", UI_OK, "All saves updated & verified.",
                    "(preview: no SD written)");
    } else {                     /* Trade -> demo with real sprites (Charizard <-> Pikachu) */
      uint16_t sa = 6, sb = 25;   /* Charizard <-> Pikachu: S6's crossing (OBJ is off: nothing ran boxoam_enter) */
      ui_clear();
      ui_text(84, 10, UI_TITLE, "TRADING");
      sfx_play(SFX_TRADE);
      tanim_cross(&sa, &sb, 1, romart_status() == RA_OK, config_get_anim_enabled());
      play_jingle(SFX_SUCCESS, 30);
      result_screen("TRADE COMPLETE", UI_OK, "Both saves updated & verified.",
                    "(preview: no SD written)");
    }
  }
}

static void init_system(void) {
  irq_init(NULL);
  irq_add(II_VBLANK, NULL);
  ui_init();
  sfx_init();                 /* enable the PSG for jingles (Phase 3) */
  key_repeat_mask(KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT);  /* horizontal pickers need L/R repeat */
  key_repeat_limits(16, 4);   /* hold ~0.27s, then repeat ~15/s */
}

static const char* flashcart_name(void) {
  switch (active_flashcart) {
    case EVERDRIVE_GBA_X5: return "EverDrive GBA X5";
    case EZ_FLASH_OMEGA:   return "EZ-Flash Omega/DE";
    default:               return "none";
  }
}

#ifndef PLS_TURBO   /* ================= normal interactive PokeLinkSim app ================= */
int main(void) {
  init_system();
  g_cwd[0] = '/'; g_cwd[1] = 0;
  log_init();
  log_line("=== GBA Record Mixer (graphical build) ===");
  log_line("mGBA debug log: %s", log_under_mgba() ? "active" : "absent");

  show_msg("Detecting flashcart...", NULL);
#ifdef VSD_ENABLE
  if (!vsd_attach()) halt_msg("VSD attach failed");
#else
  if (!flashcartio_activate()) {
    /* No cart. Under mGBA this is expected (the SD path isn't emulated), so boot
     * a UI PREVIEW to view the themed menu/settings in the emulator. On real
     * hardware a genuine no-flashcart still halts -- never masks a HW fault. */
    if (log_under_mgba()) ui_preview_loop();   /* never returns */
    char m[32];
    siprintf(m, "No flashcart! det=%d pg=%x",
             flashcartio_detect_code(), flashcartio_ezfo_page());
    halt_msg(m);                       /* 27 cols max; UI_COLS is 30 at x=6 */
  }
#endif
  log_line("flashcart: %s", flashcart_name());
  {
    unsigned first = 0xFFFFu;
    unsigned lookalikes = flashcartio_ezfo_lookalikes(&first);
    log_line("flashcart detect: code=%d ezfo_page=0x%x lookalikes=%u first=0x%x",
             flashcartio_detect_code(), flashcartio_ezfo_page(), lookalikes, first);
  }

  FATFS fs;
  FRESULT fr = f_mount(&fs, "", 1);
  if (fr != FR_OK) { log_line("f_mount failed (fr=%d)", fr); halt_msg("SD mount failed!"); }
  s_fs = &fs;                       /* main never returns: the fuse screen's FATFS handle */
  log_line("SD mounted OK");

  /* Keep the SD root tidy: all app files live in APP_DIR (created if missing). */
  f_mkdir(APP_DIR);                 /* FR_EXIST when it already exists -- fine */

  /* The log APPENDS across runs; stamp a dated banner so each session is dated. */
  {
    GbaRtcTime t;
    log_line(" ");
    if (gba_rtc_get(&t))
      log_line("===== SESSION %04u-%02u-%02u %02u:%02u:%02u =====",
               (unsigned)t.year, (unsigned)t.month, (unsigned)t.day,
               (unsigned)t.hour, (unsigned)t.minute, (unsigned)t.second);
    else
      log_line("===== SESSION (RTC unavailable) =====");
  }

  tp_init(PREFS_PATH);              /* load remembered secret-base selections */
  log_line("team prefs loaded");

  /* Reopen the folder we were last in (saves usually live in the same place). */
  config_load(CONFIG_PATH);
  ui_set_palette((Palette)config_get_theme());   /* apply persisted look before any menu */
  ui_set_style((Style)config_get_style());
  art_attach();
  char last_dir[PATH_MAX];
  if (config_get_last_dir(last_dir, sizeof(last_dir)) && last_dir[0] == '/') {
    if (sf_canon_dir(last_dir, g_cwd, sizeof g_cwd)) log_line("restored last dir: %s", g_cwd);
    else { strcpy(g_cwd, "/"); log_line("last dir %s: not canonical, using /", last_dir); }
  }

  int wr = log_flush_to_sd(LOG_PATH);
  log_line("log flush -> %s", wr == 0 ? "OK" : "FAILED");

  while (1) {
    if (app_menu() == 0) run_mix_flow();
    else                 run_trade_flow();
  }
  return 0;
}

#else   /* ==================== 1-Tap Turbo launcher (PLS_TURBO) ==================== *
 * A second, menu-less ROM. It boots, replays the EXACT last mix -- the same saves
 * with each save's remembered Pokemon -- hands-free, then reboots to the flashcart.
 * All configuration (which saves, which mons, backup on/off) is done in the normal
 * PokeLinkSim app; this just executes it fast. Writes are rename-aside; when the
 * "1-Tap backup" setting is On it first writes a single rolling <save>.bak
 * (overwritten each run). Built via `make turbo` into PokeLinkSim-Turbo.gba. */

static u32 lm_atou(const char* s) { u32 n = 0; while (*s >= '0' && *s <= '9') n = n * 10 + (u32)(*s++ - '0'); return n; }

/* single rolling backup: overwrite <path>.bak with the current save bytes */
static bool backup_rolling(const char* path) {
  u32 sz = load_path(path);
  if (!sz) return false;
  char bpath[PATH_MAX];
  siprintf(bpath, "%s.bak", path);
  FIL f;
  if (f_open(&f, bpath, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) return false;
  UINT bw = 0; FRESULT r = f_write(&f, g_save, sz, &bw); f_close(&f);
  return r == FR_OK && bw == sz;
}

/* Parse /pokelinksim/lastmix.txt back into paths/vers/ents. Returns count (0 = none).
 * Line format: "ver|game|tidpub|tidsec|trainer|path" (path last so it may hold '/'). */
static int read_lastmix(char paths[][PATH_MAX], Gen3Version vers[], BrEntry ents[], int maxn) {
  FIL f;
  if (f_open(&f, LASTMIX_PATH, FA_READ) != FR_OK) return 0;
  static char EWRAM_BSS buf[(PATH_MAX + 48) * MIX_MAX_SAVES + 24];
  UINT br = 0;
  FRESULT r = f_read(&f, buf, sizeof(buf) - 1, &br);
  f_close(&f);
  if (r != FR_OK || br == 0) return 0;
  buf[br] = 0;

  int got = 0;
  char* p = buf;
  while (*p && got < maxn) {
    char* line = p;
    while (*p && *p != '\n' && *p != '\r') p++;
    if (*p) { *p = 0; p++; }
    while (*p == '\n' || *p == '\r') p++;
    if (line[0] == 'n' && line[1] == '=') continue;   /* the count line -- ignored */
    char* fld[6]; int nf = 0;
    fld[nf++] = line;
    for (char* q = line; *q && nf < 6; q++) if (*q == '|') { *q = 0; fld[nf++] = q + 1; }
    if (nf < 6) continue;
    memset(&ents[got], 0, sizeof(ents[got]));
    vers[got]            = (Gen3Version)lm_atou(fld[0]);
    ents[got].ver        = vers[got];
    ents[got].game       = (u8)lm_atou(fld[1]);
    ents[got].tid_public = (u16)lm_atou(fld[2]);
    ents[got].tid_secret = (u16)lm_atou(fld[3]);
    copy_trunc(ents[got].trainer, fld[4], (int)sizeof(ents[got].trainer));
    copy_trunc(paths[got], fld[5], PATH_MAX);
    got++;
  }
  return got;
}

/* reboot to the loader; only returns if the cart can't reboot -> halt with a note */
static void turbo_exit(void) {
  flashcartio_reboot();
  halt_msg("Reboot unsupported (power-cycle).");
}

int main(void) {
  init_system();
  log_init();
  log_line("=== 1-TAP TURBO MIX ===");

  show_msg("1-Tap Mix", "detecting flashcart...");
  if (!flashcartio_activate()) {
    if (log_under_mgba()) {                        /* emulator: nothing to write */
      show_msg("1-Tap Mix", "Needs a flashcart + SD card.");
      ui_text(6, 120, UI_DIM, "(emulator - nothing to do)");
      while (1) vsync();
    }
    halt_msg("No flashcart detected!");
  }
  FATFS fs;
  if (f_mount(&fs, "", 1) != FR_OK) halt_msg("SD mount failed!");
  f_mkdir(APP_DIR);
  config_load(CONFIG_PATH);
  ui_set_palette((Palette)config_get_theme());     /* match the main app's look */
  ui_set_style((Style)config_get_style());
  tp_init(PREFS_PATH);

  if (active_flashcart != EZ_FLASH_OMEGA) {         /* writes -> Omega-only (rule #4) */
    show_msg("1-Tap Mix is Omega-only", "EverDrive is read-only.");
    ui_text(6, 120, UI_DIM, "B = exit"); wait_keys(KEY_B);
    turbo_exit();
  }

  static char        paths[MIX_MAX_SAVES][PATH_MAX];
  static Gen3Version vers[MIX_MAX_SAVES];
  static BrEntry     ents[MIX_MAX_SAVES];
  int n = read_lastmix(paths, vers, ents, MIX_MAX_SAVES);
  if (n < 2) {
    show_msg("No saved mix yet", "Do a Record Mix in PokeLinkSim,");
    ui_text(6, 100, UI_TEXT, "then this replays it in 1 tap.");
    ui_text(6, 120, UI_DIM, "B = exit"); wait_keys(KEY_B);
    turbo_exit();
  }

  bool bak = config_get_turbo_backup();
  log_line("1-Tap: %d saves, backup=%d", n, (int)bak);

  /* Resolve each save's remembered team into an explicit choice (same path the
   * quick-mix picker pre-fill uses: setup_save restores party + PC picks by PID). */
  show_msg("1-Tap Mix", "preparing saved teams...");
  static SbPartyChoice ch[MIX_MAX_SAVES];
  const SbPartyChoice* ovrs[MIX_MAX_SAVES];
  static uint8_t omits[MIX_MAX_SAVES];
  for (int i = 0; i < n; i++) {
    if (!setup_save(0, &ents[i], paths[i], vers[i])) {    /* shows its own error screen */
      result_screen("1-TAP ABORTED", UI_WARN, "A save could not be prepared.", "Nothing written.");
      turbo_exit();
    }
    build_choice(0, &ch[i]); ovrs[i] = &ch[i]; omits[i] = 0;
    log_line("1-Tap SAVE%d: %d mon(s)", i + 1, (int)ch[i].count);
  }

  if (bak) {                                         /* single rolling .bak per save */
    show_msg("1-Tap Mix", "(rolling backup .bak)");
    for (int i = 0; i < n; i++) backup_rolling(paths[i]);
  }

  const char* cpaths[MIX_MAX_SAVES];
  for (int i = 0; i < n; i++) cpaths[i] = paths[i];
  show_msg("1-Tap Mix", "writing saves...");
  SfStatus cst = sf_mix_multi(cpaths, vers, omits, ovrs, n, true /*commit*/,
                              false /*rolling .bak handled above*/, g_save, NULL);
  log_line("1-Tap mix: %s", cst == SF_OK ? "OK" : sf_status_str(cst));
  log_flush_to_sd(LOG_PATH);

  if (cst == SF_OK) {
    ui_clear();
    ui_text(6, 60, UI_OK,   "1-TAP MIX COMPLETE");
    ui_text(6, 78, UI_TEXT, "Rebooting to flashcart...");
    sfx_play(SFX_SUCCESS);
    for (int i = 0; i < 90; i++) { vsync(); sfx_tick(); }
    sfx_silence();
  } else {
    result_screen("1-TAP MIX FAILED", UI_DANGER, sf_status_str(cst),
                  bak ? "Rolling .bak kept." : "No backup made.");
  }
  turbo_exit();
  return 0;
}

#endif  /* PLS_TURBO */
