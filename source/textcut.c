/* UTF-8 safe "head~tail" name cuts (moved out of main.c in Trade UI v2 L6 so the sweep is host-tested). */
#include <assert.h>
#include <string.h>
#include "textcut.h"

static bool is_cont(char c) { return ((unsigned char)c & 0xC0) == 0x80; }

int tc_tail_start(const char* s, int keep) {
  int n = (int)strlen(s), t;
  assert(keep >= 0);
  t = n - keep;
  if (t < 0) t = 0;
  while (t < n && is_cont(s[t])) t++;            /* never inside a UTF-8 sequence */
  assert(t >= 0 && t <= n);
  return t;
}

void tc_mid_cols(char* out, const char* in, int cols) {
  int n = (int)strlen(in), tail = 6;
  assert(out && cols > tail + 1);
  if (n <= cols) { strcpy(out, in); return; }
  int h = cols - tail - 1;
  int t = tc_tail_start(in, tail);
  while (h > 0 && is_cont(in[h])) h--;           /* head cut on a lead byte */
  assert(h >= 0 && h < n);
  memcpy(out, in, (size_t)h); out[h] = '~'; strcpy(out + h + 1, in + t);
}

bool tc_mid_fit(char* out, const char* s, int keep, int maxw, int (*width)(const char*)) {
  int n = (int)strlen(s), t;
  assert(out && width && maxw > 0);
  t = tc_tail_start(s, keep);
  for (int h = t; h >= 0; h--) {                 /* bounded by n */
    if (h > 0 && h < n && is_cont(s[h])) continue;   /* head cut on a lead byte */
    memcpy(out, s, (size_t)h); out[h] = '~'; strcpy(out + h + 1, s + t);
    if (width(out) <= maxw) return true;
  }
  return false;
}
