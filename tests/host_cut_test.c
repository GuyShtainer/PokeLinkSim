/* Host test of the UTF-8 safe name cuts (source/textcut.c): the R3 snap of Trade UI v2 L5a.
 * cd tests && cc -O1 -Wall -I../source host_cut_test.c ../source/textcut.c -o host_cut && ./host_cut
 * The sweep puts an e-acute (2 B), an ellipsis (3 B) and an emoji (4 B) at EVERY byte position of
 * ASCII names of every length up to 48, cuts them at every width, and demands that each output is
 * valid UTF-8 and exactly prefix + '~' + suffix of the input (both on code-point boundaries).
 * The pre-R3 cut (no continuation-byte snap) fails 6770 of these cases. */
#include <stdio.h>
#include <string.h>
#include "textcut.h"

static int g_pass, g_fail;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; if (g_fail < 12) printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static int utf8_len(unsigned char c) { return c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0; }

static int valid_utf8(const char* s) {
  while (*s) {
    int l = utf8_len((unsigned char)*s);
    if (!l) return 0;
    for (int i = 1; i < l; i++) if (((unsigned char)s[i] & 0xC0) != 0x80) return 0;
    s += l;
  }
  return 1;
}

static int cps(const char* s) { int n = 0; for (; *s; s++) if (((unsigned char)*s & 0xC0) != 0x80) n++; return n; }
static int fake_w(const char* s) { return cps(s) * 5; }

/* out == head '~' tail with head a prefix and tail a suffix of in */
static int is_cut_of(const char* out, const char* in) {
  const char* m = strchr(out, '~');
  if (!m) return 0;
  size_t h = (size_t)(m - out), t = strlen(m + 1), n = strlen(in);
  return h + t <= n && memcmp(out, in, h) == 0 && memcmp(m + 1, in + n - t, t) == 0;
}

static const char* const k_glyph[3] = { "\xC3\xA9", "\xE2\x80\xA6", "\xF0\x9F\x98\x80" };

static void sweep_cols(void) {
  long cases = 0;
  for (int g = 0; g < 3; g++)
    for (int len = 8; len <= 48; len++)
      for (int pos = 0; pos < len; pos++) {
        char in[96], out[128]; int k = 0;
        for (int i = 0; i < len; i++) {
          if (i == pos) { strcpy(in + k, k_glyph[g]); k += (int)strlen(k_glyph[g]); }
          else in[k++] = (char)('a' + (i % 20));
        }
        in[k] = 0;
        for (int cols = 8; cols <= k + 2; cols++) {
          tc_mid_cols(out, in, cols);
          cases++;
          CHECK(valid_utf8(out));
          CHECK((int)strlen(out) <= (k <= cols ? k : cols));
          if (k > cols) CHECK(is_cut_of(out, in));
          else CHECK(strcmp(out, in) == 0);
        }
      }
  printf("cols sweep: %ld cases\n", cases);
}

static void sweep_fit(void) {
  long cases = 0;
  for (int g = 0; g < 3; g++)
    for (int len = 12; len <= 40; len++)
      for (int pos = 0; pos < len; pos++) {
        char in[96], out[128]; int k = 0;
        for (int i = 0; i < len; i++) {
          if (i == pos) { strcpy(in + k, k_glyph[g]); k += (int)strlen(k_glyph[g]); }
          else in[k++] = (char)('a' + (i % 20));
        }
        in[k] = 0;
        for (int keep = 0; keep <= 10; keep += 5)
          for (int maxw = 20; maxw <= len * 5 + 5; maxw += 15) {
                        cases++;
            if (tc_mid_fit(out, in, keep, maxw, fake_w)) {
              CHECK(valid_utf8(out));
              CHECK(fake_w(out) <= maxw);
              CHECK(is_cut_of(out, in));
            } else CHECK(out[0] == '~' && fake_w(out) > maxw);   /* failure: even "~tail" is too wide */
          }
      }
  printf("fit sweep: %ld cases\n", cases);
}

static void test_tail(void) {
  const char* s = "ab\xC3\xA9" "cd";                 /* a b [C3 A9] c d : 6 bytes */
  CHECK(tc_tail_start(s, 3) == 4);                   /* byte 3 is the continuation of e-acute: snap to 'c' */
  CHECK(tc_tail_start(s, 4) == 2);
  CHECK(tc_tail_start(s, 99) == 0);
  CHECK(tc_tail_start("", 5) == 0);
}

int main(void) {
  sweep_cols();
  sweep_fit();
  test_tail();
  printf("host_cut: %d passed, %d FAILED\n", g_pass, g_fail);
  return g_fail != 0;
}
