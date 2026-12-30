#!/bin/bash
set -euo pipefail
KVER=6.18
ALPINE=alpine-minirootfs-3.25.1-aarch64.tar.gz
export ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
top=$PWD
wget -q https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-$KVER.tar.xz
tar xf linux-$KVER.tar.xz
wget -q https://dl-cdn.alpinelinux.org/alpine/v3.25/releases/aarch64/$ALPINE
mkdir rootfs && tar xzf $ALPINE -C rootfs && sudo cp init rootfs/init
printf 'dir /dev 755 0 0\nnod /dev/console 600 0 0 c 5 1\n' > nodes.txt

cd linux-$KVER
cp $top/a032f.dts arch/arm64/boot/dts/sprd/
echo 'dtb-$(CONFIG_ARCH_SPRD) += a032f.dtb' >> arch/arm64/boot/dts/sprd/Makefile
make defconfig
for s in $(sed -n 's/^config \(ARCH_[A-Z0-9_]*\)$/\1/p' arch/arm64/Kconfig.platforms); do
  [ $s = ARCH_SPRD ] || scripts/config -d $s
done
scripts/config -d MODULES -d DEBUG_INFO_DWARF_TOOLCHAIN_DEFAULT -d DEBUG_INFO_BTF -e DEBUG_INFO_NONE
for s in ARCH_SPRD SPRD_COMMON_CLK SPRD_SC9863A_CLK DRM DRM_SIMPLEDRM DRM_FBDEV_EMULATION \
         FB VT VT_CONSOLE FRAMEBUFFER_CONSOLE FONTS FONT_TER16x32 DEVTMPFS BLK_DEV_INITRD \
         PSTORE PSTORE_CONSOLE PSTORE_RAM MMC MMC_SDHCI MMC_SDHCI_PLTFM MMC_SDHCI_SPRD; do
  scripts/config -e $s
done
scripts/config --set-str INITRAMFS_SOURCE "$top/rootfs $top/nodes.txt" \
  --set-val INITRAMFS_ROOT_UID -1 --set-val INITRAMFS_ROOT_GID -1
make olddefconfig
for s in ARCH_SPRD DRM_SIMPLEDRM FRAMEBUFFER_CONSOLE PSTORE_RAM; do
  grep -q "^CONFIG_$s=y" .config || { echo "CONFIG_$s не включился"; exit 1; }
done
make -j$(nproc) Image sprd/a032f.dtb
cp arch/arm64/boot/dts/sprd/a032f.dtb $top/
cp arch/arm64/boot/Image $top/Image
cp .config $top/kernel.config

cd $top
SIZE=$(python3 -c "import struct;print(0x180000+struct.unpack_from('<Q',open('Image','rb').read(64),16)[0])")
${CROSS_COMPILE}gcc -nostdlib -static -no-pie -DIMAGE_SIZE=$SIZE -Wl,-Ttext=0 -Wl,--build-id=none shim.S -o shim.elf
${CROSS_COMPILE}objcopy -O binary -j .text shim.elf shim.bin
test $(stat -c%s shim.bin) -eq $((0x180000))
python3 pack.py Image
