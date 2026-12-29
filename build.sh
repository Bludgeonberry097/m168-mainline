#!/usr/bin/env bash
set -euo pipefail

KVER="${KVER:-6.18}"
RESCUE_ROOTFS="${RESCUE_ROOTFS:-alpine-minirootfs-3.25.1-aarch64.tar.gz}"
ROOT_PARTUUID="${ROOT_PARTUUID:-}"
ARCH="arm64"
CROSS_COMPILE="${CROSS_COMPILE:-aarch64-linux-gnu-}"
TOP="$PWD"
DTS="$TOP/a032f.dts"

export ARCH CROSS_COMPILE

if [[ -n "$ROOT_PARTUUID" ]]; then
    if [[ ! "$ROOT_PARTUUID" =~ ^[[:xdigit:]-]+$ ]]; then
        echo "ROOT_PARTUUID must contain only hex digits and hyphens" >&2
        exit 1
    fi
fi

if ! command -v ccache >/dev/null 2>&1; then
    echo "ccache not installed; continuing without compiler cache" >&2
    KCC="${CROSS_COMPILE}gcc"
else
    export CCACHE_BASEDIR="$TOP"
    export CCACHE_COMPILERCHECK=content
    KCC="ccache ${CROSS_COMPILE}gcc"
fi

curl -fL --retry 3 "https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-${KVER}.tar.xz" -o "linux-${KVER}.tar.xz"
tar -xf "linux-${KVER}.tar.xz"
curl -fL --retry 3 "https://dl-cdn.alpinelinux.org/alpine/v3.25/releases/aarch64/${RESCUE_ROOTFS}" -o "$RESCUE_ROOTFS"

rm -rf "$TOP/rootfs"
mkdir -p "$TOP/rootfs"
tar -xzf "$RESCUE_ROOTFS" -C "$TOP/rootfs"
cp "$TOP/init" "$TOP/rootfs/init"

# An optional PARTUUID enables the external Arch Linux ARM root partition.
# When it is blank, the phone starts in the embedded BusyBox rescue shell.
if [[ -n "$ROOT_PARTUUID" ]]; then
    sed -i "s|rootwait rdinit=/init|root=PARTUUID=${ROOT_PARTUUID} rootfstype=ext4 rw rootwait rdinit=/init|" "$DTS"
fi

printf 'dir /dev 755 0 0\nnod /dev/console 600 0 0 c 5 1\n' > "$TOP/nodes.txt"

cd "$TOP/linux-${KVER}"
cp "$DTS" arch/arm64/boot/dts/sprd/a032f.dts
echo 'dtb-$(CONFIG_ARCH_SPRD) += a032f.dtb' >> arch/arm64/boot/dts/sprd/Makefile

make defconfig

# Keep only the SoC-critical path plus a framebuffer rescue console.
for s in $(sed -n 's/^config \(ARCH_[A-Z0-9_]*\)$/\1/p' arch/arm64/Kconfig.platforms); do
    [[ "$s" == ARCH_SPRD ]] || scripts/config -d "$s"
done
scripts/config -e ARCH_SPRD \
    -e SPRD_COMMON_CLK -e SPRD_SC9863A_CLK -e SPRD_TIMER \
    -e MMC -e MMC_BLOCK -e MMC_SDHCI -e MMC_SDHCI_PLTFM -e MMC_SDHCI_SPRD \
    -e SERIAL_SPRD \
    -e DRM -e DRM_SIMPLEDRM -e DRM_FBDEV_EMULATION \
    -e FB -e VT -e VT_CONSOLE -e FRAMEBUFFER_CONSOLE -e FONT_TER16x32 \
    -e DEVTMPFS -e DEVTMPFS_MOUNT -e BLK_DEV_INITRD \
    -e PROC_FS -e SYSFS -e DEVPTS_FS -e TMPFS \
    -e EXT4_FS -e EXT4_FS_POSIX_ACL -e EXT4_FS_SECURITY \
    -e F2FS_FS \
    -e PSTORE -e PSTORE_CONSOLE -e PSTORE_RAM \
    -e BINFMT_ELF -e BINFMT_SCRIPT

# The device has eMMC/SD, not PCIe/NVMe/SCSI/SATA/MTD or PC peripherals.
for s in \
    MODULES ACPI ACPI_DEBUG PCI PCIEPORTBUS PCIEAER HOTPLUG_PCI \
    SCSI SCSI_LOWLEVEL ATA BLK_DEV_NVME NVME_CORE BLK_DEV_MD BLK_DEV_DM \
    MTD MTD_NAND_CORE MTD_RAW_NAND MTD_SPI_NAND \
    MMC_ARMMMCI MMC_STM32_SDMMC MMC_SDHCI_ACPI MMC_SDHCI_PCI \
    MMC_SDHCI_OF_ARASAN MMC_SDHCI_OF_AT91 MMC_SDHCI_OF_DWCMSHC \
    MMC_SDHCI_CADENCE MMC_SDHCI_F_SDH30 MMC_SPI MMC_DW MMC_MTK \
    MMC_SDHCI_XENON MMC_CQHCI MMC_HSQ MMC_TEST \
    BT NFC CAN WLAN CFG80211 MAC80211 \
    BLK_DEV_LOOP BLK_DEV_NBD BLK_DEV_BSG \
    BTRFS_FS EROFS_FS SQUASHFS_FS NFS_FS CIFS \
    MEDIA_SUPPORT SOUND HDA_INTEL DRM_NOUVEAU DRM_AMDGPU DRM_V3D \
    DRM_ETNAVIV DRM_LIMA DRM_PANFROST DRM_PANTHOR DRM_VIRTIO_GPU \
    DRM_HDLCD DRM_KOMEDA DRM_MALI_DISPLAY DRM_PL111 DRM_HISI_HIBMC \
    DRM_HISI_KIRIN DRM_TIDSS DRM_POWERVR DRM_NWL_DSI DRM_CDNS_DSI \
    USB_NET_DRIVERS USB_SERIAL NFC_PN533 USB_SERIAL_FTDI_SIO \
    SERIAL_8250 SERIAL_8250_CONSOLE SERIAL_8250_PCI SERIAL_8250_PNP \
    SERIAL_AMBA_PL011 SERIAL_AMBA_PL011_CONSOLE \
    SERIAL_SPRD_CONSOLE MAGIC_SYSRQ_SERIAL \
    DEBUG_KERNEL DEBUG_FS DEBUG_MISC PNP_DEBUG_MESSAGES SLUB_DEBUG \
    PRINTK_TIME CORESIGHT CORESIGHT_LINKS CORESIGHT_LINK_AND_SINKS; do
    scripts/config -d "$s"
done

# No loadable modules: all required storage, console and filesystem drivers
# are built into Image so initramfs can see eMMC before mounting rootfs.
scripts/config -d MODULES \
    --set-str INITRAMFS_SOURCE "$TOP/rootfs $TOP/nodes.txt" \
    --set-val INITRAMFS_ROOT_UID -1 \
    --set-val INITRAMFS_ROOT_GID -1

make olddefconfig

for s in ARCH_SPRD SPRD_SC9863A_CLK MMC MMC_BLOCK MMC_SDHCI \
         MMC_SDHCI_PLTFM MMC_SDHCI_SPRD SERIAL_SPRD DRM_SIMPLEDRM \
         FRAMEBUFFER_CONSOLE DEVTMPFS EXT4_FS; do
    grep -q "^CONFIG_${s}=y$" .config || {
        echo "Required CONFIG_${s}=y missing after olddefconfig" >&2
        exit 1
    }
done
if grep -q '^CONFIG_MODULES=y$' .config; then
    echo "CONFIG_MODULES unexpectedly enabled" >&2
    exit 1
fi

make -j"$(nproc)" CC="$KCC" Image sprd/a032f.dtb
cp arch/arm64/boot/dts/sprd/a032f.dtb "$TOP/a032f.dtb"
cp arch/arm64/boot/Image "$TOP/Image"
cp .config "$TOP/kernel.config"

cd "$TOP"
SIZE=$(python3 -c "import struct; print(0x180000 + struct.unpack_from('<Q', open('Image','rb').read(64),16)[0])")
"${CROSS_COMPILE}gcc" -nostdlib -static -no-pie -DIMAGE_SIZE="$SIZE" \
    -Wl,-Ttext=0 -Wl,--build-id=none shim.S -o shim.elf
"${CROSS_COMPILE}objcopy" -O binary -j .text shim.elf shim.bin
test "$(stat -c%s shim.bin)" -eq $((0x180000))
python3 pack.py Image

if command -v ccache >/dev/null 2>&1; then
    ccache --show-stats
fi
