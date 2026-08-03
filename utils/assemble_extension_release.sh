#!/usr/bin/env bash

set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." >/dev/null 2>&1 && pwd)"
RELEASE_DIR="${1:-${REPO_ROOT}/build/releases}"
mkdir -p "${RELEASE_DIR}"
RELEASE_DIR="$(cd "${RELEASE_DIR}" >/dev/null 2>&1 && pwd)"
PLATFORMS=(arm64-macos x86_64-macos x86_64-linux arm64-linux x86_64-win32)
TOOL_VERSION="$(sed -n 's/^project(lightmap_bake VERSION \([^ ]*\).*/\1/p' \
    "${REPO_ROOT}/tools/lightmap-bake/CMakeLists.txt" | head -n 1)"
ARCHIVE_NAME="defold-lightbaker-${TOOL_VERSION}.zip"
ARCHIVE="${RELEASE_DIR}/${ARCHIVE_NAME}"
STAGING="$(mktemp -d "${TMPDIR:-/tmp}/lightbaker-extension.XXXXXX")"
cleanup() { rm -rf "${STAGING}"; }
trap cleanup EXIT
if ! command -v zip >/dev/null 2>&1; then
    echo "Info-ZIP is required to create reproducible release archives" >&2
    exit 2
fi

while IFS= read -r tracked; do
    mkdir -p "${STAGING}/$(dirname "${tracked}")"
    cp "${REPO_ROOT}/${tracked}" "${STAGING}/${tracked}"
done < <(cd "${REPO_ROOT}" && git ls-files lightbaker | LC_ALL=C sort)

for platform in "${PLATFORMS[@]}"; do
    host_archive="${RELEASE_DIR}/lightbaker-host-${platform}.zip"
    if [[ ! -s "${host_archive}" ]]; then
        echo "Missing host archive: ${host_archive}" >&2
        exit 2
    fi
    (cd "${STAGING}" && cmake -E tar xf "${host_archive}")
done

find "${STAGING}" -type d -exec chmod 0755 {} +
find "${STAGING}" -type f -exec chmod 0644 {} +
for platform in "${PLATFORMS[@]}"; do
    executable="${STAGING}/lightbaker/plugins/bin/${platform}/lightmap-bake"
    if [[ "${platform}" == *-win32 ]]; then executable="${executable}.exe"; fi
    chmod 0755 "${executable}"
done
find "${STAGING}" -exec touch -t 198001010000 {} +

rm -f "${ARCHIVE}"
(
    cd "${STAGING}"
    ARCHIVE_FILES=()
    while IFS= read -r file; do ARCHIVE_FILES+=("${file}"); done \
        < <(find lightbaker \( -type f -o -type l \) -print | LC_ALL=C sort)
    zip -X -q "${ARCHIVE}" "${ARCHIVE_FILES[@]}"
)
checksum="$("${SCRIPT_DIR}/sha256_file.sh" "${ARCHIVE}")"
printf '%s  %s\n' "${checksum}" "${ARCHIVE_NAME}" > "${ARCHIVE}.sha256"
echo "Assembled ${ARCHIVE}"
