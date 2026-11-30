/* Host test for source/fuse_text.c (pls-903): every limit of the fuse screens by strlen.
 *   cc -Wall -Wextra -I source tests/host_fuse_text_test.c source/fuse_text.c */
#include <stdio.h>
#include <string.h>
#include "fuse_text.h"

static int g_n = 0, g_ok = 0;
static void check(int c, const char* what) {
  g_n++;
  if (c) g_ok++; else printf("FAIL: %s\n", what);
}
static void lim(const char* s, size_t max, const char* what) {
  char m[96];
  snprintf(m, sizeof m, "%s: '%s' (%zu > %zu)", what, s, strlen(s), max);
  check(strlen(s) <= max, m);
}
static void line_sub(const char* s, const char* what) {   /* a %s line with LeafGreen substituted */
  char b[FT_LINE_MAX * 2];
  snprintf(b, sizeof b, s, "LeafGreen");
  lim(b, FT_BODY_MAX, what);
}

int main(void) {
  char o[FT_LINE_MAX], m[12];
  /* Settings rows */
  for (int i = 0; i < FT_ROW_N; i++) {
    const FtRowText* r = &ft_row[i];
    if (r->value) lim(r->value, FT_VALUE_MAX, "row value");
    check(strlen(r->left) + 1 + strlen(r->right) <= FT_HINT_MAX, "row hint pair");
  }
  check(ft_row[FT_ROW_READY].value == NULL, "ready value is the game");
  lim("LeafGreen", FT_VALUE_MAX, "game as row value");
  /* info boxes and bodies */
  for (int i = 0; i < FT_BOX_N; i++) {
    const FtBox* b = &ft_box[i];
    lim(b->title, FT_BODY_MAX, "box title");
    check(b->n >= 1 && b->n <= 5, "box lines <= 5");
    for (int k = 0; k < b->n; k++) {
      if (strchr(b->lines[k], '%')) line_sub(b->lines[k], "box line"); else lim(b->lines[k], FT_BODY_MAX, "box line");
    }
  }
  for (int i = 0; i < FT_BODY_N; i++) {
    const FtBox* b = &ft_body[i];
    check(b->n >= 1 && b->n <= 5, "body lines <= 5");
    for (int k = 0; k < b->n; k++) lim(b->lines[k], FT_BODY_MAX, "body line");
  }
  /* F3c: the not-exact box text is exactly the 9b-6d wording */
  check(!strcmp(ft_box[FT_BOX_NOT_EXACT].title, "Not an exact dump") && ft_box[FT_BOX_NOT_EXACT].n == 2 &&
        !strcmp(ft_box[FT_BOX_NOT_EXACT].lines[0], "Use an unmodified dump of") &&
        !strcmp(ft_box[FT_BOX_NOT_EXACT].lines[1], "your own cartridge."), "not-exact box text");
  /* fixed strings */
  const char* fx[] = { ft_title_fuse, ft_checking_card, ft_checking_game, ft_replaces_1, ft_replaces_2, ft_keep_1, ft_keep_2,
    ft_keep_3, ft_delete_old_a, ft_delete_q, ft_makes, ft_rereading, ft_ok_1, ft_ok_2, ft_ok_3, ft_ok_keep,
    ft_ok_cache, ft_stopped, ft_cant_fuse, ft_no_space, ft_frag_1, ft_phase[0], ft_phase[1], ft_phase[2], ft_phase[3] };
  for (unsigned i = 0; i < sizeof fx / sizeof fx[0]; i++) lim(fx[i], FT_BODY_MAX, "fixed line");
  lim(ft_uv_old_gone, FT_BODY_MAX, "uv old gone");
  for (int i = 1; i < 4; i++) lim(ft_uv_why[i], FT_BODY_MAX, "uv why");
  line_sub(ft_uv_why[4], "uv sample (name only)");
  check(strlen(ft_hint_fuse_l) + 1 + strlen(ft_hint_back_r) <= FT_HINT_MAX, "hint fuse/back");
  check(strlen(ft_hint_delete_l) + 1 + strlen(ft_hint_back_r) <= FT_HINT_MAX, "hint delete/back");
  check(strlen(ft_hint_stop_l) + 1 + strlen(ft_hint_goon_r) <= FT_HINT_MAX, "hint stop/go on");
  check(strlen(ft_hint_ok_l) + 1 + strlen(ft_hint_back_r) <= FT_HINT_MAX, "hint ok/back");
  check(strlen(ft_hint_exit_l) + 1 + strlen(ft_hint_back_r) <= FT_HINT_MAX, "hint exit/back");
  lim(ft_foot_pick, FT_HINT_MAX, "picker footer");
  lim(ft_pick_title, 14, "picker title");   /* 14 = strlen("Art ROM (.gba)") */
  lim(ft_hint_stop_r, FT_HINT_MAX, "progress hint");
  check(strcmp(ft_makes, "Makes PokeLinkSim.gba in") == 0, "makes line text");
  /* builders at their worst */
  ft_line_game(o, "LeafGreen", "BPGE", 0); lim(o, FT_BODY_MAX, "game line");
  check(strcmp(o, "Game  LeafGreen (BPGE rev 0)") == 0 && strlen(o) == 28, "game line is 28");
  ft_line_from(o, "/a/very/long/folder/name/that/never/ends/LeafGreen.gba"); check(strlen(o) == 6 + 23, "from line fitted");
  ft_line_folder(o, "/a/very/long/folder/name/that/never/ends/here/"); check(strlen(o) == 2 + 27, "folder line fitted");
  ft_line_folder(o, "/pokelinksim/"); check(strcmp(o, "  /pokelinksim/") == 0, "folder short");
  ft_line_size(o, 17019904u); check(strcmp(o, "Size  16.2 MiB") == 0, "size line");
  ft_line_free(o, 1203u * 1024u); lim(o, 17, "free line"); check(strcmp(o, "Free  1203.0 MiB") == 0, "free line text");
  ft_line_free(o, 4294967295u); lim(o, 17, "free line max");
  ft_line_short(o, 4300000u); check(strcmp(o, "Short by 4.1 MiB.") == 0, "short line");
  ft_line_need(o, 17019904u); check(strcmp(o, "Needs 16.2 MiB free") == 0, "need line");
  ft_line_progress(o, 7500000u, 17019904u); check(strcmp(o, "7.2 / 16.2 MiB") == 0, "progress line");
  ft_line_crc(o, 0x1A2B3C4Du); check(strcmp(o, "CRC32 1A2B3C4D") == 0, "crc line");
  ft_line_outpath(o, "/pokelinksim/"); check(strcmp(o, "/pokelinksim/PokeLinkSim.gba") == 0 && strlen(o) == 28, "outpath 28");
  ft_line_outpath(o, "/a/very/long/folder/name/that/never/ends/here/"); check(strlen(o) == 29, "outpath fitted to 29");
  ft_line_write_failed(o, 17019904u); check(strcmp(o, "Write failed at 16.2 MiB.") == 0 && strlen(o) == 25, "write failed");
  ft_line_check_failed(o, 17019904u); check(strcmp(o, "Check failed at 16.2 MiB.") == 0, "check failed");
  ft_line_pieces(o, 73); check(strcmp(o, "73 pieces (limit 60).") == 0, "pieces");
  ft_line_already(o, "LeafGreen"); check(strcmp(o, "This copy has LeafGreen") == 0 && strlen(o) == 23, "already line");
  ft_line_resample(o, 17019904u); check(strcmp(o, "Re-read failed at 16.2 MiB") == 0 && strlen(o) == 26, "resample line");
  /* fmt_mib */
  fmt_mib(0, m); check(!strcmp(m, "0.0 MiB"), "fmt 0");
  fmt_mib(1, m); check(!strcmp(m, "0.0 MiB"), "fmt 1");
  fmt_mib(1048575u, m); check(!strcmp(m, "1.0 MiB"), "fmt 1048575 rounds to 1.0");
  fmt_mib(16777216u, m); check(!strcmp(m, "16.0 MiB"), "fmt 16 MiB");
  fmt_mib(17019904u, m); check(!strcmp(m, "16.2 MiB"), "fmt 17019904");
  fmt_mib(1203u << 20, m); check(!strcmp(m, "1203.0 MiB"), "fmt 1203 MiB");
  fmt_mib(4294967295u, m); check(!strcmp(m, "4096.0 MiB"), "fmt u32 max");
  fmt_mib_kib(1024u, m); check(!strcmp(m, "1.0 MiB"), "kib 1024");
  fmt_mib_kib(1023u, m); check(!strcmp(m, "1.0 MiB"), "kib 1023 rounds up");
  fmt_clock(42, m); check(!strcmp(m, "0:42"), "clock 0:42");
  fmt_clock(725, m); check(!strcmp(m, "12:05"), "clock 12:05");
  /* path_fit at 22/23/24 chars */
  const char* p24 = "/roms/abcdefghijklm.gba!";           /* 24 chars */
  check(strlen(p24) == 24, "p24 length");
  path_fit(p24, o, 24); check(!strcmp(o, p24), "path_fit 24 fits as is");
  path_fit(p24, o, 23); check(strlen(o) == 23 && o[0] == '/' && o[22] == '!' && !strncmp(o + 10, "...", 3), "path_fit 24 -> 23");
  path_fit(p24, o, 22); check(strlen(o) == 22 && o[0] == '/' && o[21] == '!' && strstr(o, "..."), "path_fit 24 -> 22 keeps ends");
  path_fit("/a/very/long/folder/name/that/never/ends/here/", o, 27);
  check(strlen(o) == 27 && o[26] == '/' && !strncmp(o, "/a/very/lon", 11), "path_fit to 27");
  printf("CASES %d/%d\n", g_ok, g_n);
  return g_ok == g_n ? 0 : 1;
}
