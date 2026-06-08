# TinyUF2 on i.MX RT1170 under QEMU — Track A bring-up report

**Date:** 2026-06-08
**Firmware:** Adafruit TinyUF2, board `imxrt1170_evk` (`MCU_VARIANT MIMXRT1176`, `CPU_MIMXRT1176DVMAA_cm7`)
**QEMU:** prebuilt `qemu-system-arm` 11.0.50 (`v11.0.0-1659-g550f055d9f-dirty`), machine `-M mimxrt1170-evk`, branch `imxrt1170-cm7-skeleton` (read-only; not modified)
**Toolchain:** GNU Arm Embedded 10.2.1 (`/Applications/ARM_10`), `ld` (binutils) 2.35.1
**mcux-sdk:** pinned `9990f264f98430f6d885041ab0f24224d68f4958`

---

## TL;DR

All five Track A success criteria are met. TinyUF2 **builds**, the RAM image **loads and starts**, it runs `SystemInit` + `BOARD_BootClockRUN` (PLL/clock bring-up) and **prints to the LPUART1 console**, and it reaches **`tud_init()` and the idle `tud_task()` main loop** — where it correctly sits waiting for USB *device* events that never arrive on this host-only USB model. That idle state is the defined success end-state for Track A.

Three blockers were found and resolved; each is either a genuine, toolchain-version build fix (safe for hardware) or a sim-only shim behind `-DQEMU_SIM=1` (no effect on real-hardware builds). One additional QEMU-model gap (USB **device mode**) is the subject of Track B and is reported below, with the exact register inventory.

Final LPUART1 console:

```
TinyUF2
App invalid
Start DFU mode
Boot Mode = 0, fcfb_valid = 0
Writing TinyUF2 image to flash.
Erase and Write at address = 0x30000000
 ... (0x30001000 .. 0x30009000) ...
Erase and Write at address = 0x3000A000
TinyUF2 copied to flash.
QEMU_SIM: tud_init() returned, entering main loop
QEMU_SIM: main loop alive (tud_task idle, awaiting USB device events)
QEMU_SIM: main loop alive (tud_task idle, awaiting USB device events)
   ...heartbeat repeats forever...
```

---

## How to reproduce

```bash
# 1. deps (once): clones mcux-sdk + inits tinyusb/uf2 submodules
cd /Users/nicholasnewdigate/Development/tinyuf2
python tools/get_deps.py mimxrt10xx
git submodule update --init --depth 1 lib/tinyusb lib/uf2

# 2. build + run headless (builds the QEMU_SIM variant, boots, prints console)
ports/mimxrt10xx/qemu/run-qemu.sh 8
```

Logs land in `/tmp/uf2_qemu/{serial,unimp,usbtrace}.log`.

The **default (real-hardware) build** is unchanged and still links:

```bash
cd ports/mimxrt10xx
cmake -B build -G Ninja -DBOARD=imxrt1170_evk -DTOOLCHAIN=gcc \
  -DCMAKE_BUILD_TYPE=MinSizeRel \
  -DCMAKE_C_COMPILER=/Applications/ARM_10/bin/arm-none-eabi-gcc
cmake --build build       # -> build/tinyuf2.{elf,bin,hex,uf2}, identical text size
```

---

## Success criteria — status

| # | Criterion | Status | Evidence |
|---|-----------|--------|----------|
| 1 | Builds with ARM_10 GCC | ✅ | `build/tinyuf2.elf` (text 25700) and `build-qemu/tinyuf2.elf` (text 25260) both link |
| 2 | RAM image loads + starts on `-M mimxrt1170-evk` | ✅ | reaches `main()` / first `TUF2_LOG` (needs the loader PC fix, below) |
| 3 | Runs clock/UART init, prints to LPUART1 | ✅ | `SystemInit` + `BOARD_BootClockRUN` complete; `TinyUF2\r\n` etc. on console |
| 4 | Reaches `tud_init()` / idle main loop | ✅ | `tud_init() returned` + repeating `main loop alive` heartbeat |
| 5 | Written report + gap list + register inventory | ✅ | this file, `usb-device-register-inventory.md` |

Memory layout of the loaded ELF (matches the model's RAM map; all RAM-backed):

| Section | VMA | Note |
|---|---|---|
| `.flash_config` | `0x2024c400` | FCFB |
| `.ivt` | `0x2024d000` | image vector table |
| `.interrupts` | `0x2024e000` | ARM vector table (`__isr_vector`) |
| `.text` | `0x2024e400` | code; entry point ~`0x202519xx` (Thumb) |
| `.data` | `0x20260000` | (DTCM-mapped-to-OCRAM in the RAM linker) |
| stack top | `0x20280000` | `ORIGIN(m_data)+LENGTH(m_data)` |

---

## Blockers found & resolutions

### B1 — Link failure: "invalid length for memory region m_ivt"  (build fix, not sim-only)

`cmake --build` failed at link with:

```
ld: invalid length for memory region m_ivt
```

**Root cause.** In `ports/mimxrt10xx/linker/boot.ld` (and `app.ld`) the MEMORY-region
lengths were defined with `PROVIDE(...)`:

```ld
PROVIDE(_ivt_length = 0x1000);
...
m_ivt (RX) : ORIGIN = _ivt_origin, LENGTH = _ivt_length
```

GNU `ld` 2.35.1 evaluates `MEMORY` lengths in an early pass, *before* `PROVIDE`
symbols are resolved, so `_ivt_length` reads as undefined there → "invalid length".
The first region whose length is `PROVIDE`-only (`m_ivt`) is exactly where it dies;
`m_flash_config` survives because its length (`_fcfb_length`) is a plain assignment.
(Older parts like `MIMXRT1011_ram.ld` already plain-assign `_text_length`, so this
was latent for RT1176, which relied entirely on the `PROVIDE`s. Newer toolchains
were evidently more lenient; ARM_10 / binutils 2.35.1 is not.)

**Fix.** Convert the three length symbols from `PROVIDE(...)` to plain assignments
in `boot.ld` and `app.ld`. The output is byte-identical (the C externs that read
`_ivt_length`/`_interrupts_length` see the same addresses), so this is **safe for
real hardware** and is arguably a real bug fix, not a sim hack. *Not* guarded by
`QEMU_SIM`.

### B2 — CPU lockup at reset: PC=0, SP=0  (run-side fix, no QEMU edit)

First raw run aborted instantly:

```
qemu: fatal: Lockup: can't escalate 3 to HardFault (current priority -1)
R13=ffffffe0 R14=fffffff9 R15=00000000
```

**Root cause.** `hw/arm/fsl-imxrt1170.c` resets the CM7 with
`init-nsvtor = FLEXSPI1_BASE (0x30000000)` — i.e. it expects an **XIP image**
whose vector table is at the FlexSPI window. TinyUF2 is a **RAM image**: its vector
table is at `0x2024e000` (OCRAM) and `0x30000000` is uninitialised (=0) RAM. The
M7 reset therefore latches SP=`*0x30000000`=0 and PC=`*0x30000004`=0 → instant
fault → lockup. There is no BootROM/SDP model to redirect the vector base.

**Fix (no QEMU change).** The NXP `Reset_Handler` is self-sufficient — it sets
`SCB->VTOR = __isr_vector` *and* loads MSP from the vector table itself before
touching the stack:

```asm
Reset_Handler:
    cpsid i
    ldr r0,=0xE000ED08 ; ldr r1,=__isr_vector ; str r1,[r0]   ; VTOR = 0x2024e000
    ldr r2,[r1] ; msr msp, r2                                  ; MSP  = __StackTop
```

So we only need the core to **start at the ELF entry**. The board calls
`armv7m_load_kernel` during machine init (registering the CPU reset first); a
generic-loader device created from `-device` realizes afterward, so its reset runs
*after* the CPU reset and can override PC. Hence:

```
-device loader,cpu-num=0,addr=<ELF entry>
```

This overrides PC to the entry; `Reset_Handler` then fixes SP and VTOR. (Writing
SP/PC into `0x30000000` via `loader,data=` would be too late — the CPU has already
latched them. Setting PC directly is the reliable path.) The run script extracts
the entry from the ELF automatically.

> **Model suggestion (optional, for the QEMU owner):** support RAM-linked images.
> Either (a) honour the ELF entry point for M-profile reset, or (b) expose
> `init-nsvtor` as a settable machine property / accept a second small "boot vector"
> blob, or (c) add a minimal BootROM/SDP stub that sets VTOR to the loaded image's
> vector table. Any of these removes the need for the `-device loader` workaround.

### B3 — Infinite spin: USB PHY PLL lock never sets  (sim-only shim, `QEMU_SIM`)

After "Start DFU mode" the firmware spun forever; the `-d` log filled with:

```
imx_usbphy_read: Read from non-existing USB PHY register 0xa0   (x ~1.7M)
```

**Root cause.** `board_dfu_init()` → `board_usb_init()` →
`CLOCK_EnableUsbhs0PhyPllClock()` (mcux-sdk `fsl_clock.c:1753`) ends with:

```c
while (0UL == (USBPHY1->PLL_SIC & USBPHY_PLL_SIC_PLL_LOCK_MASK)) { }
```

`USBPHY1->PLL_SIC` is offset **0xA0** (PLL control/status; `PLL_LOCK` = bit 31,
read-only). QEMU's `imx.usbphy` model does **not** implement offset 0xA0, returns 0
("non-existing register 0xa0"), so `PLL_LOCK` never sets → hang.

**Fix.** Under `QEMU_SIM`, skip the USB PHY PLL clock-enable calls in
`board_usb_init()` (the PHY PLL only matters for real USB signalling; the rest of
PHY setup and the DCD do not need the lock). See *QEMU-model gaps* G3 below for the
hardware-model fix.

### Aftermath — FlexSPI ROM API would fault next  (sim-only shim, `QEMU_SIM`)

With B3 bypassed, the next step `board_flash_init()` calls `ROM_API_Init()` /
`ROM_FLEXSPI_NorFlash_Init()` (mcux-sdk `fsl_romapi.c`), which dereference the NXP
**BootROM** FlexSPI API function table. There is no BootROM mapped in the model, so
the fetched function pointer is garbage/unmapped → fault.

**Fix.** Under `QEMU_SIM`, `board_flash.c`:
- skips `ROM_API_Init()` / `ROM_FLEXSPI_NorFlash_Init()`,
- makes `board_flash_flush()` a **RAM-backed** `memcpy` into the `0x30000000`
  FlexSPI window (which *is* RAM in the model), and
- makes `board_flash_erase_app()` a RAM-backed `memset(0xFF)`.

This not only unblocks Track A (the self-flash on first boot now completes — see the
`Erase and Write at 0x3000xxxx` console lines) but also provides the **RAM-backed
flash write path Track B needs** to land a UF2 payload.

---

## TinyUF2-side changes (all isolated, hardware-safe)

| File | Change | Guard |
|------|--------|-------|
| `linker/boot.ld` | `PROVIDE(_ivt_length/_interrupts_length/_text_length)` → plain assignment | none (build fix, byte-identical) |
| `linker/app.ld` | same as above | none |
| `CMakeLists.txt` | `-DQEMU_SIM=1` → `target_compile_definitions(tinyuf2 PRIVATE QEMU_SIM=1)` | — |
| `boards.c` | skip USB PHY PLL clock-enable / lock-wait | `#if !QEMU_SIM` |
| `board_flash.c` | RAM-backed flush/erase, skip ROM API init | `#if QEMU_SIM` |
| `src/main.c` | bring-up markers after `tud_init()` + loop heartbeat | `#if QEMU_SIM` |

**Regression check:** the default build (no `QEMU_SIM`) links to a byte-identical
text size (25700) before and after these edits — real-hardware USB + FlexSPI paths
are untouched.

---

## QEMU-model gaps (for the model owner)

Phrased as actionable items. G1 is the Track B headline; the rest are smaller.

### G1 — USB OTG **device/peripheral mode** is not modelled (the big one)

- **What.** `USB_OTG1` @ `0x40430000` is wired as `TYPE_CHIPIDEA`, which models only
  the **host (EHCI)** side. TinyUF2 is a USB **device**; its TinyUSB ChipIdea HS DCD
  (`dcd_ci_hs.c`) puts the controller in device mode and drives device-side DMA
  structures (dQH/dTD). The model ignores device mode, so the gadget never
  enumerates.
- **Observed.** Runtime trace of the DCD init against the model (EHCI opreg view):

  | order | op | offset | EHCI name | device-mode meaning | value |
  |---|---|---|---|---|---|
  | 1 | rd | `0x140` | USBCMD | USBCMD | `0x80000` |
  | 2 | wr | `0x140` | USBCMD | set RST | `0x80002` → model self-resets (good) |
  | 3 | wr | `0x158` | ASYNCLISTADDR | **ENDPTLISTADDR** (dQH base) | `0x20262000` |
  | 4 | wr | `0x144` | USBSTS | USBSTS (W1C) | `0x1000` |
  | 5 | wr | `0x148` | USBINTR | USBINTR | `0x107` (UI+UEI+PCI+URI) |
  | 6 | wr | `0x140` | USBCMD | set RS (run) | `0x1` |

  The DCD's **`USBMODE` write (offset `0x1A8`, CM=device) does not even reach the
  EHCI opreg layer** — the controller stays in host mode. After `RUN`, the DCD is
  interrupt-driven and waits for a USB **reset** event (`USBSTS.URI`) that a host
  controller never raises to a "device", so it idles forever.
- **Fix (Track B).** Add ChipIdea **device-mode** behaviour: honour `USBMODE.CM`,
  implement the device register block (`DEVICEADDR 0x154`, `ENDPTLISTADDR 0x158`,
  `USBMODE 0x1A8`, `ENDPTSETUPSTAT 0x1AC`, `ENDPTPRIME 0x1B0`, `ENDPTFLUSH 0x1B4`,
  `ENDPTSTAT 0x1B8`, `ENDPTCOMPLETE 0x1BC`, `ENDPTCTRL[0..7] 0x1C0..0x1DC`), walk
  the dQH/dTD lists, and raise `USBSTS`/`USBINTR` events (reset, port change,
  transfer complete). Full surface in `usb-device-register-inventory.md`.

### G2 — Cortex-M reset assumes an XIP image; RAM-linked images can't boot unaided

- **What.** `init-nsvtor = 0x30000000` only. A RAM image (vector table in OCRAM)
  resets to SP=PC=0 and locks up. (Detail in B2.)
- **Fix.** Honour the ELF entry for M-profile, or make `init-nsvtor` settable
  (machine property / `-global`), or add a tiny BootROM/SDP stub. Currently worked
  around with `-device loader,cpu-num=0,addr=<entry>`.

### G3 — `imx.usbphy` does not implement `PLL_SIC` (offset 0xA0); `PLL_LOCK` never sets

- **What.** Reads of USBPHY `0xA0` log "non-existing register 0xa0" and return 0.
  Any SDK that polls `USBPHY->PLL_SIC & PLL_LOCK` (the standard USB-HS clock bring-up)
  spins forever. (Detail in B3.)
- **Fix.** Model `PLL_SIC`/`PLL_SIC_SET/CLR/TOG` (0xA0/0xA4/0xA8/0xAC) and return
  `PLL_LOCK` (bit 31) set once `PLL_POWER`+`PLL_EN_USB_CLKS` are programmed. This is
  a ~10-line stub and would let the **unmodified** SDK USB clock init run, removing
  one `QEMU_SIM` shim.

### G4 — FlexSPI controller (`0x400CC000`) is a stub; no BootROM FlexSPI ROM-API

- **What.** `flexspi1-ctrl` is `create_unimplemented_device`; the boot logs show a
  few `MCR0` (offset 0x0) touches (1 write `SWRESET=0x1`, 2 reads) that no-op. More
  importantly, there is no BootROM, so the NXP `fsl_romapi.c` FlexSPI program/erase
  API (which TinyUF2 uses for real flashing) has nothing to call. The `0x30000000`
  XIP window itself is plain RAM (reads/writes act as RAM), which is why the
  `QEMU_SIM` RAM-backed flash shim works.
- **Fix (needed for Track B end-to-end).** Either model the FlexSPI controller with
  a backing flash, or keep the RAM-backed `0x30000000` window and let
  `board_flash_*` land there (the `QEMU_SIM` shim already does this). Track B can use
  the RAM-backed window as-is.

### Not a gap — things that worked out of the box

CCM, ANADIG/PLL (`BOARD_BootClockRUN` completes), DCDC, SRC, SNVS (LPGPR), IOMUXC,
OCOTP (serial read), LPUART1 console, SysTick, and the ChipIdea controller-reset
(`USBCMD.RST` self-clears, so `dcd_init` does not hang). Clock/PLL bring-up did
**not** require any bypass — good fidelity there.

---

## Files in this directory

- `run-qemu.sh` — repeatable headless build+run, captures all three logs.
- `REPORT.md` — this report.
- `usb-device-register-inventory.md` — the exact USB device-mode register/descriptor
  surface TinyUSB's DCD touches (Track B input, deliverable #4).
