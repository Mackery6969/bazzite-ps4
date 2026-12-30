#!/usr/bin/bash
# Build the initramfs for internal PS4 installs.
#
#   build-ps4-initramfs.sh [output] [base]
#
# GattoDev's initramfs-ps4 already unlocks the PS4 drive and boots
# /user/home/linux.img. The kernel unpacks concatenated cpio archives in
# order, so appending ps4_initramfs/ adds install-bazzite.sh without
# rebuilding it. The Linux loader payload appends the HDD key and GPU firmware
# the same way at boot.
#
# base is an initramfs.cpio.gz to append to, instead of downloading
# initramfs-ps4. GattoDev's repository was deleted from GitHub, so pass the
# initramfs.cpio.gz you already have, such as the one in /data/linux/boot on
# the PS4. One made by an older version of this script works too: files in the
# last archive win.

set -euo pipefail

OUT="$(realpath -m "${1:-initramfs.cpio.gz}")"
SRC="$(dirname "$(realpath "$0")")/../ps4_initramfs"
GATTO_REPO=GattoDev-debug/initramfs-ps4
GATTO_TAG=build-8404a67
GATTO_SHA256=52241ad1b44e8b35adc181c960a5bc8144c3ca68c515fa4ef0f6385baa50da6f

WORK="$(mktemp -d)"
trap 'rm -rf "${WORK}"' EXIT

if [[ -n "${2:-}" ]]; then
    gzip -t "$2"
    cp "$2" "${WORK}/base.cpio.gz"
elif curl -fsSL --retry 3 -o "${WORK}/base.cpio.gz" \
    "https://github.com/${GATTO_REPO}/releases/download/${GATTO_TAG}/initramfs.cpio.gz"; then
    echo "${GATTO_SHA256}  ${WORK}/base.cpio.gz" | sha256sum -c --quiet
else
    echo "Could not download initramfs-ps4. Pass an existing initramfs.cpio.gz as the base:" >&2
    echo "  build-ps4-initramfs.sh ${1:-initramfs.cpio.gz} <base>" >&2
    exit 1
fi

(cd "${SRC}" && find . -mindepth 1 | sort | cpio -o -H newc --owner=0:0 --quiet) | gzip -9 > "${WORK}/bazzite.cpio.gz"

cat "${WORK}/base.cpio.gz" "${WORK}/bazzite.cpio.gz" > "${OUT}"
echo "Wrote ${OUT} (${2:-initramfs-ps4 ${GATTO_TAG}} + ps4_initramfs)"
