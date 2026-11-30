/* Host shim for source/sys.h so source/savefile.c dual-compiles on the Mac against the
 * REAL lib/fatfs (tests/host_sf_test.c). Adapted from PokeDNA tests/hostfat/sys.h at ce6b63d4:
 * the GBA memory-placement attributes are empty on the host, and the short integer
 * typedefs the GBA headers provide are declared here (only what savefile.c needs).
 * Never put this directory on the include path of a GBA build. */
#ifndef SYS_H
#define SYS_H
#include <stdint.h>
#define EWRAM_BSS
#define EWRAM_CODE
#define IWRAM_CODE
typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t  s32;
#endif /* SYS_H */
