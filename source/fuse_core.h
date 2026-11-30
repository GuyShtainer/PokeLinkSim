/* NEW (pls-901). Pure C: <stdint.h>, <stdbool.h>, <string.h>, rom_map.h. No tonc, no FatFs.
 *
 * The planning, streaming-layout, patching and CRC maths of the fuser, shared by the cart
 * (F3a/F3b), the PC script's C twin (tools/fuse_host.c) and the host tests. Nothing in here
 * does I/O; callers hand it bytes.
 *
 * Image layout (see docs/plans/fuse-users-rom.md 1a):
 *   [0, app_len)                   PokeLinkSim's own image, record patched
 *   [app_len, rom_off)             0xFF up to a 512-byte boundary
 *   [rom_off, rom_off+rom_len)     the user's ROM, byte for byte
 *   [.., total)                    0xFF tail pad, FUSE_TAIL bytes */
#ifndef FUSE_CORE_H
#define FUSE_CORE_H

#include <stdint.h>
#include <stdbool.h>
#include "rom_map.h"

#define FUSE_ALIGN     512u
#define FUSE_TAIL      0x2400u
#define FUSE_LIMIT     0x01400000u
#define FUSE_REC_BYTES 24u
#define FUSE_ROM_BYTES 0x01000000u

typedef enum {
  FC_OK = 0, FC_IO = 1, FC_NOT_RETAIL = 2, FC_ALREADY_FUSED = 3, FC_TOO_BIG = 4,
  FC_BAD_APP = 5, FC_MAGIC_IN_ROM = 6, FC_WRONG_SIZE = 7
} FcStatus;

typedef struct { uint32_t app_len, rec_off, rom_off, rom_len, total; } FusePlan;

/* Decide whether (app, rom) may be fused and where everything lands. `magic` is the 8-byte
 * record magic (the caller owns the only copy), `rec_off` the record's file offset,
 * `app_hdr` the first 0xC0 bytes of the app, `rec_now` the 24 record bytes as found,
 * `app_crc_seen` the CRC the caller computed with fuse_app_crc over [0, app_len),
 * `rom_hdr` the ROM's first 0xC0 bytes, `rom_len` its length. */
FcStatus fuse_plan(const uint8_t magic[8], uint32_t app_len, uint32_t rec_off,
                   const uint8_t app_hdr[0xC0], const uint8_t rec_now[24],
                   uint32_t app_crc_seen, const uint8_t rom_hdr[0xC0], uint32_t rom_len,
                   FusePlan* out);

/* Chunkable stamp CRC: feed the app in order, `pos` = file offset of buf[0]; the 16 bytes
 * after the magic (rec_off+8 .. rec_off+23) are read as zero. Start from crc = 0. */
uint32_t fuse_app_crc(uint32_t crc, uint32_t pos, const uint8_t* buf, uint32_t len,
                      uint32_t rec_off);

typedef enum { FS_APP, FS_PAD, FS_ROM, FS_TAIL } FuseSrc;

/* Longest run starting at `pos` that stays inside one region, at most `max`. Returns 0 at
 * or past `total`. *src is the region, *src_off the offset inside that region's source
 * (app file offset, ROM file offset; 0.. for the pads). */
uint32_t fuse_span(const FusePlan* p, uint32_t pos, uint32_t max, FuseSrc* src,
                   uint32_t* src_off);

/* buf holds image bytes [pos, pos+len): write the plan's offset and size into the record
 * where it overlaps. */
void fuse_patch(const FusePlan* p, uint32_t pos, uint8_t* buf, uint32_t len);

/* Streaming search for the magic in ROM bytes: feed buffers in order. The state survives
 * across calls, so a match straddling two buffers is found. Start zeroed. */
typedef struct { uint8_t tail[7]; uint8_t n; } FuseScan;
bool fuse_scan(FuseScan* s, const uint8_t magic[8], const uint8_t* buf, uint32_t len);

/* zlib-compatible CRC-32 (start from 0; the result feeds the next call). */
uint32_t fuse_crc32(uint32_t crc, const uint8_t* buf, uint32_t len);
/* Same result, ARM + IWRAM table (fuse_crc_fast.iwram.c); the F3c exact-dump pre-pass uses it. */
uint32_t fuse_crc32_fast(uint32_t crc, const uint8_t* buf, uint32_t len);

#endif /* FUSE_CORE_H */
