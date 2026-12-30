#!/usr/bin/bash
# Build the GPU half of the PS4 test app: ps4_test_app/build.sh <output file>
# Needs gcc, glslangValidator and the SDL2 and Vulkan development files.
set -euo pipefail

out="$(realpath -m "${1:?usage: build.sh <output file>}")"
cd "$(dirname "$0")"
work="$(mktemp -d)"
trap 'rm -rf "${work}"' EXIT

for shader in shaders/*.{vert,frag,comp}; do
    name="$(basename "${shader}")"
    glslangValidator -V --target-env vulkan1.2 --quiet \
        --vn "spv_${name//./_}" -o "${work}/${name}.h" "${shader}"
    echo "#include \"${name}.h\"" >> "${work}/shaders.h"
done
read -r -a flags < <(pkg-config --cflags --libs sdl2 vulkan)
gcc -std=gnu11 -O2 -Wall -Wextra -I"${work}" -o "${out}" gpu-test.c "${flags[@]}" -lm
