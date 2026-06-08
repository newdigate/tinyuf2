#ifndef GHOSTFAT_BIN_H_
#define GHOSTFAT_BIN_H_

#include <stdint.h>

// Reset all .bin-reassembly state. Call once before a transfer (e.g. at DFU init).
void bin_reset(void);

// Feed one 512-byte virtual-disk sector write at logical block address `lba`.
// Mirrors FAT/root-dir, detects the firmware .BIN entry, and places data sectors
// into flash (BOARD_FLASH_APP_START + file offset). Returns 512 (sector consumed);
// never returns 0 (msc.c treats 0 as "busy").
int bin_write_block(uint32_t lba, uint8_t const* sector);

#endif // GHOSTFAT_BIN_H_
