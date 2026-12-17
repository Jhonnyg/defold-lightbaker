#!/usr/bin/env bash
# Assemble the subset of Defold's public release used by the Linux x86-64
# baker and Bob plugin. The destination is a new DYNAMO_HOME.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
sdk="${1:?Usage: provision_linux_sdk.sh NEW_SDK_DIRECTORY [DOWNLOAD_CACHE]}"
cache="${2:-$root/build/downloads}"
version=1.14.2
release="https://github.com/defold/defold/releases/download/$version"
source_url="https://raw.githubusercontent.com/defold/defold/$version"
cache="$cache/$version"
mkdir -p "$cache" "$(dirname "$sdk")"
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

unzip -q "$cache/defoldsdk.zip" -d "$stage" \
    'defoldsdk/sdk/include/*' 'defoldsdk/share/proto/*' \
    'defoldsdk/ext/include/google/protobuf/*.proto' \
    defoldsdk/ext/bin/x86_64-linux/protoc \
    defoldsdk/lib/x86_64-linux/{libdlib,libprofile_null,libdmbedtls}.a

out="$stage/defoldsdk"
mkdir -p "$out/ext/include/stb" "$out/share/java"
cp "$cache/bob.jar" "$out/share/java/"
cp "$cache/stb_image_write.h" "$out/ext/include/stb/"
chmod +x "$out/ext/bin/x86_64-linux/protoc"
for file in sdk/include/dmsdk/dlib/array.h share/proto/gamesys/data_ddf.proto \
            share/proto/ddf/ddf_extensions.proto ext/include/google/protobuf/descriptor.proto; do
    test -s "$out/$file" || { echo "Missing SDK file: $file" >&2; exit 1; }
done
mv "$out" "$sdk"
echo "Prepared Defold $version for x86_64-linux at $sdk"
