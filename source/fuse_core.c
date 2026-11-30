/* NEW (pls-901). Pure C core of the fuser; see fuse_core.h. No tonc, no FatFs, no I/O. */
#include <assert.h>
#include <string.h>
#include "fuse_core.h"

#define HDR_BYTES   0xC0u
#define REC_MIN_OFF 0xC0u      /* the record sits past the GBA header (gbafix checksum) */
#define REC_ZERO_AT 8u         /* the 16 bytes after the magic are read as zero         */

static const uint8_t k_app_title[12] = { 'P','o','k','e','L','i','n','k','S','i','m', 0 };
static const uint8_t k_zeros[16];

static uint32_t rd32(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* The 256-entry zlib table (poly 0xEDB88320), 1 KiB of ROM. */
static const uint32_t k_crc_tab[256] = {
  0x00000000u, 0x77073096u, 0xEE0E612Cu, 0x990951BAu, 0x076DC419u, 0x706AF48Fu,
  0xE963A535u, 0x9E6495A3u, 0x0EDB8832u, 0x79DCB8A4u, 0xE0D5E91Eu, 0x97D2D988u,
  0x09B64C2Bu, 0x7EB17CBDu, 0xE7B82D07u, 0x90BF1D91u, 0x1DB71064u, 0x6AB020F2u,
  0xF3B97148u, 0x84BE41DEu, 0x1ADAD47Du, 0x6DDDE4EBu, 0xF4D4B551u, 0x83D385C7u,
  0x136C9856u, 0x646BA8C0u, 0xFD62F97Au, 0x8A65C9ECu, 0x14015C4Fu, 0x63066CD9u,
  0xFA0F3D63u, 0x8D080DF5u, 0x3B6E20C8u, 0x4C69105Eu, 0xD56041E4u, 0xA2677172u,
  0x3C03E4D1u, 0x4B04D447u, 0xD20D85FDu, 0xA50AB56Bu, 0x35B5A8FAu, 0x42B2986Cu,
  0xDBBBC9D6u, 0xACBCF940u, 0x32D86CE3u, 0x45DF5C75u, 0xDCD60DCFu, 0xABD13D59u,
  0x26D930ACu, 0x51DE003Au, 0xC8D75180u, 0xBFD06116u, 0x21B4F4B5u, 0x56B3C423u,
  0xCFBA9599u, 0xB8BDA50Fu, 0x2802B89Eu, 0x5F058808u, 0xC60CD9B2u, 0xB10BE924u,
  0x2F6F7C87u, 0x58684C11u, 0xC1611DABu, 0xB6662D3Du, 0x76DC4190u, 0x01DB7106u,
  0x98D220BCu, 0xEFD5102Au, 0x71B18589u, 0x06B6B51Fu, 0x9FBFE4A5u, 0xE8B8D433u,
  0x7807C9A2u, 0x0F00F934u, 0x9609A88Eu, 0xE10E9818u, 0x7F6A0DBBu, 0x086D3D2Du,
  0x91646C97u, 0xE6635C01u, 0x6B6B51F4u, 0x1C6C6162u, 0x856530D8u, 0xF262004Eu,
  0x6C0695EDu, 0x1B01A57Bu, 0x8208F4C1u, 0xF50FC457u, 0x65B0D9C6u, 0x12B7E950u,
  0x8BBEB8EAu, 0xFCB9887Cu, 0x62DD1DDFu, 0x15DA2D49u, 0x8CD37CF3u, 0xFBD44C65u,
  0x4DB26158u, 0x3AB551CEu, 0xA3BC0074u, 0xD4BB30E2u, 0x4ADFA541u, 0x3DD895D7u,
  0xA4D1C46Du, 0xD3D6F4FBu, 0x4369E96Au, 0x346ED9FCu, 0xAD678846u, 0xDA60B8D0u,
  0x44042D73u, 0x33031DE5u, 0xAA0A4C5Fu, 0xDD0D7CC9u, 0x5005713Cu, 0x270241AAu,
  0xBE0B1010u, 0xC90C2086u, 0x5768B525u, 0x206F85B3u, 0xB966D409u, 0xCE61E49Fu,
  0x5EDEF90Eu, 0x29D9C998u, 0xB0D09822u, 0xC7D7A8B4u, 0x59B33D17u, 0x2EB40D81u,
  0xB7BD5C3Bu, 0xC0BA6CADu, 0xEDB88320u, 0x9ABFB3B6u, 0x03B6E20Cu, 0x74B1D29Au,
  0xEAD54739u, 0x9DD277AFu, 0x04DB2615u, 0x73DC1683u, 0xE3630B12u, 0x94643B84u,
  0x0D6D6A3Eu, 0x7A6A5AA8u, 0xE40ECF0Bu, 0x9309FF9Du, 0x0A00AE27u, 0x7D079EB1u,
  0xF00F9344u, 0x8708A3D2u, 0x1E01F268u, 0x6906C2FEu, 0xF762575Du, 0x806567CBu,
  0x196C3671u, 0x6E6B06E7u, 0xFED41B76u, 0x89D32BE0u, 0x10DA7A5Au, 0x67DD4ACCu,
  0xF9B9DF6Fu, 0x8EBEEFF9u, 0x17B7BE43u, 0x60B08ED5u, 0xD6D6A3E8u, 0xA1D1937Eu,
  0x38D8C2C4u, 0x4FDFF252u, 0xD1BB67F1u, 0xA6BC5767u, 0x3FB506DDu, 0x48B2364Bu,
  0xD80D2BDAu, 0xAF0A1B4Cu, 0x36034AF6u, 0x41047A60u, 0xDF60EFC3u, 0xA867DF55u,
  0x316E8EEFu, 0x4669BE79u, 0xCB61B38Cu, 0xBC66831Au, 0x256FD2A0u, 0x5268E236u,
  0xCC0C7795u, 0xBB0B4703u, 0x220216B9u, 0x5505262Fu, 0xC5BA3BBEu, 0xB2BD0B28u,
  0x2BB45A92u, 0x5CB36A04u, 0xC2D7FFA7u, 0xB5D0CF31u, 0x2CD99E8Bu, 0x5BDEAE1Du,
  0x9B64C2B0u, 0xEC63F226u, 0x756AA39Cu, 0x026D930Au, 0x9C0906A9u, 0xEB0E363Fu,
  0x72076785u, 0x05005713u, 0x95BF4A82u, 0xE2B87A14u, 0x7BB12BAEu, 0x0CB61B38u,
  0x92D28E9Bu, 0xE5D5BE0Du, 0x7CDCEFB7u, 0x0BDBDF21u, 0x86D3D2D4u, 0xF1D4E242u,
  0x68DDB3F8u, 0x1FDA836Eu, 0x81BE16CDu, 0xF6B9265Bu, 0x6FB077E1u, 0x18B74777u,
  0x88085AE6u, 0xFF0F6A70u, 0x66063BCAu, 0x11010B5Cu, 0x8F659EFFu, 0xF862AE69u,
  0x616BFFD3u, 0x166CCF45u, 0xA00AE278u, 0xD70DD2EEu, 0x4E048354u, 0x3903B3C2u,
  0xA7672661u, 0xD06016F7u, 0x4969474Du, 0x3E6E77DBu, 0xAED16A4Au, 0xD9D65ADCu,
  0x40DF0B66u, 0x37D83BF0u, 0xA9BCAE53u, 0xDEBB9EC5u, 0x47B2CF7Fu, 0x30B5FFE9u,
  0xBDBDF21Cu, 0xCABAC28Au, 0x53B39330u, 0x24B4A3A6u, 0xBAD03605u, 0xCDD70693u,
  0x54DE5729u, 0x23D967BFu, 0xB3667A2Eu, 0xC4614AB8u, 0x5D681B02u, 0x2A6F2B94u,
  0xB40BBE37u, 0xC30C8EA1u, 0x5A05DF1Bu, 0x2D02EF8Du,
};

uint32_t fuse_crc32(uint32_t crc, const uint8_t* buf, uint32_t len) {
  uint32_t i;
  assert(buf != NULL || len == 0u);
  assert(k_crc_tab[1] == 0x77073096u);
  if (buf == NULL) return crc;
  crc = ~crc;
  for (i = 0; i < len; i++) crc = k_crc_tab[(crc ^ buf[i]) & 0xFFu] ^ (crc >> 8);
  return ~crc;
}

uint32_t fuse_app_crc(uint32_t crc, uint32_t pos, const uint8_t* buf, uint32_t len,
                      uint32_t rec_off) {
  uint32_t z0 = rec_off + REC_ZERO_AT, z1 = rec_off + FUSE_REC_BYTES;
  uint64_t cur = pos, end = (uint64_t)pos + len;
  assert(buf != NULL || len == 0u);
  assert(rec_off >= REC_MIN_OFF && rec_off <= 0xFFFFFFE0u);
  if (buf == NULL) return crc;
  while (cur < end) {                       /* at most three segments: before, zeroed, after */
    uint32_t n;
    if (cur < z0) {
      n = (uint32_t)((end < z0 ? end : z0) - cur);
      crc = fuse_crc32(crc, buf + (cur - pos), n);
    } else if (cur < z1) {
      n = (uint32_t)((end < z1 ? end : z1) - cur);
      assert(n <= sizeof k_zeros);
      crc = fuse_crc32(crc, k_zeros, n);
    } else {
      n = (uint32_t)(end - cur);
      crc = fuse_crc32(crc, buf + (cur - pos), n);
    }
    cur += n;
  }
  return crc;
}

FcStatus fuse_plan(const uint8_t magic[8], uint32_t app_len, uint32_t rec_off,
                   const uint8_t app_hdr[0xC0], const uint8_t rec_now[24],
                   uint32_t app_crc_seen, const uint8_t rom_hdr[0xC0], uint32_t rom_len,
                   FusePlan* out) {
  uint32_t rom_off;
  assert(out != NULL);
  assert(HDR_BYTES == 0xC0u);
  if (!magic || !app_hdr || !rec_now || !rom_hdr || !out) return FC_IO;
  if (memcmp(app_hdr + 0xA0, k_app_title, sizeof k_app_title) != 0) return FC_BAD_APP;
  if (app_len == 0u || rec_off < REC_MIN_OFF || (rec_off & 3u) != 0u ||
      rec_off > app_len || app_len - rec_off < FUSE_REC_BYTES) return FC_BAD_APP;
  if (memcmp(rec_now, magic, 8) != 0) return FC_BAD_APP;
  if (rd32(rec_now + 8) != 0u || rd32(rec_now + 12) != 0u) return FC_ALREADY_FUSED;
#ifndef MUT_STAMP
  if (rd32(rec_now + 16) != app_len || rd32(rec_now + 20) != app_crc_seen) return FC_BAD_APP;
#else
  (void)app_crc_seen;
  if (rd32(rec_now + 16) != app_len) return FC_BAD_APP;     /* planted-red: no CRC compare */
#endif
  if (rom_len != FUSE_ROM_BYTES) return FC_WRONG_SIZE;
  if (rom_identify(rom_hdr, rom_len, NULL) != ROM_ID_RETAIL) return FC_NOT_RETAIL;
  if (app_len > FUSE_LIMIT) return FC_TOO_BIG;
  rom_off = (app_len + (FUSE_ALIGN - 1u)) & ~(FUSE_ALIGN - 1u);
  if (rom_off > FUSE_LIMIT || rom_len > FUSE_LIMIT - rom_off ||
      FUSE_TAIL > FUSE_LIMIT - rom_off - rom_len) return FC_TOO_BIG;
  out->app_len = app_len;
  out->rec_off = rec_off;
  out->rom_off = rom_off;
  out->rom_len = rom_len;
  out->total   = rom_off + rom_len + FUSE_TAIL;
  assert(out->total <= FUSE_LIMIT && (out->rom_off % FUSE_ALIGN) == 0u);
  return FC_OK;
}

uint32_t fuse_span(const FusePlan* p, uint32_t pos, uint32_t max, FuseSrc* src,
                   uint32_t* src_off) {
  uint32_t end, rom_end, n;
  assert(p != NULL && src != NULL && src_off != NULL);
  assert(p->rom_off >= p->app_len);
  if (!p || !src || !src_off || pos >= p->total) return 0u;
  rom_end = p->rom_off + p->rom_len;
  if (pos < p->app_len)      { *src = FS_APP;  *src_off = pos;               end = p->app_len; }
  else if (pos < p->rom_off) { *src = FS_PAD;  *src_off = pos - p->app_len;  end = p->rom_off; }
  else if (pos < rom_end)    { *src = FS_ROM;  *src_off = pos - p->rom_off;  end = rom_end; }
  else                       { *src = FS_TAIL; *src_off = pos - rom_end;     end = p->total; }
  n = end - pos;
  return n < max ? n : max;
}

void fuse_patch(const FusePlan* p, uint32_t pos, uint8_t* buf, uint32_t len) {
  uint32_t i;
  assert(p != NULL);
  assert(buf != NULL || len == 0u);
  if (!p || !buf) return;
  for (i = 0; i < 8u; i++) {                /* record bytes +8..+15: offset, size (LE) */
    uint64_t at = (uint64_t)p->rec_off + REC_ZERO_AT + i;
    uint32_t v = (i < 4u) ? p->rom_off : p->rom_len;
    if (at >= pos && at - pos < len) buf[at - pos] = (uint8_t)(v >> (8u * (i & 3u)));
  }
}

/* Longest k <= n+1 with (tail[0..n) + b) ending in magic[0..k); 0 if none. */
static uint8_t scan_step(const FuseScan* s, const uint8_t magic[8], uint8_t b) {
  uint8_t w[8], k, j;
  uint8_t n = s->n;
  memcpy(w, s->tail, n);
  w[n] = b;
  for (k = (uint8_t)(n + 1u); k >= 1u; k--) {
    uint8_t base = (uint8_t)(n + 1u - k);
    for (j = 0; j < k && w[base + j] == magic[j]; j++) { }
    if (j == k) return k;
  }
  return 0u;
}

bool fuse_scan(FuseScan* s, const uint8_t magic[8], const uint8_t* buf, uint32_t len) {
  uint32_t i;
  assert(s != NULL && magic != NULL);
  assert(s->n < 8u);
  if (!s || !magic || (!buf && len)) return false;
  for (i = 0; i < len; i++) {
    uint8_t k = (buf[i] == magic[s->n]) ? (uint8_t)(s->n + 1u) : scan_step(s, magic, buf[i]);
    if (k == 8u) { memset(s, 0, sizeof *s); return true; }
    memcpy(s->tail, magic, k);              /* the matched prefix IS the state */
    s->n = k;
  }
  return false;
}
