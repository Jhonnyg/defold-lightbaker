#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." >/dev/null 2>&1 && pwd)"

detect_platform() {
    case "$(uname -s):$(uname -m)" in
        Darwin:arm64) echo "arm64-macos" ;;
        Darwin:x86_64) echo "x86_64-macos" ;;
        Linux:x86_64) echo "x86_64-linux" ;;
        Linux:aarch64|Linux:arm64) echo "arm64-linux" ;;
        MINGW*:x86_64|MSYS*:x86_64|CYGWIN*:x86_64) echo "x86_64-win32" ;;
        *)
            echo "Unsupported host: $(uname -s) $(uname -m)" >&2
            return 1
            ;;
    esac
}

PLATFORM="${1:-$(detect_platform)}"
if [[ "${SKIP_BUILD:-0}" != "1" ]]; then
    "${SCRIPT_DIR}/build_host_tool.sh" "${PLATFORM}"
fi

TOOL="${REPO_ROOT}/lightbaker/plugins/bin/${PLATFORM}/lightmap-bake"
if [[ "${PLATFORM}" == "x86_64-win32" ]]; then
    TOOL="${TOOL}.exe"
fi
[[ -x "${TOOL}" ]] || {
    echo "Host tool is missing or not executable: ${TOOL}" >&2
    exit 1
}

TEST_DIR="$(mktemp -d "${TMPDIR:-/tmp}/defold-lightbaker-first-cut.XXXXXX")"
trap 'rm -rf "${TEST_DIR}"' EXIT

FIXTURE="${REPO_ROOT}/fixtures/minimal/minimal.gltf"
GENERATED="${TEST_DIR}/minimal-lightmapped.glb"

SELF_TEST_OUTPUT="$("${TOOL}" --self-test)"
echo "${SELF_TEST_OUTPUT}"
if [[ "${PLATFORM}" == "arm64-linux" ]]; then
    echo "${SELF_TEST_OUTPUT}" | grep -F '"denoiser":"bilateral"' >/dev/null
else
    echo "${SELF_TEST_OUTPUT}" | grep -F '"denoiser":"oidn-rtlightmap"' >/dev/null
fi
"${TOOL}" --inspect-glb "${FIXTURE}" | grep -F '"triangles":22' >/dev/null
"${TOOL}" --generate-uv "${FIXTURE}" "${GENERATED}" --resolution 128 --padding 4
"${TOOL}" --validate-uv "${GENERATED}" --resolution 128 | grep -F '"status":"ok"' >/dev/null

bake_fixture() {
    local stem="$1"
    local denoise_iterations="${2:-1}"
    "${TOOL}" --bake "${GENERATED}" \
        --output "${TEST_DIR}/${stem}.hdr" \
        --preview "${TEST_DIR}/${stem}.png" \
        --width 128 --height 128 --samples 4 --bounces 2 --padding 4 \
        --seed 1337 --denoise-iterations "${denoise_iterations}" --firefly-clamp 8 \
        --ambient 1,1,1,0.03 \
        --directional 0.4,-1,-0.2,1,0.95,0.9,1.0 \
        --point 0,2.5,-1.25,1,0.92,0.8,3,8 \
        --spot 0,2.8,-1.5,0,-1,0,0.7,0.8,1,2,8,25,50
}

bake_fixture first
bake_fixture second
DISABLED_DIAGNOSTICS="$(bake_fixture disabled 0)"
echo "${DISABLED_DIAGNOSTICS}"
echo "${DISABLED_DIAGNOSTICS}" | grep -F '"denoiser":"disabled"' >/dev/null
cmp "${TEST_DIR}/first.hdr" "${TEST_DIR}/second.hdr"
cmp "${TEST_DIR}/first.png" "${TEST_DIR}/second.png"

echo "First Cut smoke test passed (${PLATFORM})"
