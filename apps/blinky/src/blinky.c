/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2020 Ha Thach (tinyusb.org) for Adafruit Industries
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include <stdlib.h>
#include <stdio.h>
#include <stdbool.h>

#include "board_api.h"

// Blinky app to test tinyuf2 bootloader

//--------------------------------------------------------------------+
// MACRO TYPEDEF CONSTANT ENUM DECLARATION
//--------------------------------------------------------------------+
uint8_t const RGB_WRITING[] = { 0xcc, 0x66, 0x00 };
uint8_t const RGB_OFF[] = { 0x00, 0x00, 0x00 };
static volatile uint32_t _timer_count = 0;

// Emit a line on the serial debug UART (LPUART) -- so on hardware or in QEMU you
// can see the app start and keep blinking. `len` <= 0 is ignored.
static void serial_log(const char *msg, int len) {
  if (len > 0) {
    board_uart_write(msg, len);
  }
}

int main(void) {
  board_init();

  // Announce on startup (before the timer loop, so it does not depend on the
  // timer IRQ). The closed-loop harness greps for this exact line to confirm the
  // app booted after the bootloader jumped to it.
  serial_log("APP: blinky alive\r\n", 19);

  board_timer_start(1);

  bool led_on = false;
  uint32_t blinks = 0;

  while (1) {
    if ((_timer_count & 0xfful) == 0) {
      uint32_t count = _timer_count >> 8;
      // Original pattern: toggle twice, then pause.
      bool want_on = !((count & 0x1ul) || (count & 0x4ul));

      // Act + log only on an actual state change (edge), so the fast spin loop
      // emits one serial line per real toggle instead of a burst.
      if (want_on != led_on) {
        led_on = want_on;
        board_led_write(led_on ? 0xff : 0x000);
        board_rgb_write(led_on ? RGB_WRITING : RGB_OFF);

        if (led_on) {
          blinks++;
        }
        char msg[40];
        int n = snprintf(msg, sizeof(msg), "APP: blink #%lu %s\r\n",
                         (unsigned long)blinks, led_on ? "ON" : "OFF");
        serial_log(msg, n < (int)sizeof(msg) ? n : (int)sizeof(msg) - 1);
      }
    }
  }
}

void board_timer_handler(void) {
  _timer_count++;
}

//--------------------------------------------------------------------+
// Logger newlib retarget
//--------------------------------------------------------------------+

// Enable only with LOG is enabled (Note: ESP32-S2 has built-in support already)
#if TUF2_LOG // && (CFG_TUSB_MCU != OPT_MCU_ESP32S2)

#if defined(LOGGER_RTT)
#include "SEGGER_RTT.h"
#endif

__attribute__ ((used)) int _write(int fhdl, const void* buf, size_t count) {
  (void)fhdl;

#if defined(LOGGER_RTT)
  SEGGER_RTT_Write(0, (char*) buf, (int) count);
  return count;
#else
  return board_uart_write(buf, count);
#endif
}

#endif
