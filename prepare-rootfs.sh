#!/usr/bin/env bash
set -euo pipefail

ROOTFS="$1"
CACHE_DIR="$2"
SOFTKBD_BINARY="$3"
SERVICE_FILE="$4"

FASTFETCH_VERSION="2.73.1"
FASTFETCH_URL="https://github.com/fastfetch-cli/fastfetch/releases/download/$FASTFETCH_VERSION/fastfetch-linux-aarch64-polyfilled.tar.gz"
FASTFETCH_SHA256="412f9ba9f96db80d23d4dc36d56a4452d65bff47daf88d2bf2e5918d99c225c1"

fail() {
    echo "ROOTFS ERROR: $*" >&2
    exit 1
}

[[ -d "$ROOTFS/etc" ]] || fail "Arch rootfs directory is missing /etc"
[[ -x "$ROOTFS/usr/lib/systemd/systemd" ]] || fail "Arch Linux ARM rootfs must contain /usr/lib/systemd/systemd"
[[ -x "$SOFTKBD_BINARY" ]] || fail "a03-fbsoftkbd binary missing"
[[ -f "$SERVICE_FILE" ]] || fail "soft keyboard systemd unit missing"

for tool in useradd usermod groupadd groupmod openssl curl sha256sum bsdtar install; do
    command -v "$tool" >/dev/null 2>&1 || fail "host tool '$tool' is missing"
done

mkdir -p "$CACHE_DIR"
FASTFETCH_ARCHIVE="$CACHE_DIR/fastfetch-linux-aarch64-polyfilled-$FASTFETCH_VERSION.tar.gz"
if [[ ! -s "$FASTFETCH_ARCHIVE" ]]; then
    curl -fL --retry 3 "$FASTFETCH_URL" -o "$FASTFETCH_ARCHIVE"
fi
printf '%s  %s\n' "$FASTFETCH_SHA256" "$FASTFETCH_ARCHIVE" | sha256sum -c -

FASTFETCH_STAGE="$(mktemp -d)"
trap 'rm -rf "$FASTFETCH_STAGE"' EXIT
bsdtar -xf "$FASTFETCH_ARCHIVE" -C "$FASTFETCH_STAGE"
FASTFETCH_BIN="$(find "$FASTFETCH_STAGE" -type f \( -name fastfetch -o -name fastfetch-linux-aarch64-polyfilled \) -perm /111 -print -quit)"
[[ -n "$FASTFETCH_BIN" ]] || fail "Fastfetch archive contains no executable"
install -D -o root -g root -m 0755 "$FASTFETCH_BIN" "$ROOTFS/usr/bin/fastfetch"

# Rename Arch Linux ARM's standard 'alarm' account instead of creating a
# second default user. Preserve the existing UID and home contents.
if grep -q '^alarm:' "$ROOTFS/etc/passwd"; then
    if grep -q '^a3core:' "$ROOTFS/etc/passwd"; then
        fail "both alarm and a3core users already exist in the rootfs"
    fi
    usermod --root "$ROOTFS" --login a3core --home /home/a3core --move-home alarm
elif ! grep -q '^a3core:' "$ROOTFS/etc/passwd"; then
    useradd --root "$ROOTFS" --create-home --home-dir /home/a3core --shell /bin/bash a3core
fi

if grep -q '^alarm:' "$ROOTFS/etc/group" && ! grep -q '^a3core:' "$ROOTFS/etc/group"; then
    groupmod --root "$ROOTFS" --new-name a3core alarm
fi
if ! grep -q '^a3core:' "$ROOTFS/etc/group"; then
    groupadd --root "$ROOTFS" a3core
fi
usermod --root "$ROOTFS" --gid a3core --shell /bin/bash a3core

for group in wheel audio video input storage; do
    if ! grep -q "^$group:" "$ROOTFS/etc/group"; then
        groupadd --root "$ROOTFS" "$group"
    fi
done
usermod --root "$ROOTFS" --append --groups wheel,audio,video,input,storage a3core
PASSWORD_HASH="$(printf '%s' 'root' | openssl passwd -6 -stdin)"
usermod --root "$ROOTFS" --password "$PASSWORD_HASH" a3core
unset PASSWORD_HASH

if [[ -d "$ROOTFS/home/a3core" ]]; then
    read -r A3CORE_UID A3CORE_GID < <(awk -F: '$1 == "a3core" { print $3, $4 }' "$ROOTFS/etc/passwd")
    chown -R --no-dereference "$A3CORE_UID:$A3CORE_GID" "$ROOTFS/home/a3core"
fi

printf 'a03core\n' > "$ROOTFS/etc/hostname"
printf 'LANG=C.UTF-8\n' > "$ROOTFS/etc/locale.conf"
cat > "$ROOTFS/etc/issue" <<'ISSUE'
Galaxy A03 Core / SC9863A
Arch Linux ARM - mainline kernel
ISSUE

install -d -o root -g root -m 0755 "$ROOTFS/etc/profile.d"
cat > "$ROOTFS/etc/profile.d/fastfetch.sh" <<'PROFILE'
case "$-" in
    *i*)
        if [ -t 1 ] && command -v fastfetch >/dev/null 2>&1; then
            fastfetch
        fi
        ;;
esac
PROFILE
chmod 0644 "$ROOTFS/etc/profile.d/fastfetch.sh"

# Make systemd the unambiguous PID 1 and boot into a headless CLI target.
install -d -o root -g root -m 0755 "$ROOTFS/sbin"
ln -sfn /usr/lib/systemd/systemd "$ROOTFS/sbin/init"
install -d -o root -g root -m 0755 "$ROOTFS/etc/systemd/system"
[[ -f "$ROOTFS/usr/lib/systemd/system/multi-user.target" ]] \
    || fail "Arch rootfs is missing systemd multi-user.target"
ln -sfn /usr/lib/systemd/system/multi-user.target "$ROOTFS/etc/systemd/system/default.target"

install -D -o root -g root -m 0755 "$SOFTKBD_BINARY" "$ROOTFS/usr/local/bin/a03-fbsoftkbd"
install -D -o root -g root -m 0644 "$SERVICE_FILE" "$ROOTFS/etc/systemd/system/a03-fbsoftkbd.service"

if [[ -f "$ROOTFS/usr/lib/systemd/system/getty@.service" ]]; then
    install -d -m 0755 "$ROOTFS/etc/systemd/system/getty.target.wants"
    ln -sfn /usr/lib/systemd/system/getty@.service "$ROOTFS/etc/systemd/system/getty.target.wants/getty@tty1.service"
else
    fail "systemd getty@.service is missing; framebuffer login cannot be enabled"
fi

if [[ -f "$ROOTFS/usr/lib/systemd/system/serial-getty@.service" ]]; then
    install -d -m 0755 "$ROOTFS/etc/systemd/system/getty.target.wants"
    ln -sfn /usr/lib/systemd/system/serial-getty@.service "$ROOTFS/etc/systemd/system/getty.target.wants/serial-getty@ttyGS0.service"
fi

install -d -m 0755 "$ROOTFS/etc/systemd/system/multi-user.target.wants"
ln -sfn /etc/systemd/system/a03-fbsoftkbd.service "$ROOTFS/etc/systemd/system/multi-user.target.wants/a03-fbsoftkbd.service"

if [[ -x "$ROOTFS/usr/bin/sudo" ]]; then
    install -d -m 0750 "$ROOTFS/etc/sudoers.d"
    printf '%%wheel ALL=(ALL:ALL) ALL\n' > "$ROOTFS/etc/sudoers.d/10-wheel"
    chmod 0440 "$ROOTFS/etc/sudoers.d/10-wheel"
fi

echo "[ROOTFS] Fastfetch $FASTFETCH_VERSION installed"
echo "[ROOTFS] Login account configured: a3core / root"
echo "[ROOTFS] PID 1: systemd; default target: multi-user.target"\necho "[ROOTFS] Enabled getty@tty1, serial-getty@ttyGS0 (if available), and a03-fbsoftkbd"
