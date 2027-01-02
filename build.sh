#!/usr/bin/env bash
set -euo pipefail

# Rebuild after adapting the SharkL3 MUSB remove callback to Linux 6.18.

# Rebuild after porting GPIO-PLUS callbacks to the Linux 6.18 gpio_chip API.

# Build inputs are supplied by GitHub Actions workflow_dispatch.
KVER="${KVER:-6.18}"
RESCUE_ROOTFS="${RESCUE_ROOTFS:-alpine-minirootfs-3.25.1-aarch64.tar.gz}"
USERDATA_SIZE_BYTES="${USERDATA_SIZE_BYTES:-}"
ARCH="arm64"
CROSS_COMPILE="${CROSS_COMPILE:-aarch64-linux-gnu-}"
TOP="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
DTS="$TOP/a032f.dts"
INITRAMFS_ROOT="$TOP/initramfs-root"
ARCH_ROOTFS_TARBALL="ArchLinuxARM-aarch64-latest.tar.gz"
# The official generic AArch64 page publishes this endpoint over HTTP; the detached GPG signature is verified below.
ARCH_ROOTFS_URL="http://os.archlinuxarm.org/os/${ARCH_ROOTFS_TARBALL}"
ARCH_ROOTFS_CACHE_DIR="${ARCH_ROOTFS_CACHE_DIR:-$TOP/.cache/archlinuxarm}"
ARCH_ROOTFS_GPG_FINGERPRINT="68B3537F39A313B3E574D06777193F152BDBE6A6"

export ARCH CROSS_COMPILE
cd "$TOP"

fail() {
    echo "ERROR: $*" >&2
    exit 1
}

[[ -f "$DTS" ]] || fail "Missing device tree source: $DTS"
[[ -f "$TOP/usb-acm-init.sh" ]] || fail "Missing USB ACM helper: $TOP/usb-acm-init.sh"
[[ -f "$TOP/prepare-rootfs.sh" ]] || fail "Missing Arch rootfs preparation helper"
[[ -f "$TOP/drivers/usb/musb/musb_sprd.c" ]] || fail "Missing SharkL3 MUSB glue source"
[[ -f "$TOP/drivers/gpio/gpio-plus-sprd.c" ]] || fail "Missing SharkL3 GPIO-PLUS source"
[[ -f "$TOP/shim.S" && -f "$TOP/pack.py" && -f "$TOP/header.bin" && -f "$TOP/stock.dtb" ]] \
    || fail "Missing boot packaging input (shim.S, pack.py, header.bin or stock.dtb)"

if [[ ! "$KVER" =~ ^[0-9]+\.[0-9]+(\.[0-9]+)?$ ]]; then
    fail "KVER must look like 6.18, 6.18.71 or 7.4"
fi

if [[ -n "$USERDATA_SIZE_BYTES" ]]; then
    [[ "$USERDATA_SIZE_BYTES" =~ ^[0-9]+$ ]] \
        || fail "USERDATA_SIZE_BYTES must be an integer byte count from adb shell blockdev --getsize64"
    # Avoid accidental octal interpretation and bound the value before arithmetic.
    USERDATA_SIZE_BYTES="$((10#$USERDATA_SIZE_BYTES))"
    (( USERDATA_SIZE_BYTES >= 2147483648 )) \
        || fail "USERDATA_SIZE_BYTES is under 2 GiB; refusing an undersized Arch rootfs image"
    (( USERDATA_SIZE_BYTES <= 549755813888 )) \
        || fail "USERDATA_SIZE_BYTES is over 512 GiB; refusing an implausible partition size"
    (( USERDATA_SIZE_BYTES % 4096 == 0 )) \
        || fail "USERDATA_SIZE_BYTES must be 4096-byte aligned; read the exact userdata size again"
fi

# ccache is populated/restored by actions/cache in build.yml.
if command -v ccache >/dev/null 2>&1; then
    export CCACHE_BASEDIR="$TOP"
    export CCACHE_COMPILERCHECK=content
    export CCACHE_DIR="${CCACHE_DIR:-$TOP/.ccache}"
    ccache -M 4G
    KCC="ccache ${CROSS_COMPILE}gcc"
else
    echo "WARNING: ccache not installed; compiling without cache" >&2
    KCC="${CROSS_COMPILE}gcc"
fi

command -v "${CROSS_COMPILE}gcc" >/dev/null 2>&1 \
    || fail "Cross compiler not found: ${CROSS_COMPILE}gcc"

KERNEL_MAJOR="${KVER%%.*}"
KERNEL_SERIES="v${KERNEL_MAJOR}.x"
KERNEL_TARBALL="linux-${KVER}.tar.xz"
KERNEL_URL="https://cdn.kernel.org/pub/linux/kernel/${KERNEL_SERIES}/${KERNEL_TARBALL}"

rm -rf "$TOP/linux-${KVER}"
curl -fL --retry 3 "$KERNEL_URL" -o "$TOP/$KERNEL_TARBALL"
tar -xf "$TOP/$KERNEL_TARBALL" -C "$TOP"

curl -fL --retry 3 \
    "https://dl-cdn.alpinelinux.org/alpine/v3.25/releases/aarch64/${RESCUE_ROOTFS}" \
    -o "$TOP/$RESCUE_ROOTFS"

# Build an Alpine/OpenRC initramfs. It searches GPT PARTNAME=userdata,
# mounts that partition as ext4, then switches to Arch Linux ARM/systemd.
sudo rm -rf "$INITRAMFS_ROOT"
sudo mkdir -p "$INITRAMFS_ROOT"
sudo bsdtar -xpf "$TOP/$RESCUE_ROOTFS" -C "$INITRAMFS_ROOT"
sudo chown -R "$(id -u):$(id -g)" "$INITRAMFS_ROOT"

# Rescue Alpine uses OpenRC. The Arch root later switches to its own systemd PID 1.
command -v qemu-aarch64-static >/dev/null 2>&1 || fail "qemu-aarch64-static is required to stage Alpine OpenRC"
[[ -x "$INITRAMFS_ROOT/sbin/apk" ]] || fail "Alpine minirootfs is missing /sbin/apk"
# Extra rescue packages from packages-alpine.txt. It all lives in RAM and inside boot.img.
ALPINE_PKGS=()
if [[ -f "$TOP/packages-alpine.txt" ]]; then
    mapfile -t ALPINE_PKGS < <(sed 's/#.*//' "$TOP/packages-alpine.txt" | tr -s ' \t\r' '\n' | sed '/^$/d')
fi
sudo rm -f "$INITRAMFS_ROOT/etc/resolv.conf"
sudo cp -L /etc/resolv.conf "$INITRAMFS_ROOT/etc/resolv.conf"
sudo qemu-aarch64-static -L "$INITRAMFS_ROOT" "$INITRAMFS_ROOT/sbin/apk" \
    --root "$INITRAMFS_ROOT" --arch aarch64 --initdb \
    --repositories-file "$INITRAMFS_ROOT/etc/apk/repositories" \
    --no-cache --no-scripts add openrc openrc-init "${ALPINE_PKGS[@]}"
# apk ran as root: give the tree back to the build user, later steps write into it.
sudo chown -R "$(id -u):$(id -g)" "$INITRAMFS_ROOT"
test -x "$INITRAMFS_ROOT/sbin/openrc-init" || fail "Alpine OpenRC init package was not installed"
test -x "$INITRAMFS_ROOT/sbin/openrc" || fail "Alpine OpenRC service manager was not installed"
test -x "$INITRAMFS_ROOT/sbin/openrc-run" || fail "Alpine OpenRC service runner was not installed"

mkdir -p "$INITRAMFS_ROOT/etc/init.d" \
         "$INITRAMFS_ROOT/etc/runlevels/sysinit" \
         "$INITRAMFS_ROOT/etc/runlevels/boot" \
         "$INITRAMFS_ROOT/etc/runlevels/default" \
         "$INITRAMFS_ROOT/run"

cat > "$INITRAMFS_ROOT/etc/rc.conf" <<'RC'
rc_default_runlevel="default"
rc_sys=""
RC

cat > "$INITRAMFS_ROOT/etc/init.d/a03-rescue-tty1" <<'SERVICE'
#!/sbin/openrc-run
description="A03 Core local rescue console"
supervisor="supervise-daemon"
command="/bin/busybox"
command_args="getty -n -l /bin/sh 38400 tty1 linux"
pidfile="/run/a03-rescue-tty1.pid"

depend() {
    after localmount
}
SERVICE

cat > "$INITRAMFS_ROOT/etc/init.d/a03-usb-gadget" <<'SERVICE'
#!/sbin/openrc-run
description="A03 Core USB CDC ACM gadget setup"
command="/usr/local/sbin/a03-usb-acm"
command_args="setup"
SERVICE

cat > "$INITRAMFS_ROOT/etc/init.d/a03-usb-console" <<'SERVICE'
#!/sbin/openrc-run
description="A03 Core USB rescue login"
command="/usr/local/sbin/a03-usb-acm"
command_args="console"
command_background="yes"
pidfile="/run/a03-usb-console.pid"

depend() {
    need a03-usb-gadget
}
SERVICE

chmod 0755 "$INITRAMFS_ROOT/etc/init.d/a03-rescue-tty1" \
           "$INITRAMFS_ROOT/etc/init.d/a03-usb-gadget" \
           "$INITRAMFS_ROOT/etc/init.d/a03-usb-console"
ln -sfn /etc/init.d/a03-rescue-tty1 "$INITRAMFS_ROOT/etc/runlevels/default/a03-rescue-tty1"
ln -sfn /etc/init.d/a03-usb-gadget "$INITRAMFS_ROOT/etc/runlevels/default/a03-usb-gadget"
ln -sfn /etc/init.d/a03-usb-console "$INITRAMFS_ROOT/etc/runlevels/default/a03-usb-console"

# Экранная клавиатура: статический бинарник для Alpine rescue и Arch.
"${CROSS_COMPILE}gcc" -static -Os -Wall -s -o "$TOP/a03-fbsoftkbd" "$TOP/osk/a03-fbsoftkbd.c" \
    || fail "Cannot build a03-fbsoftkbd"
sudo install -m 0755 "$TOP/a03-fbsoftkbd" "$INITRAMFS_ROOT/usr/bin/a03-fbsoftkbd"
sudo install -m 0755 "$TOP/osk/a03-diag" "$INITRAMFS_ROOT/usr/bin/a03-diag"
sudo install -m 0755 "$TOP/osk/usb" "$INITRAMFS_ROOT/usr/bin/usb"
sudo tee "$INITRAMFS_ROOT/etc/init.d/a03-softkbd" >/dev/null <<'SERVICE'
#!/sbin/openrc-run
description="A03 framebuffer keyboard"
command="/usr/bin/a03-fbsoftkbd"
command_background=true
pidfile="/run/a03-softkbd.pid"
output_log="/var/log/a03-softkbd.log"
error_log="/var/log/a03-softkbd.log"
SERVICE
sudo chmod 0755 "$INITRAMFS_ROOT/etc/init.d/a03-softkbd"
sudo ln -sfn /etc/init.d/a03-softkbd "$INITRAMFS_ROOT/etc/runlevels/default/a03-softkbd"

sudo tee "$INITRAMFS_ROOT/etc/init.d/a03-diag" >/dev/null <<'SERVICE'
#!/sbin/openrc-run
description="A03 on-screen diagnostics"
start() {
    ( sleep 30; a03-diag; sleep 60; a03-diag ) >/dev/tty1 2>&1 &
}
SERVICE
sudo chmod 0755 "$INITRAMFS_ROOT/etc/init.d/a03-diag"
sudo ln -sfn /etc/init.d/a03-diag "$INITRAMFS_ROOT/etc/runlevels/default/a03-diag"

cat > "$TOP/initramfs-init" <<'INIT'
#!/bin/busybox sh

BB=/bin/busybox
export PATH=/usr/sbin:/usr/bin:/sbin:/bin

$BB mount -t proc proc /proc 2>/dev/null || true
$BB mount -t sysfs sysfs /sys 2>/dev/null || true
$BB mount -t devtmpfs devtmpfs /dev 2>/dev/null || true
$BB mkdir -p /dev/pts /dev/shm /newroot /tmp /run
$BB mount -t devpts -o gid=5,mode=620 devpts /dev/pts 2>/dev/null || true
$BB mount -t tmpfs -o mode=1777,nosuid,nodev tmpfs /dev/shm 2>/dev/null || true
$BB mount -t tmpfs -o mode=755,nosuid,nodev tmpfs /run 2>/dev/null || true
$BB dmesg -n 2 2>/dev/null || true

# Report what the board actually brought up; unknown hardware is never marked OK.
report_hw_status() {
    status_file=/tmp/a03-hw-status.log
    {
        echo "=== A03 Core hardware status ==="
        echo "Kernel: $(uname -r)"

        if [ -e /dev/fb0 ] || [ -d /sys/class/graphics/fb0 ]; then
            echo "[A03-HW] FRAMEBUFFER: PRESENT"
            [ -r /proc/fb ] && cat /proc/fb
        elif [ -e /dev/dri/card0 ] || [ -d /sys/class/drm/card0 ]; then
            echo "[A03-HW] DRM: PRESENT; fbdev node not confirmed"
        else
            echo "[A03-HW] FRAMEBUFFER: NOT DETECTED"
        fi

        touch_found=0
        echo "=== Input devices ==="
        for input in /sys/class/input/input*; do
            [ -r "$input/name" ] || continue
            input_name=$($BB cat "$input/name" 2>/dev/null)
            echo "${input##*/}: $input_name"
            case "$input_name" in
                *[Tt]ouch*|*[Tt]ouchscreen*|*[Pp]anel*|*[Dd]igitizer*)
                    touch_found=1
                    ;;
            esac
        done
        if [ "$touch_found" -eq 1 ]; then
            echo "[A03-HW] TOUCH INPUT: REGISTERED"
        else
            echo "[A03-HW] TOUCH INPUT: NOT IDENTIFIED"
        fi

        echo "=== SPI touchscreen driver binding ==="
        for spi in /sys/bus/spi/devices/spi*; do
            [ -r "$spi/modalias" ] || continue
            modalias=$($BB cat "$spi/modalias" 2>/dev/null)
            [ "$modalias" = "spi:touchpanel" ] || continue
            echo "Device: ${spi##*/} ($modalias)"
            if [ -L "$spi/driver" ]; then
                echo "Driver: $($BB readlink "$spi/driver")"
            else
                echo "Driver: UNBOUND"
            fi
            if [ -L "$spi/driver/module" ]; then
                echo "Module: $($BB readlink "$spi/driver/module")"
            else
                echo "Module: built-in or not exposed"
            fi
        done

        echo "=== SPI devices ==="
        for spi in /sys/bus/spi/devices/spi*; do
            [ -e "$spi" ] || continue
            echo "--- ${spi##*/} ---"
            [ -r "$spi/modalias" ] && $BB cat "$spi/modalias"
            [ -r "$spi/uevent" ] && $BB cat "$spi/uevent"
            [ -L "$spi/driver" ] && echo "driver: $($BB readlink "$spi/driver")"
        done
    } > "$status_file" 2>&1
    $BB cat "$status_file"
}

# Print explicit framebuffer/touch discovery markers to the active console.
report_hw_status

# Configure CDC ACM as soon as a USB device controller (UDC) is registered.
# The MUSB platform/PHY glue is a separate hardware bring-up step.
if [ -x /usr/local/sbin/a03-usb-acm ]; then
    /usr/local/sbin/a03-usb-acm setup >/tmp/usb-acm-setup.log 2>&1 || true
fi

ROOT_DEV=
MATCH_COUNT=0

find_userdata() {
    ROOT_DEV=
    MATCH_COUNT=0

    # Linux exposes GPT partition names in each partition's sysfs uevent.
    # Example from Galaxy A03 Core: PARTNAME=userdata, DEVNAME=mmcblk0p55.
    for node in /sys/class/block/mmcblk*p*; do
        [ -r "$node/uevent" ] || continue
        part_name=
        dev_name=
        while IFS='=' read -r key value; do
            case "$key" in
                PARTNAME) part_name=$value ;;
                DEVNAME)  dev_name=$value ;;
            esac
        done < "$node/uevent"

        if [ "$part_name" = "userdata" ] && [ -n "$dev_name" ]; then
            MATCH_COUNT=$((MATCH_COUNT + 1))
            ROOT_DEV="/dev/$dev_name"
        fi
    done

    [ "$MATCH_COUNT" -eq 1 ] && [ -b "$ROOT_DEV" ]
}

$BB echo "[A03] Searching GPT for PARTNAME=userdata ..."
tries=0
while [ "$tries" -lt 60 ]; do
    if find_userdata; then
        break
    fi
    if [ "$MATCH_COUNT" -gt 1 ]; then
        $BB echo "[A03] More than one GPT partition is named userdata; refusing an ambiguous root."
        ROOT_DEV=
        break
    fi
    ROOT_DEV=
    tries=$((tries + 1))
    $BB sleep 1
 done

if [ -n "$ROOT_DEV" ]; then
    $BB echo "[A03] Found userdata: $ROOT_DEV; mounting ext4 ..."
    if $BB mount -t ext4 -o rw,noatime "$ROOT_DEV" /newroot; then
        INIT_PATH=
        if [ -x /newroot/usr/lib/systemd/systemd ]; then
            INIT_PATH=/usr/lib/systemd/systemd
        elif [ -x /newroot/sbin/init ]; then
            INIT_PATH=/sbin/init
        fi

        if [ -n "$INIT_PATH" ]; then
            $BB mkdir -p /newroot/dev /newroot/proc /newroot/sys /newroot/run
            $BB mount -t tmpfs -o mode=755,nosuid,nodev tmpfs /newroot/run 2>/dev/null || true

            # Persist early bring-up diagnostics so they remain available from
            # the userdata filesystem even when USB CDC ACM does not enumerate.
            $BB mkdir -p /newroot/var/log
            $BB dmesg > /newroot/var/log/a03-kernel.log 2>&1 || true
            if [ -f /tmp/usb-acm-setup.log ]; then
                $BB cp /tmp/usb-acm-setup.log /newroot/var/log/a03-usb-acm-setup.log
            fi
            $BB ls -la /sys/class/udc > /newroot/var/log/a03-udc-state.log 2>&1 || true
            if [ -f /tmp/a03-hw-status.log ]; then
                $BB cp /tmp/a03-hw-status.log /newroot/var/log/a03-hw-status.log
            fi

            {
                echo "=== /sys/class/graphics ==="
                ls -la /sys/class/graphics
                echo "=== /sys/class/drm ==="
                ls -la /sys/class/drm
                echo "=== /dev/fb* and /dev/dri ==="
                ls -la /dev/fb* /dev/dri 2>&1 || true
                echo "=== /proc/fb ==="
                cat /proc/fb 2>&1 || true
                echo "=== framebuffer and touch dmesg ==="
                dmesg | grep -iE 'simpledrm|simple-framebuffer|fbcon|framebuffer|drm|dpu|dsi|touchpanel|touch|spi' | tail -n 160
            } > /newroot/var/log/a03-display-state.log 2>&1 || true

            # Keyboard and diagnostics come from boot.img, so updating them needs no userdata flash.
            $BB mkdir -p /newroot/run/a03 /newroot/run/systemd/system/multi-user.target.wants
            $BB cp /usr/bin/a03-fbsoftkbd /usr/bin/a03-diag /usr/bin/usb /newroot/run/a03/
            $BB ln -sf /run/a03/usb /newroot/usr/local/bin/usb
            $BB rm -f /newroot/etc/systemd/system/multi-user.target.wants/a03-softkbd.service
            $BB printf '%s\n' '[Unit]' 'Description=A03 keyboard (from boot.img)' '[Service]' \
                'Environment=PATH=/run/a03:/usr/local/bin:/usr/bin' \
                'ExecStart=/run/a03/a03-fbsoftkbd' 'Restart=on-failure' 'RestartSec=3' \
                'StandardError=truncate:/var/log/a03-softkbd.log' \
                >/newroot/run/systemd/system/a03-kbd.service
            $BB printf '%s\n' '[Unit]' 'Description=A03 diagnostics' '[Service]' \
                'ExecStart=/bin/sh -c "sleep 30; { /run/a03/a03-diag; systemctl --failed --no-pager; } 2>&1 | tee /var/log/a03-diag.log >/dev/tty1"' \
                >/newroot/run/systemd/system/a03-diag.service
            for u in a03-kbd a03-diag; do
                $BB ln -sf ../$u.service /newroot/run/systemd/system/multi-user.target.wants/$u.service
            done

            # Move the initramfs API filesystems under the new root before switch_root.
            if $BB mount -o move /proc /newroot/proc \
                && $BB mount -o move /sys /newroot/sys \
                && $BB mount -o move /dev /newroot/dev; then
                $BB echo "[A03] Switching to Arch Linux ARM ($ROOT_DEV) ..."
                exec $BB switch_root /newroot "$INIT_PATH"
            fi
            $BB echo "[A03] Could not move /proc, /sys and /dev into the Arch root."
        else
            $BB echo "[A03] userdata is ext4, but /sbin/init and systemd were not found."
        fi
        $BB umount /newroot 2>/dev/null || true
    else
        $BB echo "[A03] $ROOT_DEV is present, but ext4 mount failed (userdata may still be F2FS)."
    fi
else
    $BB echo "[A03] GPT PARTNAME=userdata was not found; entering rescue."
fi

$BB dmesg > /tmp/boot-dmesg.log 2>/dev/null || true
$BB echo
$BB echo "=== A03 Core Alpine rescue: $(uname -r) ==="
$BB echo "Block devices:"
$BB cat /proc/partitions
for node in /sys/class/block/mmcblk*; do
    [ -r "$node/uevent" ] || continue
    $BB echo "--- ${node##*/} ---"
    $BB cat "$node/uevent"
done
$BB echo "Kernel log: /tmp/boot-dmesg.log"
$BB echo "Init system: OpenRC"

if [ -x /sbin/openrc-init ]; then
    $BB echo "[A03] Starting Alpine rescue under OpenRC..."
    exec /sbin/openrc-init
fi

$BB echo "[A03] ERROR: OpenRC init is unavailable; falling back to BusyBox rescue shell."
while true; do
    $BB setsid sh -c 'exec sh -l </dev/tty1 >/dev/tty1 2>&1' || true
    $BB sleep 1
done
INIT
[[ "$(head -c 2 "$TOP/initramfs-init")" == '#!' ]] || fail "initramfs /init must start with a shebang"
sh -n "$TOP/initramfs-init" || fail "initramfs /init has a syntax error"
chmod 0755 "$TOP/initramfs-init"
sudo install -o root -g root -m 0755 "$TOP/initramfs-init" "$INITRAMFS_ROOT/init"
sudo install -D -o root -g root -m 0755 "$TOP/usb-acm-init.sh" "$INITRAMFS_ROOT/usr/local/sbin/a03-usb-acm"
test -x "$INITRAMFS_ROOT/bin/busybox" || fail "Alpine rescue rootfs does not contain /bin/busybox"

printf 'dir /dev 755 0 0\nnod /dev/console 600 0 0 c 5 1\n' > "$TOP/nodes.txt"

# Work on a generated DTS copy: keep the repository's a032f.dts untouched.
python3 - "$DTS" "$TOP/a032f-build.dts" <<'PY'
from pathlib import Path
import re
import sys

source = Path(sys.argv[1]).read_text()
match = re.search(r'bootargs\s*=\s*"([^"]*)"\s*;', source)
if not match:
    raise SystemExit("Could not find chosen.bootargs in a032f.dts")

args = match.group(1).split()
args = [arg for arg in args if not (
    arg.startswith("root=") or arg.startswith("rootfstype=")
    or arg.startswith("loglevel=") or arg.startswith("panic=")
    or arg.startswith("rdinit=") or arg == "quiet"
)]
if "console=tty0" not in args:
    args.insert(0, "console=tty0")
args.extend(("quiet", "loglevel=2", "oops=panic", "panic=0", "log_buf_len=1M", "rdinit=/init"))
replacement = 'bootargs = "' + " ".join(args) + '";'
Path(sys.argv[2]).write_text(source[:match.start()] + replacement + source[match.end():])
PY

cd "$TOP/linux-${KVER}"

# Overlay the minimal peripheral-only SharkL3 MUSB platform glue on the
# downloaded upstream tree. Keep the upstream MUSB core untouched.
cp "$TOP/drivers/usb/musb/musb_sprd.c" drivers/usb/musb/musb_sprd.c
python3 - <<'PY'
from pathlib import Path

kconfig = Path("drivers/usb/musb/Kconfig")
text = kconfig.read_text()
symbol = "config USB_MUSB_SPRD"
if symbol not in text:
    marker = 'comment "Platform Glue Layer"\n'
    if marker not in text:
        raise SystemExit("Cannot find MUSB platform glue Kconfig insertion point")
    block = (
        marker +
        '\nconfig USB_MUSB_SPRD\n'
        '\ttristate "Spreadtrum SharkL3 peripheral controller"\n'
        '\tdepends on ARCH_SPRD && OF\n'
        '\tdepends on USB_MUSB_HDRC && USB_MUSB_GADGET\n'
        '\tselect USB_PHY\n'
        '\tselect MFD_SYSCON\n'
        '\thelp\n'
        '\t  Enable the PIO-only USB peripheral glue for the Spreadtrum SharkL3\n'
        '\t  MUSB controller. This initial implementation supports CDC ACM\n'
        '\t  device mode; it does not provide host or OTG operation.\n\n'
    )
    kconfig.write_text(text.replace(marker, block, 1))

makefile = Path("drivers/usb/musb/Makefile")
text = makefile.read_text()
entry = 'obj-$(CONFIG_USB_MUSB_SPRD)\t\t+= musb_sprd.o'
if entry not in text:
    makefile.write_text(text + '\n' + entry + '\n')
PY

# Overlay the SharkL3 GPIO-PLUS controller used for touch IRQ/reset GPIOs.
# Mainline does not list the SC2721 PMIC (buttons hang off it).
python3 - <<'PY'
from pathlib import Path
p = Path("drivers/mfd/sprd-sc27xx-spi.c"); s = p.read_text()
if "sc2721_data" not in s:
    def add(anchor, text, before=True):
        global s
        assert s.count(anchor) == 1, anchor
        s = s.replace(anchor, text + anchor if before else anchor + text)
    add('static const struct sprd_pmic_data sc2731_data = {',
        'static const struct sprd_pmic_data sc2721_data = {\n\t.irq_base = 0xc0,\n\t.num_irqs = 11,\n};\n\n')
    add('\t{ .compatible = "sprd,sc2731", .data = &sc2731_data },',
        '\t{ .compatible = "sprd,sc2721", .data = &sc2721_data },\n')
    add('{ .name = "sc2731", .driver_data = (unsigned long)&sc2731_data },',
        '{ .name = "sc2721", .driver_data = (unsigned long)&sc2721_data },\n\t')
    p.write_text(s)

# A03: the boot chain leaves a watchdog running (reset after ~5 min). Stop both.
p = Path("drivers/mfd/sprd-sc27xx-spi.c"); s = p.read_text()
if "A03 WDT" not in s:
    a = '\tplatform_set_drvdata'
    b = '\tret = devm_regmap_add_irq_chip('
    assert s.count(b) == 1
    s = s.replace(b, '''	if (of_device_is_compatible(spi->dev.of_node, "sprd,sc2721")) {
		unsigned int ctl = 0;

		/* PMIC watchdog: base 0x40, CTRL +0x08 (run, reset), LOCK +0x20 */
		regmap_read(ddata->regmap, 0x48, &ctl);
		dev_info(&spi->dev, "A03 WDT pmic ctrl=0x%x\\n", ctl);
		regmap_write(ddata->regmap, 0x60, 0xe551);
		regmap_update_bits(ddata->regmap, 0x48, BIT(1) | BIT(3), 0);
		regmap_write(ddata->regmap, 0x60, 0);
		/* USB PHY supply: LDO_VDDUSB33, PD at 0xd24 bit0, 1.2V + n*10mV at 0xd28 */
		regmap_read(ddata->regmap, 0xd24, &ctl);
		dev_info(&spi->dev, "A03 USB vddusb33 pd=0x%x\\n", ctl);
		regmap_read(ddata->regmap, 0xd28, &ctl);
		dev_info(&spi->dev, "A03 USB vddusb33 vol=0x%x\\n", ctl);
		regmap_write(ddata->regmap, 0xefc, 0x6e7f);
		regmap_update_bits(ddata->regmap, 0xd28, 0x7f, 185);
		regmap_update_bits(ddata->regmap, 0xd24, BIT(0), 0);
		regmap_write(ddata->regmap, 0xefc, 0);
	}

''' + b)
    s = s.replace('#include <linux/', '#include <linux/io.h>\n#include <linux/', 1)
    p.write_text(s)

# A03: spi-sprd rejects every transfer whose word_delay was never set (-EINVAL).
p = Path("drivers/spi/spi-sprd.c"); s = p.read_text()
old = "if (d->unit != SPI_DELAY_UNIT_SCK)"
new = "if (d->value && d->unit != SPI_DELAY_UNIT_SCK)"
if new not in s:
    assert s.count(old) == 1
    p.write_text(s.replace(old, new))
PY
cp "$TOP/drivers/gpio/gpio-plus-sprd.c" drivers/gpio/gpio-plus-sprd.c
python3 - <<'PY'
from pathlib import Path

kconfig = Path("drivers/gpio/Kconfig")
text = kconfig.read_text()
symbol = "config GPIO_SPRD_PLUS"
if symbol not in text:
    marker = "config GPIO_SPRD\n"
    if marker not in text:
        raise SystemExit("Cannot find Spreadtrum GPIO Kconfig insertion point")
    block = (
        "config GPIO_SPRD_PLUS\n"
        "\ttristate \"Spreadtrum SharkL3 GPIO-PLUS controller\"\n"
        "\tdepends on ARCH_SPRD && OF_GPIO\n"
        "\tselect GPIOLIB_IRQCHIP\n"
        "\thelp\n"
        "\t  Enable the SharkL3 256-line AP GPIO-PLUS controller and its\n"
        "\t  chained interrupt controller.\n\n"
    )
    kconfig.write_text(text.replace(marker, block + marker, 1))

makefile = Path("drivers/gpio/Makefile")
text = makefile.read_text()
entry = "obj-$(CONFIG_GPIO_SPRD_PLUS) += gpio-plus-sprd.o"
if entry not in text:
    makefile.write_text(text + "\n" + entry + "\n")
PY


# Overlay the A03 Core Chipone CTS SPI driver (Linux 6.18-adapted source).
mkdir -p drivers/input/touchscreen/a03chipone
cp -a "$TOP/drivers/input/touchscreen/a03chipone/." drivers/input/touchscreen/a03chipone/
python3 - <<'PY'
from pathlib import Path
kconfig = Path("drivers/input/touchscreen/Kconfig")
text = kconfig.read_text()
entry = 'source "drivers/input/touchscreen/a03chipone/Kconfig"'
if entry not in text:
    kconfig.write_text(text + "\n" + entry + "\n")
makefile = Path("drivers/input/touchscreen/Makefile")
text = makefile.read_text()
entry = "obj-$(CONFIG_TOUCHSCREEN_A03_CHIPONE) += a03chipone/"
if entry not in text:
    makefile.write_text(text + "\n" + entry + "\n")
PY

# Only the hardware-confirmed Chipone CTS backend is built for spi1.0.
cp "$TOP/a032f-build.dts" arch/arm64/boot/dts/sprd/a032f.dts
if ! grep -q '^dtb-$(CONFIG_ARCH_SPRD) += a032f.dtb$' arch/arm64/boot/dts/sprd/Makefile; then
    echo 'dtb-$(CONFIG_ARCH_SPRD) += a032f.dtb' >> arch/arm64/boot/dts/sprd/Makefile
fi

make defconfig

# Keep the SC9863A SoC path and framebuffer rescue console.
for s in $(sed -n 's/^config \(ARCH_[A-Z0-9_]*\)$/\1/p' arch/arm64/Kconfig.platforms); do
    [[ "$s" == ARCH_SPRD ]] || scripts/config -d "$s"
done
# This kernel exposes only the device-side CDC ACM console; disable USB host mode.
# network over USB needs these two files as well as build.sh
grep -q 'ncm.usb0' "$TOP/usb-acm-init.sh" || fail "usb-acm-init.sh is the old one (no NCM)"
grep -q 'MUSB_EP_FIFO_SINGLE(6, FIFO_RX' "$TOP/drivers/usb/musb/musb_sprd.c" || fail "musb_sprd.c is the old one (3 endpoints)"

scripts/config -e ARCH_SPRD \
    -e SPRD_COMMON_CLK -e SPRD_SC9863A_CLK -e SPRD_TIMER \
    -e MMC -e MMC_BLOCK -e MMC_SDHCI -e MMC_SDHCI_PLTFM -e MMC_SDHCI_SPRD \
    -e PARTITION_ADVANCED -e EFI_PARTITION \
    -e SPI -e SPI_MASTER -e SPI_SPRD \
    -e GPIOLIB -e OF_GPIO -e GPIO_SPRD_PLUS \
    -e SPI_SPRD_ADI -e MFD_SC27XX_PMIC -e GPIO_EIC_SPRD -e GPIO_PMIC_EIC_SPRD \
    -e INPUT_KEYBOARD -e KEYBOARD_GPIO \
    -d USB_MASS_STORAGE -e DEBUG_FS \
    -e INPUT -e INPUT_EVDEV -e INPUT_MISC -e INPUT_UINPUT -e INPUT_TOUCHSCREEN -e TOUCHSCREEN_A03_CHIPONE -e POWER_SUPPLY \
    -e TTY \
    -e USB_CONFIGFS_ACM -e USB_F_ACM -e CONFIGFS_FS \
    -e NET -e INET -e USB_CONFIGFS_NCM \
    -e SECURITY -e SECURITY_LANDLOCK -e SECCOMP -e SECCOMP_FILTER --set-str LSM landlock \
    -e USB_MUSB_HDRC -e USB_MUSB_GADGET -e USB_MUSB_SPRD -e MUSB_PIO_ONLY -e REGULATOR \
    -e SERIAL_SPRD \
    -e DRM -e DRM_SIMPLEDRM -e DRM_FBDEV_EMULATION \
    -e FB -e VT -e VT_CONSOLE -e FRAMEBUFFER_CONSOLE -e FONT_TER16x32 \
    -e DEVTMPFS -e DEVTMPFS_MOUNT -e BLK_DEV_INITRD \
    -e PROC_FS -e SYSFS -e DEVPTS_FS -e TMPFS \
    -e EXT4_FS -e EXT4_FS_POSIX_ACL -e EXT4_FS_SECURITY \
    -e F2FS_FS \
    -e PSTORE -e PSTORE_CONSOLE -e PSTORE_RAM \
    -e BINFMT_ELF -e BINFMT_SCRIPT

# The current SharkL3 MUSB glue is deliberately peripheral-only for CDC ACM.
# USB host/HID keyboard support must wait for real ID/VBUS/OTG role handling from the target DT.
# Keep the USB host core disabled until that host/OTG path is implemented; do not imply HID works yet.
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
    USB USB_NET_DRIVERS USB_SERIAL NFC_PN533 USB_SERIAL_FTDI_SIO \
    SERIAL_8250 SERIAL_8250_CONSOLE SERIAL_8250_PCI SERIAL_8250_PNP \
    SERIAL_AMBA_PL011 SERIAL_AMBA_PL011_CONSOLE \
    SERIAL_SPRD_CONSOLE MAGIC_SYSRQ_SERIAL \
    DEBUG_KERNEL DEBUG_MISC PNP_DEBUG_MESSAGES SLUB_DEBUG \
    PRINTK_TIME CORESIGHT CORESIGHT_LINKS CORESIGHT_LINK_AND_SINKS; do
    scripts/config -d "$s"
done

# All storage, display and filesystem drivers needed during boot are built in.
scripts/config -d MODULES \
    --set-str INITRAMFS_SOURCE "$INITRAMFS_ROOT $TOP/nodes.txt" \
    --set-val INITRAMFS_ROOT_UID "$(id -u)" \
    --set-val INITRAMFS_ROOT_GID "$(id -g)"

make olddefconfig

# MUSB gadget-only mode: disable the host-side USB stack.
if ! grep -q '^# CONFIG_USB is not set$' .config; then
    echo "ERROR: USB host support must be disabled for MUSB gadget-only mode" >&2
    grep -E '^(CONFIG_(USB|USB_SUPPORT|USB_GADGET|HAS_DMA|NO_DMA|USB_MUSB_HDRC|USB_MUSB_GADGET|USB_MUSB_DUAL_ROLE|USB_MUSB_HOST|USB_MUSB_SPRD|USB_PHY|MUSB_PIO_ONLY)=|# CONFIG_(USB|USB_GADGET|USB_MUSB_GADGET|USB_MUSB_DUAL_ROLE|USB_MUSB_HOST|USB_PHY) is not set)' .config >&2 || true
    fail "USB host stack is enabled after olddefconfig"
fi

for s in ARCH_SPRD SPRD_SC9863A_CLK \
         MMC MMC_BLOCK MMC_SDHCI MMC_SDHCI_PLTFM MMC_SDHCI_SPRD \
         PARTITION_ADVANCED EFI_PARTITION \
         SPI SPI_MASTER SPI_SPRD \
         INPUT_EVDEV INPUT_TOUCHSCREEN TOUCHSCREEN_A03_CHIPONE INPUT_UINPUT \
         GPIOLIB OF_GPIO GPIO_SPRD_PLUS \
         SPI_SPRD_ADI MFD_SC27XX_PMIC GPIO_EIC_SPRD GPIO_PMIC_EIC_SPRD KEYBOARD_GPIO \
         USB_SUPPORT HAS_DMA USB_GADGET USB_LIBCOMPOSITE USB_CONFIGFS \
         TTY USB_CONFIGFS_ACM USB_F_ACM USB_MUSB_HDRC USB_MUSB_GADGET \
         USB_MUSB_SPRD USB_PHY MUSB_PIO_ONLY REGULATOR \
         SERIAL_SPRD DRM_SIMPLEDRM FRAMEBUFFER_CONSOLE DEVTMPFS EXT4_FS; do
    if ! grep -q "^CONFIG_${s}=y$" .config; then
        echo "Relevant USB/MUSB config after olddefconfig:" >&2
        grep -E '^(CONFIG_(USB|USB_SUPPORT|USB_GADGET|HAS_DMA|NO_DMA|USB_MUSB_HDRC|USB_MUSB_GADGET|USB_MUSB_DUAL_ROLE|USB_MUSB_HOST|USB_MUSB_SPRD|USB_PHY|MUSB_PIO_ONLY)=|# CONFIG_(USB|USB_GADGET|USB_MUSB_GADGET|USB_MUSB_DUAL_ROLE|USB_MUSB_HOST|USB_PHY) is not set)' .config >&2 || true
        fail "Required CONFIG_${s}=y missing after olddefconfig"
    fi
done

if grep -q '^CONFIG_MODULES=y$' .config; then
    fail "CONFIG_MODULES unexpectedly enabled"
fi

make -j"$(nproc)" CC="$KCC" Image sprd/a032f.dtb
cp arch/arm64/boot/dts/sprd/a032f.dtb "$TOP/a032f.dtb"
cp arch/arm64/boot/Image "$TOP/Image"
cp .config "$TOP/kernel.config"

cd "$TOP"
IMAGE_SIZE=$(python3 -c "import struct; print(0x180000 + struct.unpack_from('<Q', open('Image','rb').read(64),16)[0])")
"${CROSS_COMPILE}gcc" -nostdlib -static -no-pie -DIMAGE_SIZE="$IMAGE_SIZE" \
    -Wl,-Ttext=0 -Wl,--build-id=none shim.S -o shim.elf
"${CROSS_COMPILE}objcopy" -O binary -j .text shim.elf shim.bin
test "$(stat -c%s shim.bin)" -eq $((0x180000))
python3 pack.py Image

# Build a fastbootd-flashable sparse ext4 userdata image when a size is supplied.
# The image contains Arch Linux ARM directly at /; there is no /data/linux subdir.
if [[ -n "$USERDATA_SIZE_BYTES" ]]; then
    for tool in curl gpg bsdtar mke2fs e2fsck img2simg; do
        command -v "$tool" >/dev/null 2>&1 || fail "Required userdata image tool missing: $tool"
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
        --keyserver hkps://keyserver.ubuntu.com \
        --recv-keys "$ARCH_ROOTFS_GPG_FINGERPRINT"
    IMPORTED_FINGERPRINT="$(gpg --batch --homedir "$GNUPGHOME" \
        --with-colons --fingerprint "$ARCH_ROOTFS_GPG_FINGERPRINT" \
        | awk -F: '$1 == "fpr" { print toupper($10); exit }')"
    [[ "$IMPORTED_FINGERPRINT" == "$ARCH_ROOTFS_GPG_FINGERPRINT" ]] \
        || fail "Imported Arch Linux ARM signing key fingerprint does not match the pinned key"
    gpg --batch --homedir "$GNUPGHOME" --verify "$ARCH_SIGNATURE" "$ARCH_TARBALL"

    ARCH_ROOTFS_DIR="$TOP/arch-rootfs"
    sudo rm -rf --one-file-system "$ARCH_ROOTFS_DIR"
    sudo mkdir -p "$ARCH_ROOTFS_DIR"
    sudo bsdtar -xpf "$ARCH_TARBALL" -C "$ARCH_ROOTFS_DIR"

    if [[ ! -x "$ARCH_ROOTFS_DIR/sbin/init" && ! -x "$ARCH_ROOTFS_DIR/usr/lib/systemd/systemd" ]]; then
        fail "Arch rootfs has neither executable /sbin/init nor /usr/lib/systemd/systemd"
    fi

    # Configure the actual Arch root: systemd, framebuffer/USB gettys, default
    # a3core account, Fastfetch, and the Arch systemd login services.
    sudo bash "$TOP/prepare-rootfs.sh" "$ARCH_ROOTFS_DIR" "$ARCH_ROOTFS_CACHE_DIR"
    sudo install -D -m 0755 "$TOP/a03-fbsoftkbd" "$ARCH_ROOTFS_DIR/usr/local/bin/a03-fbsoftkbd"
    sudo install -m 0755 "$TOP/osk/a03-diag" "$ARCH_ROOTFS_DIR/usr/local/bin/a03-diag"
    sudo install -d -m 0755 "$ARCH_ROOTFS_DIR/etc/systemd/system/multi-user.target.wants"
    sudo tee "$ARCH_ROOTFS_DIR/etc/systemd/system/a03-softkbd.service" >/dev/null <<'UNIT'
[Unit]
Description=A03 framebuffer keyboard

[Service]
ExecStart=/usr/local/bin/a03-fbsoftkbd
Restart=on-failure
RestartSec=3

[Install]
WantedBy=multi-user.target
UNIT
    sudo ln -sfn ../a03-softkbd.service "$ARCH_ROOTFS_DIR/etc/systemd/system/multi-user.target.wants/a03-softkbd.service"

    # Start a login prompt on the USB CDC ACM console after Arch/systemd takes over.
    if [[ -f "$ARCH_ROOTFS_DIR/usr/lib/systemd/system/serial-getty@.service" ]]; then
        sudo install -d -m 0755 "$ARCH_ROOTFS_DIR/etc/systemd/system/getty.target.wants"
        sudo ln -sfn /usr/lib/systemd/system/serial-getty@.service \
            "$ARCH_ROOTFS_DIR/etc/systemd/system/getty.target.wants/serial-getty@ttyGS0.service"
    fi

    ROOTFS_USED_BYTES="$(sudo du -sx --block-size=1 "$ARCH_ROOTFS_DIR" | awk '{print $1}')"
    if (( ROOTFS_USED_BYTES * 100 > USERDATA_SIZE_BYTES * 90 )); then
        fail "Arch rootfs uses ${ROOTFS_USED_BYTES} bytes; need at least 10% free space in ${USERDATA_SIZE_BYTES}-byte userdata"
    fi

    RAW_IMAGE="$TOP/userdata.raw.img"
    SPARSE_IMAGE="$TOP/userdata.img"
    rm -f "$RAW_IMAGE" "$SPARSE_IMAGE" "$SPARSE_IMAGE.sha256"
    truncate -s "$USERDATA_SIZE_BYTES" "$RAW_IMAGE"

    # Disable lazy table initialization: the image is intended to replace an
    # existing F2FS userdata partition, not to inherit any previous contents.
    sudo mke2fs -F -t ext4 -m 0 -L ARCHROOT \
        -E lazy_itable_init=0,lazy_journal_init=0 \
        -d "$ARCH_ROOTFS_DIR" "$RAW_IMAGE"
    sudo e2fsck -fn "$RAW_IMAGE"
    img2simg "$RAW_IMAGE" "$SPARSE_IMAGE"
    chmod 0644 "$SPARSE_IMAGE"
    (cd "$TOP" && sha256sum userdata.img > userdata.img.sha256)
    rm -f "$RAW_IMAGE"
    sudo rm -rf --one-file-system "$ARCH_ROOTFS_DIR"

    echo "Created Android sparse ext4 image: $SPARSE_IMAGE"
    echo "Logical userdata size: $USERDATA_SIZE_BYTES bytes"
    ls -lh "$SPARSE_IMAGE"
fi

if command -v ccache >/dev/null 2>&1; then
    ccache --show-stats
fi
