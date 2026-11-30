/* ported verbatim from PokeDNA source/map_render.c L13-44, L45-144, L202-205, L207-234, L236-238 @ce6b63d4; removed: rd16 (L11, unused here), mr_lz77_range and the rest of map_render.c, the dangling mr_lz77_range comment (L146-151); renamed: none */
#include <string.h>
#include "rom_lz77.h"

uint32_t mr_lz77_size(const RomCtx* rom, uint32_t addr) {
  uint8_t h[4];
  if (!rom_read_at(rom, addr, h, 4)) return 0;
  if (h[0] != 0x10) return 0;                     /* LZ10 only */
  return (uint32_t)h[1] | ((uint32_t)h[2] << 8) | ((uint32_t)h[3] << 16);
}

#define MR_FNV_OFFSET 2166136261u
#define MR_FNV_PRIME  16777619u

/* Streaming LZ77 (LZ10) core, shared by mr_lz77_w() and mr_lz77_x(). Pulls the
 * compressed bytes through a window so a 16 MiB ROM on the SD is never fully
 * resident, and hard-caps every write to dst. When `out_consumed`/`out_hash`
 * are non-NULL, every consumed input byte -- the 4 header bytes included --
 * is folded into an FNV-1a running hash and counted, so the caller learns the
 * EXACT compressed span this decode actually read (BACKLOG #103 step 4).
 *
 * BACKLOG #103 (speed): the hash is folded over each window CHUNK as it is retired (every
 * byte of a chunk is consumed by then) instead of byte-by-byte inside the token loop, and a
 * flag byte whose eight tokens cannot reach a window refill or the output cap (>= 16 input
 * bytes left in the window, >= 8*18 output bytes left) is decoded without any per-byte bound
 * test. The slow per-token path below is the original and handles every flag byte near a
 * refill or the end of the output. The sequence of window reads, the consumed span, the hash,
 * the bytes written and every failure return are identical to the byte-at-a-time decoder
 * when `win` does not overlap dst[0,size) -- every caller guarantees this or rejects
 * n != size first; an overlapping window can only change the hash toward a false reject,
 * never accept garbage (tests/host_lz77_diff_test.c holds the original as the reference). */
static inline uint32_t mr_fnv_fold(uint32_t hash, const uint8_t* p, uint32_t n) {
  while (n--) { hash ^= *p++; hash *= MR_FNV_PRIME; }
  return hash;
}


static uint32_t lz77_run(const RomCtx* rom, uint32_t addr, uint8_t* dst, uint32_t dst_cap,
                         uint8_t* win, uint32_t win_bytes,
                         uint32_t* out_consumed, uint32_t* out_hash) {
  uint8_t h[4];
  if (!rom_read_at(rom, addr, h, 4)) return 0;
  if (h[0] != 0x10) return 0;                     /* LZ10 only */
  uint32_t size = (uint32_t)h[1] | ((uint32_t)h[2] << 8) | ((uint32_t)h[3] << 16);
  if (!size || !dst || size > dst_cap) return 0;
  if (win_bytes && !win) return 0;

  int track = (out_consumed || out_hash) ? 1 : 0;
  uint32_t hash = MR_FNV_OFFSET;
  uint32_t consumed = 4;
  if (track) hash = mr_fnv_fold(hash, h, 4);

  uint8_t stack_buf[64];
  uint8_t* buf = win_bytes ? win : stack_buf;
  uint32_t buf_cap = win_bytes ? win_bytes : (uint32_t)sizeof stack_buf;
  const uint8_t* p = buf;                         /* the window holds [buf, pend); p is the cursor */
  const uint8_t* pend = buf;
  uint32_t src = addr + 4;
  uint32_t out = 0;
  /* LZ10 all-literal upper bound on the compressed span: 4 header bytes + `size`
   * literal bytes + one flag byte per (up to) 8 literals, PLUS one more byte
   * (BACKLOG #103 F4, review-opus LOW): a stream whose FINAL token is a
   * back-reference clamped by `len > size - out` (this decoder's own clamp,
   * a few lines below) still spends its full 2-byte back-reference token in
   * the compressed stream even though it produces fewer than `len` output
   * bytes -- the plain `size / 8` flag-byte count alone under-covers that
   * token's own bytes by one in the worst case. An over-read past this bound
   * can never be needed to decode a well-formed stream. */
  uint32_t span_end = addr + 4 + size + 1u + (size + 7u) / 8u;
  uint32_t img_end = ROM_BASE + rom->size;

  /* one byte of compressed input, buffered; a refill retires the whole current chunk */
  #define NEXT(v) do {                                                        \
      if (p == pend) {                                                        \
        uint32_t remain_span = (src < span_end) ? (span_end - src) : 0u;      \
        uint32_t remain_img  = (src < img_end)  ? (img_end - src)  : 0u;      \
        uint32_t want = buf_cap;                                              \
        if (remain_span < want) want = remain_span;                           \
        if (remain_img  < want) want = remain_img;                            \
        if (!want) return 0;                                                  \
        if (track) { hash = mr_fnv_fold(hash, buf, (uint32_t)(p - buf));      \
                     consumed += (uint32_t)(p - buf); }                       \
        if (!rom_read_at(rom, src, buf, want)) return 0;                      \
        p = buf; pend = buf + want; src += want;                              \
      }                                                                       \
      (v) = *p++;                                                             \
    } while (0)

  while (out < size) {
    uint8_t flags;
    NEXT(flags);
    if ((uint32_t)(pend - p) >= 16u && size - out >= 144u) {
      /* eight tokens, at most 16 input bytes and 144 output bytes: nothing below can need a
       * refill or a clamp. */
      for (uint32_t m = 0x80u; m; m >>= 1) {
        if (flags & m) {
          uint32_t b1 = p[0], b2 = p[1];
          p += 2;
          uint32_t len  = (b1 >> 4) + 3u;
          uint32_t disp = (((b1 & 0x0Fu) << 8) | b2) + 1u;
          if (disp > out) return 0;               /* reference before the start */
          uint8_t* d = dst + out;
          const uint8_t* from = d - disp;
          out += len;
          /* byte-wise on purpose: overlapping runs are legal and common */
          do { *d++ = *from++; } while (--len);
        } else {
          dst[out++] = *p++;
        }
      }
      continue;
    }
    for (int bit = 0; bit < 8 && out < size; bit++) {
      if (flags & (0x80 >> bit)) {
        uint8_t b1, b2;
        NEXT(b1); NEXT(b2);
        uint32_t len  = (uint32_t)(b1 >> 4) + 3;
        uint32_t disp = ((uint32_t)(b1 & 0x0F) << 8 | b2) + 1;
        if (disp > out) return 0;                 /* reference before the start */
        if (len > size - out) len = size - out;
        uint32_t from = out - disp;
        /* byte-wise on purpose: overlapping runs are legal and common */
        for (uint32_t k = 0; k < len; k++) dst[out + k] = dst[from + k];
        out += len;
      } else {
        uint8_t lit;
        NEXT(lit);
        dst[out++] = lit;
      }
    }
  }
  #undef NEXT
  if (track) { hash = mr_fnv_fold(hash, buf, (uint32_t)(p - buf)); consumed += (uint32_t)(p - buf); }
  if (out_consumed) *out_consumed = consumed;
  if (out_hash) *out_hash = hash;
  return out;
}

uint32_t mr_lz77_w(const RomCtx* rom, uint32_t addr, uint8_t* dst, uint32_t dst_cap,
                   uint8_t* win, uint32_t win_bytes) {
  return lz77_run(rom, addr, dst, dst_cap, win, win_bytes, 0, 0);
}

uint32_t mr_lz77_x(const RomCtx* rom, uint32_t addr, uint8_t* dst, uint32_t dst_cap,
                   uint8_t* win, uint32_t win_bytes, uint32_t* consumed, uint32_t* in_hash) {
  uint32_t c = 0, hv = 0;
  uint32_t n = lz77_run(rom, addr, dst, dst_cap, win, win_bytes, &c, &hv);
  if (consumed) *consumed = n ? c : 0;
  if (in_hash)  *in_hash  = n ? hv : 0;
  return n;
}

bool mr_hash_span(const RomCtx* rom, uint32_t addr, uint32_t len,
                  uint8_t* win, uint32_t win_bytes, uint32_t* out_hash) {
  if (!rom || !len) return false;
  if (win_bytes && !win) return false;

  uint8_t stack_buf[64];
  uint8_t* buf = win_bytes ? win : stack_buf;
  uint32_t buf_cap = win_bytes ? win_bytes : (uint32_t)sizeof stack_buf;
  uint32_t hash = MR_FNV_OFFSET;
  uint32_t src = addr, remaining = len;
  while (remaining) {
    uint32_t chunk = (remaining < buf_cap) ? remaining : buf_cap;
    if (!rom_read_at(rom, src, buf, chunk)) return false;
    for (uint32_t i = 0; i < chunk; i++) { hash ^= buf[i]; hash *= MR_FNV_PRIME; }
    src += chunk; remaining -= chunk;
  }
  if (out_hash) *out_hash = hash;
  return true;
}

uint32_t mr_lz77(const RomCtx* rom, uint32_t addr, uint8_t* dst, uint32_t dst_cap) {
  return mr_lz77_w(rom, addr, dst, dst_cap, 0, 0);
}
