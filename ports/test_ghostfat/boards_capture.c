// Capturing board_* mocks for the UF2 write-path test.
// Records every board_flash_write() into a global log the test can assert on.
#include "boards.h"
#include "boards_capture.h"
#include <assert.h>

cap_write_t g_writes[CAP_MAX];
uint32_t    g_write_count = 0;

uint32_t board_flash_size(void) { return CFG_UF2_FLASH_SIZE; }

bool board_flash_write(uint32_t addr, void const* data, uint32_t len) {
  assert(g_write_count < CAP_MAX);  // fail loudly rather than silently dropping writes
  if (g_write_count < CAP_MAX) {
    g_writes[g_write_count].addr = addr;
    g_writes[g_write_count].len  = len;
    uint32_t n = len > 512 ? 512 : len;
    memcpy(g_writes[g_write_count].data, data, n);
    g_write_count++;
  }
  return true;
}

void board_flash_read(uint32_t addr, void* buffer, uint32_t len) {
  (void) addr; memset(buffer, 0xFF, len);
}
void board_flash_flush(void) {}
void board_self_update(const uint8_t* bl, uint32_t len) { (void) bl; (void) len; }
bool board_flash_protect_bootloader(bool p) { (void) p; return false; }

// .bin reassembler signals completion via board_dfu_complete(); on hardware this
// resets, but for host tests we just record it (and return) so the test continues.
volatile int g_dfu_complete = 0;
void board_dfu_complete(void) { g_dfu_complete = 1; }
