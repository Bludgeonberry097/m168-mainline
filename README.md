# Galaxy A03 Core (SC9863A) — mainline Linux bring-up bundle

This bundle is a build overlay, not a full copy of the Linux source tree. The
GitHub Actions workflow downloads the vanilla Linux 6.18 source from kernel.org,
then applies the A03 Core DTS, kernel config changes, initramfs init and boot
image packaging from this repository.

## What changed

- Explicitly enables SC9863A SDIO0 (microSD) and SDIO3 (on-board eMMC) in the
  board DTS, and assigns stable MMC aliases (`mmc0` = eMMC, `mmc1` = microSD).
  The SoC include supplies the `sprd,sdhci-r11` nodes, clocks and IRQs.
- Keeps `MMC`, `MMC_BLOCK`, `MMC_SDHCI`, `MMC_SDHCI_PLTFM` and
  `MMC_SDHCI_SPRD` built-in. Adds the Spreadtrum UART driver, but does not
  select it as the console.
- Reduces console noise: `quiet loglevel=2` suppresses the SDHCI error-level
  register tables from the framebuffer console. The rescue init saves the full
  kernel ring buffer to `/tmp/boot-dmesg.log` before lowering the live console
  level, so the MMC failure details remain inspectable.
- Removes modules and unrelated PC storage/controller stacks (PCI, NVMe, SCSI,
  SATA, MTD, unrelated MMC hosts, Bluetooth and generic Wi-Fi stacks).
- Uses `ccache` in GitHub Actions with a persistent Actions cache.
- Builds a small embedded Alpine/BusyBox rescue initramfs. The large Arch Linux
  ARM filesystem is downloaded separately as a rootfs artifact.

## Where the Arch Linux ARM rootfs goes

**Do not flash `ArchLinuxARM-aarch64-latest.tar.gz` to the Android `boot`
partition.** It is a filesystem archive, not an Android boot image. Extract it
as root onto an ext4 Linux root partition (a microSD partition is the safest
first target while eMMC detection is being debugged). Preserve ownership,
permissions, symlinks, ACLs and extended attributes when extracting.

The `boot.img` contains the kernel plus a small built-in rescue initramfs. It
boots to a BusyBox shell by default and prints `/proc/partitions`. Once the
root partition is prepared and its PARTUUID is known, run the workflow with
`root_partuuid` set to that value. The initramfs waits for the matching block
partition, mounts it as ext4, and switches to `/sbin/init` in Arch Linux ARM.

The bundle intentionally does not choose an A03 Core internal partition number
or repartition eMMC. The current kernel run did not enumerate eMMC. The video
appears to show the standard SDHCI register dump emitted on controller errors;
this identifies an MMC/SD host failure, but the recording is not sharp enough
to read the exact command, timeout or register values. Hiding those rows from
the display does not fix the host: the complete log is retained at
`/tmp/boot-dmesg.log` in rescue mode. The uploaded files do not establish a safe
unused internal partition or its size. Do not write the rootfs to an internal
`mmcblk0pN` until the device's live partition map has been verified.

## Build outputs

The workflow artifact includes:

- `boot.img` and `boot-mainline-odin.tar` — kernel boot payloads.
- `kernel.config` — exact generated kernel config.
- `a032f.dtb` — the custom board DTB embedded by `shim.S` into the kernel
  payload. The stock DTB in the Android header is retained for packaging
  compatibility; it is not the DTB handed to mainline by the shim.
- `ArchLinuxARM-aarch64-latest.tar.gz` plus its `.sig` — generic AArch64
  userspace rootfs and upstream signature.

## Important limits

This is a source-level bring-up fix, not a claim that eMMC now works on the
physical A03 Core. If the eMMC controller still fails to probe, the next useful
artifact is the boot log around `sdhci-sprd` / `mmc`, plus `/sys/firmware/devicetree/base`
status of `mmc@20600000`. The next likely layer to inspect is board-specific
power/pinctrl/clock state; do not guess a partition to flash.

The Arch Linux ARM generic AArch64 image is userspace only for this purpose;
use the SC9863A kernel and DTB from this repository rather than its generic
kernel files.


## Arch Linux ARM console rootfs

When the workflow receives a non-empty userdata size (the A03 Core value is
26755444736 bytes), it creates a sparse ext4 image containing Arch Linux ARM
at the filesystem root. The image is intended for the GPT partition named
`userdata`; flashing it replaces that partition's contents.

The rootfs uses **systemd as PID 1**, with `multi-user.target` as its default target. BusyBox in the embedded initramfs only discovers
and mounts userdata, then calls `switch_root`. The Arch rootfs starts the
normal systemd PID 1 and enables `getty@tty1` for the framebuffer console and
`serial-getty@ttyGS0` for the USB CDC ACM console when that unit is present.

The default interactive account is `a3core`, password `root` (lab-only,
change it before exposing the device to an untrusted network). Fastfetch runs
in interactive shells. `a03-fbsoftkbd` draws a QWERTY keyboard on tty1 and
injects keystrokes via uinput; it requires a working framebuffer and a direct multitouch
evdev device (`INPUT_PROP_DIRECT` plus `ABS_MT_POSITION_X/Y`). Detection is by input
capabilities, not by device name, so multiple touchscreen backends can share it.
## Touchscreen status

The A03 Core vendor CTS source maps HWID `0x991110` and FWID `0x9954` to
Chipone **ICNL9911C**. The board DTS now uses that driver's expected
`chipone,x-res` and `chipone,y-res` properties. The vendor 4.14 CTS driver
has not yet been ported to the mainline 6.18 API, so this build does not claim
that touch or the soft keyboard is already operational.
