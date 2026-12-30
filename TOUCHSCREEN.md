# A03 Core multi-revision touchscreen bring-up

Galaxy A03 Core is not safe to model as one fixed touchscreen IC. The A03 Core
vendor kernel/device sources and recovery package expose separate controller
families. The current Linux port must not hard-code the test handset's Chipone
panel as the only supported revision.

## Controller families and evidence

| Family | Evidence in A03 Core vendor/device files | Bus / status |
|---|---|---|
| Chipone CTS / ICNL9911 family | `chipone-tddi_ss.ko`, `a03_cts_fw.bin` (63,316 bytes), `a03_cts_fw_txd.bin` (62,108 bytes); HWID/FWID identification in vendor CTS source | SPI1; source is present in the Vildan 4.14 tree; port required |
| Novatek NT36xxx / NT36525B | `nt36xxx_ss.ko`, `a03_nts_fw.bin` and MP firmware; NVT trim-ID probe in vendor source | SPI1; source is present; port required |
| Ilitek TDDI | `ilitek-tddi.ko`, `a03_its_fw.bin` and MP configuration | SPI according to module strings; source is external to the inspected A03 Core kernel tree; port/adaptation required |
| FocalTech FT5x0x / FT6336GU | `focaltech_ts.ko`; module metadata reports an I2C driver | I2C; no matching A03 Core controller node or source was found in the inspected kernel tree; do not bind speculatively |

GalaxyCore (`gcore_ss`, `gcore_7202h`, `GC7202/GC7202H`) is intentionally
excluded from this Linux bring-up. Do not copy its source, firmware, Kconfig
symbols, or DT nodes into the mainline build.

The test handset's Android logs identify its active controller as Chipone
ICNL9911C (HWID `0x991110`, FWID `0x9954`). That is one revision, not a
universal A03 Core assumption.

## Probe and firmware rules

All controllers on the shared SPI1/CS0 path must have independent, bounded
read-only identification probes. A backend must return `-ENODEV` if the
controller identity does not match. The generic `touchpanel` OF node may be
matched by multiple backends only if every backend safely rejects unknown IDs.

No backend may erase flash or write firmware before confirming its own chip ID
and the matching firmware family. Firmware files are separate per family:
`a03_cts_fw*.bin`, `a03_nts_fw.bin`, and `a03_its_fw.bin`. Never substitute one
family's firmware for another. Initial mainline bring-up should prefer the
controller's already-running firmware and keep automatic flashing disabled
until read-only identification and transfer stability are proven.

## Port status

- Chipone CTS SPI source is available in the A03 Core 4.14 vendor kernel. Its
  vendor module init must be changed: it currently registers only when a
  vendor `lcd_name=` boot argument matches one particular panel name. Mainline
  must rely on DT plus CTS HWID/FWID probe instead.
- Novatek source is available in the same vendor tree. It has its own trim-ID
  table and panel-specific firmware properties; retain those checks and do not
  force the Chipone properties onto it.
- Ilitek's A03 Core module is SPI-based. The public IPIO TDDI source documents
  SPRD and SPI support, but its supported chip IDs and firmware must be matched
  to the A03 `a03_its_fw.bin` image before it is enabled in the device tree.
- FocalTech's A03 Core recovery module is I2C (`i2c:focaltech_ts`) and reports
  FT5x0x/FT6336GU strings. The inspected A03 touchpanel DTS only describes a
  shared SPI node. Until the board's FocalTech I2C address, IRQ/reset GPIO and
  DT node are confirmed, keep this backend unbound rather than guessing an I2C
  address or reusing SPI pins.
- The on-screen keyboard selects a direct multitouch evdev device by input
  capabilities rather than by a fixed device name. It can therefore work with
  Chipone, Novatek, Ilitek or FocalTech once the matching driver is registered.

## Validation required

1. Build every enabled backend against the selected Linux 6.18 baseline.
2. Verify that only one backend binds on a given phone and that wrong-ID probes
   leave the controller untouched.
3. Test at least one device from each available panel revision, checking
   multitouch coordinates, reset/IRQ behaviour and long-duration stability.
4. Test firmware loading separately; do not treat a successful compile or a
   registered input device as proof that the screen is working.
