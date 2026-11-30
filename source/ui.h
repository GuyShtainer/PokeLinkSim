#ifndef UI_H
#define UI_H

#include <tonc.h>
#include <stdbool.h>

/* Bitmap (Mode 3) UI helper layer: filled panels, bordered boxes, colored text,
 * and a solid selection-highlight bar. Text still goes through libtonc TTE
 * (tte_write/tte_set_ink/tte_set_pos), but is rendered into the Mode 3 bitmap.
 * Initialise the mode + TTE in main (see ui_init).
 *
 * Look & feel is driven by TWO orthogonal, persisted axes (see design/spec/):
 *   Palette (7)  = the 16 RGB15 colour tokens below (g_palettes[]).
 *   Style   (4)  = chrome/rendering (panels, selection, cursor, overlay, icons).
 * ui_panel()/ui_text_sel()/ui_cursor()/ui_overlay() branch on the active style so
 * screen code stays style-agnostic; the legacy UI_* names resolve to the active
 * palette at runtime, so every existing screen is re-themed with no edit. */

#define UI_SCR_W   240
#define UI_SCR_H   160
#define UI_ROW_H   8            /* sys8 font line height (px)                   */
#define UI_COLS    30           /* 240/8 fixed-width columns                    */

/* ---- Palette: 16 colour tokens (RGB15). 7 palettes defined in ui.c. ------- */
typedef struct {
  u16 bg;        /* screen background                       */
  u16 panel;     /* content panel fill                      */
  u16 panel2;    /* app-bar / hint-bar fill                 */
  u16 line;      /* panel/divider border (dim)              */
  u16 border;    /* brighter accent border                  */
  u16 text;      /* primary text                            */
  u16 dim;       /* secondary / dim text                    */
  u16 accent;    /* headers / highlight accent              */
  u16 accent2;   /* secondary accent                        */
  u16 gold;      /* Cartridge-style frame / marker          */
  u16 ok;        /* good / green                            */
  u16 warn;      /* warning / orange                        */
  u16 danger;    /* danger / red (no-backup etc)            */
  u16 sel;       /* selection highlight bar (list)          */
  u16 selText;   /* text on the highlight bar               */
  u16 dir;       /* directory rows                          */
} Theme;

typedef enum { PAL_SAPPHIRE, PAL_EMERALD, PAL_RUBY, PAL_INDIGO,
               PAL_DMG, PAL_MIDNIGHT, PAL_PAPER, PAL_COUNT } Palette;

typedef enum { ST_POCKET, ST_CARTRIDGE, ST_TERMINAL, ST_LCD, ST_COUNT } Style;

typedef enum { ML_LIST, ML_DPAD, ML_QUAD, ML_COUNT } MenuLayout;

extern Theme        g_theme;            /* active colours (a copy of g_palettes[g_palette]) */
extern Style        g_style;            /* active chrome                                    */
extern Palette      g_palette;          /* active palette index                             */
extern const Theme  g_palettes[PAL_COUNT];

const char* ui_palette_name(Palette p);
const char* ui_style_name(Style s);
const char* ui_menu_layout_name(MenuLayout m);

void ui_set_palette(Palette p);         /* copies g_palettes[p] into g_theme + sets paper   */
void ui_set_style(Style s);

/* Legacy palette tokens -> active theme (read at runtime). Every existing screen
 * is themed for free. Mapping mirrors design/spec/THEME-TOKENS.md ("ui.h role"). */
#define UI_BG       (g_theme.bg)
#define UI_PANEL    (g_theme.panel)
#define UI_BORDER   (g_theme.line)
#define UI_TEXT     (g_theme.text)
#define UI_DIM      (g_theme.dim)
#define UI_TITLE    (g_theme.accent)
#define UI_SEL      (g_theme.sel)
#define UI_SELTEXT  (g_theme.selText)
#define UI_OK       (g_theme.ok)
#define UI_WARN     (g_theme.warn)
#define UI_DANGER   (g_theme.danger)
#define UI_DIRCLR   (g_theme.dir)
#define UI_SAVECLR  (g_theme.text)

/* Switch to Mode 3 and init bitmap TTE with the fixed 8x8 system font. */
void ui_init(void);

/* Clear the whole screen to UI_BG. */
void ui_clear(void);

/* Filled rectangle with a border. Style-aware: Pocket = 1px `border`; Cartridge =
 * double gold+`border` frame; Terminal = 1px `accent`; LCD = 2px `dim`. */
void ui_panel(int x, int y, int w, int h, u16 fill, u16 border);
/* Only the frame of ui_panel (no fill): recolours a border without repainting the contents. */
void ui_panel_frame(int x, int y, int w, int h, u16 border);

/* A horizontal divider line at pixel row y, from x..x+w. */
void ui_hline(int x, int y, int w, u16 color);

/* Draw text at pixel (x,y) in colour `ink`. */
void ui_text(int x, int y, u16 ink, const char* s);

/* Draw a list row of width `w` px at (x,y). When `selected`, applies the active
 * style's selection treatment (Pocket `sel` bar / Cartridge gold pointer /
 * Terminal+LCD hard invert) and keeps text legible; else draws in `ink`. */
void ui_text_sel(int x, int y, int w, bool selected, u16 ink, const char* s);

/* Style-aware focus cue for a grid cell / card, drawn ON TOP so a fill can't hide
 * it: Pocket = accent outline; Cartridge = 2px gold frame; Terminal = accent
 * corner brackets; LCD = 2px accent block. */
void ui_cursor(int x, int y, int w, int h);

/* Style-aware full-screen overlay, called once at the end of a frame's draw:
 * Terminal = subtle scanlines; LCD = faint dot-grid; Pocket/Cartridge = none. */
void ui_overlay(void);

/* Blit a Pokemon icon at (x,y). Source data is 32x32; each pixel is a u16:
 * 0 = transparent, else 0x8000 | RGB15 (see tools/gen_icons.py). ui_icon16
 * subsamples every other pixel for a half-size draw. NULL is a no-op. */
void ui_icon32(int x, int y, const u16* icon);
void ui_icon16(int x, int y, const u16* icon);

/* Like ui_icon32 but desaturated + dimmed — marks a "not chosen" Pokemon. */
void ui_icon32_grey(int x, int y, const u16* icon);

/* LCD style: quantize each source pixel's luma to the palette's 4-shade ramp
 * (bg -> panel -> dim -> accent) for the monochrome dot-matrix look. */
void ui_icon32_mono(int x, int y, const u16* icon);
void ui_icon16_mono(int x, int y, const u16* icon);

/* Copy `in` into `out` clamped to `max_cols` display columns, UTF-8-safe
 * (never splits a codepoint); appends '~' as the last column if truncated.
 * `out` must hold at least max_cols*4 + 1 bytes to be safe. */
void ui_truncate(char* out, const char* in, int max_cols);


/* ---- proportional 5x7 face (ported from PokeDNA; see ui_font.h) ---------- */
/* Width of `s` in pixels if drawn with ui_ptext. */
int ui_ptext_w(const char* s);
/* Draw `s` at (x,y) in the proportional face; returns the x after the last glyph. */
int ui_ptext(int x, int y, u16 ink, const char* s);
/* Draw `s` clipped to `maxw` px (a trailing '~' marks truncation); returns drawn width. */
int ui_ptext_fit(int x, int y, int maxw, u16 ink, const char* s);
/* Right-aligned: the text ends at x = `right`. */
int ui_ptext_right(int right, int y, u16 ink, const char* s);
/* Solid rectangle [x,x+w) x [y,y+h). */
void ui_fill_rect(int x, int y, int w, int h, u16 color);
/* Artless name chip: a bordered w*h box with the species name in the 5x7 face
 * (clean prefix, no '~'). */
void ui_name_chip(int x, int y, int w, int h, u16 bg, u16 ink, const char* name);

/* Tight-spaced face (1 px/glyph narrower), ported from PokeDNA. */
int ui_ptext_w_tight(const char* s);
int ui_ptext_tight(int x, int y, u16 ink, const char* s);
int ui_ptext_fit_tight(int x, int y, int maxw, u16 ink, const char* s);
int ui_ptext_fit_shadow_tight(int x, int y, int maxw, u16 ink, u16 shadow, const char* s);
/* Coloured w*h type chip: normal face, then tight face, then abbreviation, centred. */
void ui_type_chip(int x, int y, int w, int h, uint8_t type_id);

#endif /* UI_H */
