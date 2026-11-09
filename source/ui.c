#include "ui.h"
#include <string.h>
#include "ui_font.h"   /* our proportional 5x7 face (ported from PokeDNA) */
#include "ui_ascii.h"  /* UTF-8 collapse shared by pnext() below */

/* libtonc's RGB15() is an INLINE function, so it can't initialise a const table.
 * C15 is the same BGR555 pack as a constant expression (channels are disjoint
 * bit fields, so | == +). Use it for compile-time colours. */
#define C15(r, g, b) ((u16)((r) | ((g) << 5) | ((b) << 10)))

/* ======================================================================== *
 *  Palette table (RGB15) — verbatim from design/spec/THEME-TOKENS.md.
 *  Do NOT paste 8-bit hex here: these are the 0..31-per-channel triples.
 * ======================================================================== */
const Theme g_palettes[PAL_COUNT] = {
  [PAL_SAPPHIRE] = {
    .bg=C15(1,2,5),   .panel=C15(2,5,10),  .panel2=C15(2,4,9),   .line=C15(3,8,15),
    .border=C15(6,13,25), .text=C15(28,29,31), .dim=C15(15,19,24), .accent=C15(10,25,28),
    .accent2=C15(6,17,27), .gold=C15(31,25,12), .ok=C15(12,27,19), .warn=C15(31,25,11),
    .danger=C15(31,13,13), .sel=C15(4,10,17), .selText=C15(28,30,31), .dir=C15(15,25,31),
  },
  [PAL_EMERALD] = {
    .bg=C15(1,3,2),   .panel=C15(2,7,4),   .panel2=C15(2,5,4),   .line=C15(3,9,6),
    .border=C15(4,13,8), .text=C15(28,30,29), .dim=C15(15,21,18), .accent=C15(11,28,19),
    .accent2=C15(7,22,14), .gold=C15(28,23,11), .ok=C15(11,28,19), .warn=C15(29,22,8),
    .danger=C15(31,11,10), .sel=C15(4,13,8), .selText=C15(28,31,29), .dir=C15(12,27,23),
  },
  [PAL_RUBY] = {
    .bg=C15(5,1,1),   .panel=C15(11,3,4),  .panel2=C15(9,2,3),   .line=C15(15,5,5),
    .border=C15(23,7,5), .text=C15(31,28,28), .dim=C15(24,19,17), .accent=C15(29,20,9),
    .accent2=C15(28,14,7), .gold=C15(29,23,9), .ok=C15(15,25,13), .warn=C15(31,21,9),
    .danger=C15(31,11,10), .sel=C15(17,5,4), .selText=C15(31,29,28), .dir=C15(31,22,15),
  },
  [PAL_INDIGO] = {
    .bg=C15(2,1,5),   .panel=C15(5,4,10),  .panel2=C15(4,3,9),   .line=C15(7,5,14),
    .border=C15(13,9,25), .text=C15(29,28,31), .dim=C15(20,17,25), .accent=C15(22,18,31),
    .accent2=C15(17,12,27), .gold=C15(31,25,12), .ok=C15(13,27,21), .warn=C15(31,25,11),
    .danger=C15(31,13,13), .sel=C15(8,5,16), .selText=C15(30,28,31), .dir=C15(24,19,31),
  },
  [PAL_DMG] = {
    .bg=C15(2,5,2),   .panel=C15(4,10,4),  .panel2=C15(4,9,4),   .line=C15(7,13,3),
    .border=C15(17,21,2), .text=C15(24,27,13), .dim=C15(15,19,7), .accent=C15(19,23,2),
    .accent2=C15(17,21,2), .gold=C15(25,28,13), .ok=C15(19,23,2), .warn=C15(25,28,13),
    .danger=C15(28,11,7), .sel=C15(17,21,2), .selText=C15(2,5,2), .dir=C15(22,26,9),
  },
  [PAL_MIDNIGHT] = {
    .bg=C15(1,1,2),   .panel=C15(2,3,6),   .panel2=C15(1,3,5),   .line=C15(3,6,9),
    .border=C15(5,9,13), .text=C15(27,28,29), .dim=C15(13,16,19), .accent=C15(8,25,29),
    .accent2=C15(4,18,24), .gold=C15(31,25,12), .ok=C15(10,27,19), .warn=C15(31,25,11),
    .danger=C15(31,13,13), .sel=C15(3,7,10), .selText=C15(28,30,31), .dir=C15(15,26,31),
  },
  [PAL_PAPER] = {
    .bg=C15(28,27,25), .panel=C15(30,30,29), .panel2=C15(30,29,27), .line=C15(26,25,21),
    .border=C15(24,22,17), .text=C15(6,5,4), .dim=C15(17,15,12), .accent=C15(23,7,5),
    .accent2=C15(22,10,5), .gold=C15(22,16,5), .ok=C15(8,17,9), .warn=C15(24,15,3),
    .danger=C15(23,7,5), .sel=C15(6,5,4), .selText=C15(30,30,29), .dir=C15(15,11,5),
  },
};

Theme   g_theme;                 /* active colours (copied from g_palettes)   */
Style   g_style   = ST_POCKET;   /* active chrome                             */
Palette g_palette = PAL_SAPPHIRE;/* active palette index                      */

static const char* PAL_NAMES[PAL_COUNT] =
  { "Sapphire", "Emerald", "Ruby", "Indigo", "Game Boy", "Midnight", "Paper" };
static const char* STYLE_NAMES[ST_COUNT] =
  { "Pocket OS", "Cartridge", "Terminal", "LCD" };
static const char* ML_NAMES[ML_COUNT] =
  { "List", "D-Pad", "4-Box" };

const char* ui_palette_name(Palette p)   { return (p < PAL_COUNT) ? PAL_NAMES[p]   : "?"; }
const char* ui_style_name(Style s)       { return (s < ST_COUNT)  ? STYLE_NAMES[s] : "?"; }
const char* ui_menu_layout_name(MenuLayout m) { return (m < ML_COUNT) ? ML_NAMES[m] : "?"; }

void ui_set_palette(Palette p) {
  if (p >= PAL_COUNT) p = PAL_SAPPHIRE;
  g_palette = p;
  g_theme   = g_palettes[p];
  tte_set_paper(g_theme.bg);
}
void ui_set_style(Style s) { g_style = (s < ST_COUNT) ? s : ST_POCKET; }

void ui_init(void) {
  REG_DISPCNT = DCNT_MODE3 | DCNT_BG2;
  tte_init_bmp(DCNT_MODE3, &sys8Font, NULL);  /* fixed 8x8 font on the M3 bitmap */
  ui_set_palette(g_palette);                  /* default palette until config loads */
}

void ui_clear(void) {
  m3_fill(UI_BG);
}

/* ---- small colour helpers (for the style overlays) ---------------------- */
static inline u16 col_scale(u16 c, int num, int den) {   /* darken: each ch * num/den */
  int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
  return C15(r * num / den, g * num / den, b * num / den);
}

/* ---- panels ------------------------------------------------------------- */
void ui_panel(int x, int y, int w, int h, u16 fill, u16 border) {
  m3_rect(x, y, x + w, y + h, fill);
  switch (g_style) {
    case ST_CARTRIDGE:                                   /* double frame: gold + inner */
      m3_frame(x, y, x + w - 1, y + h - 1, g_theme.gold);
      m3_frame(x + 2, y + 2, x + w - 3, y + h - 3, border);
      break;
    case ST_TERMINAL:                                    /* 1px accent outline         */
      m3_frame(x, y, x + w - 1, y + h - 1, g_theme.accent);
      break;
    case ST_LCD:                                         /* 2px dim border             */
      m3_frame(x, y, x + w - 1, y + h - 1, g_theme.dim);
      m3_frame(x + 1, y + 1, x + w - 2, y + h - 2, g_theme.dim);
      break;
    case ST_POCKET:
    default:
      m3_frame(x, y, x + w - 1, y + h - 1, border);
      break;
  }
}

void ui_hline(int x, int y, int w, u16 color) {
  m3_line(x, y, x + w - 1, y, color);
}

void ui_text(int x, int y, u16 ink, const char* s) {
  tte_set_ink(ink);
  tte_set_pos(x, y);
  tte_write(s);
}

/* small right-pointing triangle (Cartridge list cursor), tip at right-centre */
static void tri_right(int x, int y, u16 c) {
  for (int r = 0; r < 7; r++) {
    int d = (r > 3) ? (r - 3) : (3 - r);
    m3_line(x, y + r, x + (3 - d), y + r, c);
  }
}

void ui_text_sel(int x, int y, int w, bool selected, u16 ink, const char* s) {
  u16 tcol = ink;
  int tx = x + 1;
  if (selected) {
    switch (g_style) {
      case ST_TERMINAL:
      case ST_LCD:                                        /* hard invert */
        m3_rect(x, y, x + w, y + UI_ROW_H, g_theme.accent);
        tcol = g_theme.bg;
        break;
      case ST_CARTRIDGE:                                  /* gold pointer + accent text */
        m3_rect(x, y, x + w, y + UI_ROW_H, g_theme.sel);
        tri_right(x + 1, y + 1, g_theme.gold);
        tcol = g_theme.accent;
        tx = x + 8;
        break;
      case ST_POCKET:
      default:
        m3_rect(x, y, x + w, y + UI_ROW_H, g_theme.sel);
        tcol = g_theme.selText;
        break;
    }
  }
  tte_set_ink(tcol);
  tte_set_pos(tx, y);
  tte_write(s);
}

/* ---- grid / card focus cue (drawn on top) ------------------------------- */
void ui_cursor(int x, int y, int w, int h) {
  u16 a = g_theme.accent, gold = g_theme.gold;
  switch (g_style) {
    case ST_CARTRIDGE:                                    /* 2px gold frame */
      m3_frame(x, y, x + w - 1, y + h - 1, gold);
      m3_frame(x + 1, y + 1, x + w - 2, y + h - 2, gold);
      break;
    case ST_LCD:                                          /* 2px accent block */
      m3_frame(x, y, x + w - 1, y + h - 1, a);
      m3_frame(x + 1, y + 1, x + w - 2, y + h - 2, a);
      break;
    case ST_TERMINAL: {                                   /* accent corner brackets */
      int L = 5;
      m3_line(x, y, x + L, y, a);                 m3_line(x, y, x, y + L, a);
      m3_line(x + w - 1 - L, y, x + w - 1, y, a); m3_line(x + w - 1, y, x + w - 1, y + L, a);
      m3_line(x, y + h - 1, x + L, y + h - 1, a); m3_line(x, y + h - 1 - L, x, y + h - 1, a);
      m3_line(x + w - 1 - L, y + h - 1, x + w - 1, y + h - 1, a);
      m3_line(x + w - 1, y + h - 1 - L, x + w - 1, y + h - 1, a);
      break; }
    case ST_POCKET:
    default:
      m3_frame(x, y, x + w - 1, y + h - 1, a);
      break;
  }
}

/* ---- full-screen style overlay (call last in a frame's draw) ------------- *
 * Reads back the framebuffer and darkens pixels in place, so text under the
 * overlay stays legible (no solid clobbering). Only runs on `dirty` redraws. */
void ui_overlay(void) {
  if (g_style == ST_TERMINAL) {                 /* CRT scanlines: dim every 2nd row */
    for (int y = 14; y < 147; y += 2)
      for (int x = 1; x < 239; x++)
        m3_mem[y][x] = col_scale(m3_mem[y][x], 11, 16);
  } else if (g_style == ST_LCD) {               /* dot-matrix lattice: faint dot / 4px */
    for (int y = 2; y < 160; y += 4)
      for (int x = 2; x < 240; x += 4)
        m3_mem[y][x] = col_scale(m3_mem[y][x], 12, 16);
  }
}

/* true if (px,py) is on the Mode-3 screen; m3_plot has no clipping of its own, so
 * off-screen icon pixels (e.g. mid-slide trade animation) would smear onto the
 * wrong scanline without this guard. */
static inline bool px_on_screen(int px, int py) {
  return (unsigned)px < 240u && (unsigned)py < 160u;
}

void ui_icon32(int x, int y, const u16* icon) {
  if (!icon) return;
  for (int j = 0; j < 32; j++) {
    for (int i = 0; i < 32; i++) {
      u16 p = icon[j * 32 + i];
      if ((p & 0x8000) && px_on_screen(x + i, y + j)) m3_plot(x + i, y + j, (u16)(p & 0x7FFF));
    }
  }
}

void ui_icon32_grey(int x, int y, const u16* icon) {
  if (!icon) return;
  for (int j = 0; j < 32; j++) {
    for (int i = 0; i < 32; i++) {
      u16 p = icon[j * 32 + i];
      if (!(p & 0x8000)) continue;
      if (!px_on_screen(x + i, y + j)) continue;
      int r = p & 31, g = (p >> 5) & 31, b = (p >> 10) & 31;
      int lum = (r * 77 + g * 150 + b * 29) >> 8;   /* luma, 0..31 */
      lum = (lum * 5) >> 3;                          /* dim to ~62% = clearly "off" */
      m3_plot(x + i, y + j, (u16)C15(lum, lum, lum));
    }
  }
}

void ui_icon16(int x, int y, const u16* icon) {
  if (!icon) return;
  for (int j = 0; j < 16; j++) {
    for (int i = 0; i < 16; i++) {
      u16 p = icon[(j * 2) * 32 + (i * 2)];   /* subsample the 32x32 source */
      if ((p & 0x8000) && px_on_screen(x + i, y + j)) m3_plot(x + i, y + j, (u16)(p & 0x7FFF));
    }
  }
}

/* LCD monochrome: quantize luma to the palette's 4-shade ramp bg<panel<dim<accent */
static u16 mono_ramp(int lum) {
  if (lum < 8)  return g_theme.bg;
  if (lum < 16) return g_theme.panel;
  if (lum < 24) return g_theme.dim;
  return g_theme.accent;
}
void ui_icon32_mono(int x, int y, const u16* icon) {
  if (!icon) return;
  for (int j = 0; j < 32; j++) {
    for (int i = 0; i < 32; i++) {
      u16 p = icon[j * 32 + i];
      if (!(p & 0x8000)) continue;
      if (!px_on_screen(x + i, y + j)) continue;
      int r = p & 31, g = (p >> 5) & 31, b = (p >> 10) & 31;
      m3_plot(x + i, y + j, mono_ramp((r * 77 + g * 150 + b * 29) >> 8));
    }
  }
}
void ui_icon16_mono(int x, int y, const u16* icon) {
  if (!icon) return;
  for (int j = 0; j < 16; j++) {
    for (int i = 0; i < 16; i++) {
      u16 p = icon[(j * 2) * 32 + (i * 2)];
      if (!(p & 0x8000)) continue;
      if (!px_on_screen(x + i, y + j)) continue;
      int r = p & 31, g = (p >> 5) & 31, b = (p >> 10) & 31;
      m3_plot(x + i, y + j, mono_ramp((r * 77 + g * 150 + b * 29) >> 8));
    }
  }
}

void ui_truncate(char* out, const char* in, int max_cols) {
  if (max_cols < 1) { out[0] = 0; return; }
  int cols = 0, i = 0, o = 0, last_start = 0;
  while (in[i] && cols < max_cols) {
    unsigned char c = (unsigned char)in[i];
    if ((c & 0xC0) != 0x80) { last_start = o; cols++; }  /* UTF-8 lead = new col */
    out[o++] = in[i++];
  }
  if (in[i]) {                 /* more remained -> turn the last column into '~' */
    o = last_start;
    out[o++] = '~';
  }
  out[o] = 0;
}

/* ported verbatim from PokeDNA source/ui.c L129-131 @ce6b63d4; removed: nothing; renamed: nothing */
void ui_fill_rect(int x, int y, int w, int h, u16 color) {
  m3_rect(x, y, x + w, y + h, color);
}

/* ported verbatim from PokeDNA source/ui.c L338-410 @ce6b63d4; removed: nothing; renamed: nothing (UI_SCR_W/H come from ui.h) */
#define PGLYPH(c) (&ui_font_bits[((unsigned)(c) - 32) * 8])
#define PADV(c)   (ui_font_w[(unsigned)(c) - 32])

/* Map any byte onto a drawable glyph. Gen-3 name tables are plain ASCII once
 * decoded, but a corrupt save can hand us anything, and drawing a random 8 KB
 * past the table would be a lot worse than printing '?'. */
static inline unsigned pchar(unsigned char c) {
  return (c >= 32 && c <= 127) ? c : (unsigned)'?';
}

/* Next glyph, advancing `*ps` past the bytes it consumed. BACKLOG #222: this walk moved
 * to source/ui_ascii.c (ui_ascii_next, pure C, no tonc headers) so the exact same
 * collapse also backs the bounded ui_text()/ui_text_sel() above -- one definition, not
 * two that could drift. See ui_ascii.h for the full contract. */
static unsigned pnext(const char** ps) {
  return ui_ascii_next(ps);
}

int ui_ptext_w(const char* s) {
  int w = 0;
  while (*s) w += PADV(pnext(&s));
  return w;
}

int ui_ptext(int x, int y, u16 ink, const char* s) {
  while (*s) {
    unsigned c = pnext(&s);
    const unsigned char* gl = PGLYPH(c);
    for (int r = 0; r < 8; r++) {
      int py = y + r;
      if ((unsigned)py >= (unsigned)UI_SCR_H) continue;
      unsigned bits = gl[r];
      u16* row = &vid_mem[py * UI_SCR_W];
      while (bits) {
        int col = 0;
        while (!((bits >> col) & 1u)) col++;      /* lowest set bit = leftmost ink */
        bits &= ~(1u << col);
        int px = x + col;
        if ((unsigned)px < (unsigned)UI_SCR_W) row[px] = ink;
      }
    }
    x += PADV(c);
  }
  return x;
}

int ui_ptext_fit(int x, int y, int maxw, u16 ink, const char* s) {
  int full = ui_ptext_w(s);
  if (full <= maxw) return ui_ptext(x, y, ink, s) - x;

  /* Does not fit: keep as many glyphs as leave room for the '~' marker. Byte offsets are
   * taken BEFORE each glyph so a two-byte sequence is never cut in half. */
  int tw = PADV((unsigned)'~');
  const char* p = s;
  int w = 0;
  while (*p) {
    const char* q = p;
    int a = PADV(pnext(&p));
    if (w + a + tw > maxw) { p = q; break; }
    w += a;
  }
  int n = (int)(p - s);
  char buf[64];
  if (n > (int)sizeof buf - 2) n = (int)sizeof buf - 2;
  for (int i = 0; i < n; i++) buf[i] = s[i];
  buf[n] = '~';
  buf[n + 1] = 0;
  return ui_ptext(x, y, ink, buf) - x;
}

int ui_ptext_right(int right, int y, u16 ink, const char* s) {
  return ui_ptext(right - ui_ptext_w(s), y, ink, s);
}

/* ported verbatim from PokeDNA source/ui.c L602-618 @ce6b63d4; removed: nothing; renamed: nothing */
/* Clip a label to `maxw` px WITHOUT ui_ptext_fit's '~' marker: on a 22 px chip the
 * marker would eat a third of the label ("MA~"); a clean prefix ("MAG") reads better. */
static void chip_label(char t[12], const char* name, int maxw) {
  int n = 0;
  while (name[n] && n < 11) {
    t[n] = name[n]; t[n + 1] = 0;
    if (ui_ptext_w(t) > maxw) { t[n] = 0; break; }
    n++;
  }
}

void ui_name_chip(int x, int y, int w, int h, u16 bg, u16 ink, const char* name) {
  ui_fill_rect(x, y, w, h, bg);
  m3_frame(x, y, x + w - 1, y + h - 1, UI_BORDER);
  char t[12]; t[0] = 0; chip_label(t, name, w - 4);
  ui_ptext(x + 2, y + (h - 8) / 2 + 1, ink, t);
}
