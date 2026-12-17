#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." >/dev/null 2>&1 && pwd)"

detect_platform() {
    case "$(uname -s):$(uname -m)" in
        Darwin:arm64)
            echo "arm64-macos"
            ;;
        Darwin:x86_64)
            echo "x86_64-macos"
            ;;
        Linux:x86_64)
            echo "x86_64-linux"
            ;;
        Linux:aarch64|Linux:arm64)
            echo "arm64-linux"
            ;;
        MINGW*:x86_64|MSYS*:x86_64|CYGWIN*:x86_64)
            echo "x86_64-win32"
            ;;
        *)
            echo "Unsupported host: $(uname -s) $(uname -m)" >&2
            return 1
            ;;
    esac
}

PLATFORM="${1:-$(detect_platform)}"
CONFIG="${CONFIG:-Release}"
BUILD_DIR="${REPO_ROOT}/build/host-tool/${PLATFORM}"
OUTPUT_DIR="${REPO_ROOT}/lightbaker/plugins/bin/${PLATFORM}"
HOST_SYSTEM="$(uname -s)"

case "${PLATFORM}" in
    arm64-macos|x86_64-macos)
        [[ "${HOST_SYSTEM}" == "Darwin" ]] || {
            echo "${PLATFORM} must be built on macOS" >&2
            exit 1
        }
        ;;
    arm64-linux|x86_64-linux)
        [[ "${HOST_SYSTEM}" == "Linux" ]] || {
            echo "${PLATFORM} must be built on Linux" >&2
            exit 1
        }
        ;;
    x86_64-win32)
        case "${HOST_SYSTEM}" in
            MINGW*|MSYS*|CYGWIN*|Windows_NT)
                ;;
            *)
                echo "${PLATFORM} must be built on Windows" >&2
                exit 1
                ;;
        esac
        ;;
    *)
        echo "Unsupported target platform: ${PLATFORM}" >&2
        exit 1
        ;;
esac

CMAKE_ARGS=(
    -S "${REPO_ROOT}/tools/lightmap-bake"
    -B "${BUILD_DIR}"
    -DCMAKE_BUILD_TYPE="${CONFIG}"
)

SDK_ROOT="${DYNAMO_HOME:-}"
if [[ -z "${SDK_ROOT}" ]]; then
    echo "DYNAMO_HOME must point at a Defold SDK containing protoc and libprotobuf" >&2
    exit 2
fi
CMAKE_ARGS+=("-DDEFOLD_SDK_ROOT=${SDK_ROOT}")
if [[ -n "${LIGHTBAKER_EMBREE_ROOT:-}" ]]; then
    CMAKE_ARGS+=("-DLIGHTBAKER_EMBREE_ROOT=${LIGHTBAKER_EMBREE_ROOT}")
else
    CMAKE_ARGS+=(-ULIGHTBAKER_EMBREE_ROOT)
fi

case "${PLATFORM}" in
    arm64-macos)
        CMAKE_ARGS+=("-DCMAKE_OSX_ARCHITECTURES=arm64")
        ;;
    x86_64-macos)
        CMAKE_ARGS+=("-DCMAKE_OSX_ARCHITECTURES=x86_64")
        ;;
    x86_64-win32)
        # Defold's public Windows SDK links the static Visual C++ runtime.
        CMAKE_ARGS+=('-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded$<$<CONFIG:Debug>:Debug>')
        ;;
    x86_64-linux|arm64-linux)
        ;;
esac

cmake "${CMAKE_ARGS[@]}"
# An unqualified --parallel overrides CMAKE_BUILD_PARALLEL_LEVEL on CI.
parallel=(--parallel)
if [[ -n "${CMAKE_BUILD_PARALLEL_LEVEL:-}" ]]; then
    parallel+=("$CMAKE_BUILD_PARALLEL_LEVEL")
fi
cmake --build "${BUILD_DIR}" --config "${CONFIG}" "${parallel[@]}"
cmake -E remove_directory "${OUTPUT_DIR}"
cmake --install "${BUILD_DIR}" --config "${CONFIG}" --component lightbaker_tool --prefix "${OUTPUT_DIR}"

if [[ "${PLATFORM}" == "x86_64-win32" ]]; then
    TOOL_PATH="${OUTPUT_DIR}/lightmap-bake.exe"
else
    TOOL_PATH="${OUTPUT_DIR}/lightmap-bake"
fi

"${TOOL_PATH}" --self-test
echo "Installed ${TOOL_PATH}"
