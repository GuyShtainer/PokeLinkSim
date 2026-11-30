/* Shared 8 KiB EWRAM arena with an owner check -- see artbuf.h. adapted from PokeDNA
 * source/artbuf.c @ce6b63d4 (the buffer + epoch), plus the owner discipline. */
#include <assert.h>
#include "artbuf.h"

#ifdef TP_HOST
#define AB_EWRAM
#define AB_LOG(...) ((void)0)
#else
#include "log.h"
#define AB_EWRAM __attribute__((section(".sbss")))   /* the section the GBA linker maps to EWRAM */
#define AB_LOG(...) log_line(__VA_ARGS__)
#endif

/* aligned(4): diskio's direct DMA path wants a word-aligned destination. */
static uint8_t AB_EWRAM s_artbuf[ARTBUF_BYTES] __attribute__((aligned(4)));

/* IWRAM .bss, 8 bytes in all (EWRAM has no room to spare). */
uint32_t artbuf_epoch = 0;
static ArtOwner s_holder = AB_NONE;
static uint8_t  s_soft = 0;             /* the holder's hold is a cache: others may steal it */

uint8_t* artbuf_take(ArtOwner who) {
  assert(s_holder >= AB_NONE && s_holder < AB_COUNT);
  assert(s_soft <= 1);
  if (who <= AB_NONE || who >= AB_COUNT) return 0;      /* a bad owner id never takes */
  if (s_holder != AB_NONE && s_holder != who && s_soft) {
    s_holder = AB_NONE;                                /* a cache holder is stolen from silently */
    s_soft = 0;
  }
  if (s_holder != AB_NONE && s_holder != who) {
    AB_LOG("artbuf: take by %d refused, held by %d", (int)who, (int)s_holder);
    return 0;
  }
  s_holder = who;
  s_soft = 0;
  artbuf_epoch++;
  assert(s_holder == who && !s_soft);                  /* postcondition: the taker holds it hard */
  return s_artbuf;
}
void artbuf_soft(ArtOwner who) {
  assert(s_holder >= AB_NONE && s_holder < AB_COUNT);
  assert(who >= AB_NONE && who < AB_COUNT);
  if (who == s_holder && who != AB_NONE) s_soft = 1;
}
uint8_t* artbuf_cached(ArtOwner who) {
  assert(s_holder >= AB_NONE && s_holder < AB_COUNT);
  assert(who >= AB_NONE && who < AB_COUNT);
  return (who != AB_NONE && who == s_holder) ? s_artbuf : 0;
}

void artbuf_give(ArtOwner who) {
  assert(s_holder >= AB_NONE && s_holder < AB_COUNT);
  assert(who >= AB_NONE && who < AB_COUNT);
  if (who != s_holder) {
    AB_LOG("artbuf: give by %d ignored, holder %d", (int)who, (int)s_holder);
    return;
  }
  s_holder = AB_NONE;
  s_soft = 0;
  assert(s_holder == AB_NONE);
}

ArtOwner artbuf_holder(void) {
  assert(s_holder >= AB_NONE && s_holder < AB_COUNT);
  assert(s_soft <= 1 && (s_holder != AB_NONE || !s_soft));   /* a soft hold needs a holder */
  return s_holder;
}
