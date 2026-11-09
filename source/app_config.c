/*
 * Minimal INI config for the record-mixer. Values: last_dir, the folder the
 * browser was last in, so the next launch reopens it (the saves usually live in
 * the same place); and quick_mode, the one-confirm no-backup mix toggle. Stored
 * at the SD root, next to /pokelinksim_teams.json.
 *
 * GBA-only (uses FatFs). Not part of the host-tested pure-C core. Large buffers
 * go in EWRAM via .sbss (the section the GBA linker maps into EWRAM — same trick
 * team_prefs.c uses) so they never sit on the scarce IWRAM stack.
 */
#include <stdio.h>   /* siprintf */
#include <string.h>

#include "ff.h"
#include "app_config.h"

#define CFG_EWRAM  __attribute__((section(".sbss")))
#define CFG_DIR_MAX 256

static char CFG_EWRAM s_last_dir[CFG_DIR_MAX];
static int            s_quick_mode = 0;
static int            s_anim = 1;   /* trade/mix animations on by default */
static int            s_sfx  = 1;   /* sound effects on by default        */
static int            s_backup   = 1;   /* make a .bak before each write (safe default) */
static int            s_show_bak = 0;   /* hide .bak files in the browser by default     */
static int            s_theme    = 0;   /* palette index      (0 = Sapphire, default)    */
static int            s_style    = 0;   /* chrome style index (0 = Pocket OS, default)   */
static int            s_menu     = 0;   /* main-menu layout   (0 = List, default)        */
static char CFG_EWRAM s_art_rom[CFG_DIR_MAX];  /* path of the registered art ROM, "" = none */
static int            s_turbo_bak = 1;  /* 1-Tap launcher rolling backup (safe default)  */

static void store_dir(const char* dir) {
  int i = 0;
  if (dir) for (; dir[i] && i < CFG_DIR_MAX - 1; i++) s_last_dir[i] = dir[i];
  s_last_dir[i] = 0;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static int cfg_atoi(const char* v) {      /* tiny unsigned parse (values are 0..N) */
  int n = 0;
  while (*v >= '0' && *v <= '9') { n = n * 10 + (*v - '0'); v++; }
  return n;
}

void config_set_last_dir(const char* dir) { store_dir(dir); }

static void store_art(const char* p) {
  int i = 0;
  if (p) for (; p[i] && i < CFG_DIR_MAX - 1; i++) s_art_rom[i] = p[i];
  s_art_rom[i] = 0;
}
void config_set_art_rom(const char* path) { store_art(path); }
bool config_get_art_rom(char* out, int cap) {
  int i = 0;
  if (!out || cap < 1) return false;
  for (; s_art_rom[i] && i < cap - 1; i++) out[i] = s_art_rom[i];
  out[i] = 0;
  return out[0] != 0;
}

bool config_get_quick_mode(void)      { return s_quick_mode != 0; }
void config_set_quick_mode(bool on)   { s_quick_mode = on ? 1 : 0; }
bool config_get_anim_enabled(void)    { return s_anim != 0; }
void config_set_anim_enabled(bool on) { s_anim = on ? 1 : 0; }
bool config_get_sfx_enabled(void)     { return s_sfx != 0; }
void config_set_sfx_enabled(bool on)  { s_sfx = on ? 1 : 0; }
bool config_get_make_backups(void)    { return s_backup != 0; }
void config_set_make_backups(bool on) { s_backup = on ? 1 : 0; }
bool config_get_show_bak(void)        { return s_show_bak != 0; }
void config_set_show_bak(bool on)     { s_show_bak = on ? 1 : 0; }
int  config_get_theme(void)           { return s_theme; }
void config_set_theme(int idx)        { s_theme = clampi(idx, 0, 6); }   /* PAL_COUNT-1 */
int  config_get_style(void)           { return s_style; }
void config_set_style(int idx)        { s_style = clampi(idx, 0, 3); }   /* ST_COUNT-1  */
int  config_get_menu_layout(void)     { return s_menu; }
void config_set_menu_layout(int idx)  { s_menu = clampi(idx, 0, 2); }    /* ML_COUNT-1  */
bool config_get_turbo_backup(void)    { return s_turbo_bak != 0; }
void config_set_turbo_backup(bool on) { s_turbo_bak = on ? 1 : 0; }

bool config_get_last_dir(char* out, int cap) {
  if (!out || cap <= 0) return false;
  out[0] = 0;
  if (s_last_dir[0] == 0) return false;
  int i = 0;
  for (; s_last_dir[i] && i < cap - 1; i++) out[i] = s_last_dir[i];
  out[i] = 0;
  return out[0] != 0;
}

void config_load(const char* ini_path) {
  s_last_dir[0] = 0;
  s_art_rom[0]  = 0;
  s_quick_mode  = 0;
  s_anim = 1;             /* defaults if the file lacks the key */
  s_sfx  = 1;
  s_backup   = 1;
  s_show_bak = 0;
  s_theme = 0; s_style = 0; s_menu = 0;
  s_turbo_bak = 1;
  FIL f;
  if (f_open(&f, ini_path, FA_READ) != FR_OK) return;     /* no file yet: defaults */
  static char CFG_EWRAM buf[768];
  UINT br = 0;
  FRESULT fr = f_read(&f, buf, sizeof(buf) - 1, &br);
  f_close(&f);
  if (fr != FR_OK || br == 0) return;
  buf[br] = 0;

  /* Walk lines; set whichever known key matches. Section/comment/blank lines are
   * skipped. Tolerant: anything unrecognized is ignored (a corrupt file degrades
   * to defaults). */
  static const char K_DIR[]   = "last_dir=";
  static const char K_QUICK[] = "quick_mode=";
  static const char K_ANIM[]  = "anim=";
  static const char K_SFX[]   = "sfx=";
  static const char K_BAK[]   = "backup=";
  static const char K_SHOWB[] = "show_bak=";
  static const char K_THEME[] = "theme=";
  static const char K_STYLE[] = "style=";
  static const char K_MENU[]  = "menu_layout=";
  static const char K_TBAK[]  = "turbo_backup=";
  static const char K_ART[]   = "art_rom=";
  char* p = buf;
  while (*p) {
    char* line = p;
    while (*p && *p != '\n' && *p != '\r') p++;
    if (*p) { *p = 0; p++; }
    while (*p == '\n' || *p == '\r') p++;            /* swallow CR/LF runs */

    char* s = line;
    while (*s == ' ' || *s == '\t') s++;             /* trim leading ws */
    if (*s == 0 || *s == '#' || *s == ';' || *s == '[') continue;

    if (strncmp(s, K_DIR, sizeof(K_DIR) - 1) == 0) {
      char* v = s + (sizeof(K_DIR) - 1);
      while (*v == ' ' || *v == '\t') v++;
      int n = (int)strlen(v);
      while (n > 0 && (v[n - 1] == ' ' || v[n - 1] == '\t')) v[--n] = 0;
      store_dir(v);
    } else if (strncmp(s, K_QUICK, sizeof(K_QUICK) - 1) == 0) {
      char* v = s + (sizeof(K_QUICK) - 1);
      while (*v == ' ' || *v == '\t') v++;
      s_quick_mode = (*v == '1') ? 1 : 0;
    } else if (strncmp(s, K_ANIM, sizeof(K_ANIM) - 1) == 0) {
      char* v = s + (sizeof(K_ANIM) - 1);
      while (*v == ' ' || *v == '\t') v++;
      s_anim = (*v == '0') ? 0 : 1;
    } else if (strncmp(s, K_SFX, sizeof(K_SFX) - 1) == 0) {
      char* v = s + (sizeof(K_SFX) - 1);
      while (*v == ' ' || *v == '\t') v++;
      s_sfx = (*v == '0') ? 0 : 1;
    } else if (strncmp(s, K_BAK, sizeof(K_BAK) - 1) == 0) {
      char* v = s + (sizeof(K_BAK) - 1);
      while (*v == ' ' || *v == '\t') v++;
      s_backup = (*v == '0') ? 0 : 1;
    } else if (strncmp(s, K_SHOWB, sizeof(K_SHOWB) - 1) == 0) {
      char* v = s + (sizeof(K_SHOWB) - 1);
      while (*v == ' ' || *v == '\t') v++;
      s_show_bak = (*v == '1') ? 1 : 0;
    } else if (strncmp(s, K_THEME, sizeof(K_THEME) - 1) == 0) {
      char* v = s + (sizeof(K_THEME) - 1);
      while (*v == ' ' || *v == '\t') v++;
      config_set_theme(cfg_atoi(v));
    } else if (strncmp(s, K_STYLE, sizeof(K_STYLE) - 1) == 0) {
      char* v = s + (sizeof(K_STYLE) - 1);
      while (*v == ' ' || *v == '\t') v++;
      config_set_style(cfg_atoi(v));
    } else if (strncmp(s, K_MENU, sizeof(K_MENU) - 1) == 0) {
      char* v = s + (sizeof(K_MENU) - 1);
      while (*v == ' ' || *v == '\t') v++;
      config_set_menu_layout(cfg_atoi(v));
    } else if (strncmp(s, K_ART, sizeof(K_ART) - 1) == 0) {
      char* v = s + (sizeof(K_ART) - 1);
      while (*v == ' ' || *v == '\t') v++;
      int n = (int)strlen(v);
      while (n > 0 && (v[n - 1] == ' ' || v[n - 1] == '\t')) v[--n] = 0;
      store_art(v);
    } else if (strncmp(s, K_TBAK, sizeof(K_TBAK) - 1) == 0) {
      char* v = s + (sizeof(K_TBAK) - 1);
      while (*v == ' ' || *v == '\t') v++;
      s_turbo_bak = (*v == '0') ? 0 : 1;
    }
  }
}

bool config_save(const char* ini_path) {
  static char CFG_EWRAM out[CFG_DIR_MAX + CFG_DIR_MAX + 160];
  int n = sniprintf(out, sizeof(out),
                   "[pokelinksim]\nlast_dir=%s\nquick_mode=%d\nanim=%d\nsfx=%d\nbackup=%d\n"
                   "show_bak=%d\ntheme=%d\nstyle=%d\nmenu_layout=%d\nturbo_backup=%d\nart_rom=%s\n",
                   s_last_dir, s_quick_mode, s_anim, s_sfx, s_backup,
                   s_show_bak, s_theme, s_style, s_menu, s_turbo_bak, s_art_rom);
  if (n <= 0 || n >= (int)sizeof(out)) return false;   /* never write a truncated INI */
  FIL f;
  if (f_open(&f, ini_path, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) return false;
  UINT bw = 0;
  FRESULT fr = f_write(&f, out, (UINT)n, &bw);
  f_close(&f);
  return fr == FR_OK && bw == (UINT)n;
}
