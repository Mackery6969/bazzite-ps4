#!/usr/bin/bash
# Check that a restart stays in Linux and starts the newest deployment.
#
#   sudo tests/ps4-restart/run.sh [image]
#
# Installs the published image into a loop-mounted ext4 file the way
# build-ps4-image.sh does, with this checkout's system_files/ps4 on top, and
# starts the real boot shim in its own namespaces. guest.sh then runs inside on
# every start. Needs about 40 GB in /var/tmp. Only use it on a throwaway
# machine: Bazzite's services run as root there.

set -euo pipefail

IMAGE="${1:-ghcr.io/mackery6969/bazzite-ps4:stable}"
HERE="$(dirname "$(realpath "$0")")"
REPO="$(realpath "${HERE}/../..")"
WORK="$(mktemp -d /var/tmp/ps4-restart.XXXXXX)"
MNT="${WORK}/mnt"
LOG="${WORK}/console.log"

# The files go in as an image layer, so that the update staged by guest.sh, which
# deploys the same commit again, has them too.
# Hardware and network setup is masked: it has nothing to find here.
TEST_IMAGE=localhost/bazzite-ps4-restart-test
podman build --tag "${TEST_IMAGE}" --file - "${REPO}" <<CONTAINERFILE
FROM ${IMAGE}
COPY system_files/ps4/ /
COPY tests/ps4-restart/guest.sh /usr/libexec/ps4-restart-test
COPY tests/ps4-restart/ps4-restart-test.service /usr/lib/systemd/system/
RUN systemctl enable bazzite-ps4-restart.service ps4-restart-test.service && \\
    systemctl set-default multi-user.target && \\
    systemctl mask systemd-udevd.service systemd-udev-trigger.service \\
        systemd-udev-settle.service systemd-networkd-wait-online.service \\
        NetworkManager-wait-online.service bazzite-hardware-setup.service \\
        bazzite-ps4-growfs.service
CONTAINERFILE

truncate -s 40G "${WORK}/root.ext4"
mkfs.ext4 -q -L psxitarch "${WORK}/root.ext4"
uuid="$(blkid -s UUID -o value "${WORK}/root.ext4")"
mkdir "${MNT}"
mount -o loop "${WORK}/root.ext4" "${MNT}"

# shellcheck source=just_scripts/ps4-deploy.sh
. "${REPO}/just_scripts/ps4-deploy.sh"
deploy_ps4 "${MNT}" "${uuid}" "${TEST_IMAGE}" "${IMAGE}"

# What the initramfs leaves behind: the partition as /, and /dev
export MNT
status=0
# shellcheck disable=SC2016
timeout 900 script -qefc 'unshare --mount --pid --fork --uts --ipc --net --cgroup --kill-child bash -euc '\''
    mount --make-rprivate /
    cd "${MNT}"
    mount -t tmpfs tmpfs dev
    for n in null zero full random urandom tty; do touch "dev/${n}"; mount --bind "/dev/${n}" "dev/${n}"; done
    loop="$(findmnt -n -o SOURCE "${MNT}")"
    cp -a "${loop}" dev/
    ln -s /proc/self/fd dev/fd
    mkdir dev/pts dev/shm
    mount -t devpts -o newinstance,ptmxmode=0666 devpts dev/pts
    ln -s pts/ptmx dev/ptmx
    touch dev/console && mount --bind "$(tty)" dev/console
    pivot_root . run
    export container=ps4-restart-test
    exec /bazzite/busybox sh -c "/bazzite/busybox umount -l /run; exec /sbin/init"
'\''' "${LOG}" </dev/null >/dev/null || status=$?

results="$(echo "${MNT}"/ostree/deploy/*/var)/ps4-restart-test.log"
echo "=== console (end)"
tail -n 200 "${LOG}"
echo "=== results (exit ${status})"
cat "${results}" || true
grep -qx 'ALL PASSED' "${results}"
