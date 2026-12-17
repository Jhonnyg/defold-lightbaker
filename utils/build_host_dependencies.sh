#!/usr/bin/env bash
# The public SDK omits the native protobuf library. Build the compiler and
# runtime together at Ubuntu 24.04's version for hosts without that package.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
prefix="$root/build/host-deps"
work="$root/build/host-deps-src"
mkdir -p "$work"
cd "$work"
fetch_source() {
    curl -fsSL --retry 3 --connect-timeout 20 --max-time 300 "$1" -o source.tar.gz
    if [[ "$("$root/utils/sha256_file.sh" source.tar.gz)" != "$2" ]]; then
        echo "SHA-256 mismatch for $1" >&2
        exit 1
    fi
    tar -xzf source.tar.gz
}

args=(-DCMAKE_BUILD_TYPE=Release "-DCMAKE_INSTALL_PREFIX=$prefix" -DCMAKE_POLICY_VERSION_MINIMUM=3.5)
if [[ "$(uname -s)" == MINGW* ]]; then
    # Match the static runtime used by the Defold libraries.
    args+=(-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded)
    fetch_source https://github.com/madler/zlib/archive/refs/tags/v1.3.1.tar.gz \
        17e88863f3600672ab49182f217281b6fc4d3c762bde361935e436a95214d05c
    cmake -S zlib-1.3.1 -B zlib-build "${args[@]}" -DZLIB_BUILD_EXAMPLES=OFF -DCMAKE_POLICY_DEFAULT_CMP0091=NEW
    cmake --build zlib-build --config Release --target zlibstatic
    mkdir -p "$prefix/include" "$prefix/lib"
    cp zlib-1.3.1/zlib.h zlib-build/zconf.h "$prefix/include/"
    cp zlib-build/zlibstatic.lib "$prefix/lib/"
fi

fetch_source https://github.com/protocolbuffers/protobuf/archive/refs/tags/v21.12.tar.gz \
    22fdaf641b31655d4b2297f9981fa5203b2866f8332d3c6333f6b0107bb320de
cmake -S protobuf-21.12 -B proto-build "${args[@]}" \
    -Dprotobuf_BUILD_TESTS=OFF -Dprotobuf_WITH_ZLIB=OFF -Dprotobuf_BUILD_SHARED_LIBS=OFF
cmake --build proto-build --config Release --target install
