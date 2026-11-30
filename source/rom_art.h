#ifndef ROM_ART_H
#define ROM_ART_H
#include <stdint.h>
#include <stdbool.h>
#include "rom_map.h"

/*
 * The user's own retail Pokemon ROM as the app's ONLY art source. PokeLinkSim ships no
 * Nintendo art: when the user registers a ROM (Settings > Art ROM) the box icons, the
 * box wallpapers and the glove cursor are read out of it at runtime, read-only, and
 * nothing is copied anywhere. Without a ROM (or for an asset the ROM's revision does not
 * pin) every caller falls back to its artless look (name chips, grass, arrow).
 *
 * Adapted from PokeDNA app_icon_rom_open (pdna_main.c L3493), iconrom_fatfs_read (L3243),
 * wp_rom_stage / draw_wallpaper_rom (pdna_box.c L596-706) @ce6b63d4. State is plain static
 * (IWRAM .bss) -- see the plan's section 1b for why it is not EWRAM.
 *
 * OS-MODE: every read here is a FatFs read of the ROM FILE. Call only from main-loop code
 * (box load, panel open, wallpaper stage, prefetch), never between VBlankIntrWait and an
 * OAM commit. Reads land in RAM (s_stage / the arena), never straight into VRAM.
 */
typedef enum { RA_NONE = 0, RA_OK, RA_MISSING, RA_UNSUPPORTED } RaStatus;

/* Closes any open ROM, opens `path`. True = a retail Gen-3 ROM whose icon tables are
 * pinned. False leaves status RA_MISSING (cannot open) or RA_UNSUPPORTED (not a pinned
 * retail Pokemon ROM) and no file open. */
bool romart_open(const char* path);
void romart_close(void);
/* The ROM appended to this image (fuse): same readers, memcpy reads; false = not fused or not a pinned retail ROM. */
bool romart_open_fused(void);
bool romart_is_fused(void);                    /* RA_OK and read from the built-in ROM */
/* Raw file-mode read for the fuse writer; false when fused or not RA_OK. Main loop only (FatFs). */
bool romart_read_raw(uint32_t off, void* dst, uint32_t len);
uint32_t romart_size(void);                    /* open ROM's byte size, 0 unless RA_OK */
const char* romart_game(void);                 /* "Emerald".."LeafGreen" while RA_OK, else "" */
RaStatus romart_status(void);
/* "none" / "missing" / "unsupported" / e.g. "Emerald BPEE0" (static string). */
const char* romart_label(void);

/* Read species' (or the Egg's, row 412) 512 B frame 0 into the internal stage buffer; the
 * palette bank (0..2) comes back in *bank. One checked file read. */
bool romart_icon_frame(uint16_t species, bool egg, int* bank);
uint8_t* romart_stage(void);                   /* the 512 B frame romart_icon_frame just read */
/* BOTH frames in one read: frame 0 -> romart_stage(), frame 1 -> romart_stage1() (stage + 512). */
bool romart_icon_frames(uint16_t species, bool egg, int* bank);
uint8_t* romart_stage1(void);
/* The open ROM's reader context (for rom_sprite_*), or NULL unless RA_OK. */
const RomCtx* romart_ctx(void);
/* FILE offset of that icon (ROM_MON_OFF_NONE if none / no ROM): box loads sort by it. */
uint32_t romart_icon_offset(uint16_t species, bool egg);
const uint16_t* romart_icon_pals(void);        /* 3 x 16 RGB15, bit 15 clear, valid while RA_OK */

/* Paint wallpaper `wp` (0..15 only) clipped to the screen rect (x,y,w,h); the wallpaper's
 * own origin is the box view's. False (nothing drawn) = the caller draws grass. */
bool romart_wallpaper_draw(int wp, int x, int y, int w, int h);

/* The cursor glove, frame 0, re-anchored to the compiled-art crop. False for R/S. */
bool romart_hand(uint8_t dst[512], uint16_t pal[16]);

#endif /* ROM_ART_H */
