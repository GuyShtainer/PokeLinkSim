#ifndef APP_BORROW_H
#define APP_BORROW_H
/* Borrowed RAM: the unused tail of the browser's g_entries[] (main.c). Valid only while the
 * folder listing is not being re-scanned; a canary in the last 4 bytes of g_entries[] detects
 * an overrun. Under PLS_TURBO no caller is linked (NULL / true). */
#include <stdint.h>
#include <stdbool.h>

#define APP_BOX_SWAP_BYTES (30u * 512u)
_Static_assert(APP_BOX_SWAP_BYTES == 15360u, "pose cache is 30 icon slots of 512 B");

/* `need` bytes starting at &g_entries[g_nentries], or NULL when need + 4 does not fit. */
uint8_t* app_entries_tail(uint32_t need);
/* True while the canary written by app_entries_tail is intact. */
bool     app_entries_canary_ok(void);

#endif
