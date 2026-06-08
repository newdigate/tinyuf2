/*
 * MIMXRT1176 XIP linker variant for the QEMU closed-loop (Track C).
 *
 * Identical to MIMXRT1176_ram.ld except the boot header origin (_fcfb_origin)
 * is placed in the FlexSPI NOR XIP window instead of OCRAM, so boot.ld lays the
 * FCFB / IVT / interrupts / text out at their flash addresses (the "Flash
 * Stored" column in MIMXRT1176_ram.ld):
 *   FCFB 0x30000400, IVT 0x30001000, interrupts 0x30002000, text 0x30002400.
 * This works in the QEMU model because the FlexSPI window is modelled as RAM, so
 * no real FlexSPI controller configuration is needed to execute from it.
 * data/bss/stack still live in RAM (OCRAM/DTCM); only code + headers are XIP.
 */
_itcm_base  = 0x00000000;
_itcm_size  = 256K;

_dtcm_base  = 0x20260000;
_dtcm_size  = 128K;

_ocram_base = 0x20280000;
_ocram_size = 128K;

/* XIP: boot header in the FlexSPI NOR window (flash_base + 0x400). */
_fcfb_origin = 0x30000400;

_flash_base = 0x30000000;
