#!/bin/sh
# Galaxy Tab A 9.7 with S Pen (SM-P550): the front camera's driver and the
# libcamera it needs, from the fork's CI builds, onto a tablet that deploy.sh
# already set up (it installs the device tree part, dtb-camera.py).
#
#   sh devices/samsung-gt5note10wifi/camera/install-camera.sh DIR [user@172.16.42.1]
#
# DIR: where the two CI artifacts were downloaded (gh run download puts each
# in a folder of its own; give their parent):
#   sr200pc20-6.12.1-msm8916      workflow p550-camera.yml: sr200pc20.ko
#   libcamera-0.8.0-r102-aarch64  workflow p550-libcamera.yml: libcamera*.apk
#
# What changes on the tablet:
# - sr200pc20.ko in /lib/modules/<kernel>/extra, only if it was built for
#   the running kernel (after a kernel update it needs a new build);
# - libcamera 0.8.0-r102: Alpine's package with one patch (libcamera/), as
#   the simple pipeline refuses sensors without a Bayer format. Unsigned,
#   so installed with --allow-untrusted. Alpine's own comes back with its
#   next version, or now with: apk add libcamera=0.8.0-r2 libcamera-ipa=0.8.0-r2
#   libcamera-gstreamer=0.8.0-r2 libcamera-tools=0.8.0-r2
# - the device tree hook runs; the camera is there from the next start.
set -eu

DIR="${1:?usage: install-camera.sh DIR [user@host]}"
HOST="${2:-user@172.16.42.1}"
KO=$(find "$DIR" -name sr200pc20.ko | head -n 1)
[ -n "$KO" ] || { echo "no sr200pc20.ko under $DIR" >&2; exit 1; }
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
cp "$KO" "$STAGE/"
# the parts the shell uses: the library, its image algorithms, the
# GStreamer source and the cam tool
for p in libcamera libcamera-ipa libcamera-gstreamer libcamera-tools; do
	a=$(find "$DIR" -name "$p-0.8.0-r102.apk" | head -n 1)
	[ -n "$a" ] || { echo "no $p-0.8.0-r102.apk under $DIR" >&2; exit 1; }
	cp "$a" "$STAGE/"
done

cat > "$STAGE/install.sh" <<'EOF'
D=/tmp/cheip-camera
K=/lib/modules/$(uname -r)
want=$(modinfo -F vermagic "$D/sr200pc20.ko" | cut -d' ' -f1)
[ "$want" = "$(uname -r)" ] || { echo "sr200pc20.ko is for $want, the tablet runs $(uname -r): build it again"; exit 1; }
[ -x /usr/libexec/cheip/dtb-camera.py ] || { echo "run deploy.sh first (dtb-camera.py missing)"; exit 1; }
install -Dm644 "$D/sr200pc20.ko" "$K/extra/sr200pc20.ko"
depmod -a
apk add -q --allow-untrusted "$D"/libcamera*.apk
/usr/libexec/cheip/cheip-dtb-gt5note10wifi
cd /
rm -rf "$D"
echo "Front camera installed: in effect after the next reboot if the device tree changed above."
EOF

echo "Copying to $HOST..."
(cd "$STAGE" && tar -cf - .) | ssh "$HOST" 'rm -rf /tmp/cheip-camera && mkdir -p /tmp/cheip-camera && tar -C /tmp/cheip-camera -xf -'
echo "Installing (sudo on the tablet may ask for your password)..."
T=""; [ -t 0 ] && T=-t
ssh $T "$HOST" 'sed -i "s/\r$//" /tmp/cheip-camera/install.sh && sudo sh -eu /tmp/cheip-camera/install.sh'
