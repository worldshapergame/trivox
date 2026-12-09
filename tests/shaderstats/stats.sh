#!/bin/sh
# Shader statistics from Mesa's compilers for phone GPUs, without the GPU (Mesa's drm-shim fakes the device).
#   DRIVER=freedreno: Adreno (ir3). GPU=630 (Snapdragon 845), 650, 660, ...
#   DRIVER=panfrost:  Mali. GPU=7212 (G52, Bifrost), 9003 (G57, Valhall), a807 (G610)
# usage: MESA_BUILD=path/to/mesa/build DRIVER=... [GPU=...] tests/shaderstats/stats.sh a.vert a.frag [b.vert b.frag ...]
# Mesa build (meson): -Dgallium-drivers=freedreno or panfrost -Dtools=drm-shim -Dplatforms= -Degl=enabled
#   -Dglx=disabled -Dgles2=enabled (panfrost also needs LLVM, libclc and the SPIR-V LLVM translator)
# The harness: cc -O1 -o sc tests/shaderstats/sc.c -lEGL -lGLESv2 (in the directory of this script, or SC=path)
# Prints the driver's per-shader line: Adreno instructions per category, registers and waves; Mali instructions,
# estimated cycles per unit (arithmetic, texture, load/store), threads and register spills.
# STAGE=vertex: the vertex shaders' lines instead of the fragment shaders' (on Mali, with the position and the
# varying shader of each where the GPU splits them).
set -e
: "${MESA_BUILD:?path to a Mesa build with drm-shim}"
DRIVER=${DRIVER:-freedreno}
if [ "${STAGE:-fragment}" = vertex ]; then pan=MESA_SHADER_VERTEX ir3=vs ir3prog=VERT; else pan=MESA_SHADER_FRAGMENT ir3=fs ir3prog=FRAG; fi
SC=${SC:-$(dirname "$(realpath "$0")")/sc}
vendor=$(mktemp)
echo "{\"file_format_version\":\"1.0.0\",\"ICD\":{\"library_path\":\"$MESA_BUILD/src/egl/libEGL_mesa.so.0\"}}" > "$vendor"
export __EGL_VENDOR_LIBRARY_FILENAMES="$vendor" LIBGL_DRIVERS_PATH="$MESA_BUILD/src/gallium/targets/dri"
export LD_LIBRARY_PATH="$MESA_BUILD/src/gallium/targets/dri" MESA_SHADER_CACHE_DISABLE=true MESA_LOADER_DRIVER_OVERRIDE=$DRIVER
if [ "$DRIVER" = panfrost ]; then
  export LD_PRELOAD="$MESA_BUILD/src/panfrost/drm-shim/libpanfrost_noop_drm_shim.so" PAN_GPU_ID=${GPU:-7212} PAN_MESA_DEBUG=shaderdb
  "$SC" "$@" 2>&1 | grep "$pan\|FAIL" | sed 's/.*shader: //' | sort -u
else
  # ir3 prints its statistics with the shader dump (fs, vs); its instruction total is 16 bit: add up the categories
  export LD_PRELOAD="$MESA_BUILD/src/freedreno/drm-shim/libfreedreno_noop_drm_shim.so" FD_GPU_ID=${GPU:-630}
  export FD_MESA_DEBUG=shaderdb IR3_SHADER_DEBUG=nocache,$ir3
  "$SC" "$@" 2>&1 | grep "$ir3prog prog [0-9]*/1:\|FAIL" | grep -v TTN | sed "s/.*$ir3prog prog [0-9]*\/1: //"
fi
rm -f "$vendor"
