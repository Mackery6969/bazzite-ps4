export project_root := `git rev-parse --show-toplevel`
export default_image := "kinoite"
export default_target := "bazzite"

alias run := run-container

_default:
    @just --list

# Check Just Syntax
just-check:
    #!/usr/bin/bash
    find "${project_root}" -type f -name "*.just" | while read -r file; do
    	echo "Checking syntax: $file"
    	just --unstable --fmt --check -f $file
    done
    just --unstable --fmt --check -f ${project_root}/Justfile

# Fix Just Syntax
[private]
just-fix:
    #!/usr/bin/bash
    find "${project_root}" -type f -name "*.just" | while read -r file; do
    	echo "Checking syntax: $file"
    	just --unstable --fmt -f $file
    done
    just --unstable --fmt -f ${project_root}/Justfile

# Build image
build target="" image="":
    #!/usr/bin/bash
    set -eo pipefail
    target="{{ target }}"
    image="{{ image }}"
    . "${project_root}/just_scripts/get-defaults.sh"
    "${project_root}/build.py" build --image "${image}"

# Run Container
run-container target="" image="":
    #!/usr/bin/bash
    set -eo pipefail
    target="{{ target }}"
    image="{{ image }}"
    . "${project_root}/just_scripts/get-defaults.sh"
    "${project_root}/build.py" shell --image "${image}"

# List Images
list-images:
    @{{ project_root }}/just_scripts/list-images.sh

# Clean Images
clean-images:
    @{{ project_root }}/just_scripts/cleanup-images.sh

# Build the PS4 image locally (PS4_SKIP_MESA=1 skips the patched Mesa swap)
build-ps4:
    podman build -f {{ project_root }}/Containerfile.ps4 \
        --build-arg PS4_SKIP_MESA="${PS4_SKIP_MESA:-}" \
        -t localhost/bazzite-ps4:stable {{ project_root }}

# Install the PS4 image onto a PS4 Linux root partition (erases it)
install-ps4 partition image="ghcr.io/mackery6969/bazzite-ps4:stable":
    @{{ project_root }}/just_scripts/install-ps4.sh {{ partition }} {{ image }}

# Build bazzite-ps4.ext4.xz for internal PS4 installs (needs sudo)
build-ps4-image output="bazzite-ps4.ext4.xz" image="ghcr.io/mackery6969/bazzite-ps4:stable":
    @{{ project_root }}/just_scripts/build-ps4-image.sh {{ output }} {{ image }}

# Build the internal-install initramfs (initramfs-ps4 + install-bazzite.sh)
build-ps4-initramfs output="initramfs.cpio.gz" base="":
    @{{ project_root }}/just_scripts/build-ps4-initramfs.sh {{ output }} {{ base }}
