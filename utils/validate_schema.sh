#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." >/dev/null 2>&1 && pwd)"
SCHEMA="${REPO_ROOT}/lightbaker/commonsrc/lightbaker_ddf.proto"
FIXTURE="${REPO_ROOT}/fixtures/schema/minimal_bake_scene.textproto"

SDK_ROOT="${1:-${DYNAMO_HOME:-}}"
if [[ -z "${SDK_ROOT}" ]]; then
    echo "Usage: DYNAMO_HOME=/path/to/dynamo_home $0" >&2
    echo "   or: $0 /path/to/dynamo_home" >&2
    exit 2
fi

PROTO_ROOT="${SDK_ROOT}/share/proto"
if [[ ! -f "${PROTO_ROOT}/gamesys/data_ddf.proto" ]]; then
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

VALIDATION_DIR="$(mktemp -d "${TMPDIR:-/tmp}/lightbaker-schema.XXXXXX")"
trap 'rm -rf "${VALIDATION_DIR}"' EXIT
mkdir -p "${VALIDATION_DIR}/cpp" "${VALIDATION_DIR}/java" "${VALIDATION_DIR}/ddf"

PROTO_ARGS=(
    "--proto_path=${REPO_ROOT}/lightbaker/commonsrc"
    "--proto_path=${PROTO_ROOT}"
    "--proto_path=${SDK_ROOT}/ext/include"
)

"${PROTOC_BIN}" "${PROTO_ARGS[@]}" \
    --descriptor_set_out="${VALIDATION_DIR}/lightbaker.desc" \
    --include_imports \
    "${SCHEMA}"

"${PROTOC_BIN}" "${PROTO_ARGS[@]}" \
    --cpp_out="${VALIDATION_DIR}/cpp" \
    "lightbaker_ddf.proto" \
    "gamesys/data_ddf.proto" \
    "ddf/ddf_struct.proto" \
    "ddf/ddf_extensions.proto"

# Bob already supplies Java classes for the imported Defold messages. Generate
# only the extension-owned class to catch package/import compatibility without
# creating duplicate Defold classes for the future plugin JAR.
"${PROTOC_BIN}" "${PROTO_ARGS[@]}" \
    --java_out="${VALIDATION_DIR}/java" \
    "lightbaker_ddf.proto"

# Standard protoc accepts forward references that Defold's C++ DDF generator
# cannot always compile. Generate the native extension representation too and,
# on Unix hosts, compile it against the SDK headers.
if [[ "${HOST_PLATFORM}" == "x86_64-win32" ]]; then
    DDFC_CXX="${SDK_ROOT}/bin/ddfc_cxx.bat"
else
    DDFC_CXX="${SDK_ROOT}/bin/ddfc_cxx"
fi
if [[ ! -f "${DDFC_CXX}" ]]; then
    echo "Defold DDF C++ generator not found at ${DDFC_CXX}" >&2
    exit 2
fi

DDFC_PYTHONPATH="${SDK_ROOT}/ext/lib/python:${SDK_ROOT}/lib/python:${SDK_ROOT}/bin"
PYTHONPATH="${DDFC_PYTHONPATH}${PYTHONPATH:+:${PYTHONPATH}}" \
    "${PROTOC_BIN}" "${PROTO_ARGS[@]}" \
    --plugin="protoc-gen-ddf=${DDFC_CXX}" \
    --ddf_out="${VALIDATION_DIR}/ddf" \
    "lightbaker_ddf.proto"

if [[ "${HOST_PLATFORM}" != "x86_64-win32" ]]; then
    CXX_BIN="${CXX:-c++}"
    "${CXX_BIN}" -std=c++11 -DDDF_EXPOSE_DESCRIPTORS \
        -I"${VALIDATION_DIR}/ddf" \
        -I"${SDK_ROOT}/include" \
        -I"${SDK_ROOT}/sdk/include" \
        -c "${VALIDATION_DIR}/ddf/lightbaker_ddf.cpp" \
        -o "${VALIDATION_DIR}/ddf/lightbaker_ddf.o"
fi

"${PROTOC_BIN}" "${PROTO_ARGS[@]}" \
    --encode=dmLightbakerDDF.BakeScene \
    "${SCHEMA}" \
    < "${FIXTURE}" \
    > "${VALIDATION_DIR}/first.pb"

"${PROTOC_BIN}" "${PROTO_ARGS[@]}" \
    --decode=dmLightbakerDDF.BakeScene \
    "${SCHEMA}" \
    < "${VALIDATION_DIR}/first.pb" \
    > "${VALIDATION_DIR}/decoded.textproto"

"${PROTOC_BIN}" "${PROTO_ARGS[@]}" \
    --encode=dmLightbakerDDF.BakeScene \
    "${SCHEMA}" \
    < "${VALIDATION_DIR}/decoded.textproto" \
    > "${VALIDATION_DIR}/second.pb"

cmp "${VALIDATION_DIR}/first.pb" "${VALIDATION_DIR}/second.pb"

echo "Validated protobuf and native DDF C++, generated Java bindings, and round-tripped fixture"
