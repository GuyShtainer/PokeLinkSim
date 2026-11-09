#ifndef APP_CONFIG_H
#define APP_CONFIG_H

#include <stdbool.h>

/* Tiny INI-style persistent config for the record-mixer. Today it holds one
 * value — last_dir, the folder the SD browser was last in — so the next launch
 * reopens it (the saves usually live in the same place). Stored on the SD card
 * root next to the team-prefs JSON. GBA-only (uses FatFs); not host-tested. */

void config_load(const char* ini_path);       /* read + parse the INI (defaults if absent) */
bool config_get_last_dir(char* out, int cap);  /* copy stored last dir; false if none      */
void config_set_last_dir(const char* dir);     /* update the in-memory last dir             */
bool config_get_quick_mode(void);              /* quick (one-confirm, no-backup) mix toggle */
void config_set_quick_mode(bool on);           /* update the in-memory quick-mode flag       */
bool config_get_anim_enabled(void);            /* trade/mix animations on?                   */
void config_set_anim_enabled(bool on);
bool config_get_sfx_enabled(void);             /* sound effects on?                          */
void config_set_sfx_enabled(bool on);
bool config_get_make_backups(void);            /* make an immutable .bak before each write?  */
void config_set_make_backups(bool on);
bool config_get_show_bak(void);                /* list/use .bak backup files in the browser? */
void config_set_show_bak(bool on);
int  config_get_theme(void);                   /* palette index 0..PAL_COUNT-1 (see ui.h)    */
void config_set_theme(int idx);
int  config_get_style(void);                   /* chrome style index 0..ST_COUNT-1 (see ui.h)*/
void config_set_style(int idx);
int  config_get_menu_layout(void);             /* main-menu layout 0 list / 1 dpad / 2 quad  */
void config_set_menu_layout(int idx);
bool config_get_turbo_backup(void);            /* 1-Tap launcher: write a rolling .bak first? */
void config_set_turbo_backup(bool on);
bool config_get_art_rom(char* out, int cap);   /* registered art-ROM path; false if none     */
void config_set_art_rom(const char* path);     /* "" clears it                               */
bool config_save(const char* ini_path);        /* write the INI back to the SD card         */

#endif /* APP_CONFIG_H */
