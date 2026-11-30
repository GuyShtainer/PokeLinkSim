/* NEW (pls-903, F3b). See fuse_text.h. */
#include <string.h>
#include <stdio.h>
#include <assert.h>
#include "fuse_text.h"

#define MIB 1048576u

static void put_mib(uint32_t whole, uint32_t tenth, char out[12]) {
  assert(out != NULL && tenth <= 9u);
  if (whole > 9999u) { whole = 9999u; tenth = 9u; }      /* "9999.9 MiB" = 10 chars at most */
  snprintf(out, 12, "%u.%u MiB", (unsigned)whole, (unsigned)tenth);
}

void fmt_mib(uint32_t bytes, char out[12]) {
  uint32_t whole = bytes >> 20, frac = ((bytes & (MIB - 1u)) * 10u + (MIB >> 1)) >> 20;
  assert(out != NULL);
  if (frac >= 10u) { whole++; frac = 0; }
  put_mib(whole, frac, out);
}

void fmt_mib_kib(uint32_t kib, char out[12]) {
  uint32_t whole = kib >> 10, frac = ((kib & 1023u) * 10u + 512u) >> 10;
  assert(out != NULL);
  if (frac >= 10u) { whole++; frac = 0; }
  put_mib(whole, frac, out);
}

void path_fit(const char* in, char* out, int max) {
  int n = (int)strlen(in);
  assert(max >= 4 && out != NULL);
  if (n <= max) { memcpy(out, in, (size_t)n + 1u); return; }
  int head = (max - 3) / 2, tail = max - 3 - head;
  memcpy(out, in, (size_t)head);
  memcpy(out + head, "...", 3);
  memcpy(out + head + 3, in + n - tail, (size_t)tail);
  out[max] = 0;
}

void fmt_clock(uint32_t secs, char out[8]) {
  assert(out != NULL);
  if (secs > 5999u) secs = 5999u;
  snprintf(out, 8, "%u:%02u", (unsigned)(secs / 60u), (unsigned)(secs % 60u));
}

const FtRowText ft_row[FT_ROW_N] = {
  [FT_ROW_FUSED]     = { "Already fused",    "A info",                      "B back" },
  [FT_ROW_OMEGA]     = { "Omega only",       "Omega only (PC: see README)", "" },
  [FT_ROW_NEEDS_ART] = { "Needs Art ROM",    "Choose an Art ROM first",     "" },
  [FT_ROW_UNSTAMPED] = { "Unstamped build",  "Unstamped build",             "" },
  [FT_ROW_CLEAN]     = { "Clean boot needed","Clean boot needed to fuse",   "" },
  [FT_ROW_READY]     = { NULL,               "A fuse",                      "B back" },
};

const FtBox ft_box[FT_BOX_N] = {
  [FT_BOX_ALREADY] = { "Already fused", { "This copy has %s", "built in. To fuse a game,",
        "start PokeLinkSim-artless", "and use Settings > Fuse." }, 4 },
  [FT_BOX_OMEGA]   = { "Omega only", { "Fusing writes 16 MiB to the", "card: Omega DE only.",
        "On a PC, use", "tools/fuse_rom.py (README)." }, 4 },
  [FT_BOX_CLEAN]   = { "Clean boot needed.", { "Start PokeLinkSim from the",
        "Omega menu with no add-ons,", "then fuse." }, 3 },
  [FT_BOX_WHICH]   = { "Which file did you start?", { "Pick PokeLinkSim-artless.gba",
        "(the file you started).", "The fused copy goes in", "the same folder." }, 4 },
  [FT_BOX_NOT_APP] = { "Not this app's file", { "That file is not the one",
        "running now. Pick the file", "you started." }, 3 },
  [FT_BOX_RENAME]  = { "Rename this file first", { "You started PokeLinkSim.gba.",
        "The fused copy takes that", "name. On a PC, rename this", "one PokeLinkSim-artless.gba",
        "and fuse again." }, 5 },
  [FT_BOX_CANT]    = { "Can't replace that file", { "A file named PokeLinkSim.gba",
        "is already in this folder,", "and it is not a fused copy.", "Move or rename it on a PC,",
        "then fuse again." }, 5 },
  [FT_BOX_STOP]    = { "Stop fusing? The unfinished", { "file is deleted." }, 1 },
  [FT_BOX_NOT_EXACT] = { "Not an exact dump", { "Use an unmodified dump of",
        "your own cartridge." }, 2 },
};

const FtBox ft_body[FT_BODY_N] = {
  [FT_BODY_SHARED] = { NULL, { "fuse.tmp shares space with", "the old file. Run chkdsk",
        "on a PC, then fuse again." }, 3 },
  [FT_BODY_UNVERIFIED] = { NULL, { "Couldn't confirm new file.", "Nothing was deleted.",
        "Don't use the new file yet.", "Fuse again later." }, 4 },
  [FT_BODY_NOTHING] = { NULL, { "Nothing else on the card", "was changed." }, 2 },
};

const char ft_uv_old_gone[]      = "Old file may be gone.";   /* 21: same words as FUSE_SWAP_LINE3 */
const char ft_title_fuse[]       = "Fuse ROM";
const char ft_pick_title[]       = "Started file";
const char ft_checking_card[]    = "Checking card...";
const char ft_checking_game[]    = "Checking game file...";
const char ft_hint_fuse_l[]      = "A fuse";
const char ft_hint_back_r[]      = "B back";
const char ft_hint_delete_l[]    = "A delete";
const char ft_hint_stop_l[]      = "A stop";
const char ft_hint_goon_r[]      = "B go on";
const char ft_hint_stop_r[]      = "B stop";
const char ft_hint_exit_l[]      = "A exit to menu";
const char ft_hint_info_l[]      = "A info";
const char ft_hint_ok_l[]        = "A ok";
const char ft_foot_pick[]        = "A pick  B up/back";
const char ft_replaces_1[]       = "Replaces the old file once";
const char ft_replaces_2[]       = "the new one checks out.";
const char ft_keep_1[]           = "Your game is copied into";
const char ft_keep_2[]           = "this file: keep it for";
const char ft_keep_3[]           = "yourself, never share it.";
const char ft_delete_old_a[]     = "A = delete the old file";
const char ft_delete_q[]         = "Delete the old file?";
const char ft_makes[]            = "Makes " FT_OUT_NAME " in";
const char* const ft_phase[4]    = { "Preparing", "Writing", "Checking", "Finishing" };
const char ft_rereading[]        = "Re-reading 19 spots";
const char ft_ok_1[]             = "Fused and checked.";
const char ft_ok_2[]             = "To use it: exit to the";
const char ft_ok_3[]             = "Omega menu and open";
const char ft_ok_keep[]          = "Keep the -artless file too.";
const char ft_ok_cache[]         = "Add-on cache not cleared.";
const char ft_stopped[]          = "Stopped.";
const char ft_cant_fuse[]        = "Couldn't fuse.";
const char ft_no_space[]         = "Not enough free space.";
const char ft_frag_1[]           = "Card too fragmented:";
const char* const ft_uv_why[5]   = { "", "Art ROM unreadable now.", "fuse.tmp still there.",
                                     "New file has wrong size.", "Re-read failed at %s" };

#define OUT() assert(out != NULL)

void ft_line_game(char* out, const char* game, const char* code, int rev) {
  OUT(); assert(game && code);
  snprintf(out, FT_LINE_MAX, "Game  %s (%s rev %d)", game, code, rev > 9 ? 9 : rev);
}
void ft_line_from(char* out, const char* path) {
  char f[24];
  OUT(); assert(path);
  path_fit(path, f, 23);
  snprintf(out, FT_LINE_MAX, "From  %s", f);
}
void ft_line_folder(char* out, const char* folder) {
  char f[28];
  OUT(); assert(folder);
  path_fit(folder, f, 27);
  snprintf(out, FT_LINE_MAX, "  %s", f);
}
void ft_line_size(char* out, uint32_t bytes) {
  char m[12]; OUT();
  fmt_mib(bytes, m); snprintf(out, FT_LINE_MAX, "Size  %s", m);
}
void ft_line_free(char* out, uint32_t kib) {
  char m[12]; OUT();
  fmt_mib_kib(kib, m); snprintf(out, FT_LINE_MAX, "Free  %s", m);
}
void ft_line_short(char* out, uint32_t bytes) {
  char m[12]; OUT();
  fmt_mib(bytes, m); snprintf(out, FT_LINE_MAX, "Short by %s.", m);
}
void ft_line_need(char* out, uint32_t bytes) {
  char m[12]; OUT();
  fmt_mib(bytes, m); snprintf(out, FT_LINE_MAX, "Needs %s free", m);
}
void ft_line_progress(char* out, uint32_t done, uint32_t total) {
  char a[12], b[12]; OUT();
  fmt_mib(done, a); fmt_mib(total, b);
  a[strlen(a) - 4] = 0;                      /* drop " MiB" of the first number */
  snprintf(out, FT_LINE_MAX, "%s / %s", a, b);
}
void ft_line_crc(char* out, uint32_t crc) {
  OUT();
  snprintf(out, FT_LINE_MAX, "CRC32 %08X", (unsigned)crc);
}
void ft_line_outpath(char* out, const char* folder) {
  char full[272];                       /* PATH_MAX (256) + the file name, so a long folder is not cut before path_fit */
  OUT(); assert(folder);
  snprintf(full, sizeof full, "%s%s", folder, FT_OUT_NAME);
  path_fit(full, out, 29);
}
void ft_line_write_failed(char* out, uint32_t off) {
  char m[12]; OUT();
  fmt_mib(off, m); snprintf(out, FT_LINE_MAX, "Write failed at %s.", m);
}
void ft_line_check_failed(char* out, uint32_t off) {
  char m[12]; OUT();
  fmt_mib(off, m); snprintf(out, FT_LINE_MAX, "Check failed at %s.", m);
}
void ft_line_pieces(char* out, uint32_t runs) {
  OUT();
  snprintf(out, FT_LINE_MAX, "%u pieces (limit %u).", (unsigned)runs, (unsigned)FT_RUN_LIMIT);
}
void ft_line_already(char* out, const char* game) {
  OUT(); assert(game);
  snprintf(out, FT_LINE_MAX, ft_box[FT_BOX_ALREADY].lines[0], game);
}
void ft_line_resample(char* out, uint32_t off) {
  char m[12]; OUT();
  fmt_mib(off, m); snprintf(out, FT_LINE_MAX, ft_uv_why[4], m);
}
