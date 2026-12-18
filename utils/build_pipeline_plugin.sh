#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." >/dev/null 2>&1 && pwd)"
PLUGIN_SRC="${REPO_ROOT}/lightbaker/pluginsrc"
BUILD_DIR="${REPO_ROOT}/build/pipeline-plugin"
PLUGIN_JAR="${BUILD_DIR}/pluginLightbakerExt.jar"
TARGET_JAR="${REPO_ROOT}/lightbaker/plugins/share/pluginLightbakerExt.jar"

SDK_ROOT="${1:-${DYNAMO_HOME:-}}"
if [[ -z "${SDK_ROOT}" ]]; then
    echo "Usage: DYNAMO_HOME=/path/to/dynamo_home $0" >&2
    echo "   or: $0 /path/to/dynamo_home" >&2
    exit 2
fi

BOB_JAR="${BOB:-${SDK_ROOT}/share/java/bob.jar}"
PROTO_ROOT="${SDK_ROOT}/share/proto"
if [[ ! -f "${BOB_JAR}" ]]; then
    echo "bob.jar not found at ${BOB_JAR}" >&2
    exit 2
fi
if [[ ! -f "${PROTO_ROOT}/ddf/ddf_extensions.proto" ]]; then
    echo "Defold protobuf definitions not found under ${PROTO_ROOT}" >&2
    exit 2
fi

case "$(uname -s):$(uname -m)" in
    Darwin:arm64) HOST_PLATFORM="arm64-macos" ;;
    Darwin:x86_64) HOST_PLATFORM="x86_64-macos" ;;
    Linux:x86_64) HOST_PLATFORM="x86_64-linux" ;;
    Linux:aarch64|Linux:arm64) HOST_PLATFORM="arm64-linux" ;;
    MINGW*:x86_64|MSYS*:x86_64|CYGWIN*:x86_64) HOST_PLATFORM="x86_64-win32" ;;
    *)
        echo "Unsupported host: $(uname -s) $(uname -m)" >&2
        exit 2
        ;;
esac

if [[ -n "${PROTOC:-}" ]]; then
    PROTOC_BIN="${PROTOC}"
elif [[ -x "${SDK_ROOT}/ext/bin/${HOST_PLATFORM}/protoc" ]]; then
    PROTOC_BIN="${SDK_ROOT}/ext/bin/${HOST_PLATFORM}/protoc"
elif [[ -x "${SDK_ROOT}/ext/bin/${HOST_PLATFORM}/protoc.exe" ]]; then
    PROTOC_BIN="${SDK_ROOT}/ext/bin/${HOST_PLATFORM}/protoc.exe"
else
    echo "protoc not found for ${HOST_PLATFORM} under ${SDK_ROOT}/ext/bin" >&2
    exit 2
fi

rm -rf "${BUILD_DIR}"
mkdir -p "${BUILD_DIR}/generated" "${BUILD_DIR}/classes"

"${PROTOC_BIN}" \
    "--proto_path=${REPO_ROOT}" \
    "--proto_path=${PROTO_ROOT}" \
    "--proto_path=${SDK_ROOT}/ext/include" \
    "--java_out=${BUILD_DIR}/generated" \
    lightbaker/commonsrc/lightmap_ddf.proto \
    lightbaker/commonsrc/lightbaker_ddf.proto \
    lightbaker/commonsrc/probevolume_ddf.proto

JAVA_SOURCES=()
while IFS= read -r java_source; do
    JAVA_SOURCES+=("${java_source}")
done < <(find "${PLUGIN_SRC}" "${BUILD_DIR}/generated" -name '*.java' -type f -print)
if [[ "${#JAVA_SOURCES[@]}" -eq 0 ]]; then
    echo "No pipeline plugin Java sources found" >&2
    exit 2
fi

javac \
    --release 11 \
    -encoding UTF-8 \
    -classpath "${BOB_JAR}" \
    -d "${BUILD_DIR}/classes" \
    "${JAVA_SOURCES[@]}"

# Pin the same native release and archive checksums used by the editor.
cp "${REPO_ROOT}/lightbaker/editor/resources/install.lightbakerhost" \
    "${BUILD_DIR}/classes/com/defold/extension/pipeline/"
jar --create --file "${PLUGIN_JAR}" -C "${BUILD_DIR}/classes" .
mkdir -p "$(dirname "${TARGET_JAR}")"
cp "${PLUGIN_JAR}" "${TARGET_JAR}"

# A running Editor keeps its extracted plugins under build/plugins. Refresh an
# existing staging directory as a convenience; fresh builds extract the source
# JAR automatically.
EDITOR_TARGET_DIR="${REPO_ROOT}/build/plugins/lightbaker/plugins/share"
if [[ -d "${REPO_ROOT}/build/plugins/lightbaker" ]]; then
    mkdir -p "${EDITOR_TARGET_DIR}"
    cp "${PLUGIN_JAR}" "${EDITOR_TARGET_DIR}/pluginLightbakerExt.jar"
fi

echo "Built ${TARGET_JAR}"
