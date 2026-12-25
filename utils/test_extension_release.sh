#!/usr/bin/env bash
# Resolve the final game dependency in a clean project so the checkout's
# plugin, host binaries and cached bakes cannot hide a packaging error.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
bob="${BOB:-${DYNAMO_HOME:?Set DYNAMO_HOME or BOB}/share/java/bob.jar}"
archive="${1:?Pass the assembled Lightbaker ZIP}"
name="$(basename "$archive")"
scratch="$(mktemp -d "${TMPDIR:-/tmp}/lightbaker-release.XXXXXXXX")"
project="$scratch/gallery-consumer"
cleanup() {
    if [[ -n "${server:-}" ]]; then
        kill "$server" 2>/dev/null || true
        wait "$server" 2>/dev/null || true
    fi
    rm -rf "$scratch"
}
trap cleanup EXIT

mkdir "$project" "$scratch/download"
cp "$archive" "$scratch/download/$name"
mkfifo "$scratch/ready"
jwebserver -b 127.0.0.1 -p 0 -d "$scratch/download" > "$scratch/ready" &
server=$!
# Read the listening address printed by the JDK after it binds a free port.
exec 3< "$scratch/ready"
url=""
while IFS= read -r -t 20 line <&3; do
    if [[ "$line" =~ http://127[.]0[.]0[.]1:[0-9]+/ ]]; then
        url="${BASH_REMATCH[0]}"
        break
    fi
done
if [[ -z "$url" ]]; then
    echo "The local dependency server did not start" >&2
    exit 1
fi
printf '[project]\ntitle = Lightbaker consumer\ndependencies#0 = %s%s\n' "$url" "$name" > "$project/game.project"
java -jar "$bob" --build-server http://127.0.0.1:1 --root "$project" resolve
resolved=("$project"/.internal/lib/*.zip)
cmp "$archive" "${resolved[0]}"

# Loading native extension sources during a Bob build requests a custom engine.
# Stage only the resolved build plugin and assets, and keep Bob on loopback.
game="$scratch/cornell-consumer"
mkdir -p "$game/examples"
cp -R "$root/examples/cornell" "$game/examples/"
printf '[project]\ntitle = Lightbaker consumer\n' > "$game/game.project"
unzip -q "${resolved[0]}" 'lightbaker/plugins/*' 'lightbaker/assets/*' 'lightbaker/ext.manifest' -d "$game"
LIGHTBAKER_CACHE_DISABLE=1 java -jar "$bob" --build-server http://127.0.0.1:1 --root "$game" \
    --build-input /builtins/graphics/default.texture_profiles \
    --build-input /examples/cornell/cornell.lightmap \
    --build-input /examples/cornell/cornell.probevolume build
out="$game/build/default/examples/cornell/cornell"
test -s "$out.lightmapc"
test -s "${out}_lightmap.texturec"
test -s "$out.probevolumec"
grep -Fq '"overlap_texels":0' "${out}_lightmap_diagnostics.json"
echo "The assembled extension baked Cornell lightmaps and probes"

# Run the editor's bake and freshness check in the original consumer.
# Bob must have installed both the JAR and the native tool from the ZIP.
mkdir -p "$project/examples"
cp -R "$root/examples/gallery" "$project/examples/"
gallery="$project/examples/gallery"
cp "$root/utils/testdata/gallery.surfacegi" "$gallery/gallery.surfacegi"
plugin="$project/build/plugins/lightbaker/plugins/share/pluginLightbakerExt.jar"
test -s "$plugin"
gallery_gi() {
    java -cp "$bob:$plugin" com.defold.extension.pipeline.SurfaceGIBake \
        "$1" "$project" /examples/gallery/gallery.surfacegi
}
gallery_gi --bake | tee "$scratch/gallery.log"
surface="$gallery/gallery.giz"
reflections="$gallery/gallery_gi/reflections.rpl"
test -s "$surface"
test -s "$reflections"
# This Gallery uses matte materials. Force the polished data in the first
# bake so we also exercise its two high-resolution levels on each probe.
test "$(grep -c '^Reflection probe [0-9].*2 polished levels, matched [1-9]' "$scratch/gallery.log")" -eq 4
gallery_gi --check

# A valid reflection file from a different surface bake must be rejected.
cp "$reflections" "$scratch/original.rpl"
sed -e 's/^spacing: .*/spacing: 0.32/' -e '/^material_aware_reflections:/d' \
    "$root/utils/testdata/gallery.surfacegi" > "$gallery/gallery.surfacegi"
gallery_gi --bake
gallery_gi --check
cp "$scratch/original.rpl" "$reflections"
if gallery_gi --check > "$scratch/mismatch.log" 2>&1; then
    echo "The checker accepted Gallery reflections from a different bake" >&2
    exit 1
fi
grep -Fq 'Reflection probes do not match the surface bake' "$scratch/mismatch.log"
echo "The assembled extension baked Gallery with four reflection probes and rejected a mismatched pair"
