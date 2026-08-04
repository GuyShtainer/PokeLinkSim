/*
  io_ezfo.c
  Hardware Routines for reading the EZ Flash Omega filesystem
*/

#include "io_ezfo.h"

// SOURCE:
// https://github.com/ez-flash/omega-de-kernel/blob/main/source/Ezcard_OP.c

static void EWRAM_CODE delay(u32 R0) {
  int volatile i;

  for (i = R0; i; --i)
    ;
  return;
}
// --------------------------------------------------------------------
static void EWRAM_CODE SetSDControl(u16 control) {
  *(vu16*)0x9fe0000 = 0xd200;
  *(vu16*)0x8000000 = 0x1500;
  *(vu16*)0x8020000 = 0xd200;
  *(vu16*)0x8040000 = 0x1500;
  *(vu16*)0x9400000 = control;
  *(vu16*)0x9fc0000 = 0x1500;
}
// --------------------------------------------------------------------
static void EWRAM_CODE SD_Enable(void) {
  SetSDControl(1);
}
// --------------------------------------------------------------------
static void EWRAM_CODE SD_Read_state(void) {
  SetSDControl(3);
}
// --------------------------------------------------------------------
static void EWRAM_CODE SD_Disable(void) {
  SetSDControl(0);
}
// --------------------------------------------------------------------
static u16 EWRAM_CODE SD_Response(void) {
  return *(vu16*)0x9E00000;
}
// --------------------------------------------------------------------
static u32 EWRAM_CODE Wait_SD_Response() {
  vu16 res;
  u32 count = 0;
  while (1) {
    res = SD_Response();
    if (res != 0xEEE1) {
      return 0;
    }

    count++;
    if (count > 0x100000) {
      // DEBUG_printf("time out %x",res);
      // wait_btn();
      return 1;
    }
  }
}
// --------------------------------------------------------------------
static u32 EWRAM_CODE Read_SD_sectors(u32 address, u16 count, u8* SDbuffer) {
  SD_Enable();

  u16 i;
  u16 blocks;
  u32 res;
  for (i = 0; i < count; i += 4) {
    blocks = (count - i > 4) ? 4 : (count - i);

    /* The retry budget is PER CHUNK. Upstream declared it once outside this loop, so a
     * multi-chunk transfer shared two attempts across every chunk: one timeout early on
     * left the rest of the transfer with no retries at all. */
    u32 times = 3;

  read_again:
    *(vu16*)0x9fe0000 = 0xd200;
    *(vu16*)0x8000000 = 0x1500;
    *(vu16*)0x8020000 = 0xd200;
    *(vu16*)0x8040000 = 0x1500;
    *(vu16*)0x9600000 = ((address + i) & 0x0000FFFF);
    *(vu16*)0x9620000 = ((address + i) & 0xFFFF0000) >> 16;
    *(vu16*)0x9640000 = blocks;
    *(vu16*)0x9fc0000 = 0x1500;
    SD_Read_state();
    res = Wait_SD_Response();
    SD_Enable();
    if (res == 1) {
      if (--times) {
        delay(5000);
        goto read_again;
      }
      /* Retries exhausted. Upstream FELL THROUGH to the dmaCopy and returned 0 = success,
       * so the caller got the FPGA window's stale contents and FatFs reported FR_OK over
       * them: ff.c's ABORT(fs, FR_DISK_ERR) was dead code on this cart, and every layer
       * above — including the verified-write compare — was reasoning about bytes the card
       * never delivered. Fail instead: a loud error beats a silent wrong render, and on
       * the write path it beats silent data loss. */
      SD_Disable();
      return 1;
    }

    dmaCopy((void*)0x9E00000, SDbuffer + i * 512, blocks * 512);
  }
  SD_Disable();
  return 0;
}
// --------------------------------------------------------------------
static u32 EWRAM_CODE Write_SD_sectors(u32 address,
                                       u16 count,
                                       const u8* SDbuffer) {
  SD_Enable();
  SD_Read_state();
  u16 i;
  u16 blocks;
  u32 res;
  for (i = 0; i < count; i += 4) {
    blocks = (count - i > 4) ? 4 : (count - i);

    dmaCopy(SDbuffer + i * 512, (void*)0x9E00000, blocks * 512);
    *(vu16*)0x9fe0000 = 0xd200;
    *(vu16*)0x8000000 = 0x1500;
    *(vu16*)0x8020000 = 0xd200;
    *(vu16*)0x8040000 = 0x1500;
    *(vu16*)0x9600000 = ((address + i) & 0x0000FFFF);
    *(vu16*)0x9620000 = ((address + i) & 0xFFFF0000) >> 16;
    *(vu16*)0x9640000 = 0x8000 + blocks;
    *(vu16*)0x9fc0000 = 0x1500;

    res = Wait_SD_Response();
    if (res == 1)
      return 1;
  }
  delay(3000);
  SD_Disable();
  return 0;
}
// --------------------------------------------------------------------
static void EWRAM_CODE SetRompage(u16 page) {
  *(vu16*)0x9fe0000 = 0xd200;
  *(vu16*)0x8000000 = 0x1500;
  *(vu16*)0x8020000 = 0xd200;
  *(vu16*)0x8040000 = 0x1500;
  *(vu16*)0x9880000 = page;  // C4
  *(vu16*)0x9fc0000 = 0x1500;
}
// --------------------------------------------------------------------

#define ROMPAGE_BOOTLOADER 0x8000
#define ROMPAGE_PSRAM 0x200
#define S98WS512PE0_FLASH_PAGE_MAX 0x200
#define ROM_HEADER_CHECKSUM *(vu16*)(0x8000000 + 188)

static u16 EWRAM_BSS ROMPAGE_ROM;

// returns true if the data is a match
static bool EWRAM_CODE _EZFO_TestRompage(u16 wanted, u16 page) {
  SetRompage(page);
  if (wanted == ROM_HEADER_CHECKSUM) {
    ROMPAGE_ROM = page;
    return true;
  }
  return false;
}

bool EWRAM_CODE _EZFO_startUp(void) {
#if FLASHCARTIO_EZFO_DISABLE_IRQ != 0
  u16 ime = REG_IME;
  REG_IME = 0;
#endif
  const u16 complement = ROM_HEADER_CHECKSUM;

  // unmap rom, if the data matches, then this is not an ezflash
  if (_EZFO_TestRompage(complement, ROMPAGE_BOOTLOADER)) {
#if FLASHCARTIO_EZFO_DISABLE_IRQ != 0
    REG_IME = ime;
#endif
    return false;
  }

  // find where the rom is mapped, try psram first
  if (_EZFO_TestRompage(complement, ROMPAGE_PSRAM)) {
#if FLASHCARTIO_EZFO_DISABLE_IRQ != 0
    REG_IME = ime;
#endif
    return true;
  }

  // try and find it within norflash, test each 1MiB page (512 pages)
  for (int i = 0; i < S98WS512PE0_FLASH_PAGE_MAX; i++) {
    if (_EZFO_TestRompage(complement, i)) {
#if FLASHCARTIO_EZFO_DISABLE_IRQ != 0
      REG_IME = ime;
#endif
      return true;
    }
  }

#if FLASHCARTIO_EZFO_DISABLE_IRQ != 0
  REG_IME = ime;
#endif

  // this literally shouldn't happen, contact me if you hit this!
  return false;
}

bool EWRAM_CODE _EZFO_readSectors(u32 address, u32 count, void* buffer) {
#if FLASHCARTIO_EZFO_DISABLE_IRQ != 0
  u16 ime = REG_IME;
  REG_IME = 0;
#endif
  SetRompage(ROMPAGE_BOOTLOADER);
  const u32 result = Read_SD_sectors(address, count, buffer);
  SetRompage(ROMPAGE_ROM);
#if FLASHCARTIO_EZFO_DISABLE_IRQ != 0
  REG_IME = ime;
#endif
  return result == 0;
}

bool EWRAM_CODE _EZFO_writeSectors(u32 address, u32 count, const void* buffer) {
#if FLASHCARTIO_EZFO_DISABLE_IRQ != 0
  u16 ime = REG_IME;
  REG_IME = 0;
#endif
  SetRompage(ROMPAGE_BOOTLOADER);
  const u32 result = Write_SD_sectors(address, count, buffer);
  SetRompage(ROMPAGE_ROM);
#if FLASHCARTIO_EZFO_DISABLE_IRQ != 0
  REG_IME = ime;
#endif
  return result == 0;
}

// Soft-reboot to the EZ-Flash kernel/menu. Quiesce the system first (a bare
// SetRompage+SoftReset can leave an in-flight DMA/timer running, and the gamepak
// window is unmapped the instant the rompage flips), then map the bootloader and
// SoftReset into it. Must be EWRAM_CODE: ROM is gone after the rompage swap, so
// this function and its for(;;) tail must already be resident in EWRAM.
void EWRAM_CODE _EZFO_reboot(void) {
  REG_IME = 0;
  *(vu16*)(REG_BASE_ + 0x0200) = 0;       // REG_IE : disable all IRQ sources
  *(vu16*)(REG_BASE_ + 0x0202) = 0xFFFF;  // REG_IF : acknowledge any pending
  REG_DMA0CNT = 0; REG_DMA1CNT = 0;       // stop all DMA channels
  REG_DMA2CNT = 0; REG_DMA3CNT = 0;
  *(vu16*)(REG_BASE_ + 0x0102) = 0;       // TM0..TM3 control: disable timers
  *(vu16*)(REG_BASE_ + 0x0106) = 0;
  *(vu16*)(REG_BASE_ + 0x010A) = 0;
  *(vu16*)(REG_BASE_ + 0x010E) = 0;
  SetRompage(ROMPAGE_BOOTLOADER);         // map the kernel at 0x08000000
  asm volatile("swi 0x00" ::: "memory");  // BIOS SoftReset -> 0x08000000 (kernel/menu)
  for (;;) {}                             // unreachable
}
