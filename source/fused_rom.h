/* adapted from PokeDNA source/fused_rom.h @ce6b63d4: 24-byte record with the stamp fields,
 * PokeLinkSim's own magic, FUSE_* validity rules in fused_rom_present; no other change. */
#ifndef FUSED_ROM_H
#define FUSED_ROM_H

#include <stdint.h>
#include <stdbool.h>

/*
 * "Fused" image: the user's own Gen-3 ROM appended to PokeLinkSim's image, read straight
 * out of cartridge address space with a memcpy instead of through FatFs.
 *
 * This is the product path (one binary: the same artless image, the ROM appended, a
 * locator record patched; the only difference is the reader chosen at a few call sites).
 * It is safe because every caller runs in the main loop, never inside an SD op: during an
 * EZ-Flash SD transfer the ROM window is unmapped and this reader must not be called.
 *
 * ---- what this path does NOT test -------------------------------------------
 * Reading from cartridge space bypasses FatFs and the flashcart driver COMPLETELY. A fused
 * test proves the record, this reader, the ROM parsers and the art draw paths. It proves
 * nothing about FatFs reads of the ROM file, the fast-seek map, SD timing, DMA alignment on
 * disk_read, the Art ROM picker or its persistence. Hardware sign-off is still required for
 * anything touching the SD card.
 *
 * ---- legality ---------------------------------------------------------------
 * A fused image contains a complete copy of the user's own game. It is made on the user's
 * device, for the user's device: it is never committed, published, attached or shared.
 * PokeLinkSim itself ships no game data; the empty record, the stamp and the salt are
 * PokeLinkSim's own bytes.
 *
 * tools/fuse_rom.py (PC) and the on-cart fuser patch the record below.
 */

/* Image layout constants shared with fuse_core.h (kept here so this header stands alone). */
#define FUSE_REC_SIZE 24u

/* The locator record. `magic` is a char[8] with NO terminator, initialised element by
 * element in fused_rom.c: a string literal could be merged or duplicated, and the magic
 * must occur exactly once in the image. The record is `const volatile`: `const` puts it in
 * ROM (part of the image the tools patch), `volatile` stops the compiler folding the 0/0
 * it was built with, which would optimise the fused path away. All fields little-endian. */
typedef struct {
  char     magic[8];
  uint32_t offset;      /* byte offset of the appended ROM from the start of the file  */
  uint32_t size;        /* its length in bytes; 0 => not fused                         */
  uint32_t app_len;     /* length of PokeLinkSim's own image, written by the post-link stamp */
  uint32_t app_crc;     /* CRC32 of [0, app_len) with the 16 bytes after the magic as 0  */
} PlsFuseRec;

_Static_assert(sizeof(PlsFuseRec) == FUSE_REC_SIZE, "locator record must be 24 bytes");

#ifdef HOST_FUSE_CART
#define FR_CONST        /* host test only: writable so the test can vary the record */
#else
#define FR_CONST const
#endif
extern FR_CONST volatile PlsFuseRec g_pls_fuse;

/* Build counter; it holds no data and exists only to move the stamp CRC (make PLS_STAMP_SALT=1). */
extern const volatile uint32_t g_pls_stamp_salt;

/* Is a ROM appended to this image and is the record sane? Fills *size (may be NULL). */
bool fused_rom_present(uint32_t* size);

/* A RomReadFn (see rom_map.h) over the appended ROM. `ctx` is ignored; `off` is a file
 * offset within the appended ROM, exactly as the FatFs reader receives it. Bounds-checked
 * against the recorded size; never reads outside [offset, offset+size). */
bool fused_rom_read(void* ctx, uint32_t off, void* dst, uint32_t len);

#endif /* FUSED_ROM_H */
