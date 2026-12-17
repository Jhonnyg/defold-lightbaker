#!/usr/bin/env bash

set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." >/dev/null 2>&1 && pwd)"
RELEASE_DIR="${1:-${REPO_ROOT}/build/releases}"
MANIFEST="${RELEASE_DIR}/lightbaker-host-manifest.json"
PLATFORMS=(arm64-macos x86_64-macos x86_64-linux arm64-linux x86_64-win32)
TOOL_VERSION="$(sed -n 's/^project(lightmap_bake VERSION \([^ ]*\).*/\1/p' \
    "${REPO_ROOT}/tools/lightmap-bake/CMakeLists.txt" | head -n 1)"

mkdir -p "${RELEASE_DIR}"
RELEASE_DIR="$(cd "${RELEASE_DIR}" >/dev/null 2>&1 && pwd)"
MANIFEST="${RELEASE_DIR}/lightbaker-host-manifest.json"
TEMP_MANIFEST="${MANIFEST}.tmp"
{
    printf '{"format_version":1,"tool_version":"%s","host_artifacts":[' "${TOOL_VERSION}"
    separator=""
    for platform in "${PLATFORMS[@]}"; do
        archive_name="lightbaker-host-${platform}.zip"
        archive="${RELEASE_DIR}/${archive_name}"
        sidecar="${RELEASE_DIR}/lightbaker-host-${platform}.json"
        if [[ ! -s "${archive}" || ! -s "${sidecar}" || ! -s "${archive}.sha256" ]]; then
            echo "Missing release files for ${platform}" >&2
            exit 2
        fi
        size="$(wc -c < "${archive}" | tr -d '[:space:]')"
        if ! grep -Fq "\"tool_version\":\"${TOOL_VERSION}\"" "${sidecar}" \
                || ! grep -Fq "\"size\":${size}," "${sidecar}" \
                || ! grep -Fq "\"platform\":\"${platform}\"" "${sidecar}" \
                || ! grep -Fq "\"archive\":\"${archive_name}\"" "${sidecar}"; then
            echo "Invalid metadata sidecar for ${platform}" >&2
            exit 2
        fi
        checksum="$("${SCRIPT_DIR}/sha256_file.sh" "${archive}")"
        expected="$(awk 'NR == 1 {print $1}' "${archive}.sha256")"
        if [[ "${checksum}" != "${expected}" ]]; then
            echo "Checksum mismatch for ${archive_name}" >&2
            exit 2
        fi
        if ! grep -Fq "\"sha256\":\"${checksum}\"" "${sidecar}"; then
            echo "Sidecar checksum mismatch for ${archive_name}" >&2
            exit 2
        fi
        denoiser="oidn-rtlightmap"
        if [[ "${platform}" == "arm64-linux" ]]; then denoiser="bilateral-fallback"; fi
        printf '%s{"platform":"%s","archive":"%s","sha256":"%s","size":%s,"denoiser":"%s"}' \
            "${separator}" "${platform}" "${archive_name}" "${checksum}" "${size}" "${denoiser}"
        separator=","
    done
    printf ']'
    extension="${RELEASE_DIR}/defold-lightbaker-${TOOL_VERSION}.zip"
    if [[ -s "${extension}" ]]; then
        extension_name="$(basename "${extension}")"
        extension_checksum="$("${SCRIPT_DIR}/sha256_file.sh" "${extension}")"
        extension_size="$(wc -c < "${extension}" | tr -d '[:space:]')"
        printf ',"extension":{"archive":"%s","sha256":"%s","size":%s}' \
            "${extension_name}" "${extension_checksum}" "${extension_size}"
    fi
    printf '}\n'
} > "${TEMP_MANIFEST}"
mv "${TEMP_MANIFEST}" "${MANIFEST}"
"${SCRIPT_DIR}/sha256_file.sh" "${MANIFEST}" | \
    awk -v name="$(basename "${MANIFEST}")" '{print $1 "  " name}' > "${MANIFEST}.sha256"
echo "Generated ${MANIFEST}"
