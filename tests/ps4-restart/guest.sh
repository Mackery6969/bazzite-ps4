#!/usr/bin/bash
# Runs inside the test system on every start; see run.sh.
#
#   start 1  cold start; stages an update, restarts
#   start 2  must be the new deployment; restarts with nothing new
#   start 3  must be the same deployment again; asks for a full restart, which
#            must end the test system instead of starting it a fourth time

exec >> /var/ps4-restart-test.log 2>&1
set -u

start=$(( $(cat /var/ps4-restart-test.count 2>/dev/null || echo 0) + 1 ))
echo "${start}" > /var/ps4-restart-test.count
kernel_start="$(awk '/^btime/ { print $2 }' /proc/stat)"
booted="$(ostree admin status | awk '$1 == "*" { print $3 }')"
echo "--- start ${start}: ${booted}"

fail() {
    echo "FAILED at start ${start}: $*"
    findmnt -rn -o TARGET,SOURCE,OPTIONS | grep -v -E '^/(proc|sys|dev)'
    cat /proc/cmdline
    touch /run/bazzite-ps4/full-restart
    systemctl --no-block reboot
    exit 1
}

for path in /var /boot /sysroot /usr; do
    mountpoint -q "${path}" || fail "${path} is not mounted"
done
[[ -d /sysroot/ostree && -d /boot/loader/entries ]] || fail "sysroot or boot is wrong"
touch /usr/ps4-restart-test 2>/dev/null && fail "/usr is writable"
[[ -n "${booted}" ]] || fail "ostree does not know the booted deployment"
[[ "$(grep -o 'ostree=' /proc/cmdline | wc -l)" == 1 ]] || fail "wrong /proc/cmdline"
bootc status || fail "bootc status"

case "${start}" in
    1)
        echo "${kernel_start}" > /var/ps4-restart-test.kernel
        echo "${booted}" > /var/ps4-restart-test.first
        stateroot="$(ostree admin status | awk '$1 == "*" { print $2 }')"
        ostree admin deploy --stage --os="${stateroot}" "${booted%.*}" || fail "could not stage an update"
        [[ -e /run/ostree/staged-deployment ]] || fail "nothing was staged"
        ;;
    2)
        [[ "${booted}" != "$(cat /var/ps4-restart-test.first)" ]] || fail "still the old deployment"
        echo "${booted}" > /var/ps4-restart-test.second
        ;;
    3)
        [[ "${booted}" == "$(cat /var/ps4-restart-test.second)" ]] || fail "not the same deployment"
        [[ "${kernel_start}" == "$(cat /var/ps4-restart-test.kernel)" ]] || fail "the kernel changed"
        echo "ALL PASSED"
        touch /run/bazzite-ps4/full-restart
        ;;
    *)
        sed -i '/^ALL PASSED$/d' /var/ps4-restart-test.log
        fail "a full restart came back"
        ;;
esac
systemctl --no-block reboot
