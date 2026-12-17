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
case "${PLATFORM}" in
    arm64-macos|x86_64-macos|x86_64-linux|arm64-linux|x86_64-win32) ;;
    *) echo "Unsupported Defold host platform: ${PLATFORM}" >&2; exit 2 ;;
esac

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

LICENSES=(Embree-LICENSE.txt cgltf-LICENSE.txt xatlas-LICENSE.txt)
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
if [[ "${SELF_TEST_OUTPUT}" != *'"status":"ok"'* ]]; then
    echo "Packaged host self-test failed: ${SELF_TEST_OUTPUT}" >&2
    exit 2
fi
if [[ "${PLATFORM}" != "arm64-linux" && "${SELF_TEST_OUTPUT}" != *'"denoiser":"oidn-rtlightmap"'* ]]; then
    echo "Packaged host did not initialize OIDN: ${SELF_TEST_OUTPUT}" >&2
    exit 2
fi
if [[ "${PLATFORM}" != *-win32 ]] && ! command -v zip >/dev/null 2>&1; then
    echo "Info-ZIP is required to create reproducible release archives" >&2
    exit 2
fi

TOOL_VERSION="$(sed -n 's/^project(lightmap_bake VERSION \([^ ]*\).*/\1/p' \
    "${REPO_ROOT}/tools/lightmap-bake/CMakeLists.txt" | head -n 1)"
mkdir -p "${OUTPUT_DIR}"
OUTPUT_DIR="$(cd "${OUTPUT_DIR}" >/dev/null 2>&1 && pwd)"
ARCHIVE_NAME="lightbaker-host-${PLATFORM}.zip"
ARCHIVE="${OUTPUT_DIR}/${ARCHIVE_NAME}"
SIDECAR="${OUTPUT_DIR}/lightbaker-host-${PLATFORM}.json"
STAGING="$(mktemp -d "${TMPDIR:-/tmp}/lightbaker-package.XXXXXX")"
cleanup() { rm -rf "${STAGING}"; }
trap cleanup EXIT

# Normalize paths, permissions, and timestamps for reproducible archives.
mkdir -p "${STAGING}/lightbaker/plugins/bin"
cp -R "${ARTIFACT_DIR}" "${STAGING}/lightbaker/plugins/bin/${PLATFORM}"
find "${STAGING}" -type d -exec chmod 0755 {} +
find "${STAGING}" -type f -exec chmod 0644 {} +
chmod 0755 "${STAGING}/lightbaker/plugins/bin/${PLATFORM}/$(basename "${EXECUTABLE}")"
find "${STAGING}" -exec touch -t 198001010000 {} +

rm -f "${ARCHIVE}"
(
    cd "${STAGING}"
    ARCHIVE_FILES=()
    while IFS= read -r file; do ARCHIVE_FILES+=("${file}"); done \
        < <(find lightbaker \( -type f -o -type l \) -print | LC_ALL=C sort)
    if [[ "${PLATFORM}" == *-win32 ]]; then
        # Windows packages contain regular files only. Use the same CMake
        # archiver as the SDK installer, without an extra ZIP installation.
        cmake -E tar cf "${ARCHIVE}" --format=zip -- "${ARCHIVE_FILES[@]}"
    else
        zip -X -q "${ARCHIVE}" "${ARCHIVE_FILES[@]}"
    fi
)

# Test the payload after a real archive round trip. Compatibility symlinks are
# intentionally dereferenced by Info-ZIP, which also works on Windows hosts.
VERIFY_DIR="${STAGING}/verify"
mkdir -p "${VERIFY_DIR}"
(cd "${VERIFY_DIR}" && cmake -E tar xf "${ARCHIVE}")
VERIFIED_EXECUTABLE="${VERIFY_DIR}/lightbaker/plugins/bin/${PLATFORM}/$(basename "${EXECUTABLE}")"
chmod 0755 "${VERIFIED_EXECUTABLE}"
VERIFIED_OUTPUT="$("${VERIFIED_EXECUTABLE}" --self-test)"
if [[ "${VERIFIED_OUTPUT}" != *'"status":"ok"'* ]]; then
    echo "Extracted host self-test failed: ${VERIFIED_OUTPUT}" >&2
    exit 2
fi
if [[ "${PLATFORM}" != "arm64-linux" && "${VERIFIED_OUTPUT}" != *'"denoiser":"oidn-rtlightmap"'* ]]; then
    echo "Extracted host did not initialize OIDN: ${VERIFIED_OUTPUT}" >&2
    exit 2
fi

CHECKSUM="$("${SCRIPT_DIR}/sha256_file.sh" "${ARCHIVE}")"
SIZE="$(wc -c < "${ARCHIVE}" | tr -d '[:space:]')"
printf '%s  %s\n' "${CHECKSUM}" "${ARCHIVE_NAME}" > "${ARCHIVE}.sha256"
DENOISER="oidn-rtlightmap"
if [[ "${PLATFORM}" == "arm64-linux" ]]; then DENOISER="bilateral-fallback"; fi
cat > "${SIDECAR}" <<EOF
{"format_version":1,"tool_version":"${TOOL_VERSION}","platform":"${PLATFORM}","archive":"${ARCHIVE_NAME}","sha256":"${CHECKSUM}","size":${SIZE},"denoiser":"${DENOISER}"}
EOF

echo "Packaged ${ARCHIVE}"
echo "SHA-256 ${CHECKSUM}"
