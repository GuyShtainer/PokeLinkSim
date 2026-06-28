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

#include "flashcartio.h"
#include "ff.h"
#include "gen3_save.h"
#include "savefile.h"
#include "gba_rtc.h"
#include "log.h"
#include "ui.h"
#include "mon_icons.h"
#include "gen3_names.h"
#include "team_prefs.h"
#include "app_config.h"
#include "gen3_mon.h"     /* PkMon, pk_decode_mon, pk_read_party */
#include "gen3_box.h"     /* G3_IN_BOX, G3_TOTAL_BOXES, pk_resolve */
#include "data_tables.h"  /* pk_nature_name */
#include "sfx.h"          /* PSG jingles (Phase 3) */
#include "box_oam.h"      /* hardware-OBJ box icons + cursor + marks */
#include "box_view.h"     /* PokeDNA-look box chrome (wallpaper/panel/banner) */

/* All app files live in one folder (created at startup) so the SD root stays tidy.
 * Put PokeLinkSim.gba in /pokelinksim/ too and everything sits together. */
#define APP_DIR     "/pokelinksim"
#define LOG_PATH    APP_DIR "/log.txt"
#define PREFS_PATH  APP_DIR "/teams.json"
#define CONFIG_PATH APP_DIR "/settings.ini"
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

static u8      EWRAM_BSS g_save[G3_SAVE_FILE_SIZE];
static u8      EWRAM_BSS g_sb1[G3_SAVEBLOCK1_BYTES];
static BrEntry EWRAM_BSS g_entries[BR_MAX];
static int     g_nentries = 0;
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

static u32 load_path(const char* path) {
  FIL f;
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
  if (sz < (u32)G3_SLOT_BYTES || !gen3_parse(g_save, sz, &info) || !info.sb1_ok)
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
    e->party_n = 0;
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

static int browse_scan(void) {
  show_msg("Scanning...", g_cwd);

  g_nentries = 0;
  DIR dir; FILINFO fno;
  if (f_opendir(&dir, g_cwd) != FR_OK) { log_line("opendir %s failed", g_cwd); return -1; }

  while (g_nentries < BR_MAX && f_readdir(&dir, &fno) == FR_OK && fno.fname[0]) {
    bool is_dir = (fno.fattrib & AM_DIR) != 0;
    if (!is_dir && !has_sav_ext(fno.fname) &&
        !(config_get_show_bak() && has_bak_ext(fno.fname))) continue;

    BrEntry e;
    memset(&e, 0, sizeof(e));
    copy_trunc(e.name, fno.fname, BR_NAME);
    e.is_dir = is_dir;
    e.dosdt  = ((u32)fno.fdate << 16) | fno.ftime;

    if (!is_dir) {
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

static int br_rows(void) { return g_nentries + (at_root() ? 0 : 1); }

static BrEntry* br_entry(int row) {
  int ei = at_root() ? row : row - 1;
  if (!at_root() && row == 0) return NULL;
  if (ei < 0 || ei >= g_nentries) return NULL;
  return &g_entries[ei];
}

/* Species "icon" with an art-free fallback. The public build bundles no sprite
 * art, so mon_icon_for() returns NULL and these draw a short text tag instead, so
 * Pokemon stay identifiable. A local icon build (tools/gen_icons.py ->
 * source/mon_icons_data.h, gitignored) restores real icons automatically. */
static void draw_mon16(int x, int y, uint16_t species) {
  const u16* ic = mon_icon_for(species);
  if (ic) { ui_icon16(x, y, ic); return; }
  char t[5]; const char* n = gen3_species_name(species);
  int i = 0; for (; i < 3 && n[i]; i++) t[i] = n[i]; t[i] = 0;
  ui_text(x, y + 4, UI_TEXT, t);
}
static void draw_mon32(int x, int y, uint16_t species, bool grey) {
  const u16* ic = mon_icon_for(species);
  if (ic) { if (grey) ui_icon32_grey(x, y, ic); else ui_icon32(x, y, ic); return; }
  char t[7]; const char* n = gen3_species_name(species);
  int i = 0; for (; i < 6 && n[i]; i++) t[i] = n[i]; t[i] = 0;
  ui_text(x, y + 12, grey ? UI_DIM : UI_TEXT, t);
}

/* Draw a save summary panel (trainer + game, time + battle status, full party). */
static void render_save_panel(int px, int py, int ph, const BrEntry* e, bool active,
                              const char* empty) {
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
  for (int i = 0; i < nshow; i++) {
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
  while (1) {
    int rows = br_rows();
    if (rows == 0) sel = 0; else if (sel >= rows) sel = rows - 1;
    if (sel < 0) sel = 0;
    if (sel < top) top = sel;
    if (sel >= top + LIST_ROWS) top = sel - LIST_ROWS + 1;
    if (top < 0) top = 0;

    if (dirty) {
      ui_clear();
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
    else if (hit & KEY_SELECT){ run_self_test(br_entry(sel)); }
    else if (hit & KEY_START) {
      if (n >= 2) return n;                                    /* >=2 picked -> begin the mix */
      else if (config_get_quick_mode()) {                      /* else toggle quick mode (as before) */
        config_set_quick_mode(false); config_save(CONFIG_PATH);
      } else if (quick_enable_confirm()) {                     /* turning ON needs the danger confirm */
        config_set_quick_mode(true); config_save(CONFIG_PATH);
      }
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

/* Full-screen stats for one mon (richer than party-only: nature + IV/EV sums).
 * `chosen` greys the sprite + dims the header when the mon is toggled out. */
static void render_mon_stats(const PkMon* m, const char* owner, bool chosen) {
  char line[48];
  ui_clear();
  ui_text(4, 2, UI_TITLE, "POKEMON");
  if (owner) ui_text(64, 2, UI_DIM, owner);
  draw_mon32(8, 14, m->species, !chosen);
  ui_text(48, 14, chosen ? UI_TEXT : UI_DIM, m->nickname[0] ? m->nickname : "?");
  ui_text(48, 26, UI_TITLE, gen3_species_name(m->species));
  siprintf(line, "Lv%d  %s  %s", m->level, pk_nature_name(m->nature), chosen ? "(in)" : "(out)");
  ui_text(48, 38, chosen ? UI_TEXT : UI_DIM, line);
  siprintf(line, "Held: %s", m->heldItem ? gen3_item_name(m->heldItem) : "(none)");
  ui_text(8, 52, UI_DIM, line);

  ui_text(8, 66, UI_TITLE, "Stats");
  siprintf(line, "HP %3d   Atk %3d", m->stats[0], m->stats[1]); ui_text(8, 78, UI_TEXT, line);
  siprintf(line, "Def %3d  Spe %3d", m->stats[2], m->stats[3]); ui_text(8, 90, UI_TEXT, line);
  siprintf(line, "SpA %3d  SpD %3d", m->stats[4], m->stats[5]); ui_text(8, 102, UI_TEXT, line);
  int ivsum = m->ivs[0]+m->ivs[1]+m->ivs[2]+m->ivs[3]+m->ivs[4]+m->ivs[5];
  siprintf(line, "IVsum %d   EVsum %d", ivsum, m->evSum); ui_text(8, 114, UI_DIM, line);

  ui_text(8, 124, UI_TITLE, "Moves");
  ui_text(8,   134, UI_TEXT, gen3_move_name(m->moves[0]));
  ui_text(8,   144, UI_TEXT, gen3_move_name(m->moves[1]));
  ui_text(124, 134, UI_TEXT, gen3_move_name(m->moves[2]));
  ui_text(124, 144, UI_TEXT, gen3_move_name(m->moves[3]));
  ui_text(2, FOOT_Y, UI_DIM, "D-pad next  A in/out  B back");
}

/* Flip through the occupied mons of the current view (party or one box) with the
 * D-pad; A toggles the shown mon in/out of the team; B or SELECT returns. */
static void team_stats_screen(int s, PkMon* arr, int nslots, uint8_t src, uint8_t box,
                              const char* owner, int* cur) {
  int c = *cur;
  bool dirty = true;
  while (1) {
    if (arr[c].species == 0) {                  /* land on the first occupied */
      int f = -1;
      for (int i = 0; i < nslots; i++) if (arr[i].species) { f = i; break; }
      if (f < 0) return;
      c = f;
    }
    bool chosen = chosen_find(s, src, box, (uint8_t)c) >= 0;
    if (dirty) { render_mon_stats(&arr[c], owner, chosen); dirty = false; }
    vsync();
    u16 hit = key_hit(KEY_LEFT | KEY_RIGHT | KEY_UP | KEY_DOWN | KEY_A | KEY_B | KEY_SELECT);
    if (!hit) continue;
    if (hit & (KEY_B | KEY_SELECT)) { *cur = c; return; }
    if (hit & KEY_A) {
      chosen_toggle(s, src, box, (uint8_t)c, &arr[c]); dirty = true;
    } else if (hit & (KEY_RIGHT | KEY_DOWN)) {
      for (int i = c + 1; i < nslots; i++) if (arr[i].species) { c = i; dirty = true; break; }
    } else if (hit & (KEY_LEFT | KEY_UP)) {
      for (int i = c - 1; i >= 0; i--) if (arr[i].species) { c = i; dirty = true; break; }
    }
  }
}

/* ---- combined two-save register screen (side-by-side) ----------------------
 * Both parties are shown at once (left = save 0, right = save 1). Shoulder L/R
 * opens the PC box of whichever save the cursor is on (its party row + box show
 * below). A toggles a mon in/out of THAT save's team (<=6 each); START commits. */

/* One save's 3x2 party grid + N/6 count, in a panel. fcell>=0 highlights a cell. */
static void render_team_side(int s, int bx, const char* owner, int fcell) {
  ui_panel(bx, 16, BP_W, 128, UI_PANEL, fcell >= 0 ? UI_TITLE : UI_BORDER);
  char hbuf[16], lab[12];
  ui_truncate(hbuf, owner, 12);
  ui_text(bx + 4, 19, UI_TITLE, hbuf);
  siprintf(lab, "%d/6", g_nchosen[s]);
  ui_text(bx + BP_W - 26, 19, g_nchosen[s] ? UI_OK : UI_WARN, lab);
  for (int cell = 0; cell < 6; cell++) {
    int cx = bx + 5 + (cell % 3) * 38;
    int cy = 34 + (cell / 3) * 50;
    if (cell == fcell) m3_frame(cx - 2, cy - 2, cx + 34, cy + 44, UI_TITLE);
    if (cell >= g_npty[s]) continue;
    bool ch = chosen_find(s, TP_PARTY, 0, (uint8_t)cell) >= 0;
    draw_mon32(cx, cy, g_pty[s][cell].species, !ch);
    siprintf(lab, "Lv%d", g_pty[s][cell].level);
    ui_text(cx, cy + 34, ch ? UI_TEXT : UI_DIM, lab);
  }
  if (g_npty[s] == 0) ui_text(bx + 4, 36, UI_DIM, "(no party)");
}


/* (render_box_view removed -- the PC box picker is now box_pick_modal, the PokeDNA-look
 *  OBJ-icon box view in box_oam.c + box_view.c.) */

/* Load save `s`, verify it has its own Secret Base, decode its party, default-
 * select the live party. Leaves save `s` resident in g_save. */
static bool setup_save(int s, const BrEntry* e, const char* path, Gen3Version ver) {
  u32 sz = load_path(path);
  Gen3SaveInfo info;
  if (!sz || !gen3_parse(g_save, sz, &info) || !info.sb1_ok) {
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
      boxview_panel(m, owner, g_nchosen[s], ch, true /*show_team*/);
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
    vsync(); sfx_tick();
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
        int c = cur; team_stats_screen(s, g_boxmons, G3_IN_BOX, TP_PC, (uint8_t)box, owner, &c); cur = c;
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
               frame = 0; tick = 0; rdr_chrome = rdr_marks = true; }   /* load_box reset s_frame=0; re-sync the bob phase */
      } else if (mv & KEY_RIGHT) {
        if (col < 5) cur++;
        else { box = (box + 1) % G3_TOTAL_BOXES; g_curbox[s] = box;
               read_box_into(g_save, g_mslot[s], box); boxoam_load_box(g_boxmons); cur = row * 6;
               frame = 0; tick = 0; rdr_chrome = rdr_marks = true; }
      } else if (mv & KEY_UP)   { cur = (row > 0) ? cur - 6 : cur + 24; }
      else if (mv & KEY_DOWN)   { cur = (row < 4) ? cur + 6 : cur - 24; }
      rdr_panel = true;
    }
  }
  boxoam_exit();
  g_curbox[s] = box;
}

/* PokeDNA-look modal PC-box picker for the TRADE flow (single pick). The save must be
 * resident in g_save; `slot` is its save slot. Returns 1 with *out set (TLOC_BOX) when
 * a mon is picked, or 0 when the user backs out (B / L / R) to the party view. */
static int box_trade_modal(int slot, const char* owner, TradeLoc* out) {
  uint8_t wpid[14]; read_box_wallpapers(slot, wpid);
  int box = 0, cur = 0, bob = 0, frame = 0, tick = 0;
  read_box_into(g_save, slot, box);
  boxoam_enter();
  boxoam_load_box(g_boxmons);
  bool rdr_chrome = true, rdr_panel = true;
  while (1) {
    if (rdr_chrome) {
      ui_clear();
      char bn[16]; siprintf(bn, "BOX %d", box + 1);
      boxview_wallpaper(wpid[box]);
      boxview_banner(bn);
      ui_text(BV_WP_X + 2, 152, UI_DIM, "A pick SEL stat <>box B/L/R");
      rdr_chrome = false; rdr_panel = true;
    }
    if (rdr_panel) {
      const PkMon* m = g_boxmons[cur].species ? &g_boxmons[cur] : NULL;
      boxview_panel(m, owner, 0, true, false /*single pick: no team count*/);
      rdr_panel = false;
    }
    boxoam_cursor(cur, false);
    vsync(); sfx_tick();
    if (++tick >= 32) { tick = 0; frame ^= 1; bob ^= 1; boxoam_set_frame(frame); boxoam_set_bob(bob); }
    boxoam_commit();
    u16 mv  = key_repeat(KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT);
    u16 hit = key_hit(KEY_A | KEY_B | KEY_SELECT | KEY_L | KEY_R);
    if (!mv && !hit) continue;

    if (hit & (KEY_B | KEY_L | KEY_R)) { boxoam_exit(); return 0; }   /* back to party */
    else if (hit & KEY_SELECT) {
      if (g_boxmons[cur].species) {
        boxoam_suspend();
        render_mon_stats(&g_boxmons[cur], owner, true); wait_keys(KEY_B | KEY_SELECT);
        boxoam_resume();
        rdr_chrome = true;
      }
    } else if (hit & KEY_A) {
      if (g_boxmons[cur].species) {
        out->kind = TLOC_BOX; out->box = (uint8_t)box; out->bslot = (uint8_t)cur; out->pslot = 0;
        boxoam_exit(); return 1;
      }
    } else {
      int col = cur % 6, row = cur / 6;
      if (mv & KEY_LEFT) {
        if (col > 0) cur--;
        else { box = (box + G3_TOTAL_BOXES - 1) % G3_TOTAL_BOXES; read_box_into(g_save, slot, box);
               boxoam_load_box(g_boxmons); cur = row * 6 + 5; frame = 0; tick = 0; rdr_chrome = true; }
      } else if (mv & KEY_RIGHT) {
        if (col < 5) cur++;
        else { box = (box + 1) % G3_TOTAL_BOXES; read_box_into(g_save, slot, box);
               boxoam_load_box(g_boxmons); cur = row * 6; frame = 0; tick = 0; rdr_chrome = true; }
      } else if (mv & KEY_UP)   { cur = (row > 0) ? cur - 6 : cur + 24; }
      else if (mv & KEY_DOWN)   { cur = (row < 4) ? cur + 6 : cur - 24; }
      rdr_panel = true;
    }
  }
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
  bool dirty = true;
  while (1) {
    int cell = grow * 3 + (gcol % 3);
    if (dirty) {
      ui_clear();
      char hdr[36]; siprintf(hdr, "REGISTER  save %d/%d", which, total);
      ui_text(2, 0, UI_TITLE, hdr);
      ui_text(150, 0, UI_DIM, "up to 6");
      render_team_side(0, 60, owner, cell);
      ui_text(2, FOOT_Y, warn ? UI_WARN : UI_DIM, warn ? warn : "A pick L/R PC SEL stat START");
      dirty = false;
    }
    vsync();
    u16 mv  = key_repeat(KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT);
    u16 hit = key_hit(KEY_A | KEY_B | KEY_START | KEY_SELECT | KEY_L | KEY_R);
    if (!mv && !hit) continue;
    dirty = true; warn = NULL;

    if (hit & KEY_START) {
      if (g_nchosen[0] == 0) { warn = "Pick >=1 mon!"; continue; }
      build_choice(0, out);
      remember_team_choice(0, e);    /* tp_set_team; caller tp_saves after commit */
      return true;
    }
    if (hit & KEY_B) return false;                 /* cancel the whole mix */
    else if (hit & (KEY_L | KEY_R)) box_pick_modal(0, owner);   /* PokeDNA-look PC box picker */
    else if (hit & KEY_SELECT) {
      if (g_npty[0]) { int cur = cell; team_stats_screen(0, g_pty[0], 6, TP_PARTY, 0, owner, &cur); gcol = cur % 3; grow = cur / 3; }
    }
    else if (hit & KEY_A) {
      if (cell < g_npty[0] && !chosen_toggle(0, TP_PARTY, 0, (uint8_t)cell, &g_pty[0][cell])) warn = "Team is full (6)!";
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

/* Trade animation: the two mons slide in, flash, and swap out. */
static void trade_animation(uint16_t spA, uint16_t spB) {
  if (!config_get_anim_enabled()) { play_jingle(SFX_TRADE, 30); return; }  /* sound only */
  const u16* iA = mon_icon_for(spA);
  const u16* iB = mon_icon_for(spB);
  sfx_play(SFX_TRADE);
  for (int t = 0; t <= 30; t += anim_fast()) {              /* slide toward centre */
    ui_clear();
    ui_text(84, 8, UI_TITLE, "TRADING...");
    if (iA) ui_icon32(-32 + (132 * t) / 30, 64, iA);
    if (iB) ui_icon32(240 - (132 * t) / 30, 64, iB);
    ui_text(2, FOOT_Y, UI_DIM, "hold R = fast");
    anim_frame();
  }
  for (int t = 0; t < 6; t += anim_fast()) {                /* flash */
    m3_fill((t & 1) ? UI_TEXT : UI_BG);
    anim_frame();
  }
  for (int t = 0; t <= 30; t += anim_fast()) {              /* swap outward */
    ui_clear();
    ui_text(84, 8, UI_TITLE, "TRADING...");
    if (iA) ui_icon32(100 + (140 * t) / 30, 64, iA);
    if (iB) ui_icon32(108 - (140 * t) / 30, 64, iB);
    anim_frame();
  }
  sfx_silence();
}

/* Post-write celebration showing what each side received. */
static void trade_success_anim(uint16_t spA_recv, uint16_t spB_recv) {
  if (!config_get_anim_enabled()) { play_jingle(SFX_SUCCESS, 45); return; }
  const u16* iA = mon_icon_for(spA_recv);
  const u16* iB = mon_icon_for(spB_recv);
  sfx_play(SFX_SUCCESS);
  for (int t = 0; t < 55; t += anim_fast()) {
    ui_clear();
    ui_text(66, 24, UI_OK, "TRADE COMPLETE!");
    if (iA) ui_icon32(66, 78, iA);
    if (iB) ui_icon32(138, 78, iB);
    if (t & 8) { m3_frame(62, 74, 102, 114, UI_TITLE); m3_frame(134, 74, 174, 114, UI_TITLE); }
    anim_frame();
  }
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
    play_jingle(SFX_SUCCESS, 45);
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

static void render_trade_list(const char* title, int sel, int top) {
  ui_clear();
  char line[48], nbuf[40], hdr[40];
  siprintf(line, "%s  %s", title, g_cwd);
  ui_truncate(hdr, line, 29);
  ui_text(2, HDR_Y, UI_TITLE, hdr);
  ui_panel(0, 12, 240, 134, UI_PANEL, UI_BORDER);
  int rows = br_rows();
  for (int r = 0; r < TRADE_LIST_ROWS; r++) {
    int row = top + r;
    if (row >= rows) break;
    int y = 15 + r * 9;
    BrEntry* e = br_entry(row);
    u16 ink;
    if (!e) { siprintf(line, "[..] up"); ink = UI_WARN; }
    else if (e->is_dir) { ui_truncate(nbuf, e->name, 24); siprintf(line, "%-24s  DIR", nbuf); ink = UI_DIRCLR; }
    else { ui_truncate(nbuf, e->name, 15); siprintf(line, "%-15s %-7s %s", nbuf, e->trainer, trade_tag(e)); ink = UI_SAVECLR; }
    ui_text_sel(3, y, 234, row == sel, ink, line);
  }
  if (rows == 0) ui_text(40, 60, UI_DIM, "No Gen-3 saves here");
  BrEntry* curT = br_entry(sel);     /* full filename of the highlighted save */
  if (curT && !curT->is_dir) { char fn[32]; ui_truncate(fn, curT->name, 29); ui_text(4, 135, UI_OK, fn); }
  ui_text(2, FOOT_Y, UI_DIM, "A pick/open B up L/R end");
}

/* Pick one save (any Gen-3 game incl. FRLG). `exclude` (or NULL) is rejected so
 * SAVE 2 can't equal SAVE 1. Returns false if the user cancels. */
static bool trade_browse_pick(const char* title, const char* exclude, char* out_path, BrEntry* out) {
  if (browse_scan() < 0) halt_msg("Cannot read SD");
  int sel = 0, top = 0;
  bool dirty = true;
  while (1) {
    int rows = br_rows();
    if (rows == 0) sel = 0; else if (sel >= rows) sel = rows - 1;
    if (sel < 0) sel = 0;
    if (sel < top) top = sel;
    if (sel >= top + TRADE_LIST_ROWS) top = sel - TRADE_LIST_ROWS + 1;
    if (top < 0) top = 0;
    if (dirty) { render_trade_list(title, sel, top); dirty = false; }
    vsync();
    u16 mv  = key_repeat(KEY_UP | KEY_DOWN);
    u16 hit = key_hit(KEY_LEFT | KEY_RIGHT | KEY_L | KEY_R | KEY_A | KEY_B);
    if (!mv && !hit) continue;
    dirty = true;
    if (mv & KEY_DOWN)       { if (rows) sel = (sel + 1) % rows; }
    else if (mv & KEY_UP)    { if (rows) sel = (sel == 0) ? rows - 1 : sel - 1; }
    else if (hit & KEY_RIGHT){ sel += 7; if (sel >= rows) sel = rows - 1; }
    else if (hit & KEY_LEFT) { sel -= 7; if (sel < 0) sel = 0; }
    else if (hit & KEY_L)    { sel = 0; }
    else if (hit & KEY_R)    { sel = rows ? rows - 1 : 0; }
    else if (hit & KEY_B)    { if (!at_root()) { path_up(); browse_scan(); sel = 0; top = 0; persist_cwd(); } else return false; }
    else if (hit & KEY_A) {
      BrEntry* e = br_entry(sel);
      if (!e) { if (!at_root()) { path_up(); browse_scan(); sel = 0; top = 0; persist_cwd(); } }
      else if (e->is_dir) {
        char np[PATH_MAX];
        if (path_join(g_cwd, e->name, np)) { strcpy(g_cwd, np); browse_scan(); sel = 0; top = 0; persist_cwd(); }
      } else {
        if (path_join(g_cwd, e->name, out_path)) {
          if (exclude && strcmp(out_path, exclude) == 0) {
            show_msg("Already SAVE 1", "Pick a different save.");
            ui_text(6, 100, UI_DIM, "B = back"); wait_keys(KEY_B);
            continue;                       /* re-render, stay in the picker */
          }
          *out = *e; return true;
        }
      }
    }
  }
}

/* Pick one Pokemon to trade -- from the live party OR any of the 14 PC boxes.
 * Shoulder L/R flips between the party row and the PC-box grid (D-pad <> changes
 * box at the grid edges). Eggs/empties aren't selectable. Fills `out_loc`. */
static bool trade_pick_mon(const char* path, const BrEntry* e, TradeLoc* out_loc) {
  u32 sz = load_path(path);
  Gen3SaveInfo info;
  if (!sz || !gen3_parse(g_save, sz, &info) || !info.sb1_ok) {
    show_msg("Cannot read save", base_name(path)); ui_text(6, 100, UI_DIM, "B = back"); wait_keys(KEY_B);
    return false;
  }
  int slot = info.slot;
  gen3_read_saveblock1(g_save, slot, g_sb1);
  TradeGame g = trade_detect_game(g_save, slot, g_sb1);
  TradeLayout L;
  if (!trade_layout(g, &L)) {
    show_msg("Unknown game", base_name(path)); ui_text(6, 100, UI_DIM, "B = back"); wait_keys(KEY_B);
    return false;
  }
  bool occ[6]; int first = -1;
  for (int i = 0; i < 6; i++) {
    occ[i] = pk_decode_mon(g_sb1 + L.party_off + i * 100, true, &g_party[i]) &&
             g_party[i].species && !g_party[i].isEgg && !g_party[i].isBadEgg;
    if (occ[i] && first < 0) first = i;
  }
  char owner[20]; siprintf(owner, "%s %s", e->trainer, trade_tag(e));

  /* No party mon -> straight to the PC-box picker (B there cancels the trade). */
  if (first < 0) return box_trade_modal(slot, owner, out_loc) == 1;

  int cur = first;                              /* party cursor */
  bool dirty = true;
  while (1) {
    if (dirty) {
      ui_clear();
      ui_text(2, 0, UI_TITLE, "PICK A POKEMON");
      { char ob[16]; ui_truncate(ob, owner, 14); ui_text(140, 0, UI_DIM, ob); }
      for (int i = 0; i < 6; i++) {
        int x = 8 + i * 38, y = 40;
        if (i == cur) m3_frame(x - 2, y - 2, x + 34, y + 44, UI_TITLE);
        if (!occ[i]) continue;
        draw_mon32(x, y, g_party[i].species, false);
        char lab[8]; siprintf(lab, "Lv%d", g_party[i].level);
        ui_text(x, y + 34, UI_TEXT, lab);
      }
      const PkMon* f = occ[cur] ? &g_party[cur] : NULL;
      if (f) {
        char l[40];
        ui_text(8, 100, UI_TITLE, gen3_species_name(f->species));
        siprintf(l, "Lv%d  %s", f->level, pk_nature_name(f->nature));
        ui_text(8, 112, UI_DIM, l);
      }
      ui_text(2, FOOT_Y, UI_DIM, "A pick  L/R PC box  SEL stats  B");
      dirty = false;
    }
    vsync();
    u16 mv  = key_repeat(KEY_LEFT | KEY_RIGHT | KEY_UP | KEY_DOWN);
    u16 hit = key_hit(KEY_A | KEY_B | KEY_SELECT | KEY_L | KEY_R);
    if (!mv && !hit) continue;
    dirty = true;

    if (hit & KEY_B) return false;
    else if (hit & (KEY_L | KEY_R)) { if (box_trade_modal(slot, owner, out_loc) == 1) return true; }
    else if (hit & KEY_A) {
      if (occ[cur]) { out_loc->kind = TLOC_PARTY; out_loc->pslot = (uint8_t)cur;
                      out_loc->box = 0; out_loc->bslot = 0; return true; }
      else if (box_trade_modal(slot, owner, out_loc) == 1) return true;
    }
    else if (hit & KEY_SELECT) { if (occ[cur]) { render_mon_stats(&g_party[cur], owner, true); wait_keys(KEY_B | KEY_SELECT); } }
    else if (mv & (KEY_LEFT | KEY_UP))    { for (int i = cur - 1; i >= 0; i--) if (occ[i]) { cur = i; break; } }
    else if (mv & (KEY_RIGHT | KEY_DOWN)) { for (int i = cur + 1; i < 6; i++)  if (occ[i]) { cur = i; break; } }
  }
}

static bool trade_confirm(const BrEntry* a, const BrEntry* b, const TradeResult* tr) {
  ui_clear();
  char line[48];
  ui_text(6, 4, UI_TITLE, "CONFIRM TRADE");
  siprintf(line, "%s gives %s", a->trainer, gen3_species_name(tr->givenA)); ui_text(6, 24, UI_TEXT, line);
  siprintf(line, "%s gives %s", b->trainer, gen3_species_name(tr->givenB)); ui_text(6, 36, UI_TEXT, line);
  siprintf(line, "%s gets %s%s", a->trainer, gen3_species_name(tr->a_recv_final), tr->a_evolved ? " (EVOLVES!)" : "");
  ui_text(6, 56, UI_OK, line);
  siprintf(line, "%s gets %s%s", b->trainer, gen3_species_name(tr->b_recv_final), tr->b_evolved ? " (EVOLVES!)" : "");
  ui_text(6, 68, UI_OK, line);
  ui_text(6, 90,  UI_DIM,  "Genuine: friendship reset,");
  ui_text(6, 102, UI_DIM,  "Pokedex + trade counter set.");
  ui_text(6, 122, UI_WARN, "Writes BOTH saves (backups).");
  ui_text(6, 140, UI_TEXT, "A = trade   B = cancel");
  u16 c = wait_keys(KEY_A | KEY_B);
  return (c & KEY_A) != 0;
}

static void run_trade_flow(void) {
  if (active_flashcart != EZ_FLASH_OMEGA) {
    show_msg("Trade is Omega-only", "EverDrive runs read-only.");
    ui_text(6, 100, UI_DIM, "B = back"); wait_keys(KEY_B);
    return;
  }
  char pathA[PATH_MAX], pathB[PATH_MAX];
  static BrEntry eA, eB;
  TradeLoc locA = {0,0,0,0}, locB = {0,0,0,0};
  g_trade_mode = 1;
  bool ok = trade_browse_pick("TRADE: pick SAVE 1", NULL, pathA, &eA) &&
            trade_pick_mon(pathA, &eA, &locA) &&
            trade_browse_pick("TRADE: pick SAVE 2", pathA, pathB, &eB) &&
            trade_pick_mon(pathB, &eB, &locB);
  g_trade_mode = 0;
  if (!ok) return;
  if (strcmp(pathA, pathB) == 0) {
    show_msg("Pick two DIFFERENT saves", NULL); ui_text(6, 100, UI_DIM, "B = back"); wait_keys(KEY_B);
    return;
  }

  {
    char la[16], lb[16];
    if (locA.kind == TLOC_BOX) siprintf(la, "box%d slot%d", locA.box + 1, locA.bslot + 1);
    else                       siprintf(la, "party#%d", locA.pslot + 1);
    if (locB.kind == TLOC_BOX) siprintf(lb, "box%d slot%d", locB.box + 1, locB.bslot + 1);
    else                       siprintf(lb, "party#%d", locB.pslot + 1);
    log_line("=== TRADE ===");
    log_save_identity("TRADE SAVE1", pathA, trade_tag(&eA), &eA);
    log_save_identity("TRADE SAVE2", pathB, trade_tag(&eB), &eB);
    log_line("TRADE: SAVE1 gives from %s; SAVE2 gives from %s", la, lb);
    log_flush_to_sd(LOG_PATH);
  }

  bool bak = config_get_make_backups();
  show_msg("Checking trade...", "(nothing written)");
  log_line("=== TRADE dry-run: %s <-> %s ===", pathA, pathB);
  TradeResult tr;
  SfStatus st = sf_trade(pathA, &locA, pathB, &locB, false, bak, g_save, &tr);
  log_flush_to_sd(LOG_PATH);
  if (st != SF_OK) { result_screen("TRADE CHECK FAILED", UI_WARN, sf_status_str(st), "Nothing written."); return; }

  if (!trade_confirm(&eA, &eB, &tr)) { play_jingle(SFX_CANCEL, 18); return; }

  trade_animation(tr.givenA, tr.givenB);       /* before the write (ROM mapped) */
  show_msg("Trading (writing both)...", NULL);
  log_line("=== TRADE commit (backup=%d) ===", (int)bak);
  st = sf_trade(pathA, &locA, pathB, &locB, true, bak, g_save, &tr);   /* silent write */
  log_line("trade commit: %s", st == SF_OK ? "OK" : sf_status_str(st));
  log_flush_to_sd(LOG_PATH);
  if (st == SF_OK) {
    trade_success_anim(tr.a_recv_final, tr.b_recv_final);   /* after the write */
    result_screen("TRADE COMPLETE", UI_OK, bak ? "Both saves updated & backed up." : "Both saves updated (no .bak).",
                  "Genuine: friendship/dex/evo.");
  } else {
    result_screen("TRADE FAILED", UI_WARN, sf_status_str(st), bak ? "Backups kept." : "No backup made.");
  }
}

/* ===================== main ============================================= */

/* Settings: toggle animations / sound / quick-mix; persisted to /pokelinksim/settings.ini. */
static void app_settings(void) {
  int sel = 0;
  bool dirty = true;
  while (1) {
    if (dirty) {
      ui_clear();
      ui_text(36, 12, UI_TITLE, "SETTINGS");
      char l[40];
      siprintf(l, "Animations  : %s", config_get_anim_enabled() ? "ON" : "OFF");
      ui_text_sel(20, 40, 200, sel == 0, UI_TEXT, l);
      siprintf(l, "Sound       : %s", config_get_sfx_enabled() ? "ON" : "OFF");
      ui_text_sel(20, 54, 200, sel == 1, UI_TEXT, l);
      siprintf(l, "Quick mix   : %s", config_get_quick_mode() ? "ON" : "OFF");
      ui_text_sel(20, 68, 200, sel == 2, UI_TEXT, l);
      siprintf(l, "Make backups: %s", config_get_make_backups() ? "ON" : "OFF");
      ui_text_sel(20, 82, 200, sel == 3, config_get_make_backups() ? UI_TEXT : UI_WARN, l);
      siprintf(l, "Show .bak   : %s", config_get_show_bak() ? "ON" : "OFF");
      ui_text_sel(20, 96, 200, sel == 4, UI_TEXT, l);
      ui_text(20, 120, UI_DIM, "A toggle   B save+back");
      ui_text(20, 132, UI_DIM, sel == 3 && config_get_make_backups()
                                 ? "(OFF = no .bak undo; faster)"
                                 : "(hold R speeds animations)");
      dirty = false;
    }
    vsync(); sfx_tick();
    u16 mv  = key_repeat(KEY_UP | KEY_DOWN);
    u16 hit = key_hit(KEY_A | KEY_B);
    if (!mv && !hit) continue;
    dirty = true;
    if (hit & KEY_B) { config_save(CONFIG_PATH); return; }
    else if (hit & KEY_A) {
      if (sel == 0)      config_set_anim_enabled(!config_get_anim_enabled());
      else if (sel == 1) { config_set_sfx_enabled(!config_get_sfx_enabled());
                           if (config_get_sfx_enabled()) sfx_play(SFX_BLIP);
                           else sfx_silence(); }            /* kill any sounding note now */
      else if (sel == 2) { if (config_get_quick_mode()) config_set_quick_mode(false);   /* off freely */
                           else if (quick_enable_confirm()) config_set_quick_mode(true); /* on: confirm */ }
      else if (sel == 3) { if (config_get_make_backups()) { if (backup_off_confirm()) config_set_make_backups(false); }
                           else config_set_make_backups(true); }   /* on freely */
      else if (sel == 4) config_set_show_bak(!config_get_show_bak());
    }
    else if (mv & KEY_UP)   { sel = (sel + 4) % 5; }
    else if (mv & KEY_DOWN) { sel = (sel + 1) % 5; }
  }
}

/* Top menu: a D-pad list confirmed with A (matches every other screen), with a
 * one-line subtitle per item so Mix vs the destructive Trade is never ambiguous. */
static int app_menu(void) {
  static const char* items[4] = { "Record Mix", "Trade Pokemon", "Settings",
                                  "Exit to flashcart" };
  static const char* subs[4]  = { "share secret-base teams",
                                  "swap a party mon (perm.)",
                                  "anim / sound / quick mix",
                                  "reboot to EZ-Flash menu" };
  int sel = 0; bool dirty = true;
  while (1) {
    if (dirty) {
      ui_clear();
      ui_text(36, 10, UI_TITLE, "PokeLinkSim");
      for (int i = 0; i < 4; i++) {
        ui_text_sel(20, 34 + i * 24, 200, sel == i, UI_TEXT, items[i]);
        ui_text(30, 34 + i * 24 + 10, UI_DIM, subs[i]);
      }
      ui_text(20, 134, UI_DIM,
              active_flashcart == EZ_FLASH_OMEGA ? "Omega: read + write"
                                                 : "EverDrive: read-only (no write)");
      ui_text(20, 148, UI_DIM, "D-pad move   A select");
      dirty = false;
    }
    vsync(); sfx_tick();
    u16 mv  = key_repeat(KEY_UP | KEY_DOWN);
    u16 hit = key_hit(KEY_A);
    if (!mv && !hit) continue;
    dirty = true;
    if (hit & KEY_A) {
      if (sel == 2) { app_settings(); continue; }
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
    else if (mv & KEY_UP)   sel = (sel + 3) % 4;
    else if (mv & KEY_DOWN) sel = (sel + 1) % 4;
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

int main(void) {
  init_system();
  g_cwd[0] = '/'; g_cwd[1] = 0;
  log_init();
  log_line("=== GBA Record Mixer (graphical build) ===");
  log_line("mGBA debug log: %s", log_under_mgba() ? "active" : "absent");

  show_msg("Detecting flashcart...", NULL);
  if (!flashcartio_activate()) halt_msg("No flashcart detected!");
  log_line("flashcart: %s", flashcart_name());

  FATFS fs;
  FRESULT fr = f_mount(&fs, "", 1);
  if (fr != FR_OK) { log_line("f_mount failed (fr=%d)", fr); halt_msg("SD mount failed!"); }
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
  char last_dir[PATH_MAX];
  if (config_get_last_dir(last_dir, sizeof(last_dir)) &&
      last_dir[0] == '/' && dir_exists(last_dir)) {
    strcpy(g_cwd, last_dir);
    log_line("restored last dir: %s", g_cwd);
  }

  int wr = log_flush_to_sd(LOG_PATH);
  log_line("log flush -> %s", wr == 0 ? "OK" : "FAILED");

  while (1) {
    if (app_menu() == 0) run_mix_flow();
    else                 run_trade_flow();
  }
  return 0;
}
