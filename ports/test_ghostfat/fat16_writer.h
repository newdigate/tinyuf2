// Test-only helper: synthesize the FAT16 sector writes an OS makes when copying
// a firmware .bin onto GhostFAT, and feed them (in a chosen order) to the
// reassembler. Geometry mirrors ghostfat_bin.c / ghostfat.c via CFG_UF2_* macros.
#ifndef FAT16_WRITER_H_
#define FAT16_WRITER_H_

#include <stdint.h>

// One synthesized 512-byte sector write.
typedef struct { uint32_t lba; uint8_t data[512]; } fw_write_t;

// Geometry (mirror of ghostfat_bin.c; CFG_UF2_* come from uf2.h via boards.h).
#define FW_SECTOR_SIZE         512u
#define FW_SPC                 ((uint32_t)CFG_UF2_SECTORS_PER_CLUSTER)
#define FW_RESERVED            1u
#define FW_DIV_CEIL(v,d)       (((v)/(d)) + ((v)%(d) ? 1u : 0u))
#define FW_TOTAL_SECTORS       ((uint32_t)CFG_UF2_NUM_BLOCKS)
#define FW_FAT_ENTRIES_PER_SEC (FW_SECTOR_SIZE / 2u)
#define FW_TOTAL_CLUSTERS_RU   FW_DIV_CEIL(FW_TOTAL_SECTORS, FW_SPC)
#define FW_SECTORS_PER_FAT     FW_DIV_CEIL(FW_TOTAL_CLUSTERS_RU, FW_FAT_ENTRIES_PER_SEC)
#define FW_ROOT_SECTORS        4u
#define FW_BYTES_PER_CLUSTER   (FW_SECTOR_SIZE * FW_SPC)
#define FW_FS_FAT0             (FW_RESERVED)
#define FW_FS_FAT1             (FW_FS_FAT0 + FW_SECTORS_PER_FAT)
#define FW_FS_ROOTDIR          (FW_FS_FAT1 + FW_SECTORS_PER_FAT)
#define FW_FS_CLUSTERS         (FW_FS_ROOTDIR + FW_ROOT_SECTORS)

// Build the full write set for a file named name(8)+ext(3) of `size` bytes whose
// payload byte k is (uint8_t)(seed + k), occupying `clusters` (in order) as its
// chain. Appends fw_write_t entries to out[] (cap `out_max`); returns the count.
// Emits: 1 root-dir sector (entry in slot 0) + the FAT sectors covering the chain
// + one write per data sector.
uint32_t fw_build(fw_write_t* out, uint32_t out_max,
                  const char name[8], const char ext[3],
                  uint16_t start_cluster, const uint16_t* clusters,
                  uint32_t cluster_count, uint32_t size, uint8_t seed);

// Build one root-dir sector write from `nbytes` of raw 32-byte directory entries.
uint32_t fw_rootdir_raw(fw_write_t* out, const uint8_t* entries, uint32_t nbytes);

#endif // FAT16_WRITER_H_
