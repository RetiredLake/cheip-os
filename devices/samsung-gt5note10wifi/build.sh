#!/bin/sh
# Build the bootloader for the Samsung Galaxy Tab A 9.7 with S Pen
# (SM-P550, gt5note10wifi, APQ8016). Called by the release device matrix.
#
# Inputs:
#   CHEIP_OUT          directory to write artifacts into. Defaults to
#                      <repo root>/boot-gt5note10wifi/ when unset.
#   TOOLCHAIN_PREFIX   ARM toolchain prefix. Defaults to arm-none-eabi-.
#   LK2ND_REF          lk2nd commit to build. Defaults to the one this
#                      port was tested with.
#
# Expects git, make, python3, gcc-arm-none-eabi, device-tree-compiler and
# libfdt-dev (Debian/Ubuntu names) on PATH.
#
# Output:
#   $CHEIP_OUT/lk2nd-msm8916.img: lk2nd for the tablet.
#
# Notes:
#   - Upstream lk2nd recognises the SM-P550 by its bootloader version
#     (P550*) and starts it with the mainline msm8916-samsung-gt510
#     device tree (msm8916-mainline/lk2nd#783, merged 2026-11-29). That
#     is newer than the last lk2nd release (23.1), so a commit of main is
#     built instead of a release.
#   - lk/cheip-sd.patch applies cleanly on that commit: microSD writes over
#     fastboot, WinUSB descriptors for Windows, and the kernel log kept
#     after a crash (LK2ND_RAMOOPS_DEFAULT).
set -eu

DEVICE_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$DEVICE_DIR/../.." && pwd)"
CHEIP_OUT="${CHEIP_OUT:-$REPO_ROOT/boot-gt5note10wifi}"
TOOLCHAIN_PREFIX="${TOOLCHAIN_PREFIX:-arm-none-eabi-}"
LK2ND_REF="${LK2ND_REF:-14de0e39a0347a3040369654a3a42fc92df00139}"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

git init -q "$WORK/lk2nd"
cd "$WORK/lk2nd"
git fetch -q --depth 1 https://github.com/msm8916-mainline/lk2nd "$LK2ND_REF"
git checkout -q FETCH_HEAD
grep -q '"P550\*"' lk2nd/device/dts/msm8916/apq8016-samsung.dts || {
	echo "this lk2nd does not know the SM-P550 (lk2nd#783)" >&2
	exit 1
}
git apply "$REPO_ROOT/lk/cheip-sd.patch"

make TOOLCHAIN_PREFIX="$TOOLCHAIN_PREFIX" lk2nd-msm8916 \
    LK2ND_RAMOOPS_DEFAULT="1" \
    -j"$(nproc)"

mkdir -p "$CHEIP_OUT"
cp build-lk2nd-msm8916/lk2nd.img "$CHEIP_OUT/lk2nd-msm8916.img"
ls -l "$CHEIP_OUT/lk2nd-msm8916.img"
