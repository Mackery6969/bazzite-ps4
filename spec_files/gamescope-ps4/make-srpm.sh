#!/usr/bin/bash
# Rebuild Terra's gamescope source RPM (the one Bazzite ships) with legacy
# modesetting, which the PS4's display driver needs.
#
#   make-srpm.sh <outdir> [version-release]
#
# Run on Fedora with network access. The release gets a ".ps4" suffix. Terra's
# spec clones the sources while building; they go into the source RPM instead,
# so both architectures build the same code and mock needs no network.

set -euo pipefail

OUTDIR="$(realpath "${1:?usage: $0 <outdir> [version-release]}")"
VERSION="${2:-}"
HERE="$(dirname "$(realpath "$0")")"
WORK="$(mktemp -d)"
trap 'rm -rf "${WORK}"' EXIT

if ! rpm -q terra-release-extras >/dev/null 2>&1; then
    # $releasever is expanded by dnf, not the shell
    # shellcheck disable=SC2016
    dnf -y install --nogpgcheck \
        --repofrompath 'terra,https://repos.fyralabs.com/terra$releasever' \
        terra-release-extras >&2
fi

dnf -y --setopt=terra-extras-source.enabled=1 download --source \
    --destdir="${WORK}" "terra-gamescope${VERSION:+-${VERSION}}" >&2

TOPDIR="${WORK}/rpmbuild"
rpm -i --define "_topdir ${TOPDIR}" "${WORK}"/terra-gamescope-*.src.rpm
SPEC="${TOPDIR}/SPECS/terra-gamescope.spec"
cp "${HERE}/ps4-legacy-kms.patch" "${TOPDIR}/SOURCES/"

url="$(sed -n 's/^URL:[[:space:]]*//p' "${SPEC}")"
ref="$(sed -n 's/^%global ver //p' "${SPEC}")"
[[ "${url}" == https://github.com/* && -n "${ref}" ]] || \
    { echo "could not read the gamescope source from terra-gamescope.spec" >&2; exit 1; }
git clone --depth 1 --branch "${ref}" --recurse-submodules --shallow-submodules \
    "${url}" "${WORK}/gamescope" >&2
tar -C "${WORK}" -czf "${TOPDIR}/SOURCES/gamescope-src.tar.gz" gamescope

grep -q '^%git_clone ' "${SPEC}" || { echo "terra-gamescope.spec no longer uses %git_clone" >&2; exit 1; }
grep -q '^%autopatch -p1' "${SPEC}" || { echo "terra-gamescope.spec no longer uses %autopatch -p1" >&2; exit 1; }
last_patch="$(grep -n '^Patch[0-9]*:' "${SPEC}" | tail -n1 | cut -d: -f1)"
sed -i \
    -e "${last_patch}a Patch900:       ps4-legacy-kms.patch\nSource900:      gamescope-src.tar.gz" \
    -e 's/^%git_clone .*/%setup -q -T -b 900 -n gamescope/' \
    "${SPEC}"

# Terra's build macros define this one, Fedora's don't. Without it the packages
# would require the literal text "%{evr}" and could not be installed.
sed -i '1i %define evr %{?epoch:%{epoch}:}%{version}-%{release}' "${SPEC}"

sed -i -E 's/^(Release:[[:space:]]*[0-9.]+)%\{\?dist\}/\1.ps4%{?dist}/' "${SPEC}"
grep -q '^Release:.*\.ps4%{?dist}' "${SPEC}" || { echo "could not tag Release in terra-gamescope.spec" >&2; exit 1; }

rpmbuild -bs --nodeps --define "_topdir ${TOPDIR}" "${SPEC}" >&2
mkdir -p "${OUTDIR}"
cp "${TOPDIR}"/SRPMS/terra-gamescope-*.src.rpm "${OUTDIR}/"
ls "${OUTDIR}"/terra-gamescope-*.ps4*.src.rpm
