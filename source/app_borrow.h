#ifndef APP_BORROW_H
#define APP_BORROW_H
/* Borrowed RAM: the unused tail of the browser's g_entries[] (main.c). Valid only while the
 * folder listing is not being re-scanned: a canary word right behind the borrowed bytes catches an
 * overrun, and the scan generation recorded at borrow time catches a rescan. Under PLS_TURBO no
 * caller is linked (NULL / true). */
#include <stdint.h>
#include <stdbool.h>

#define APP_BOX_SWAP_BYTES (30u * 512u)
_Static_assert(APP_BOX_SWAP_BYTES == 15360u, "pose cache is 30 icon slots of 512 B");

/* Pure core (host-tested). arr = array base, esz = element size (multiple of 4), n used of max. */
uint8_t* ab_borrow(uint8_t* arr, uint32_t esz, uint32_t n, uint32_t max, uint32_t gen, uint32_t need);
bool     ab_canary_ok(const uint8_t* arr, uint32_t gen);

/* `need` (rounded up to 4) bytes starting at &g_entries[g_nentries], or NULL when need + 4 does not fit. */
uint8_t* app_entries_tail(uint32_t need);
/* True while the canary is intact AND no rescan happened since the borrow. */
bool     app_entries_canary_ok(void);

#endif
