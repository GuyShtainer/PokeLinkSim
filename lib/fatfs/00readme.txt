FatFs Module Source Files R0.15


FILES

  00readme.txt   This file.
  00history.txt  Revision history.
  ff.c           FatFs module.
  ffconf.h       Configuration file of FatFs module.
  ff.h           Common include file for FatFs and application module.
  diskio.h       Common include file for FatFs and disk I/O module.
  diskio.c       An example of glue function to attach existing disk I/O module to FatFs.
  ffunicode.c    Optional Unicode utility functions.
  ffsystem.c     An example of optional O/S related functions.


  Low level disk I/O module is not included in this archive because the FatFs
  module is only a generic file system layer and it does not depend on any specific
  storage device. You need to provide a low level disk I/O module written to
  control the storage device that attached to the target system.


POKELINKSIM LOCAL CHANGES TO THIS COPY

  ff.c, f_lseek() CREATE_LINKMAP: the chain walk loop ends when the link map is full
  (ulen > tlen) as well as at the end of the chain, so a FAT entry that points back into
  the chain cannot loop forever. Marked "PokeLinkSim: bounded walk, F3a re-verify R2".
  The caller still sees FR_NOT_ENOUGH_CORE, because ulen > tlen. Re-apply on a FatFs update.

POKELINKSIM NOTE (N3): after the bounded CREATE_LINKMAP walk returns FR_NOT_ENOUGH_CORE on a looped chain,
tbl[0] is no longer the real required map size; callers that log it (rom_art.c) log a bound, not a need.
