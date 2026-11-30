/* NEW (pls-900, F3c). Known exact dumps (spec: docs/plans/fuse-users-rom.md 9b-6). Pure C.
 * rom_known_match: true when (code, revision, whole-file CRC32) is a row of the table in
 * rom_known.c. The cart decides on the CRC32; tools/fuse_rom.py reads the SHA-1 from the same
 * table. No function here returns or prints an expected value. */
#ifndef ROM_KNOWN_H
#define ROM_KNOWN_H

#include <stdint.h>
#include <stdbool.h>

bool rom_known_match(const char code[4], uint8_t rev, uint32_t crc32);

#ifdef ROM_KNOWN_HOST_TEST
void rom_known_test_add(const char code[4], uint8_t rev, uint32_t crc32);   /* host tests only */
#endif

#endif
