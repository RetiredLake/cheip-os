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
# What changes on the tablet:
# - the shell's own files, from the package; its OpenRC services, Lumia
#   firmware and modules stay out, and so does its modprobe file (it
#   blacklists msm, which drives this tablet's screen);
# - this folder's files/: the systemd service, touch calibration and
#   controller layout, the Home key, sound (asound.conf);
# - /boot/msm8916-samsung-gt510.dtb: sound without the modem DSP
#   (dtb-sound-lpass.py), the S Pen's I2C bus (dtb-spen.py) and the front
#   camera (dtb-camera.py), the stock tree kept next to it as .orig, and an
#   apk hook that converts it again after a kernel update. In effect from
#   the next start. The camera's driver and libcamera: camera/install-camera.sh
# No partition is written, nothing outside userdata.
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
cp "$HERE"/files/* "$STAGE/"

# what runs on the tablet, as root
cat > "$STAGE/install.sh" <<'EOF'
D=/tmp/cheip-deploy
grep -qa 'samsung,gt510' /proc/device-tree/compatible || { echo "not a Galaxy Tab A 9.7 (samsung,gt510)"; exit 1; }
[ "$(uname -m)" = aarch64 ] || { echo "not aarch64"; exit 1; }
[ -d /run/systemd/system ] || { echo "this base does not run systemd"; exit 1; }
# a Windows checkout gives the files CRLF line ends: "#!/bin/sh\r" is not
# found and udev, systemd and asound misread the rest. Text files only
for f in "$D"/*; do
	case "$f" in *.apk|*.pub|*/install.sh) continue ;; esac
	sed -i 's/\r$//' "$f"
done
missing=""
for c in python3 dtc aplay amixer doas libinput; do command -v $c >/dev/null || missing="$missing $c"; done
# the S Pen's service: GPIO lines and a virtual input device from Python
python3 -c "import gpiod, evdev" 2>/dev/null || missing="$missing py3-libgpiod/py3-evdev"
[ -z "$missing" ] || { echo "missing on the tablet:$missing (see the README: apk add ...)"; exit 1; }
# the Cheip OS key, as postmarketos-ui-cheip installs it, so apk checks the package
[ -e /etc/apk/keys/cheip-os.rsa.pub ] || install -m644 "$D/cheip-os.rsa.pub" /etc/apk/keys/cheip-os.rsa.pub
rm -rf "$D/x" && mkdir "$D/x"
apk extract --destination "$D/x" "$D/cheip-shell.apk"
cd "$D/x"
# files only (no directories, so existing ones keep their owners and modes)
find usr/bin usr/libexec usr/share usr/lib/udev/rules.d/90-cheip.rules \
	etc/doas.d/cheip.conf etc/NetworkManager/conf.d/cheip-wifi.conf ! -type d > "$D/files.txt"
tar -cf - -T "$D/files.txt" | tar -C / -xf -
mkdir -p /var/lib/cheip
sed 's|^|/|' "$D/files.txt" > /var/lib/cheip/deployed-files.txt
grep -m1 '^pkgver' "$D/x/.PKGINFO" 2>/dev/null > /var/lib/cheip/deployed-version || true
cd "$D"
# the shell as a systemd service
install -Dm644 cheip-shell.service /etc/systemd/system/cheip-shell.service
install -Dm755 cheip-pre-gt5note10wifi /usr/libexec/cheip/cheip-pre-gt5note10wifi
install -Dm644 shell.env /var/lib/cheip/shell.env
# touch: the controller layout at every boot, the calibration; Home key
install -Dm755 cheip-touch-gt5note10wifi /usr/libexec/cheip/cheip-touch-gt5note10wifi
install -Dm644 cheip-touch-gt5note10wifi.service /etc/systemd/system/cheip-touch-gt5note10wifi.service
install -Dm644 90-cheip-gt5note10wifi.rules /usr/lib/udev/rules.d/90-cheip-gt5note10wifi.rules
install -Dm644 61-cheip-gt5note10wifi.hwdb /etc/udev/hwdb.d/61-cheip-gt5note10wifi.hwdb
# sound: the speaker as the default output; the device tree without the
# DSP, with the S Pen's I2C bus and the front camera
install -Dm644 asound.conf /etc/asound.conf
install -Dm755 dtb-sound-lpass.py /usr/libexec/cheip/dtb-sound-lpass.py
install -Dm755 dtb-spen.py /usr/libexec/cheip/dtb-spen.py
install -Dm755 dtb-camera.py /usr/libexec/cheip/dtb-camera.py
install -Dm755 cheip-dtb-gt5note10wifi /usr/libexec/cheip/cheip-dtb-gt5note10wifi
install -Dm755 cheip-dtb-hook.sh /etc/apk/commit_hooks.d/cheip-gt5note10wifi-dtb.sh
/usr/libexec/cheip/cheip-dtb-gt5note10wifi
# the S Pen: a service reads the digitizer and gives it as a touchscreen
install -Dm755 cheip-spen-gt5note10wifi /usr/libexec/cheip/cheip-spen-gt5note10wifi
install -Dm644 cheip-spen-gt5note10wifi.service /etc/systemd/system/cheip-spen-gt5note10wifi.service
systemd-hwdb update
# the shell is a system service, but its Wayland socket and its apps' files
# live in /run/user/<uid>: without lingering, systemd removes that folder
# when the last ssh login of the user ends, and apps can no longer connect
loginctl enable-linger user
udevadm control --reload-rules
udevadm trigger --action=change --subsystem-match=input
systemctl daemon-reload
systemctl enable cheip-touch-gt5note10wifi.service cheip-spen-gt5note10wifi.service cheip-shell.service
systemctl restart cheip-touch-gt5note10wifi.service cheip-spen-gt5note10wifi.service
systemctl restart cheip-shell.service
cd /
rm -rf "$D"
echo "Cheip OS shell started: log in /var/log/cheip-shell.log"
echo "Sound and the S Pen start working after the next reboot, if the device tree was converted above."
EOF

echo "Copying to $HOST..."
(cd "$STAGE" && tar -cf - .) | ssh "$HOST" 'rm -rf /tmp/cheip-deploy && mkdir -p /tmp/cheip-deploy && tar -C /tmp/cheip-deploy -xf -'
echo "Installing (sudo on the tablet may ask for your password)..."
T=""; [ -t 0 ] && T=-t
ssh $T "$HOST" 'sudo sh -eu /tmp/cheip-deploy/install.sh'
