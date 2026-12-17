#!/usr/bin/env bash
# Round-trip both examples through the UV tool, Bob's mesh importer and the
# collection baker. Keep all generated files out of the source project.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
tool="${1:?Pass the path to the lightmap-bake executable}"
bob="${BOB:-${DYNAMO_HOME:?Set DYNAMO_HOME or BOB}/share/java/bob.jar}"
project="$(mktemp -d "${TMPDIR:-/tmp}/lightbaker-uv.XXXXXXXX")"
trap 'rm -rf "$project"' EXIT
mkdir "$project/lightbaker"
cp -R "$root/examples" "$project/"
cp -R "$root/lightbaker/"{plugins,assets,ext.manifest} "$project/lightbaker/"
printf '[project]\ntitle = UV round trip\n' > "$project/game.project"

# The generated GLB must import with all material slots and usable lightmap UVs.
check_example() {
    local name="$1" resolution="$2" triangles="$3"
    local base="$project/examples/$name/$name"
    local output="$project/build/default/examples/$name/$name"
    # Also exercise a source that has no lightmap coordinates at all.
    if [[ "$name" == cornell ]]; then
        sed -e '/"TEXCOORD_1":/d' -e '/"TEXCOORD_0":/s/,$//' "$root/examples/$name/$name.gltf" > "$base.gltf"
    fi
    "$tool" --generate-uv "$base.gltf" "$base.glb" --resolution "$resolution" --padding 4
    "$tool" --generate-uv "$base.gltf" "$project/repeat.glb" --resolution "$resolution" --padding 4
    cmp "$base.glb" "$project/repeat.glb"
    "$tool" --validate-uv "$base.glb" --resolution "$resolution" | grep -F '"status":"ok"'
    "$tool" --inspect-glb "$base.glb" | grep -F "\"triangles\":$triangles,"
    java -cp "$bob" "$root/utils/pipeline_plugin/UvRoundTripVerifier.java" "$base.gltf" "$base.glb"
    sed "s/$name\\.gltf/$name.glb/" "$root/examples/$name/$name.model" > "$base.model"
    sed 's/samples_per_texel: [0-9]*/samples_per_texel: 4/' "$root/examples/$name/$name.lightmap" > "$base.lightmap"
    printf '\natlas { width: %d height: %d }\n' "$resolution" "$resolution" >> "$base.lightmap"
    java -jar "$bob" --root "$project" \
        --build-input /builtins/graphics/default.texture_profiles \
        --build-input "/examples/$name/$name.lightmap" build
    test -s "$output.lightmapc"
    test -s "${output}_lightmap.texturec"
    test -s "${output}_lightmap_preview.png"
    grep -F '"overlap_texels":0' "${output}_lightmap_diagnostics.json"
}

check_example cornell 128 246
check_example gallery 512 3332

# Exercise an embedded buffer in text glTF and GLB as input to the UV command.
"$tool" --generate-uv "$project/examples/cornell/cornell.glb" "$project/roundtrip.gltf" --resolution 128
"$tool" --validate-uv "$project/roundtrip.gltf" --resolution 128 | grep -F '"status":"ok"'
echo "Gallery and Cornell UV round trips passed"
