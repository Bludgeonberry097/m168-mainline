#!/bin/busybox sh
# Configure one CDC ACM function for the A03 Core USB peripheral controller.
# This script only handles configfs. A working UDC still requires the
# SC9863A MUSB platform glue and SharkL3 PHY driver in the kernel.

BB=/bin/busybox
CONFIGFS=/sys/kernel/config
GADGET="$CONFIGFS/usb_gadget/a03core"

log() {
    echo "[A03 USB] $*"
}

setup_gadget() {
    mkdir -p "$CONFIGFS"
    mount -t configfs configfs "$CONFIGFS" 2>/dev/null || true

    if [ ! -d "$CONFIGFS/usb_gadget" ]; then
        log "configfs USB gadget support is unavailable"
        return 1
    fi

    # Built-in controllers should register before init runs. Do not hold up
    # boot if the MUSB platform glue is absent or has failed to probe.
    udc_name=
    tries=0
    # The MUSB platform device may finish probing after init starts. Wait
    # for the UDC instead of making this a one-shot check at boot.
    while [ "$tries" -lt 30 ]; do
        for udc in /sys/class/udc/*; do
            [ -e "$udc" ] || continue
            udc_name=${udc##*/}
            break
        done
        [ -n "$udc_name" ] && break
        tries=$((tries + 1))
        sleep 1
    done

    if [ -z "$udc_name" ]; then
        log "no USB device controller registered after 30 seconds"
        dmesg | grep -iE 'musb|usb|phy|regulator|clock' | tail -n 40
        return 1
    fi

    mkdir -p "$GADGET"
    [ -e "$GADGET/idVendor" ] || echo 0x0525 > "$GADGET/idVendor"
    [ -e "$GADGET/idProduct" ] || echo 0xa4a8 > "$GADGET/idProduct"
    echo 0x0100 > "$GADGET/bcdDevice"
    echo 0x0200 > "$GADGET/bcdUSB"

    mkdir -p "$GADGET/strings/0x409"
    echo "A03CORE0001" > "$GADGET/strings/0x409/serialnumber"
    echo "Samsung" > "$GADGET/strings/0x409/manufacturer"
    echo "Galaxy A03 Core Linux CDC ACM" > "$GADGET/strings/0x409/product"

    mkdir -p "$GADGET/configs/c.1/strings/0x409"
    echo "CDC ACM serial console" > "$GADGET/configs/c.1/strings/0x409/configuration"
    echo 100 > "$GADGET/configs/c.1/MaxPower"

    mkdir -p "$GADGET/functions"
    if [ ! -d "$GADGET/functions/acm.usb0" ]; then
        mkdir "$GADGET/functions/acm.usb0" || {
            log "could not create CDC ACM function"
            return 1
        }
    fi

    if [ ! -e "$GADGET/configs/c.1/acm.usb0" ]; then
        (cd "$GADGET" && ln -s functions/acm.usb0 configs/c.1/)
    fi

    # Composite device with interface association descriptors (ACM + NCM).
    echo 0xEF > "$GADGET/bDeviceClass"
    echo 0x02 > "$GADGET/bDeviceSubClass"
    echo 0x01 > "$GADGET/bDeviceProtocol"

    # USB network. The WINNCM MS OS descriptor makes Windows load UsbNcm.
    if [ ! -e "$GADGET/configs/c.1/ncm.usb0" ] && mkdir -p "$GADGET/functions/ncm.usb0"; then
        echo "02:a0:3c:00:00:01" > "$GADGET/functions/ncm.usb0/dev_addr"
        echo "02:a0:3c:00:00:02" > "$GADGET/functions/ncm.usb0/host_addr"
        echo 1 > "$GADGET/os_desc/use"
        echo 0xcd > "$GADGET/os_desc/b_vendor_code"
        echo MSFT100 > "$GADGET/os_desc/qw_sign"
        echo WINNCM > "$GADGET/functions/ncm.usb0/os_desc/interface.ncm/compatible_id"
        (cd "$GADGET" && ln -s functions/ncm.usb0 configs/c.1/ && ln -s configs/c.1 os_desc/)
    fi

    current_udc=
    [ -r "$GADGET/UDC" ] && current_udc=$(cat "$GADGET/UDC")
    if [ -z "$current_udc" ]; then
        if ! echo "$udc_name" > "$GADGET/UDC"; then
            log "bind with network failed, falling back to serial only"
            dmesg | grep -iE 'ncm|gadget|musb|configfs|udc' | tail -n 8
            rm -f "$GADGET/os_desc/c.1" "$GADGET/configs/c.1/ncm.usb0"
            echo 0 > "$GADGET/os_desc/use"
            echo "$udc_name" > "$GADGET/UDC" || {
                log "failed to bind gadget to UDC $udc_name"
                return 1
            }
        fi
    fi

    # Static fallback address; DHCP (Windows connection sharing) is added by the OS.
    "$BB" ip link set usb0 up 2>/dev/null && "$BB" ip addr add 192.168.7.2/24 dev usb0 2>/dev/null

    log "CDC ACM + NCM gadget bound to $udc_name; connect the phone to the PC"
    return 0
}

start_rescue_console() {
    tries=0
    while [ "$tries" -lt 60 ] && [ ! -c /dev/ttyGS0 ]; do
        sleep 1
        tries=$((tries + 1))
    done

    if [ ! -c /dev/ttyGS0 ]; then
        log "/dev/ttyGS0 did not appear"
        return 1
    fi

    # BusyBox getty provides a normal login prompt when that applet is enabled.
    if "$BB" --list 2>/dev/null | grep -qx getty; then
        exec "$BB" getty -n -l /bin/sh -L 115200 ttyGS0 vt100
    fi

    # Minimal rescue BusyBox configurations sometimes omit getty. Keep a
    # direct interactive root shell as a development fallback on the USB port.
    log "BusyBox getty is absent; starting a direct rescue shell on ttyGS0"
    exec "$BB" setsid sh -c 'exec sh -i </dev/ttyGS0 >/dev/ttyGS0 2>&1'
}

case "${1:-setup}" in
    setup)
        setup_gadget
        ;;
    console)
        start_rescue_console
        ;;
    *)
        echo "Usage: $0 [setup|console]" >&2
        exit 2
        ;;
esac
