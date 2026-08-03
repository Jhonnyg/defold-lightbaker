#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." >/dev/null 2>&1 && pwd)"

case "$(uname -s):$(uname -m)" in
    Darwin:arm64) DEFAULT_PLATFORM="arm64-macos" ;;
    Darwin:x86_64) DEFAULT_PLATFORM="x86_64-macos" ;;
    Linux:x86_64) DEFAULT_PLATFORM="x86_64-linux" ;;
    Linux:aarch64|Linux:arm64) DEFAULT_PLATFORM="arm64-linux" ;;
    MINGW*:x86_64|MSYS*:x86_64|CYGWIN*:x86_64) DEFAULT_PLATFORM="x86_64-win32" ;;
    *) DEFAULT_PLATFORM="" ;;
esac

PLATFORM="${1:-${DEFAULT_PLATFORM}}"
if [[ -z "${PLATFORM}" ]]; then
    echo "Usage: $0 <defold-host-platform> [output-directory]" >&2
    exit 2
fi

ARTIFACT_DIR="${REPO_ROOT}/lightbaker/plugins/bin/${PLATFORM}"
OUTPUT_DIR="${2:-${REPO_ROOT}/build/releases}"
EXECUTABLE="${ARTIFACT_DIR}/lightmap-bake"
if [[ "${PLATFORM}" == *-win32 ]]; then
    EXECUTABLE="${ARTIFACT_DIR}/lightmap-bake.exe"
fi

if [[ ! -x "${EXECUTABLE}" && ! ( "${PLATFORM}" == *-win32 && -f "${EXECUTABLE}" ) ]]; then
    echo "Missing host executable: ${EXECUTABLE}" >&2
    echo "Build it first with utils/build_host_tool.sh on the matching host." >&2
    exit 2
fi

LICENSES=(Embree-LICENSE.txt tinygltf-LICENSE.txt xatlas-LICENSE.txt)
if [[ "${PLATFORM}" != "arm64-linux" ]]; then
    LICENSES+=(OIDN-LICENSE.txt OIDN-third-party-programs.txt)
fi
for license in "${LICENSES[@]}"; do
    if [[ ! -s "${ARTIFACT_DIR}/licenses/${license}" ]]; then
        echo "Missing dependency license: ${ARTIFACT_DIR}/licenses/${license}" >&2
        exit 2
    fi
done

SELF_TEST_OUTPUT="$("${EXECUTABLE}" --self-test)"
if [[ "${PLATFORM}" != "arm64-linux" && "${SELF_TEST_OUTPUT}" != *'"denoiser":"oidn-rtlightmap"'* ]]; then
    echo "Packaged host did not initialize OIDN: ${SELF_TEST_OUTPUT}" >&2
    exit 2
fi
mkdir -p "${OUTPUT_DIR}"
ARCHIVE="${OUTPUT_DIR}/lightbaker-host-${PLATFORM}.zip"
rm -f "${ARCHIVE}"
(
    cd "${REPO_ROOT}"
    zip -X -q -r "${ARCHIVE}" "lightbaker/plugins/bin/${PLATFORM}"
)

echo "Packaged ${ARCHIVE}"
