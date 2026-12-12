#!/bin/sh
# Puts Cheip OS on a Galaxy Tab A 9.7 with S Pen (SM-P550) that already runs
# postmarketOS (generic qcom-msm8916 image, systemd), over ssh on USB.
#
#   sh devices/samsung-gt5note10wifi/deploy.sh CHEIP_SHELL_APK [user@172.16.42.1]
#
# CHEIP_SHELL_APK: the aarch64 cheip-shell package of a release, found in the
# release's dist-cheip-os-ota.tar under aarch64/. The tablet checks its
# signature against the Cheip OS public key (keys/cheip-os.rsa.pub).
#
# Only files in the Linux root file system change: the shell's own files,
# this folder's systemd service, and /var/lib/cheip/shell.env. Nothing in
# /boot, no partition, no bootloader. The shell package's OpenRC services,
# Lumia firmware and Lumia modules stay out, and so does its modprobe file
# (it blacklists msm, which drives this tablet's screen).
#
# Back to the text console: sudo systemctl disable --now cheip-shell
set -eu

APK="${1:?usage: deploy.sh CHEIP_SHELL_APK [user@host]}"
HOST="${2:-user@172.16.42.1}"
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
[ -s "$APK" ] || { echo "no file $APK" >&2; exit 1; }

STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
cp "$APK" "$STAGE/cheip-shell.apk"
cp "$ROOT/keys/cheip-os.rsa.pub" "$STAGE/"
cp "$HERE/files/cheip-shell.service" "$HERE/files/cheip-pre-gt5note10wifi" "$HERE/files/shell.env" "$STAGE/"

# what runs on the tablet, as root
cat > "$STAGE/install.sh" <<'EOF'
D=/tmp/cheip-deploy
grep -qa 'samsung,gt510' /proc/device-tree/compatible || { echo "not a Galaxy Tab A 9.7 (samsung,gt510)"; exit 1; }
[ "$(uname -m)" = aarch64 ] || { echo "not aarch64"; exit 1; }
[ -d /run/systemd/system ] || { echo "this base does not run systemd"; exit 1; }
# the Cheip OS key, as postmarketos-ui-cheip installs it, so apk checks the package
[ -e /etc/apk/keys/cheip-os.rsa.pub ] || install -m644 "$D/cheip-os.rsa.pub" /etc/apk/keys/cheip-os.rsa.pub
rm -rf "$D/x" && mkdir "$D/x"
apk extract --destination "$D/x" "$D/cheip-shell.apk"
cd "$D/x"
# files only (no directories, so existing ones keep their owners and modes)
find usr/bin usr/libexec usr/share usr/lib/udev/rules.d/90-cheip.rules \
	etc/doas.d/cheip.conf etc/NetworkManager/conf.d/cheip-wifi.conf ! -type d > "$D/files.txt"
tar -cf - -T "$D/files.txt" | tar -C / -xf -
install -Dm644 "$D/cheip-shell.service" /etc/systemd/system/cheip-shell.service
install -Dm755 "$D/cheip-pre-gt5note10wifi" /usr/libexec/cheip/cheip-pre-gt5note10wifi
install -Dm644 "$D/shell.env" /var/lib/cheip/shell.env
mkdir -p /var/lib/cheip
sed 's|^|/|' "$D/files.txt" > /var/lib/cheip/deployed-files.txt
grep -m1 '^pkgver' "$D/x/.PKGINFO" 2>/dev/null > /var/lib/cheip/deployed-version || true
udevadm control --reload-rules
systemctl daemon-reload
systemctl enable cheip-shell.service
systemctl restart cheip-shell.service
cd /
rm -rf "$D"
echo "Cheip OS shell started: log in /var/log/cheip-shell.log"
EOF

echo "Copying to $HOST..."
(cd "$STAGE" && tar -cf - .) | ssh "$HOST" 'rm -rf /tmp/cheip-deploy && mkdir -p /tmp/cheip-deploy && tar -C /tmp/cheip-deploy -xf -'
echo "Installing (sudo on the tablet may ask for your password)..."
T=""; [ -t 0 ] && T=-t
ssh $T "$HOST" 'sudo sh -eu /tmp/cheip-deploy/install.sh'
