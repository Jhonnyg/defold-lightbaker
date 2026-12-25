#!/usr/bin/env bash

set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." >/dev/null 2>&1 && pwd)"
RELEASE_DIR="${1:-${REPO_ROOT}/build/releases}"
mkdir -p "${RELEASE_DIR}"
RELEASE_DIR="$(cd "${RELEASE_DIR}" >/dev/null 2>&1 && pwd)"
PLATFORMS=(arm64-macos x86_64-macos x86_64-linux arm64-linux x86_64-win32)
source "${SCRIPT_DIR}/release_versions.sh"
ARCHIVE_NAME="defold-lightbaker-${EXTENSION_VERSION}.zip"
ARCHIVE="${RELEASE_DIR}/${ARCHIVE_NAME}"
STAGING="$(mktemp -d "${TMPDIR:-/tmp}/lightbaker-extension.XXXXXX")"
cleanup() { rm -rf "${STAGING}"; }
trap cleanup EXIT
if ! command -v zip >/dev/null 2>&1 || ! command -v unzip >/dev/null 2>&1; then
    echo "Info-ZIP is required to create reproducible release archives" >&2
    exit 2
fi

# Defold discovers a library through game.project. Keep the sample game's
# bootstrap collection, renderer and local dependencies out of the library.
cat > "${STAGING}/game.project" <<PROJECT
[project]
title = Defold Lightbaker
version = ${EXTENSION_VERSION}

[library]
include_dirs = lightbaker
PROJECT
cp "${REPO_ROOT}/THIRD_PARTY_NOTICES.md" "${STAGING}/"

while IFS= read -r tracked; do
    case "${tracked}" in
        lightbaker/pluginsrc/*|lightbaker/plugins/bin/*/*) continue ;;
    esac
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
    zip -X -q "${ARCHIVE}" game.project THIRD_PARTY_NOTICES.md "${ARCHIVE_FILES[@]}"
)
unzip -p "${ARCHIVE}" game.project | grep -Fx 'include_dirs = lightbaker' >/dev/null
unzip -tq "${ARCHIVE}" lightbaker/ext.manifest lightbaker/plugins/share/pluginLightbakerExt.jar \
    lightbaker/assets/baked_lighting.glsl lightbaker/assets/probe_pbr.glsl \
    lightbaker/editor/src/surface_gi.clj lightbaker/editor/src/reflection_probes.clj \
    lightbaker/editor/resources/templates/template.surfacegi \
    lightbaker/editor/resources/install.lightbakerhost
checksum="$("${SCRIPT_DIR}/sha256_file.sh" "${ARCHIVE}")"
printf '%s  %s\n' "${checksum}" "${ARCHIVE_NAME}" > "${ARCHIVE}.sha256"
echo "Assembled ${ARCHIVE}"
