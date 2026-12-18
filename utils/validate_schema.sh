#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." >/dev/null 2>&1 && pwd)"
BAKE_SCHEMA="${REPO_ROOT}/lightbaker/commonsrc/lightbaker_ddf.proto"
LIGHTMAP_SCHEMA="${REPO_ROOT}/lightbaker/commonsrc/lightmap_ddf.proto"
PROBEVOLUME_SCHEMA="${REPO_ROOT}/lightbaker/commonsrc/probevolume_ddf.proto"
EXTENSION_MANIFEST="${REPO_ROOT}/lightbaker/ext.manifest"
BAKE_FIXTURE="${REPO_ROOT}/utils/testdata/schema/cornell_bake_scene.textproto"
PROBE_FIXTURE="${REPO_ROOT}/utils/testdata/schema/cornell_probe_request.textproto"
OBSTRUCTED_PROBE_FIXTURE="${REPO_ROOT}/utils/testdata/schema/obstructed_probe_request.textproto"
PROBEVOLUME_FIXTURE="${REPO_ROOT}/examples/cornell/cornell.probevolume"
LIGHTMAP_FIXTURE="${REPO_ROOT}/examples/cornell/cornell.lightmap"
OIDN_LIGHTMAP_FIXTURE="${REPO_ROOT}/utils/testdata/denoising/cornell_oidn.lightmap"
NO_DENOISE_LIGHTMAP_FIXTURE="${REPO_ROOT}/utils/testdata/denoising/cornell_no_denoise.lightmap"
DENSITY_LIGHTMAP_FIXTURE="${REPO_ROOT}/utils/testdata/traversal/traversal.lightmap"
MULTI_ATLAS_LIGHTMAP_FIXTURE="${REPO_ROOT}/utils/testdata/traversal/multi_atlas.lightmap"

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

# Native resource and component registration functions are referenced only by
# name. Extender needs every symbol in ext.manifest or the final linker can
# dead-strip the declarations even though their source files were compiled.
for registration_symbol in \
    ResourceTypeLightmapExt \
    ComponentTypeLightmapExt \
    ResourceTypeProbeBrickExt \
    ResourceTypeProbeVolumeExt \
    ComponentTypeProbeVolumeExt; do
    if ! grep -q "\"${registration_symbol}\"" "${EXTENSION_MANIFEST}"; then
        echo "Missing native registration symbol in ext.manifest: ${registration_symbol}" >&2
        exit 1
    fi
done

PROTO_ARGS=(
    "--proto_path=${REPO_ROOT}"
    "--proto_path=${PROTO_ROOT}"
    "--proto_path=${SDK_ROOT}/ext/include"
)

BAKE_SCHEMA_REL="lightbaker/commonsrc/lightbaker_ddf.proto"
LIGHTMAP_SCHEMA_REL="lightbaker/commonsrc/lightmap_ddf.proto"
PROBEVOLUME_SCHEMA_REL="lightbaker/commonsrc/probevolume_ddf.proto"

"${PROTOC_BIN}" "${PROTO_ARGS[@]}" \
    --descriptor_set_out="${VALIDATION_DIR}/lightbaker.desc" \
    --include_imports \
    "${BAKE_SCHEMA_REL}" \
    "${LIGHTMAP_SCHEMA_REL}" \
    "${PROBEVOLUME_SCHEMA_REL}"

"${PROTOC_BIN}" "${PROTO_ARGS[@]}" \
    --cpp_out="${VALIDATION_DIR}/cpp" \
    "${BAKE_SCHEMA_REL}" \
    "${LIGHTMAP_SCHEMA_REL}" \
    "${PROBEVOLUME_SCHEMA_REL}" \
    "gamesys/data_ddf.proto" \
    "ddf/ddf_struct.proto" \
    "ddf/ddf_extensions.proto"

# Bob already supplies Java classes for the imported Defold messages. Generate
# only the extension-owned class to catch package/import compatibility without
# creating duplicate Defold classes for the future plugin JAR.
"${PROTOC_BIN}" "${PROTO_ARGS[@]}" \
    --java_out="${VALIDATION_DIR}/java" \
    "${BAKE_SCHEMA_REL}" \
    "${LIGHTMAP_SCHEMA_REL}" \
    "${PROBEVOLUME_SCHEMA_REL}"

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
for ddf_schema in "${BAKE_SCHEMA_REL}" "${LIGHTMAP_SCHEMA_REL}" "${PROBEVOLUME_SCHEMA_REL}"; do
    # Defold invokes its DDF plugin once per source schema. The generator emits
    # only the first file when protoc receives multiple input files at once.
    PYTHONPATH="${DDFC_PYTHONPATH}${PYTHONPATH:+:${PYTHONPATH}}" \
        "${PROTOC_BIN}" "${PROTO_ARGS[@]}" \
        --plugin="protoc-gen-ddf=${DDFC_CXX}" \
        --ddf_out="${VALIDATION_DIR}/ddf" \
        "${ddf_schema}"
done

# Mirror Extender's extension-root layout for the forwarding header used by
# generated cross-schema DDF includes.
mkdir -p "${VALIDATION_DIR}/ddf/lightbaker/commonsrc"
cp "${REPO_ROOT}/lightbaker/commonsrc/lightbaker_ddf.h" \
    "${VALIDATION_DIR}/ddf/lightbaker/commonsrc/lightbaker_ddf.h"

if [[ "${HOST_PLATFORM}" != "x86_64-win32" ]]; then
    CXX_BIN="${CXX:-c++}"
    for generated_source in lightbaker_ddf lightmap_ddf probevolume_ddf; do
        "${CXX_BIN}" -std=c++11 -DDDF_EXPOSE_DESCRIPTORS \
            -I"${VALIDATION_DIR}/ddf" \
            -I"${SDK_ROOT}/include" \
            -I"${SDK_ROOT}/sdk/include" \
            -c "${VALIDATION_DIR}/ddf/${generated_source}.cpp" \
            -o "${VALIDATION_DIR}/ddf/${generated_source}.o"
    done

    # Compile the runtime sources against the same generated DDF headers. This
    # catches SDK API and generated-layout drift without requiring Extender.
    for extension_source in \
        "${REPO_ROOT}/lightbaker/src/runtime_ddf_compat.cpp" \
        "${REPO_ROOT}/lightbaker/src/res_lightmap.cpp" \
        "${REPO_ROOT}/lightbaker/src/res_probevolume.cpp" \
        "${REPO_ROOT}/lightbaker/src/extension.cpp"; do
        "${CXX_BIN}" -std=c++11 -fsyntax-only \
            -I"${VALIDATION_DIR}/ddf" \
            -I"${SDK_ROOT}/include" \
            -isystem "${SDK_ROOT}/sdk/include" \
            -I"${REPO_ROOT}/lightbaker/src" \
            "${extension_source}"
    done

    # Test the compatibility adapter against the same dmArray implementation used at runtime.
    sdk_lib="${SDK_ROOT}/lib/${HOST_PLATFORM}"
    if [[ -f "${sdk_lib}/libdlib_noasan.a" ]]; then
        "${CXX_BIN}" -std=c++11 -isystem "${SDK_ROOT}/sdk/include" \
            -I"${REPO_ROOT}/lightbaker/src" \
            "${REPO_ROOT}/tools/lightmap-bake/test/test_runtime_ddf.cpp" \
            "${REPO_ROOT}/lightbaker/src/runtime_ddf_compat.cpp" \
            "${sdk_lib}/libdlib_noasan.a" \
            -o "${VALIDATION_DIR}/test-runtime-ddf"
        "${VALIDATION_DIR}/test-runtime-ddf"
        echo "Verified current, legacy and corrupt runtime DDF inputs"
    fi
fi

round_trip() {
    local message_type="$1"
    local schema="$2"
    local fixture="$3"
    local output_stem="$4"

    "${PROTOC_BIN}" "${PROTO_ARGS[@]}" \
        --encode="${message_type}" \
        "${schema}" \
        < "${fixture}" \
        > "${VALIDATION_DIR}/${output_stem}-first.pb"

    "${PROTOC_BIN}" "${PROTO_ARGS[@]}" \
        --decode="${message_type}" \
        "${schema}" \
        < "${VALIDATION_DIR}/${output_stem}-first.pb" \
        > "${VALIDATION_DIR}/${output_stem}-decoded.textproto"

    "${PROTOC_BIN}" "${PROTO_ARGS[@]}" \
        --encode="${message_type}" \
        "${schema}" \
        < "${VALIDATION_DIR}/${output_stem}-decoded.textproto" \
        > "${VALIDATION_DIR}/${output_stem}-second.pb"

    cmp "${VALIDATION_DIR}/${output_stem}-first.pb" \
        "${VALIDATION_DIR}/${output_stem}-second.pb"
}

round_trip dmLightbakerDDF.BakeScene \
    "${BAKE_SCHEMA}" "${BAKE_FIXTURE}" bake-scene
round_trip dmLightbakerDDF.SurfaceGIDesc \
    "${BAKE_SCHEMA}" "${REPO_ROOT}/utils/testdata/schema/cornell.surfacegi.textproto" cornell-surfacegi
round_trip dmLightbakerDDF.ProbeBakeRequest \
    "${BAKE_SCHEMA}" "${PROBE_FIXTURE}" probe-request
round_trip dmLightbakerDDF.ProbeBakeRequest \
    "${BAKE_SCHEMA}" "${OBSTRUCTED_PROBE_FIXTURE}" obstructed-probe-request
round_trip dmLightbakerDDF.ProbeVolumeDesc \
    "${PROBEVOLUME_SCHEMA}" "${PROBEVOLUME_FIXTURE}" cornell-probevolume
round_trip dmLightbakerDDF.LightmapDesc \
    "${LIGHTMAP_SCHEMA}" "${LIGHTMAP_FIXTURE}" cornell-lightmap
round_trip dmLightbakerDDF.LightmapDesc \
    "${LIGHTMAP_SCHEMA}" "${OIDN_LIGHTMAP_FIXTURE}" cornell-oidn-lightmap
round_trip dmLightbakerDDF.LightmapDesc \
    "${LIGHTMAP_SCHEMA}" "${NO_DENOISE_LIGHTMAP_FIXTURE}" cornell-no-denoise-lightmap
round_trip dmLightbakerDDF.LightmapDesc \
    "${LIGHTMAP_SCHEMA}" "${DENSITY_LIGHTMAP_FIXTURE}" density-lightmap
round_trip dmLightbakerDDF.LightmapDesc \
    "${LIGHTMAP_SCHEMA}" "${MULTI_ATLAS_LIGHTMAP_FIXTURE}" multi-atlas-lightmap

echo "Validated protobuf/DDF bindings, native runtime sources, generated Java bindings, and bake/lightmap/probe-volume fixtures"
