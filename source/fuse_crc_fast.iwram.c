/* NEW (pls-900, F3c). Same result as fuse_crc32 (fuse_core.c), compiled ARM and run from IWRAM with its
 * 256-entry table also in IWRAM (1 KiB, built on first use from the reflected 0xEDB88320 polynomial), so a
 * whole-file CRC32 is not bound by ROM wait states. Pure C: no tonc, no FatFs. Host-tested equal to
 * fuse_crc32 in tests/host_known_test.c. Used by the F3c exact-dump pre-pass only; the reviewed engine
 * keeps fuse_crc32. */
#include <stdint.h>
#include <stddef.h>
#include <assert.h>
#include "fuse_core.h"

static uint32_t s_tab[256];
static uint8_t  s_ready;

static void tab_build(void) {
  uint32_t i, k, c;
  for (i = 0; i < 256u; i++) {
    c = i;
    for (k = 0; k < 8u; k++) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
    s_tab[i] = c;
  }
  assert(s_tab[1] == 0x77073096u);
  s_ready = 1;
}

uint32_t fuse_crc32_fast(uint32_t crc, const uint8_t* buf, uint32_t len) {
  uint32_t i = 0;
  assert(buf != NULL || len == 0u);
  if (buf == NULL) return crc;
  if (!s_ready) tab_build();
  crc = ~crc;
  for (; i + 4u <= len; i += 4u) {            /* bound: len / 4 passes */
    crc = s_tab[(crc ^ buf[i]) & 0xFFu] ^ (crc >> 8);
    crc = s_tab[(crc ^ buf[i + 1u]) & 0xFFu] ^ (crc >> 8);
    crc = s_tab[(crc ^ buf[i + 2u]) & 0xFFu] ^ (crc >> 8);
    crc = s_tab[(crc ^ buf[i + 3u]) & 0xFFu] ^ (crc >> 8);
  }
  for (; i < len; i++) crc = s_tab[(crc ^ buf[i]) & 0xFFu] ^ (crc >> 8);   /* bound: 3 passes */
  return ~crc;
}
