#!/usr/bin/env bash
# Select software drivers and a private X11 display; not a sandbox.
set -euo pipefail
input_only=false
if [[ ${1:-} == --input-only ]]; then input_only=true; shift; fi
if (( $# == 0 )); then echo 'Usage: mesa-display.sh [--input-only] COMMAND [ARGS...]' >&2; exit 2; fi
if $input_only; then
    LVP_ICD=/dev/null
else
    : "${LVP_ICD:=/usr/share/vulkan/icd.d/lvp_icd.json}"
    [[ -r $LVP_ICD ]] || { echo 'Set LVP_ICD to the Mesa lavapipe manifest' >&2; exit 1; }
fi
private=$(mktemp -d)
server=
cleanup() {
    if [[ $server ]]; then
        kill "$server" 2>/dev/null || :
        wait "$server" 2>/dev/null || :
    fi
    rm -rf -- "$private"
}
trap cleanup EXIT
unset DISPLAY WAYLAND_DISPLAY
export SDL_VIDEO_DRIVER=x11 SDL_AUDIO_DRIVER=dummy QT_QPA_PLATFORM=xcb
export LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe __GLX_VENDOR_LIBRARY_NAME=mesa LP_NUM_THREADS=4
export __EGL_VENDOR_LIBRARY_FILENAMES=/usr/share/glvnd/egl_vendor.d/50_mesa.json
export XDG_CONFIG_HOME=$private/config XDG_DATA_HOME=$private/data
export VK_DRIVER_FILES=$LVP_ICD VK_ICD_FILENAMES=$LVP_ICD
coproc PRIVATE_X11 { exec "${XVFB_EXECUTABLE:-Xvfb}" -displayfd 1 -screen 0 1280x800x24 -nolisten tcp -noreset; }
server=$PRIVATE_X11_PID
read -r -t 8 display <&"${PRIVATE_X11[0]}"
export DISPLAY=:$display
if $input_only; then export BOARDERZONE_PRIVATE_X11_PID=$server; fi
"$@"
