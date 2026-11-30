/*
 * The user's own retail ROM as the app's art source -- see rom_art.h.
 * adapted from PokeDNA pdna_main.c app_icon_rom_open L3493 / iconrom_fatfs_read L3243 and
 * pdna_box.c wp_rom_stage / wp_rom_cell / draw_wallpaper_rom L596-706 @ce6b63d4; removed:
 * rumble_io_*, fused-ROM and fastseek rungs, the icon cache, every non-icon/hand/wallpaper
 * asset; the verbatim readers (rom_map/rom_mon/rom_wallpaper/rom_hand) are untouched.
 */
#include <tonc.h>
#include <string.h>
#include <assert.h>
#include "ff.h"
#include "log.h"
#include "artbuf.h"
#include "box_oam.h"
#include "box_view.h"
#include "rom_map.h"
#include "rom_mon.h"
#include "rom_wallpaper.h"
#include "rom_hand.h"
#include "rom_art.h"
#include "fused_rom.h"

#define RA_ROWS      440     /* rom_mon's table rows (species 0..411, Egg 412, Unown B..) */
#define RA_EGG_ROW   412
#define RA_WP_RETRIES 4      /* == wp_copy_verified's attempt count in PokeDNA, on purpose */

/* ---- IWRAM .bss state (plan section 1b; EWRAM has no room) ---- */
static FIL       s_fil;
/* FatFs fast-seek link map for s_fil (ffconf FF_USE_FASTSEEK): without it every backward seek
 * re-walks the FAT chain from the file start (7+ FAT sector reads on a 16 MB ROM). 32 DWORDs =
 * 15 fragments, EWRAM; a ROM more fragmented than that keeps the (correct, slower) chain walk. */
static uint32_t  s_cltbl[32] __attribute__((section(".sbss")));
static bool      s_fil_open = false;
static bool      s_fused = false;    /* ROM read from the appended image (fused_rom_read), no FIL */
/* "A ROM is open": a FatFs file or the fused window. Every assert that used to name s_fil_open asks this. */
static bool ra_live(void) { return s_fil_open || s_fused; }
static RomCtx    s_rc;
static RomMon    s_rm;
static RomWallpaper s_rw;
static RomHand   s_rh;
static uint32_t  s_off[RA_ROWS];          /* icon FILE offsets (ROM_MON_OFF_NONE = no icon) */
static uint8_t   s_palid[RA_ROWS];
static uint16_t  s_pals[ROM_MON_PALS][16];
static uint16_t  s_wp_map[ROM_WP_MAP_ENTRIES];                 /* verified tilemap, 720 B */
static uint16_t  s_wp_tile[64] __attribute__((aligned(4)));    /* one expanded 8x8 tile    */
/* The icon read buffer (both frames: 2 x 512 B) lives in EWRAM (.sbss): it is only copied out (to VRAM / the draw), and keeping
 * it out of IWRAM holds the new-IWRAM budget with FIL.cltbl added. */
static uint8_t   s_stage[2 * ROM_MON_ICON_BYTES] __attribute__((aligned(4), section(".sbss")));
static RaStatus  s_status = RA_NONE;
static char      s_label[16] = "none";

/* The read callback (PokeDNA iconrom_fatfs_read): one FIL, f_lseek only when the file
 * pointer is not already there; both the f_read result and br == len are checked. */
static bool romart_read_cb(void* ctx, uint32_t off, void* dst, uint32_t len) {
  (void)ctx;
  assert(dst != 0);
  assert(!s_fil_open || s_fil.cltbl == 0 || s_fil.cltbl == s_cltbl);   /* link map is ours or absent */
  assert(ra_live() || s_status != RA_OK);                              /* RA_OK implies a ROM is open */
  if (!s_fil_open || !dst || len == 0) return false;
  UINT br = 0;
  if (off != (uint32_t)f_tell(&s_fil) && f_lseek(&s_fil, off) != FR_OK) return false;
  if (f_read(&s_fil, dst, (UINT)len, &br) != FR_OK || br != len) return false;
  return true;
}

RaStatus romart_status(void) {
  assert(s_status >= RA_NONE && s_status <= RA_UNSUPPORTED);
  assert(s_status != RA_OK || ra_live());
  return s_status;
}
const char* romart_label(void) {
  assert(s_status >= RA_NONE && s_status <= RA_UNSUPPORTED);
  assert(s_label[sizeof s_label - 1] == 0);                 /* always NUL-terminated */
  assert(s_status != RA_OK || ra_live());
  switch (s_status) {
    case RA_OK:          return s_label;
    case RA_MISSING:     return "missing";
    case RA_UNSUPPORTED: return "unsupported";
    default:             return "none";
  }
}

void romart_close(void) {
  assert(s_status >= RA_NONE && s_status <= RA_UNSUPPORTED);
  if (artbuf_holder() == AB_WALLPAPER) artbuf_give(AB_WALLPAPER);   /* drop the staged wallpaper */
  s_fused = false;
  if (s_fil_open) { (void)f_close(&s_fil); s_fil_open = false; }   /* read-only handle: nothing to flush, a close error is moot */
  memset(&s_rc, 0, sizeof s_rc);
  memset(&s_rm, 0, sizeof s_rm);
  memset(&s_rw, 0, sizeof s_rw);
  memset(&s_rh, 0, sizeof s_rh);
  s_status = RA_NONE;
  strcpy(s_label, "none");
  assert(!ra_live() && s_status == RA_NONE);              /* postcondition: fully closed */
}

static const char* kind_name(RomKind k) {
  static const char* const n[] = { "?", "Emerald", "Ruby", "Sapphire", "FireRed", "LeafGreen" };
  assert((int)k >= 0 && (int)k <= (int)ROM_LEAFGREEN);
  const char* r = ((int)k >= 0 && (int)k <= (int)ROM_LEAFGREEN) ? n[k] : n[0];
  assert(r != 0);
  return r;
}

/* Open the optional assets and read the whole icon index once. False = no usable icons. */
static bool open_assets(void) {
  assert(ra_live() && s_status == RA_NONE);           /* called mid-open: ROM open, status not yet OK */
  assert(sizeof s_off / sizeof s_off[0] == RA_ROWS && sizeof s_palid == RA_ROWS);
  if (!rom_mon_open(&s_rm, &s_rc)) return false;      /* only after rom_open returned true */
  int bad = 0;
  if (!rom_mon_read_tables(&s_rm, s_off, s_palid, s_pals, &bad)) return false;
  if (!rom_wallpaper_open(&s_rw, &s_rc)) memset(&s_rw, 0, sizeof s_rw);   /* per-asset fail-closed */
  if (!rom_hand_open(&s_rh, &s_rc)) memset(&s_rh, 0, sizeof s_rh);
  log_line("romart: %s %s%u icons ok (%d bad rows) wp=%d hand=%d", kind_name(s_rc.kind), s_rc.code,
           (unsigned)s_rc.version, bad, (int)s_rw.ok, rom_hand_have(&s_rh));
  return true;
}

bool romart_open(const char* path) {
  assert(path != 0);
  romart_close();
  assert(s_status == RA_NONE && !ra_live());
  if (!path || !path[0]) return false;
  if (f_open(&s_fil, path, FA_READ) != FR_OK) { s_status = RA_MISSING; log_line("romart: cannot open %s", path); return false; }
  s_fil_open = true;
  s_cltbl[0] = 32;
  s_fil.cltbl = s_cltbl;
  if (f_lseek(&s_fil, CREATE_LINKMAP) != FR_OK) {
    s_fil.cltbl = 0;
    log_line("romart: ROM too fragmented for a fast-seek map (%u entries), slow seeks", (unsigned)s_cltbl[0]);
    (void)f_lseek(&s_fil, 0);                 /* best effort: the next read seeks explicitly anyway */
  }
  if (!rom_open(&s_rc, romart_read_cb, 0, (uint32_t)f_size(&s_fil)) || !open_assets()) {
    log_line("romart: %s is not a supported Pokemon ROM", path);
    romart_close();
    s_status = RA_UNSUPPORTED;
    return false;
  }
  s_status = RA_OK;
  assert(ra_live());
  (void)sniprintf(s_label, sizeof(s_label), "%s %s%u", kind_name(s_rc.kind), s_rc.code, (unsigned)s_rc.version);
  return true;
}

/* The appended ROM as the art source (fuse): no file, no FatFs; reads are memcpys out of the cart window.
 * False leaves nothing open and the status RA_UNSUPPORTED (a record that does not hold a pinned retail ROM). */
bool romart_open_fused(void) {
  romart_close();
  assert(s_status == RA_NONE && !ra_live());
  uint32_t size = 0;
  if (!fused_rom_present(&size)) return false;
  s_fused = true;
  if (!rom_open(&s_rc, fused_rom_read, 0, size) || !open_assets()) {
    log_line("romart: fused ROM is not a supported Pokemon ROM");
    romart_close();
    s_status = RA_UNSUPPORTED;
    return false;
  }
  s_status = RA_OK;
  assert(ra_live());
  (void)sniprintf(s_label, sizeof(s_label), "%s %s%u", kind_name(s_rc.kind), s_rc.code, (unsigned)s_rc.version);
  return true;
}
bool romart_is_fused(void) { return s_fused && s_status == RA_OK; }

/* Raw ROM bytes, file mode only: the fuse writer (F3) and nothing else; false when fused or not RA_OK. */
bool romart_read_raw(uint32_t off, void* dst, uint32_t len) {
  assert(dst != 0);
  if (s_status != RA_OK || s_fused || !dst || len == 0) return false;
  return romart_read_cb(0, off, dst, len);
}
uint32_t romart_size(void) { return s_status == RA_OK ? s_rc.size : 0; }
const char* romart_game(void) { return s_status == RA_OK ? rom_kind_name(s_rc.kind) : ""; }

uint8_t* romart_stage(void) {
  assert(((uintptr_t)s_stage & 3u) == 0);               /* word-aligned for the DMA read path */
  assert(sizeof s_stage == 2 * ROM_MON_ICON_BYTES);
  return s_stage;
}
uint8_t* romart_stage1(void) {
  assert(((uintptr_t)s_stage & 3u) == 0);
  assert(sizeof s_stage == 2 * ROM_MON_ICON_BYTES);
  return s_stage + ROM_MON_ICON_BYTES;
}
const RomCtx* romart_ctx(void) {
  assert(s_status >= RA_NONE && s_status <= RA_UNSUPPORTED);
  assert(s_status != RA_OK || ra_live());
  return (s_status == RA_OK) ? &s_rc : 0;
}

uint32_t romart_icon_offset(uint16_t species, bool egg) {
  assert(s_status >= RA_NONE && s_status <= RA_UNSUPPORTED);
  if (s_status != RA_OK) return ROM_MON_OFF_NONE;
  if (!egg && (species == 0 || species > 411)) return ROM_MON_OFF_NONE;
  uint16_t row = egg ? RA_EGG_ROW : species;
  assert(row < RA_ROWS);
  return (s_palid[row] < ROM_MON_PALS) ? s_off[row] : ROM_MON_OFF_NONE;
}
const uint16_t* romart_icon_pals(void) {
  assert(sizeof s_pals == ROM_MON_PALS * 16 * sizeof(uint16_t));
  assert(((uintptr_t)s_pals & 1u) == 0);
  return &s_pals[0][0];
}

bool romart_icon_frame(uint16_t species, bool egg, int* bank) {
  assert(bank != 0);
  if (s_status != RA_OK || !bank) return false;
  if (!egg && (species == 0 || species > 411)) return false;
  uint16_t row = egg ? RA_EGG_ROW : species;
  assert(row < RA_ROWS);
  uint32_t off = romart_icon_offset(species, egg);
  if (off == ROM_MON_OFF_NONE) return false;
  RomMonLoc loc;
  loc.tiles = off; loc.pal = s_palid[row]; loc.ok = 1;
  if (!rom_mon_icon_at(&s_rm, &loc, 0, s_stage)) { log_line("romart: icon %u read failed", (unsigned)row); return false; }
  *bank = s_palid[row];
  assert(*bank >= 0 && *bank < ROM_MON_PALS);
  return true;
}

/* Both icon frames in ONE file read (frames are adjacent in the sheet; rom_mon_locate bounded
 * ROM_MON_ICON_FRAMES * ROM_MON_ICON_BYTES). Frame 0 lands in romart_stage(), frame 1 in romart_stage1(). */
bool romart_icon_frames(uint16_t species, bool egg, int* bank) {
  assert(bank != 0);
  assert(ROM_MON_ICON_FRAMES == 2);
  if (s_status != RA_OK || !bank) return false;
  if (!egg && (species == 0 || species > 411)) return false;
  uint16_t row = egg ? RA_EGG_ROW : species;
  assert(row < RA_ROWS);
  uint32_t off = romart_icon_offset(species, egg);
  if (off == ROM_MON_OFF_NONE) return false;
  if (!s_rm.ok || !s_rm.rc->read(s_rm.rc->ctx, off, s_stage, 2 * ROM_MON_ICON_BYTES)) {
    log_line("romart: icon %u 2-frame read failed", (unsigned)row);
    return false;
  }
  *bank = s_palid[row];
  assert(*bank >= 0 && *bank < ROM_MON_PALS);
  return true;
}

/* ---- the glove (re-anchor from PokeDNA box_oam.c L607-650) ---- */
static uint8_t hand_px(const uint8_t* buf, int x, int y) {
  assert(buf != 0);
  assert(x >= 0 && x < 32 && y >= 0 && y < 32);
  const uint8_t* t = buf + ((y >> 3) * 4 + (x >> 3)) * 32 + (y & 7) * 4;
  uint8_t b = t[(x & 7) >> 1];
  return (uint8_t)((x & 1) ? (b >> 4) : (b & 0x0F));
}
static void hand_setpx(uint8_t* buf, int x, int y, uint8_t v) {
  assert(buf != 0 && v <= 0x0F);
  assert(x >= 0 && x < 32 && y >= 0 && y < 32);
  uint8_t* b = &buf[((y >> 3) * 4 + (x >> 3)) * 32 + (y & 7) * 4 + ((x & 7) >> 1)];
  *b = (x & 1) ? (uint8_t)((*b & 0x0F) | (v << 4)) : (uint8_t)((*b & 0xF0) | (v & 0x0F));
}
/* out(x,y) = in(x+dx, y+dy), 0 past the sheet edge; safe in place (sources lie strictly ahead). */
static void hand_anchor_shift(uint8_t* buf, int dx, int dy) {
  assert(dx >= 0 && dy >= 0);
  assert(buf != 0 && dx < 32 && dy < 32);
  for (int y = 0; y < 32; y++)
    for (int x = 0; x < 32; x++)
      hand_setpx(buf, x, y, (x + dx < 32 && y + dy < 32) ? hand_px(buf, x + dx, y + dy) : 0);
}

bool romart_hand(uint8_t dst[512], uint16_t pal[16]) {
  assert(dst != 0 && pal != 0);
  assert(s_status >= RA_NONE && s_status <= RA_UNSUPPORTED);
  if (s_status != RA_OK || !rom_hand_have(&s_rh)) return false;
  assert(ra_live());
  if (!rom_hand_frame(&s_rh, ROM_HAND_FRAME_CURSOR, dst) || !rom_hand_pal(&s_rh, pal)) {
    log_line("romart: hand read unstable");
    return false;
  }
  hand_anchor_shift(dst, 7, 4);                 /* k_hand_anchor[CURSOR] */
  return true;
}

/* ---- wallpapers (adapted wp_rom_stage / wp_rom_cell / draw_wallpaper_rom) ---- */
/* Two independent decodes must agree: map (cmp in the arena front), tiles (ta vs tb), palette
 * (pass 2 lands in tb, whose tile compare is done). Tiles stay resident in ta for the blit. */
static bool wp_pass_map(int wp, uint8_t* arena, int* retries) {
  assert(wp >= 0 && wp < ROM_WP_COUNT);
  assert(arena != 0 && retries != 0);
  for (int a = 0; a < RA_WP_RETRIES; a++) {
    uint16_t* cmp = (uint16_t*)(void*)arena;
    if (rom_wallpaper_map(&s_rw, wp, s_wp_map) && rom_wallpaper_map(&s_rw, wp, cmp) &&
        memcmp(s_wp_map, cmp, ROM_WP_MAP_BYTES) == 0) return true;
    (*retries)++;
  }
  return false;
}
static bool wp_pass_tiles(int wp, uint8_t* ta, uint8_t* tb, uint32_t* nbytes, int* retries) {
  assert(wp >= 0 && wp < ROM_WP_COUNT);
  assert(ta != 0 && tb != 0 && ta != tb && nbytes != 0 && retries != 0);
  uint32_t na = 0, nb = 0;
  for (int a = 0; a < RA_WP_RETRIES; a++) {
    if (rom_wallpaper_tiles(&s_rw, wp, ta, ROM_WP_TILES_MAX_BYTES, &na) &&
        rom_wallpaper_tiles(&s_rw, wp, tb, ROM_WP_TILES_MAX_BYTES, &nb) &&
        na == nb && memcmp(ta, tb, na) == 0) { *nbytes = na; return true; }
    (*retries)++;
  }
  return false;
}
static bool wp_pass_pal(int wp, uint16_t pal[ROM_WP_PAL_BANKS][16], uint8_t* tb, int* retries) {
  assert(wp >= 0 && wp < ROM_WP_COUNT);
  assert(pal != 0 && tb != 0 && retries != 0);
  uint16_t (*pal2)[16] = (uint16_t (*)[16])(void*)tb;
  for (int a = 0; a < RA_WP_RETRIES; a++) {
    if (rom_wallpaper_pal(&s_rw, wp, pal) && rom_wallpaper_pal(&s_rw, wp, pal2) &&
        memcmp(pal, pal2, sizeof(uint16_t) * ROM_WP_PAL_BANKS * 16) == 0) return true;
    (*retries)++;
  }
  return false;
}

static bool wp_stage(int wp, uint8_t* arena, uint32_t* tiles_bytes, uint16_t pal[ROM_WP_PAL_BANKS][16],
                     RomWpBase* bs, int* retries) {
  uint8_t* ta = arena;
  uint8_t* tb = arena + ROM_WP_TILES_MAX_BYTES;
  assert(ROM_WP_TILES_MAX_BYTES * 2 <= ARTBUF_BYTES);
  assert(wp >= 0 && wp < ROM_WP_COUNT);
  assert(arena != 0 && tiles_bytes != 0 && pal != 0 && bs != 0 && retries != 0);
  if (!wp_pass_map(wp, arena, retries)) return false;
  if (!wp_pass_tiles(wp, ta, tb, tiles_bytes, retries)) return false;
  if (!rom_wallpaper_base(&s_rw, wp, *tiles_bytes, bs)) return false;
  return wp_pass_pal(wp, pal, tb, retries);
}

/* One cell's tile expanded into s_wp_tile (15-bit masked), skipping a repeat of the last key. */
static bool wp_cell(const uint8_t* tiles, uint32_t nbytes, const RomWpBase* bs,
                    const uint16_t pal[ROM_WP_PAL_BANKS][16], uint16_t e, int tx, int ty, int32_t* last_key) {
  assert(last_key != 0);
  assert(tiles != 0 && bs != 0 && pal != 0);
  assert(tx >= 0 && tx < 20 && ty >= 0 && ty < 18);
  int32_t key = (int32_t)rom_wallpaper_cell_key(bs, e, tx, ty);
  if (key == *last_key) return true;
  if (!rom_wallpaper_expand_cell(tiles, nbytes, e, tx, ty, bs, pal, s_wp_tile)) return false;
  *last_key = key;
  uint32_t* wmk = (uint32_t*)(void*)s_wp_tile;
  for (int k = 0; k < 32; k++) wmk[k] &= 0x7FFF7FFFu;
  return true;
}

/* Blit one staged tile to (bx,by), rows x cols pixels, clipped to the rect [cx0,cx1) x [cy0,cy1). */
static void wp_blit(int bx, int by, int cx0, int cy0, int cx1, int cy1) {
  assert(cx0 <= cx1 && cy0 <= cy1);
  assert(cx0 >= 0 && cx1 <= 240 && cy0 >= 0 && cy1 <= 160);       /* inside the Mode-3 frame */
  for (int j = 0; j < 8; j++) {
    int py = by + j;
    if (py < cy0 || py >= cy1) continue;
    for (int i = 0; i < 8; i++) {
      int px = bx + i;
      if (px >= cx0 && px < cx1) vid_mem[py * 240 + px] = s_wp_tile[j * 8 + i];
    }
  }
}

static bool wp_paint(const uint8_t* tiles, uint32_t nbytes, const RomWpBase* bs,
                     const uint16_t pal[ROM_WP_PAL_BANKS][16], int cx0, int cy0, int cx1, int cy1) {
  assert(tiles != 0 && bs != 0 && pal != 0);
  assert(cx0 <= cx1 && cy0 <= cy1);
  int32_t last_key = -1;
  for (int ty = 0; ty < 18; ty++)
    for (int tx = 0; tx < 20; tx++) {
      int bx = BV_WP_X + tx * 8, by = BV_WP_Y + ty * 8;
      if (bx >= cx1 || bx + 8 <= cx0 || by >= cy1 || by + 8 <= cy0) continue;   /* outside the clip */
      if (!wp_cell(tiles, nbytes, bs, pal, s_wp_map[ty * 20 + tx], tx, ty, &last_key)) return false;
      wp_blit(bx, by, cx0, cy0, cx1, cy1);
    }
  return true;
}

/* A staged wallpaper stays in the arena (soft-held: any other owner may take it, which just
 * drops this cache) so clip repaints -- menu close, panel open, summary return -- cost no
 * SD reads. The header sits in the second half of the arena (the verify scratch `tb`). */
typedef struct {
  uint32_t magic, wp, epoch, nbytes;
  uint16_t pal[ROM_WP_PAL_BANKS][16];
  RomWpBase bs;
} WpHdr;
#define WP_MAGIC 0x57505F43u

static WpHdr* wp_hdr(uint8_t* arena) {
  assert(arena != 0);
  assert(((uintptr_t)arena & 3u) == 0);                 /* the header is word-accessed */
  return (WpHdr*)(void*)(arena + ROM_WP_TILES_MAX_BYTES);
}

/* The arena with `wp` staged, or NULL (grass fallback). Stages and soft-holds on a miss. */
static uint8_t* wp_acquire(int wp) {
  assert(wp >= 0 && wp < ROM_WP_COUNT);
  assert(s_status == RA_OK && s_rw.ok);
  uint8_t* arena = artbuf_cached(AB_WALLPAPER);
  if (arena && wp_hdr(arena)->magic == WP_MAGIC && wp_hdr(arena)->wp == (uint32_t)wp &&
      wp_hdr(arena)->epoch == artbuf_epoch) return arena;
  arena = artbuf_take(AB_WALLPAPER);
  if (!arena) { log_line("wp %d (rom): arena busy, grass fallback", wp); return 0; }
  wp_hdr(arena)->magic = 0;                                   /* partial stage = no cache */
  int retries = 0;
  uint32_t nbytes = 0;
  uint16_t pal[ROM_WP_PAL_BANKS][16];
  RomWpBase bs;
  if (!wp_stage(wp, arena, &nbytes, pal, &bs, &retries)) {
    log_line("wp %d (rom): unstable/out-of-range after %d re-decodes, grass fallback", wp, retries);
    artbuf_give(AB_WALLPAPER);
    return 0;
  }
  if (retries) log_line("wp %d (rom): %d re-decodes", wp, retries);
  WpHdr* h = wp_hdr(arena);
  memcpy(h->pal, pal, sizeof h->pal);
  h->bs = bs; h->nbytes = nbytes; h->wp = (uint32_t)wp; h->epoch = artbuf_epoch; h->magic = WP_MAGIC;
  artbuf_soft(AB_WALLPAPER);
  return arena;
}

bool romart_wallpaper_draw(int wp, int x, int y, int w, int h) {
  assert(w >= 0 && h >= 0);
  assert(s_status >= RA_NONE && s_status <= RA_UNSUPPORTED);
  assert(!s_rw.ok || ra_live());                       /* wallpaper data implies an open ROM */
  if (wp < 0 || wp >= ROM_WP_COUNT || s_status != RA_OK || !s_rw.ok) return false;   /* Walda ids -> grass */
  int cx0 = x > BV_WP_X ? x : BV_WP_X, cy0 = y > BV_WP_Y ? y : BV_WP_Y;
  int cx1 = x + w < BV_WP_X + BV_WP_W ? x + w : BV_WP_X + BV_WP_W;
  int cy1 = y + h < BV_WP_Y + BV_WP_H ? y + h : BV_WP_Y + BV_WP_H;
  if (cx0 >= cx1 || cy0 >= cy1) return true;                 /* nothing of the wallpaper in the clip */
  uint8_t* arena = wp_acquire(wp);
  if (!arena) return false;
  const WpHdr* hd = wp_hdr(arena);
  return wp_paint(arena, hd->nbytes, &hd->bs, hd->pal, cx0, cy0, cx1, cy1);
}
