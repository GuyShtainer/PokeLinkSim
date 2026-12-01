/* NEW (pls-903, F3b). Every literal of the on-cart fuse screens, plus the pure formatters.
 * Pure C (<stdint.h>, <stdbool.h>, <stddef.h>, <string.h>, <stdio.h>): no tonc, no FatFs, so
 * tests/host_fuse_text_test.c checks every limit with strlen (sys8 font, 8 px per char: body
 * lines <= 29 chars, hint pair left + 1 + right <= 28, Settings value <= 21).
 * Spec: docs/plans/fuse-users-rom.md section 2. No wording about legality or backups (9b). */
#ifndef FUSE_TEXT_H
#define FUSE_TEXT_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define FT_LINE_MAX   40          /* every builder's output buffer */
#define FT_BODY_MAX   29
#define FT_HINT_MAX   28
#define FT_VALUE_MAX  21
#define FT_OUT_NAME   "PokeLinkSim.gba"
#define FT_RUN_LIMIT  60u

/* "16.2 MiB" (one decimal, rounded half up). out >= 12. */
void fmt_mib(uint32_t bytes, char out[12]);
/* The same from a KiB count (free space; avoids a 64-bit multiply). */
void fmt_mib_kib(uint32_t kib, char out[12]);
/* Middle ellipsis: if strlen(in) <= max copy it, else head + "..." + tail, total max chars.
 * out >= max + 1; max >= 4. */
void path_fit(const char* in, char* out, int max);
/* "0:42" / "12:05". out >= 8. */
void fmt_clock(uint32_t secs, char out[8]);

/* ---- Settings Fuse row ---- */
typedef enum { FT_ROW_FUSED, FT_ROW_OMEGA, FT_ROW_NEEDS_ART, FT_ROW_UNSTAMPED, FT_ROW_CLEAN,
               FT_ROW_READY, FT_ROW_N } FtRow;
typedef struct { const char* value; const char* left; const char* right; } FtRowText;
extern const FtRowText ft_row[FT_ROW_N];     /* READY's value is NULL: the Art ROM's game name */

/* ---- info boxes (show_msg_lines: title y 70, lines y 84 + 12 i, n <= 5) ---- */
typedef enum { FT_BOX_ALREADY, FT_BOX_OMEGA, FT_BOX_CLEAN, FT_BOX_WHICH, FT_BOX_NOT_APP,
               FT_BOX_RENAME, FT_BOX_CANT, FT_BOX_STOP, FT_BOX_NOT_EXACT, FT_BOX_N } FtBoxId;
typedef struct { const char* title; const char* lines[5]; uint8_t n; } FtBox;
extern const FtBox ft_box[FT_BOX_N];

/* ---- result-screen bodies (drawn as body lines under the app bar; title is NULL) ---- */
typedef enum { FT_BODY_SHARED, FT_BODY_UNVERIFIED, FT_BODY_NOTHING, FT_BODY_N } FtBodyId;
extern const FtBox ft_body[FT_BODY_N];

/* ---- fixed strings ---- */
extern const char ft_title_fuse[];           /* "Fuse ROM" */
extern const char ft_pick_title[];           /* "Started file": the fuse picker header */
extern const char ft_checking_card[];        /* "Checking card..." */
extern const char ft_checking_game[];        /* "Checking game file...": the whole-file CRC pre-pass */
extern const char ft_hint_fuse_l[], ft_hint_back_r[], ft_hint_delete_l[], ft_hint_stop_l[],
                  ft_hint_goon_r[], ft_hint_stop_r[], ft_hint_exit_l[], ft_hint_info_l[], ft_hint_ok_l[];
extern const char ft_foot_pick[];            /* "A pick  B up/back" */
extern const char ft_replaces_1[], ft_replaces_2[], ft_keep_1[], ft_keep_2[], ft_keep_3[];
extern const char ft_delete_old_a[];         /* "A = delete the old file" */
extern const char ft_delete_q[];             /* "Delete the old file?" */
extern const char ft_makes[];                /* "Makes PokeLinkSim.gba in" */
extern const char* const ft_phase[4];        /* Preparing Writing Checking Finishing */
extern const char ft_rereading[];            /* "Re-reading 19 spots" */
extern const char ft_ok_1[], ft_ok_2[], ft_ok_3[], ft_ok_keep[], ft_ok_cache[];
extern const char ft_stopped[], ft_cant_fuse[], ft_no_space[], ft_frag_1[];
extern const char ft_uv_old_gone[];          /* Unverified line 1 when an old output existed */
extern const char* const ft_uv_why[5];       /* index UV_* (0 unused); [4] has a %s for the size */

/* ---- line builders: out is FT_LINE_MAX, the result is <= FT_BODY_MAX chars ---- */
void ft_line_game(char* out, const char* game, const char* code, int rev);
void ft_line_from(char* out, const char* path);
void ft_line_folder(char* out, const char* folder);        /* "  " + folder, folder ends in '/' */
void ft_line_size(char* out, uint32_t bytes);
void ft_line_free(char* out, uint32_t kib);
void ft_line_short(char* out, uint32_t bytes);             /* "Short by 4.1 MiB." */
void ft_line_need(char* out, uint32_t bytes);              /* "Needs 16.2 MiB free" */
void ft_line_progress(char* out, uint32_t done, uint32_t total);   /* "7.2 / 16.2 MiB" */
void ft_line_crc(char* out, uint32_t crc);
void ft_line_outpath(char* out, const char* folder);       /* folder + FT_OUT_NAME, fitted to 29 */
void ft_line_write_failed(char* out, uint32_t off);
void ft_line_check_failed(char* out, uint32_t off);
void ft_line_pieces(char* out, uint32_t runs);
void ft_line_already(char* out, const char* game);         /* "This copy has <Game>" */
void ft_line_resample(char* out, uint32_t off);            /* "Re-read failed at 16.2 MiB" */

#endif
