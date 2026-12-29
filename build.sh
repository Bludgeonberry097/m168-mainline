#!/usr/bin/env bash
set -euo pipefail

KVER="${KVER:-6.18}"
RESCUE_ROOTFS="${RESCUE_ROOTFS:-alpine-minirootfs-3.25.1-aarch64.tar.gz}"
ROOT_PARTUUID="${ROOT_PARTUUID:-}"
USERDATA_SIZE_BYTES="${USERDATA_SIZE_BYTES:-}"
ARCH="arm64"
CROSS_COMPILE="${CROSS_COMPILE:-aarch64-linux-gnu-}"
TOP="$PWD"
DTS="$TOP/a032f.dts"
ARCH_ROOTFS_TARBALL="ArchLinuxARM-aarch64-latest.tar.gz"
ARCH_ROOTFS_URL="https://os.archlinuxarm.org/os/${ARCH_ROOTFS_TARBALL}"
ARCH_ROOTFS_CACHE_DIR="${ARCH_ROOTFS_CACHE_DIR:-$TOP/.cache/archlinuxarm}"
ARCH_ROOTFS_GPG_KEY="68B3537F39A313B3E574D06777193F152BDBE6A6"

export ARCH CROSS_COMPILE

if [[ ! "$KVER" =~ ^[0-9]+\.[0-9]+(\.[0-9]+)?$ ]]; then
    echo "KVER must look like 6.18, 6.18.71 or 7.4" >&2
    exit 1
fi

if [[ -n "$ROOT_PARTUUID" && ! "$ROOT_PARTUUID" =~ ^[[:xdigit:]-]+$ ]]; then
    echo "ROOT_PARTUUID must contain only hex digits and hyphens" >&2
    exit 1
fi

if [[ -n "$USERDATA_SIZE_BYTES" ]]; then
    if [[ ! "$USERDATA_SIZE_BYTES" =~ ^[0-9]+$ ]]; then
        echo "USERDATA_SIZE_BYTES must be an integer byte count from blockdev --getsize64" >&2
        exit 1
    fi
    if (( USERDATA_SIZE_BYTES < 2147483648 )); then
        echo "USERDATA_SIZE_BYTES is under 2 GiB; refusing to create a likely undersized Arch rootfs image" >&2
        exit 1
    fi
    if (( USERDATA_SIZE_BYTES > 549755813888 )); then
        echo "USERDATA_SIZE_BYTES is over 512 GiB; refusing an implausible partition size" >&2
        exit 1
    fi
    if (( USERDATA_SIZE_BYTES % 4096 != 0 )); then
        echo "USERDATA_SIZE_BYTES must be 4096-byte aligned; read the exact userdata partition size again" >&2
        exit 1
    fi
fi

# ccache is configured by GitHub Actions and reused across workflow runs.
if command -v ccache >/dev/null 2>&1; then
    export CCACHE_BASEDIR="$TOP"
    export CCACHE_COMPILERCHECK=content
    export CCACHE_DIR="${CCACHE_DIR:-$TOP/.ccache}"
    ccache -M 4G
    KCC="ccache ${CROSS_COMPILE}gcc"
else
    echo "ccache not installed; continuing without compiler cache" >&2
    KCC="${CROSS_COMPILE}gcc"
fi

command -v "${CROSS_COMPILE}gcc" >/dev/null 2>&1 || {
    echo "Cross compiler not found: ${CROSS_COMPILE}gcc" >&2
    exit 1
}

# Use the matching kernel.org series directory (v6.x, v7.x, ...).
KERNEL_MAJOR="${KVER%%.*}"
KERNEL_SERIES="v${KERNEL_MAJOR}.x"
curl -fL --retry 3 "https://cdn.kernel.org/pub/linux/kernel/${KERNEL_SERIES}/linux-${KVER}.tar.xz" -o "linux-${KVER}.tar.xz"
tar -xf "linux-${KVER}.tar.xz"
curl -fL --retry 3 "https://dl-cdn.alpinelinux.org/alpine/v3.25/releases/aarch64/${RESCUE_ROOTFS}" -o "$RESCUE_ROOTFS"

rm -rf "$TOP/rootfs"
mkdir -p "$TOP/rootfs"
tar -xzf "$RESCUE_ROOTFS" -C "$TOP/rootfs"
cp "$TOP/init" "$TOP/rootfs/init"

# The initramfs init reads root=PARTUUID=... and mounts that ext4 partition.
# Patch the board bootargs only when the user explicitly supplies the device's
# userdata PARTUUID. With no value, the kernel enters the rescue shell.
if [[ -n "$ROOT_PARTUUID" ]]; then
    python3 - "$DTS" "$ROOT_PARTUUID" <<'PY'
from pathlib import Path
import re
import sys

path = Path(sys.argv[1])
partuuid = sys.argv[2]
text = path.read_text()
match = re.search(r'bootargs\s*=\s*"([^"]*)"\s*;', text)
if not match:
    raise SystemExit(f"Could not find chosen.bootargs in {path}")
args = [arg for arg in match.group(1).split()
        if not arg.startswith("root=") and not arg.startswith("rootfstype=")]
args.extend((f"root=PARTUUID={partuuid}", "rootfstype=ext4"))
replacement = 'bootargs = "' + " ".join(args) + '";'
text = text[:match.start()] + replacement + text[match.end():]
path.write_text(text)
PY
fi

printf 'dir /dev 755 0 0\nnod /dev/console 600 0 0 c 5 1\n' > "$TOP/nodes.txt"

cd "$TOP/linux-${KVER}"
cp "$DTS" arch/arm64/boot/dts/sprd/a032f.dts
if ! grep -q '^dtb-$(CONFIG_ARCH_SPRD) += a032f.dtb$' arch/arm64/boot/dts/sprd/Makefile; then
    echo 'dtb-$(CONFIG_ARCH_SPRD) += a032f.dtb' >> arch/arm64/boot/dts/sprd/Makefile
fi

make defconfig

# Keep the SC9863A SoC path and framebuffer rescue console.
for s in $(sed -n 's/^config \(ARCH_[A-Z0-9_]*\)$/\1/p' arch/arm64/Kconfig.platforms); do
    [[ "$s" == ARCH_SPRD ]] || scripts/config -d "$s"
done
scripts/config -e ARCH_SPRD \
    -e SPRD_COMMON_CLK -e SPRD_SC9863A_CLK -e SPRD_TIMER \
    -e MMC -e MMC_BLOCK -e MMC_SDHCI -e MMC_SDHCI_PLTFM -e MMC_SDHCI_SPRD \
    -e PARTITION_ADVANCED -e EFI_PARTITION \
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

# All required storage, console and filesystem drivers are built into Image.
scripts/config -d MODULES \
    --set-str INITRAMFS_SOURCE "$TOP/rootfs $TOP/nodes.txt" \
    --set-val INITRAMFS_ROOT_UID -1 \
    --set-val INITRAMFS_ROOT_GID -1

make olddefconfig

for s in ARCH_SPRD SPRD_SC9863A_CLK MMC MMC_BLOCK MMC_SDHCI \
         MMC_SDHCI_PLTFM MMC_SDHCI_SPRD PARTITION_ADVANCED EFI_PARTITION \
         SERIAL_SPRD DRM_SIMPLEDRM \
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

# Create a fastbootd-flashable Android sparse ext4 image only on request.
# USERDATA_SIZE_BYTES must be the exact userdata partition byte size from:
#   adb shell blockdev --getsize64 /dev/block/by-name/userdata
if [[ -n "$USERDATA_SIZE_BYTES" ]]; then
    for tool in curl gpg bsdtar mke2fs e2fsck img2simg; do
        command -v "$tool" >/dev/null 2>&1 || {
            echo "Required tool for userdata image is missing: $tool" >&2
            exit 1
        }
    done

    mkdir -p "$ARCH_ROOTFS_CACHE_DIR"
    ARCH_TARBALL="$ARCH_ROOTFS_CACHE_DIR/$ARCH_ROOTFS_TARBALL"
    ARCH_SIGNATURE="${ARCH_TARBALL}.sig"

    if [[ ! -s "$ARCH_TARBALL" ]]; then
        curl -fL --retry 3 "$ARCH_ROOTFS_URL" -o "$ARCH_TARBALL"
    fi
    if [[ ! -s "$ARCH_SIGNATURE" ]]; then
        curl -fL --retry 3 "${ARCH_ROOTFS_URL}.sig" -o "$ARCH_SIGNATURE"
    fi

    GNUPGHOME="$TOP/.gnupg-archlinuxarm"
    mkdir -p "$GNUPGHOME"
    chmod 700 "$GNUPGHOME"
    gpg --batch --homedir "$GNUPGHOME" \
        --keyserver hkps://keyserver.ubuntu.com --recv-keys "$ARCH_ROOTFS_GPG_KEY"
    gpg --batch --homedir "$GNUPGHOME" --verify "$ARCH_SIGNATURE" "$ARCH_TARBALL"

    ARCH_ROOTFS_DIR="$TOP/arch-rootfs"
    sudo rm -rf "$ARCH_ROOTFS_DIR"
    sudo mkdir -p "$ARCH_ROOTFS_DIR"
    sudo bsdtar -xpf "$ARCH_TARBALL" -C "$ARCH_ROOTFS_DIR"
    sudo test -x "$ARCH_ROOTFS_DIR/sbin/init" || {
        echo "Arch rootfs archive does not contain executable /sbin/init" >&2
        exit 1
    }

    ROOTFS_USED_BYTES=$(sudo du -sx --block-size=1 "$ARCH_ROOTFS_DIR" | awk '{print $1}')
    if (( ROOTFS_USED_BYTES * 100 > USERDATA_SIZE_BYTES * 90 )); then
        echo "Arch rootfs uses ${ROOTFS_USED_BYTES} bytes; userdata image has only ${USERDATA_SIZE_BYTES} bytes." >&2
        echo "At least 10% free space is required for first boot and package updates." >&2
        exit 1
    fi

    RAW_IMAGE="$TOP/userdata.raw.img"
    SPARSE_IMAGE="$TOP/userdata.img"
    rm -f "$RAW_IMAGE" "$SPARSE_IMAGE"
    truncate -s "$USERDATA_SIZE_BYTES" "$RAW_IMAGE"
    sudo mke2fs -F -t ext4 -m 0 -L ARCHROOT \
        -E lazy_itable_init=1,lazy_journal_init=1 \
        -d "$ARCH_ROOTFS_DIR" "$RAW_IMAGE"
    sudo e2fsck -fn "$RAW_IMAGE"
    img2simg "$RAW_IMAGE" "$SPARSE_IMAGE"
    chmod 644 "$SPARSE_IMAGE"
    sha256sum "$SPARSE_IMAGE" > "$SPARSE_IMAGE.sha256"
    rm -f "$RAW_IMAGE"
    sudo rm -rf "$ARCH_ROOTFS_DIR"

    echo "Created fastbootd sparse ext4 image: $SPARSE_IMAGE"
    echo "Logical partition size: $USERDATA_SIZE_BYTES bytes"
    ls -lh "$SPARSE_IMAGE"
fi

if command -v ccache >/dev/null 2>&1; then
    ccache --show-stats
fi
