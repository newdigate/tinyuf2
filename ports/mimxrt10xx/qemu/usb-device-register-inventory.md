# USB device-mode register & descriptor inventory (Track A → Track B input)

This is the **exact, bounded surface** that TinyUSB's ChipIdea HS device driver
(`lib/tinyusb/src/portable/chipidea/ci_hs/dcd_ci_hs.c`) touches on the i.MX RT1170
USB OTG controller. Implementing these in QEMU's `hw/usb/chipidea` device path is
sufficient to enumerate TinyUF2 and accept a UF2 write. Offsets are relative to the
USB OTG core base (`USB_OTG1 = 0x40430000`, `USB_OTG2 = 0x4042C000`).

Sources: static analysis of `dcd_ci_hs.c` + `ci_hs_type.h`, confirmed by a runtime
EHCI-opreg trace of the live DCD init (see `REPORT.md` §G1). Register layout matches
IMXRT1170RM "USB" chapter (ChipIdea / "transdimension").

---

## 1. Register map (only what the DCD uses)

Operational registers begin at core base **+0x140** (after CAPLENGTH/HCS/HCC/DCC).

| Offset | Name | Dir by DCD | Bits the DCD relies on | Notes for the model |
|-------:|------|-----------|------------------------|---------------------|
| `0x124` | `DCCPARAMS` | R | `DEN[4:0]` = device endpoint count | DCD reads it via `ci_ep_count()` to size loops. Return e.g. 8. |
| `0x140` | `USBCMD` | R/W | `RS`(0) run, `RST`(1) reset, `ITC[23:16]` | `RST` write must self-clear after a controller reset (already works). `RS`=1 starts the device. |
| `0x144` | `USBSTS` | R/W1C | `UI`(0), `UEI`(1), `PCI`(2), `URI`(6=reset), `SLI`(8 suspend), `SRI`(7 SOF) | **Model raises these** to signal events; DCD W1C-acknowledges. This is the primary event channel. |
| `0x148` | `USBINTR` | R/W | same bit positions as USBSTS | Interrupt enables. DCD sets `0x107` (UI+UEI+PCI) +/- reset/SOF. Gate IRQ with `USBSTS & USBINTR`. |
| `0x14C` | `FRINDEX` | R | frame number | Read on SOF only. Return a free-running frame counter. |
| `0x154` | `DEVICEADDR` | R/W | `USBADR[31:25]`, `USBADRA`(24) advance | DCD writes `(addr<<25)|(1<<24)` on SET_ADDRESS; model latches the device address (apply on status stage). Also read to test "addressed". **EHCI aliases this as PERIODICLISTBASE — must be device-typed.** |
| `0x158` | `ENDPTLISTADDR` | W | 2K-aligned pointer to dQH array | Base of the `dcd_qhd_t[ep][2]` array in guest RAM. **EHCI aliases this as ASYNCLISTADDR.** Trace showed `0x20262000`. |
| `0x178` | `ENDPTNAK` | R/W1C | per-endpoint NAK | DCD clears it in `bus_reset` (`reg = reg`). Can be a no-op/W1C. |
| `0x17C` | `ENDPTNAKEN` | W | | DCD writes 0. No-op. |
| `0x184` | `PORTSC1` | R/W | `CCS`(0 connect), `FPR`(6 resume), `SUSP`(7), `PSPD[27:26]` speed | **Model drives `CCS` and `PSPD`** to advertise connection + speed (00=FS, 10=HS). DCD reads these on every port-change/suspend. EHCI PORTSC, device-flavoured. |
| `0x1A4` | `OTGSC` | R/W | OTG status/control | Lightly touched; safe to stub as RAZ/WI. |
| `0x1A8` | `USBMODE` | R/W | `CM[1:0]` (2=device), `SLOM`(3) | **The switch that selects device mode.** Currently *ignored* by the host model — the headline gap. Honour `CM=2`. |
| `0x1AC` | `ENDPTSETUPSTAT` | R/W1C | bit `n` = SETUP on EP`n` OUT | **Model sets bit0** when a SETUP packet is delivered to EP0; DCD W1C-acks then reads the setup bytes from dQH[0][0]. |
| `0x1B0` | `ENDPTPRIME` | R/W | bit `n` OUT, bit `n+16` IN | DCD sets to "prime" an endpoint after building a dTD. **Model: on prime, start servicing that endpoint's dQH/dTD**, then clear the prime bit. DCD also `while(ENDPTPRIME){}` in bus_reset — must read back 0 when idle. |
| `0x1B4` | `ENDPTFLUSH` | R/W | bit mask | DCD writes `0xFFFFFFFF` then `while(ENDPTFLUSH){}`. **Model must clear it to 0** (else hang). |
| `0x1B8` | `ENDPTSTAT` | R | bit `n`/`n+16` endpoint primed/ready | Status mirror of prime/active. Return 0 when idle. |
| `0x1BC` | `ENDPTCOMPLETE` | R/W1C | bit `n` OUT, `n+16` IN | **Model sets the bit when a dTD finishes**; raises `USBSTS.UI`. DCD reads it, W1C-acks, and completes the transfer. Core of the transfer path. |
| `0x1C0..0x1DC` | `ENDPTCTRL[0..7]` | R/W | `RXE`(7)/`TXE`(23) enable, `RXT/TXT[1:0]` type @ bits2/18, `RXS`(0)/`TXS`(16) stall, `RXR`(6)/`TXR`(22) toggle reset | DCD enables/configures each endpoint. EP0 is fixed control. Model honours enable + type; stall sets a STALL response. |

**Device-mode-specific (no meaningful host-EHCI behaviour) — the registers Track B
must add or re-type:** `DEVICEADDR(0x154)`, `ENDPTLISTADDR(0x158)`, `USBMODE(0x1A8)`,
`ENDPTSETUPSTAT(0x1AC)`, `ENDPTPRIME(0x1B0)`, `ENDPTFLUSH(0x1B4)`,
`ENDPTSTAT(0x1B8)`, `ENDPTCOMPLETE(0x1BC)`, `ENDPTCTRL[0..7](0x1C0..)`,
`ENDPTNAK(0x178)`, `ENDPTNAKEN(0x17C)`.

USBSTS/USBSTS-bit reference (`dcd_ci_hs.c`): `INTR_USB=bit0`, `INTR_ERROR=bit1`,
`INTR_PORT_CHANGE=bit2`, `INTR_RESET=bit6`, `INTR_SOF=bit7`, `INTR_SUSPEND=bit8`,
`INTR_NAK=bit16`.

---

## 2. Descriptor structures in guest RAM

The DCD allocates one 2K-aligned `dcd_data_t` (`ENDPTLISTADDR` points at `qhd`):

```
dcd_data_t {
  dcd_qhd_t qhd[EP_MAX][2];   // [endpoint][0=OUT,1=IN], 64-byte each, 64-aligned
  dcd_qtd_t qtd[EP_MAX][2];   // 32-byte each, 32-aligned
}
```

### dQH — device Queue Head (64 bytes; only 48 used by HW)

| Word | Field | Meaning (model reads) |
|---|---|---|
| 0 | caps | `int_on_setup`(bit15), `max_packet_size`(bits16..26), `zero_length_termination`(bit29), `iso_mult`(30..31) |
| 1 | `qtd_addr` | current dTD pointer |
| 2..9 | `qtd_overlay` | a `dcd_qtd_t` overlay the HW updates as it executes |
| 10..11 | `setup_request` | **8-byte SETUP packet the model writes here for EP0 OUT** (`qhd[0][0].setup_request`) |
| 12..15 | sw-only (`ff`, reserved) | ignore |

### dTD — device Transfer Descriptor (32 bytes; 28 used)

| Word | Field | Meaning |
|---|---|---|
| 0 | `next` | next dTD physical addr; `0x1` = terminate (`QTD_NEXT_INVALID`) |
| 1 | token | `active`(bit7) — **model clears when done**; `halted`(6), `buffer_err`(5), `xact_err`(3), `int_on_complete`(bit15), `total_bytes`(bits16..30) — **model decrements as it moves data** |
| 2..6 | `buffer[5]` | 4K-page buffer pointers (word2 keeps low 12 bits as the start offset) |
| 7 | sw-only (`expected_bytes`) | ignore |

The DCD does `dcache_clean_invalidate` around these — a QEMU model using
`dma_memory_read/write` against guest RAM sees coherent data, no cache concern.

---

## 3. Event sequence the model must drive (enumeration → UF2 write)

The DCD is interrupt-driven. To enumerate, the model must *generate* these (none
occur today because the controller stays in host mode):

1. **Attach / reset.** Set `PORTSC1.CCS=1` and `PORTSC1.PSPD` (10=HS / 00=FS); set
   `USBSTS.URI(bit6)` + `USBSTS.PCI(bit2)`; assert IRQ. → DCD `bus_reset()` then
   `dcd_event_bus_reset`. (bus_reset writes `ENDPTFLUSH=0xFFFFFFFF` and spins until
   it reads back 0 — model must clear it.)
2. **SETUP (control).** Write the 8 SETUP bytes into `qhd[0][0].setup_request`, set
   `ENDPTSETUPSTAT.bit0=1`, set `USBSTS.UI`, assert IRQ. → DCD `dcd_event_setup_received`.
3. **Control data/status & all transfers.** DCD builds a dTD, links it into the
   dQH, writes `ENDPTPRIME` (bit `ep` OUT / `ep+16` IN). Model: read the dQH/dTD,
   move `total_bytes` between the `buffer[]` pages and the (virtual) host, clear
   `active`, set `ENDPTCOMPLETE` (same bit), set `USBSTS.UI`, assert IRQ. → DCD
   `process_edpt_complete_isr` → `dcd_event_xfer_complete`.
4. **SET_ADDRESS.** DCD writes `DEVICEADDR=(addr<<25)|(1<<24)` during the status
   stage; model latches and uses `addr` thereafter.
5. **SET_CONFIGURATION / endpoint open.** DCD writes `ENDPTCTRL[n]` (enable+type);
   model registers EP `n` IN/OUT for bulk (MSC uses bulk IN+OUT).

After enumeration, MSC BOT/SCSI (`INQUIRY`, `READ CAPACITY`, `READ(10)`,
`WRITE(10)`) flow as ordinary bulk transfers via steps 3 above. A `WRITE(10)` of a
`CURRENT.UF2` block reaches GhostFAT → `board_flash_write` → (QEMU_SIM RAM-backed)
`board_flash_flush` into the `0x30000000` window — already exercised in Track A (see
the `Erase and Write at 0x3000xxxx` console lines).

---

## 4. Minimal implementation checklist for the QEMU device model

- [ ] Decode `USBMODE.CM`; when device, route the op-register block to a device
      state machine instead of EHCI host logic.
- [ ] Implement the device registers in §1 (esp. `ENDPTLISTADDR`, `ENDPTPRIME`,
      `ENDPTFLUSH`→clears, `ENDPTCOMPLETE`, `ENDPTSETUPSTAT`, `ENDPTCTRL[]`,
      `DEVICEADDR`, `PORTSC1.CCS/PSPD`).
- [ ] dQH/dTD walker using `dma_memory_read/write` (§2); honour `active`,
      `total_bytes`, `buffer[5]`, `next`/`0x1`-terminate.
- [ ] Raise `USBSTS`/IRQ for: bus reset (URI+PCI), setup (UI+ENDPTSETUPSTAT), and
      transfer complete (UI+ENDPTCOMPLETE). Gate IRQ on `USBSTS & USBINTR`.
- [ ] Register the gadget as a `USBDevice` on an internal QEMU USB bus and translate
      dTD transfers ↔ `USBPacket` so a host controller / qtest harness can drive
      `GET_DESCRIPTOR`, `SET_CONFIGURATION`, and MSC BOT (Track B B1).
- [ ] Assert enumerated identity: `VID 0x239A`, `PID 0x0099`, product `"RT1170 EVK"`,
      MSC volume `"RT1170BOOT"`.
