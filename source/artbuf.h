#ifndef ARTBUF_H
#define ARTBUF_H
#include <stdint.h>

/*
 * The one 8 KiB EWRAM scratch arena the ROM-art paths borrow (adapted from PokeDNA
 * source/artbuf.{c,h} @ce6b63d4, "mon_decomp"). PokeDNA lets everyone scribble on it and
 * bumps an epoch; PokeLinkSim adds a RUNTIME owner check (asserts are compiled out by
 * -DNDEBUG): a take while another owner holds it is refused and logged, and the caller falls
 * back (wallpaper -> grass, animation -> text tags, team_prefs -> its load/save-failed path).
 * team_prefs' JSON scratch (tp_init / tp_save) lives here too, so the arena costs 0 net.
 */
#define ARTBUF_BYTES 8192

typedef enum { AB_NONE = 0, AB_WALLPAPER, AB_TEAMPREFS, AB_ANIM, AB_PORTRAIT, AB_COUNT } ArtOwner;

extern uint32_t artbuf_epoch;               /* +1 on every successful take */

/* NULL (and one log line) when another owner holds the arena; taking it again as the
 * current holder is allowed (a re-take re-stages). The buffer is 4-byte aligned. */
uint8_t* artbuf_take(ArtOwner who);
/* Release. A give by anyone but the holder is logged and ignored. */
void artbuf_give(ArtOwner who);
ArtOwner artbuf_holder(void);
/* A holder may mark its hold "soft" (a cache): any other owner's take then steals the arena
 * instead of being refused. artbuf_cached(who) returns the arena only while `who` still holds
 * it, i.e. nobody stole it since; NULL otherwise. A take by `who` itself clears the soft mark. */
void     artbuf_soft(ArtOwner who);
uint8_t* artbuf_cached(ArtOwner who);

#endif /* ARTBUF_H */
