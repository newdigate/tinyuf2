// On-device raw-.bin reassembler for TinyUF2's FAT16 GhostFAT volume.
// Reconstructs a dropped firmware .bin from the OS's FAT16 sector writes and
// programs it to the application slot. All gated behind TINYUF2_BIN_SUPPORT.
//
// The geometry below MIRRORS src/ghostfat.c (kept in sync via the CFG_UF2_*
// macros); see ghostfat.c for the authoritative GhostFAT layout.
#include "ghostfat_bin.h"

#if TINYUF2_BIN_SUPPORT

#include <string.h>
#include <stdbool.h>
#include "board_api.h"   // board_flash_write/flush, board_dfu_complete, BOARD_FLASH_*
#include "uf2.h"         // CFG_UF2_NUM_BLOCKS, CFG_UF2_SECTORS_PER_CLUSTER

//--- geometry (mirror of ghostfat.c) ---------------------------------------
#define BIN_SECTOR_SIZE         512u
#define BIN_SPC                 ((uint32_t)CFG_UF2_SECTORS_PER_CLUSTER)
#define BIN_RESERVED            1u
#define BIN_ROOT_ENTRIES        64u
#define BIN_TOTAL_SECTORS       ((uint32_t)CFG_UF2_NUM_BLOCKS)
#define BIN_FAT_ENTRIES_PER_SEC (BIN_SECTOR_SIZE / 2u)            // 256
#define BIN_DIV_CEIL(v,d)       (((v)/(d)) + ((v)%(d) ? 1u : 0u))
#define BIN_TOTAL_CLUSTERS_RU   BIN_DIV_CEIL(BIN_TOTAL_SECTORS, BIN_SPC)
#define BIN_SECTORS_PER_FAT     BIN_DIV_CEIL(BIN_TOTAL_CLUSTERS_RU, BIN_FAT_ENTRIES_PER_SEC)
#define BIN_DIRENTRIES_PER_SEC  (BIN_SECTOR_SIZE / 32u)           // 16
#define BIN_ROOT_SECTORS        BIN_DIV_CEIL(BIN_ROOT_ENTRIES, BIN_DIRENTRIES_PER_SEC) // 4
#define BIN_BYTES_PER_CLUSTER   (BIN_SECTOR_SIZE * BIN_SPC)
#define BIN_FS_FAT0             (BIN_RESERVED)
#define BIN_FS_FAT1             (BIN_FS_FAT0 + BIN_SECTORS_PER_FAT)
#define BIN_FS_ROOTDIR          (BIN_FS_FAT1 + BIN_SECTORS_PER_FAT)
#define BIN_FS_CLUSTERS         (BIN_FS_ROOTDIR + BIN_ROOT_SECTORS)
#define BIN_FAT_EOC_MIN         0xFFF8u   // FAT16 end-of-chain markers: 0xFFF8..0xFFFF

#define BIN_REORDER_DEPTH       32u
#define BIN_PLACED_BM_BYTES     ((BOARD_FLASH_SIZE / BIN_SECTOR_SIZE + 7u) / 8u)

typedef struct __attribute__((packed)) {
  char     name[8];
  char     ext[3];
  uint8_t  attrs;
  uint8_t  reserved;
  uint8_t  createTimeFine;
  uint16_t createTime;
  uint16_t createDate;
  uint16_t lastAccessDate;
  uint16_t highStartCluster;
  uint16_t updateTime;
  uint16_t updateDate;
  uint16_t startCluster;
  uint32_t size;
} bin_dirent_t;

//--- state -----------------------------------------------------------------
static uint8_t  s_fat[BIN_SECTORS_PER_FAT * BIN_SECTOR_SIZE];   // FAT0 mirror
static uint8_t  s_root[BIN_ROOT_SECTORS * BIN_SECTOR_SIZE];     // root-dir mirror
static uint8_t  s_placed_bm[BIN_PLACED_BM_BYTES];               // file-sectors written
static struct { uint32_t lba; uint8_t data[BIN_SECTOR_SIZE]; bool used; } s_reorder[BIN_REORDER_DEPTH];

static bool     s_found;            // firmware .BIN dir entry located
static uint16_t s_start_cluster;
static uint32_t s_size;             // bytes
static uint32_t s_placed_count;     // distinct in-file sectors written to flash
static bool     s_aborted;
static bool     s_done;

void bin_reset(void) {
  memset(s_fat, 0, sizeof(s_fat));
  memset(s_root, 0, sizeof(s_root));
  memset(s_placed_bm, 0, sizeof(s_placed_bm));
  memset(s_reorder, 0, sizeof(s_reorder));
  s_found = false; s_start_cluster = 0; s_size = 0; s_placed_count = 0;
  s_aborted = false; s_done = false;
}

// One of GhostFAT's own virtual files? (8.3 padded names; skip them)
static bool is_virtual_name(const char name[8]) {
  static const char* const v[] = { "INFO_UF2", "INDEX   ", "CURRENT ", "AUTORUN ", "FAVICON " };
  for (unsigned i = 0; i < sizeof(v)/sizeof(v[0]); i++) {
    if (0 == memcmp(name, v[i], 8)) return true;
  }
  return false;
}

// Scan the root-dir mirror for the firmware file: a live 8.3 entry, not LFN,
// not volume label, not a directory, not one of our virtual files, ext "BIN".
static void detect_firmware_entry(void) {
  if (s_found) return;
  const bin_dirent_t* d = (const bin_dirent_t*) s_root;
  unsigned count = (BIN_ROOT_SECTORS * BIN_SECTOR_SIZE) / sizeof(bin_dirent_t);
  for (unsigned i = 0; i < count; i++) {
    uint8_t c0 = (uint8_t) d[i].name[0];
    if (c0 == 0x00 || c0 == 0xE5) continue;       // free / deleted
    if (d[i].attrs == 0x0F) continue;             // long-file-name entry
    if (d[i].attrs & 0x08) continue;              // volume label
    if (d[i].attrs & 0x10) continue;              // directory
    if (is_virtual_name(d[i].name)) continue;     // GhostFAT's own files
    if (memcmp(d[i].ext, "BIN", 3) != 0) continue;// only .bin
    if (d[i].startCluster >= 2 && d[i].size > 0 && d[i].size <= BOARD_FLASH_SIZE) {
      s_start_cluster = d[i].startCluster;
      s_size = d[i].size;
      s_found = true;
    }
    return;                                        // first .bin entry wins
  }
}

static uint16_t fat_next(uint16_t cluster) {
  uint32_t byte = (uint32_t)cluster * 2u;
  if (byte + 1u >= sizeof(s_fat)) return 0;
  return (uint16_t)(s_fat[byte] | (s_fat[byte+1] << 8));
}

// Set the placed-bit for a file sector; return the previous bit value.
static bool bm_test_set(uint32_t sector_index) {
  uint32_t b = sector_index / 8u, m = 1u << (sector_index % 8u);
  if (b >= sizeof(s_placed_bm)) return true;       // out of range -> treat as set
  bool prev = (s_placed_bm[b] & m) != 0;
  s_placed_bm[b] |= m;
  return prev;
}

// Try to place one data-region sector. Returns 1 if handled (placed or dropped as
// not-ours), 0 if not yet placeable (chain/start unknown -> caller should buffer).
static int try_place(uint32_t lba, const uint8_t* sector) {
  if (!s_found) return 0;
  uint32_t rel = lba - BIN_FS_CLUSTERS;
  uint32_t cluster = 2u + rel / BIN_SPC;
  uint32_t sec_in_cluster = rel % BIN_SPC;

  // Walk the chain from start, counting hops until we reach `cluster`.
  uint32_t idx = 0, c = s_start_cluster, guard = 0;
  while (c != cluster) {
    uint16_t next = fat_next((uint16_t)c);
    if (next == 0) return 0;                        // chain not known here yet -> buffer
    if (next >= BIN_FAT_EOC_MIN) return 1;          // cluster not in this file -> drop
    c = next; idx++;
    if (++guard > BIN_TOTAL_CLUSTERS_RU) { s_aborted = true; return 1; }
  }

  uint32_t offset = idx * BIN_BYTES_PER_CLUSTER + sec_in_cluster * BIN_SECTOR_SIZE;
  if (offset + BIN_SECTOR_SIZE > BOARD_FLASH_SIZE) { s_aborted = true; return 1; }
  if (offset < s_size) {                            // only program sectors inside the file
    uint32_t file_sector = offset / BIN_SECTOR_SIZE;
    if (!bm_test_set(file_sector)) {
      board_flash_write(BOARD_FLASH_APP_START + offset, (void*)sector, BIN_SECTOR_SIZE);
      s_placed_count++;
    }
  }
  return 1;
}

static void stage(uint32_t lba, const uint8_t* sector) {
  for (uint32_t i = 0; i < BIN_REORDER_DEPTH; i++) {
    if (!s_reorder[i].used) {
      s_reorder[i].used = true;
      s_reorder[i].lba = lba;
      memcpy(s_reorder[i].data, sector, BIN_SECTOR_SIZE);
      return;
    }
  }
  s_aborted = true;   // buffer full and still unplaceable -> give up cleanly
}

static void drain(void) {
  bool progress = true;
  while (progress) {
    progress = false;
    for (uint32_t i = 0; i < BIN_REORDER_DEPTH; i++) {
      if (s_reorder[i].used && try_place(s_reorder[i].lba, s_reorder[i].data) == 1) {
        s_reorder[i].used = false;
        progress = true;
      }
    }
  }
}

static void check_complete(void) {
  if (!s_found || s_done) return;
  uint32_t need = BIN_DIV_CEIL(s_size, BIN_SECTOR_SIZE);
  if (s_placed_count >= need) {
    s_done = true;
    board_flash_flush();
    board_dfu_complete();   // resets on hardware; should not return there
  }
}

int bin_write_block(uint32_t lba, uint8_t const* sector) {
  if (s_aborted || s_done) return BIN_SECTOR_SIZE;

  // Root-dir region: mirror + (re)detect the firmware entry, then try to drain.
  if (lba >= BIN_FS_ROOTDIR && lba < BIN_FS_ROOTDIR + BIN_ROOT_SECTORS) {
    memcpy(s_root + (lba - BIN_FS_ROOTDIR) * BIN_SECTOR_SIZE, sector, BIN_SECTOR_SIZE);
    detect_firmware_entry();
    drain();
    check_complete();
    return BIN_SECTOR_SIZE;
  }

  // FAT0 region: mirror (FAT1 copy ignored), then try to drain.
  if (lba >= BIN_FS_FAT0 && lba < BIN_FS_FAT0 + BIN_SECTORS_PER_FAT) {
    memcpy(s_fat + (lba - BIN_FS_FAT0) * BIN_SECTOR_SIZE, sector, BIN_SECTOR_SIZE);
    drain();
    check_complete();
    return BIN_SECTOR_SIZE;
  }

  // Data region: place now if possible, else stage for later.
  if (lba >= BIN_FS_CLUSTERS && lba < BIN_TOTAL_SECTORS) {
    if (try_place(lba, sector) == 0) stage(lba, sector);
    check_complete();
    return BIN_SECTOR_SIZE;
  }

  // Reserved / FAT1 / out of range: ignore.
  return BIN_SECTOR_SIZE;
}

#endif // TINYUF2_BIN_SUPPORT
