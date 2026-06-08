// Shared declarations for the capturing flash mock used by the UF2 write-path tests.
#ifndef BOARDS_CAPTURE_H_
#define BOARDS_CAPTURE_H_

#include <stdint.h>

// One captured board_flash_write() call. data[] is a full sector so both the UF2
// write-path tests (256-byte payloads) and the .bin reassembler tests (512-byte
// sectors) can assert on captured bytes; larger writes are truncated.
typedef struct { uint32_t addr; uint32_t len; uint8_t data[512]; } cap_write_t;

#define CAP_MAX 4096
extern cap_write_t g_writes[CAP_MAX];
extern uint32_t    g_write_count;

#endif // BOARDS_CAPTURE_H_
