// Host tests for the raw-.bin FAT16 reassembler (ghostfat_bin.c).
// Synthesizes FAT16 sector-write sequences and asserts the captured flash mock
// receives the right bytes at the right offsets.
#include "boards.h"
#include "ghostfat_bin.h"
#include "fat16_writer.h"
#include <assert.h>

extern uint32_t g_write_count;
typedef struct { uint32_t addr; uint32_t len; uint8_t data[512]; } cap_write_t;
extern cap_write_t g_writes[];

// Feed writes to the reassembler; order[] (if non-NULL) permutes the indices.
static void feed(const fw_write_t* w, uint32_t n, const uint32_t* order) {
  for (uint32_t i = 0; i < n; i++) {
    uint32_t idx = order ? order[i] : i;
    bin_write_block(w[idx].lba, w[idx].data);
  }
}

// Rebuild the flash image from captured writes and verify bytes [0,size).
static void check_flash(uint32_t size, uint8_t seed) {
  static uint8_t img[64*1024];
  assert(size <= sizeof(img));
  memset(img, 0xAA, sizeof(img));
  for (uint32_t i = 0; i < g_write_count; i++) {
    uint32_t off = g_writes[i].addr - BOARD_FLASH_APP_START;
    assert(off + g_writes[i].len <= sizeof(img));
    memcpy(img + off, g_writes[i].data, g_writes[i].len);
  }
  for (uint32_t k = 0; k < size; k++) assert(img[k] == (uint8_t)(seed + k));
}

int main(void) {
  // --- contiguous, in-order: dir, FAT, then data ---
  {
    bin_reset(); g_write_count = 0;
    static fw_write_t w[300];
    uint16_t clusters[16]; for (int i=0;i<16;i++) clusters[i]=(uint16_t)(2+i);
    uint32_t size = 9 * 512 + 100;          // 10 sectors, last partial
    uint32_t need = (size + 511) / 512;
    uint32_t n = fw_build(w, 300, "FIRMWARE", "BIN", 2, clusters, 16, size, 0x33);
    feed(w, n, 0);
    check_flash(size, 0x33);
    assert(g_write_count == need);
    printf("PASS: contiguous in-order .bin reassembled to correct flash offsets\n");
  }

  // --- reordered: all data before FAT/dir (exercises the reorder buffer) ---
  {
    bin_reset(); g_write_count = 0;
    static fw_write_t w[300];
    uint16_t clusters[1] = {2};
    uint32_t size = 7 * 512; uint32_t need = size/512;   // 7 sectors, 1 cluster
    uint32_t n = fw_build(w, 300, "APP12345", "BIN", 2, clusters, 1, size, 0x80);
    uint32_t order[300]; for (uint32_t i=0;i<n;i++) order[i] = n-1-i;  // reverse
    feed(w, n, order);
    check_flash(size, 0x80);
    assert(g_write_count == need);
    printf("PASS: reordered (data-before-metadata) .bin drains and completes\n");
  }

  // --- fragmented: non-consecutive clusters in the chain ---
  {
    bin_reset(); g_write_count = 0;
    static fw_write_t w[300];
    uint16_t clusters[6] = {2, 9, 5, 40, 41, 3};        // scattered
    uint32_t size = (6 * FW_BYTES_PER_CLUSTER) - 300;   // spans all 6 clusters
    uint32_t need = (size + 511) / 512;
    uint32_t n = fw_build(w, 300, "FRAGFILE", "BIN", 2, clusters, 6, size, 0x10);
    feed(w, n, 0);
    check_flash(size, 0x10);
    assert(g_write_count == need);
    printf("PASS: fragmented-chain .bin reassembled in file order\n");
  }

  // --- non-.bin file is ignored (zero flash writes) ---
  {
    bin_reset(); g_write_count = 0;
    static fw_write_t w[64];
    uint16_t clusters[4] = {2,3,4,5};
    uint32_t n = fw_build(w, 64, "NOTES   ", "TXT", 2, clusters, 4, 1000, 0x01);
    feed(w, n, 0);
    assert(g_write_count == 0);
    printf("PASS: non-.bin file ignored (no flash writes)\n");
  }

  // --- LFN + volume-label + virtual entries skipped; the .BIN is selected ---
  {
    bin_reset(); g_write_count = 0;
    uint8_t root[512]; memset(root, 0, sizeof(root));
    memcpy(root+0,  "RT1170BOOT ", 11); root[0+11]  = 0x08;  // volume label
    memset(root+32, 0x41, 11);          root[32+11] = 0x0F;  // LFN entry
    memcpy(root+64, "CURRENT UF2", 11); root[64+11] = 0x20;  // virtual file
    memcpy(root+96, "REALFW  BIN", 11); root[96+11] = 0x20;  // the real firmware
    root[96+26] = 2; root[96+27] = 0;                        // startCluster = 2
    root[96+28] = 0; root[96+29] = 2;                        // size = 512
    static fw_write_t dirw; fw_rootdir_raw(&dirw, root, sizeof(root));
    bin_write_block(dirw.lba, dirw.data);
    static fw_write_t w[8];
    uint16_t clusters[1] = {2};
    uint32_t n = fw_build(w, 8, "REALFW  ", "BIN", 2, clusters, 1, 512, 0x55);
    for (uint32_t i=1;i<n;i++) bin_write_block(w[i].lba, w[i].data); // skip fw_build's own dir
    assert(g_write_count == 1);
    assert(g_writes[0].addr == BOARD_FLASH_APP_START);
    for (int k=0;k<512;k++) assert(g_writes[0].data[k]==(uint8_t)(0x55+k));
    printf("PASS: LFN/volume-label/virtual entries skipped; .BIN selected\n");
  }

  // --- overflow: data flood with no metadata -> clean abort, no writes ---
  {
    bin_reset(); g_write_count = 0;
    uint8_t sec[512]; memset(sec, 0xC3, sizeof(sec));
    for (uint32_t i = 0; i < 100; i++) {                 // far exceeds reorder depth (32)
      bin_write_block(FW_FS_CLUSTERS + i, sec);
    }
    assert(g_write_count == 0);
    printf("PASS: data-flood without metadata aborts cleanly (no flash writes)\n");
  }

  return 0;
}
