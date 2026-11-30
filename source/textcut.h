#ifndef TEXTCUT_H
#define TEXTCUT_H
#include <stdbool.h>

/* Pure-C UTF-8 safe name cuts for the trade chooser (no tonc; tests/host_cut_test.c runs it on the
 * PC). Every output is "head~tail" with head a prefix and tail a suffix of the input, both cut on
 * code-point boundaries, so a split "e-acute" can never turn into a "?" on screen. */

/* Monospace cut: at most `cols` columns, the last 6 bytes kept. `out` holds >= strlen(in) + 2
 * bytes when it is shorter than the input, else strlen(in) + 1. Needs cols > 7. */
void tc_mid_cols(char* out, const char* in, int cols);

/* Proportional cut. Tries "head~tail" with the last `keep` bytes (snapped forward to a lead
 * byte) and the longest head whose pixel width `width(out)` is <= maxw. Returns true and fills
 * `out` (>= strlen(s) + 2 bytes) when one fits; false when none does (out is scratch). The width
 * callback is the only function pointer: the GBA build passes ui_ptext_w, the host test a fake. */
bool tc_mid_fit(char* out, const char* s, int keep, int maxw, int (*width)(const char*));

/* Byte offset of the tail start for a `keep`-byte tail, snapped forward past continuation bytes. */
int tc_tail_start(const char* s, int keep);

#endif
