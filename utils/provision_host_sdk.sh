#!/usr/bin/env bash
# Assemble the subset of Defold's public release used by the host
# baker and Bob plugin. The destination is a new DYNAMO_HOME.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
platform="${1:?Pass the host platform pair}"
sdk="${2:?Usage: provision_host_sdk.sh PLATFORM NEW_SDK_DIRECTORY [DOWNLOAD_CACHE]}"
cache="${3:-$root/build/downloads}"
version=1.14.2
release="https://github.com/defold/defold/releases/download/$version"
source_url="https://raw.githubusercontent.com/defold/defold/$version"
cache="$cache/$version"
mkdir -p "$cache" "$(dirname "$sdk")"
cache="$(cd "$cache" && pwd)"
if [[ -e "$sdk" || -L "$sdk" ]]; then
    echo "Choose a new SDK directory. Already exists: $sdk" >&2
    exit 2
fi
stage="$(mktemp -d "$sdk.stage.XXXXXXXX")"
trap 'rm -rf "$stage"' EXIT

# Check the cache on every run, including restores by GitHub Actions.
fetch() {
    local file="$cache/${1##*/}" expected="$2"
    if [[ -f "$file" && "$("$root/utils/sha256_file.sh" "$file")" == "$expected" ]]; then
        return
    fi
    echo "Downloading $1"
    curl -fsSL --retry 3 --connect-timeout 20 --max-time 600 "$1" -o "$stage/download"
    if [[ "$("$root/utils/sha256_file.sh" "$stage/download")" != "$expected" ]]; then
        echo "SHA-256 mismatch for $1" >&2
        exit 1
    fi
    mv "$stage/download" "$file"
}

fetch "$release/defoldsdk.zip" 5fd30eef8580ced65e4acf4b3c42da712d1501d784ed3349a0763cc33e668658
fetch "$release/bob.jar" 360254ced485cd1ed35c56143acefc3954ee3753745e110699643c9fc9cdf7c9
# The SDK archive doesn't ship the PNG writer header used by dlib.
fetch "$source_url/engine/dlib/src/stb/stb_image_write.h" d40699777579e1a146599257f003d6c5dde4ea61d0eab43503c094f97af682e9

out="$stage/defoldsdk"
bin="ext/bin/$platform"
lib="lib/$platform"
case "$platform" in
    x86_64-win32)
        # 1.14.2 omits Windows protoc. Use the same release as Bob's compiler.
        fetch https://github.com/protocolbuffers/protobuf/releases/download/v35.1/protoc-35.1-win64.zip \
            5d3ff218d7d91eea95f7569bcb5a98f3030f8996d44151279d9772edcff76082
        mkdir -p "$out/$bin"
        (cd "$stage" && cmake -E tar xf "$cache/protoc-35.1-win64.zip" -- bin/protoc.exe)
        mv "$stage/bin/protoc.exe" "$out/$bin/"
        files=("defoldsdk/$lib/"{dlib,profile_null,dmbedtls}.lib)
        ;;
    arm64-linux|x86_64-linux|arm64-macos|x86_64-macos)
        files=("defoldsdk/$bin/protoc" "defoldsdk/$lib/"{libdlib,libprofile_null,libdmbedtls}.a)
        ;;
    *) echo "Unsupported platform: $platform" >&2; exit 2 ;;
esac
(
    cd "$stage"
    cmake -E tar xf "$cache/defoldsdk.zip" -- \
        'defoldsdk/sdk/include/*' 'defoldsdk/share/proto/*' \
        'defoldsdk/ext/include/google/protobuf/*.proto' "${files[@]}"
)

mkdir -p "$out/ext/include/stb" "$out/share/java"
cp "$cache/bob.jar" "$out/share/java/"
cp "$cache/stb_image_write.h" "$out/ext/include/stb/"
chmod +x "$out/$bin"/protoc*
for file in sdk/include/dmsdk/dlib/array.h share/proto/gamesys/data_ddf.proto \
            share/proto/ddf/ddf_extensions.proto ext/include/google/protobuf/descriptor.proto; do
    test -s "$out/$file" || { echo "Missing SDK file: $file" >&2; exit 1; }
done
mv "$out" "$sdk"
echo "Prepared Defold $version for $platform at $sdk"
