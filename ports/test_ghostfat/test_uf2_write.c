// Host test: feed synthetic UF2 blocks to uf2_write_block() and assert the
// flash backend receives the right (addr, payload) for each block.
#include "boards.h"
#include "boards_capture.h"
#include <assert.h>

#ifndef BOARD_UF2_FAMILY_ID
#define BOARD_UF2_FAMILY_ID 0x00000000
#endif

#define N_BLOCKS   4
#define PAYLOAD    256
#define APP_BASE   BOARD_FLASH_APP_START

static void make_block(UF2_Block* b, uint32_t i) {
  memset(b, 0, sizeof(*b));
  b->magicStart0 = UF2_MAGIC_START0;
  b->magicStart1 = UF2_MAGIC_START1;
  b->magicEnd    = UF2_MAGIC_END;
  b->flags       = UF2_FLAG_FAMILYID;
  b->familyID    = BOARD_UF2_FAMILY_ID;
  b->targetAddr  = APP_BASE + i * PAYLOAD;
  b->payloadSize = PAYLOAD;
  b->blockNo     = i;
  b->numBlocks   = N_BLOCKS;
  for (uint32_t k = 0; k < PAYLOAD; k++) b->data[k] = (uint8_t)(i * 17 + k);
}

int main(void) {
  uf2_init();
  WriteState st; memset(&st, 0, sizeof(st));
  g_write_count = 0;

  for (uint32_t i = 0; i < N_BLOCKS; i++) {
    UF2_Block b; make_block(&b, i);
    // block_no is the MSC LBA in production and is ignored by uf2_write_block();
    // the UF2 header's own blockNo is what matters.
    uf2_write_block(0, (uint8_t*)&b, &st);
  }

  assert(g_write_count == N_BLOCKS);
  for (uint32_t i = 0; i < N_BLOCKS; i++) {
    assert(g_writes[i].addr == APP_BASE + i * PAYLOAD);
    assert(g_writes[i].len  == PAYLOAD);
    for (uint32_t k = 0; k < PAYLOAD; k++)
      assert(g_writes[i].data[k] == (uint8_t)(i * 17 + k));
  }
  printf("PASS: in-order UF2 write places %d blocks at correct addresses\n", N_BLOCKS);

  // --- out-of-order + duplicate delivery must land identically ---
  {
    WriteState st2; memset(&st2, 0, sizeof(st2));
    g_write_count = 0;
    uint32_t order[6] = {3, 1, 1, 0, 2, 2}; // shuffled, with duplicates
    for (uint32_t j = 0; j < 6; j++) {
      UF2_Block b; make_block(&b, order[j]);
      uf2_write_block(0, (uint8_t*)&b, &st2); // block_no ignored; UF2 header carries blockNo
    }
    // Every delivered block writes to its own target address (idempotent);
    // the final contents at each address must match the in-order expectation.
    for (uint32_t j = 0; j < 6; j++) {
      uint32_t i = order[j];
      assert(g_writes[j].addr == APP_BASE + i * PAYLOAD);
      assert(g_writes[j].len  == PAYLOAD);
      for (uint32_t k = 0; k < PAYLOAD; k++)
        assert(g_writes[j].data[k] == (uint8_t)(i * 17 + k));
    }
    printf("PASS: out-of-order/duplicate UF2 blocks land at correct addresses\n");
  }
  // --- a block carrying a FOREIGN family ID must not be flashed ---
  {
    WriteState st3; memset(&st3, 0, sizeof(st3));
    g_write_count = 0;
    UF2_Block b; make_block(&b, 0);
    b.familyID = BOARD_UF2_FAMILY_ID ^ 0xDEADBEEFu; // wrong family (always != ours)
    uf2_write_block(0, (uint8_t*)&b, &st3);
    assert(g_write_count == 0); // rejected: nothing written to flash
    printf("PASS: foreign-family UF2 block is rejected (no flash write)\n");
  }
  return 0;
}
