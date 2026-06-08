#include "boards.h"          // pulls uf2.h (CFG_UF2_*) + string.h
#include "fat16_writer.h"

static void put16(uint8_t* p, uint16_t v){ p[0]=v&0xFF; p[1]=(v>>8)&0xFF; }
static void put32(uint8_t* p, uint32_t v){ p[0]=v&0xFF; p[1]=(v>>8)&0xFF; p[2]=(v>>16)&0xFF; p[3]=(v>>24)&0xFF; }

uint32_t fw_build(fw_write_t* out, uint32_t out_max,
                  const char name[8], const char ext[3],
                  uint16_t start_cluster, const uint16_t* clusters,
                  uint32_t cluster_count, uint32_t size, uint8_t seed) {
  uint32_t n = 0;

  // --- root-dir sector 0 with the 8.3 entry in slot 0 ---
  if (n < out_max) {
    fw_write_t* w = &out[n++];
    memset(w->data, 0, sizeof(w->data));
    w->lba = FW_FS_ROOTDIR;
    uint8_t* e = w->data;            // entry slot 0
    memcpy(e + 0, name, 8);
    memcpy(e + 8, ext, 3);
    e[11] = 0x20;                    // attrs = archive
    put16(e + 26, start_cluster);    // startCluster
    put32(e + 28, size);             // size
  }

  // --- FAT sectors covering the chain (FAT0), deduped by sector index ---
  for (uint32_t i = 0; i < cluster_count; i++) {
    uint16_t cl = clusters[i];
    uint16_t nextval = (i + 1 < cluster_count) ? clusters[i+1] : 0xFFFFu;
    uint32_t fat_sector = cl / FW_FAT_ENTRIES_PER_SEC;
    uint32_t lba = FW_FS_FAT0 + fat_sector;
    fw_write_t* w = 0;
    for (uint32_t j = 0; j < n; j++) if (out[j].lba == lba) { w = &out[j]; break; }
    if (!w) {
      if (n >= out_max) break;
      w = &out[n++];
      memset(w->data, 0, sizeof(w->data));
      w->lba = lba;
    }
    put16(w->data + (cl % FW_FAT_ENTRIES_PER_SEC) * 2u, nextval);
  }

  // --- data sectors (payload byte off = seed+off, 0 past end) ---
  uint32_t sectors = FW_DIV_CEIL(size, FW_SECTOR_SIZE);
  for (uint32_t s = 0; s < sectors; s++) {
    if (n >= out_max) break;
    uint32_t cluster_index = s / FW_SPC;
    uint32_t sec_in_cluster = s % FW_SPC;
    uint16_t cl = clusters[cluster_index];
    fw_write_t* w = &out[n++];
    w->lba = FW_FS_CLUSTERS + (cl - 2) * FW_SPC + sec_in_cluster;
    for (uint32_t k = 0; k < FW_SECTOR_SIZE; k++) {
      uint32_t off = s * FW_SECTOR_SIZE + k;
      w->data[k] = (off < size) ? (uint8_t)(seed + off) : 0x00;
    }
  }
  return n;
}

uint32_t fw_rootdir_raw(fw_write_t* out, const uint8_t* entries, uint32_t nbytes) {
  memset(out->data, 0, sizeof(out->data));
  out->lba = FW_FS_ROOTDIR;
  if (nbytes > sizeof(out->data)) nbytes = sizeof(out->data);
  memcpy(out->data, entries, nbytes);
  return 1;
}
