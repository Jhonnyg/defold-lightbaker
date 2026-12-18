#!/usr/bin/env bash
# Round-trip both examples through the UV tool, Bob's mesh importer and the
# collection baker. Keep all generated files out of the source project.
set -euo pipefail
# Keep Defold resource paths intact when Git Bash invokes Windows Java.
export MSYS2_ARG_CONV_EXCL="/builtins/;/examples/"

root="$(cd "$(dirname "$0")/.." && pwd)"
tool="${1:?Pass the path to the lightmap-bake executable}"
bob="${BOB:-${DYNAMO_HOME:?Set DYNAMO_HOME or BOB}/share/java/bob.jar}"
project="$(mktemp -d "${TMPDIR:-/tmp}/lightbaker-uv.XXXXXXXX")"
trap 'rm -rf "$project"' EXIT
mkdir "$project/lightbaker"
cp -R "$root/examples" "$project/"
cp -R "$root/lightbaker/"{plugins,assets,ext.manifest} "$project/lightbaker/"
mkdir -p "$project/lightbaker/editor/resources"
cp "$root/lightbaker/editor/resources/install.lightbakerhost" "$project/lightbaker/editor/resources/"
printf '[project]\ntitle = UV round trip\n' > "$project/game.project"

# Only an explicit first input can authorize setup. Even then, an existing
# native tool must be reused without a download.
setup=lightbaker/editor/resources/install.lightbakerhost
if java -jar "$bob" --root "$project" --build-input /builtins/graphics/default.texture_profiles \
        --build-input "$setup" build > "$project/implicit.log" 2>&1; then
    echo "Unexpected implicit host installation" >&2
    exit 1
fi
grep -q 'Request host installation from a Lightbaker editor command' "$project/implicit.log"
java -jar "$bob" --root "$project" --build-input "$setup" build > "$project/explicit.log" 2>&1
grep -q 'Keeping the existing Lightbaker host' "$project/explicit.log"

classpath="$("$root/utils/compile_authoring_verifier.sh" "$project" "$project/classes")"

bake_example() {
    local name="$1"
    LIGHTBAKER_CACHE_DISABLE=1 java -jar "$bob" --root "$project" \
        --build-input /builtins/graphics/default.texture_profiles \
        --build-input "/examples/$name/$name.model" \
        --build-input "/examples/$name/$name.lightmap" \
        --build-input "/examples/$name/$name.probevolume" build
}

# The generated GLB must import with all material slots and usable lightmap UVs.
check_example() {
    local name="$1" resolution="$2" triangles="$3"
    local base="$project/examples/$name/$name"
    local output="$project/build/default/examples/$name/$name"
    # Also exercise a source that has no lightmap coordinates at all.
    if [[ "$name" == cornell ]]; then
        sed -e '/"TEXCOORD_1":/d' -e '/"TEXCOORD_0":/s/,[[:space:]]*$//' "$root/examples/$name/$name.gltf" > "$base.gltf"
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
    bake_example "$name"
    # The model must build from a clean checkout before any preview is published.
    test -s "$output.modelc"
    test -s "$project/build/default/lightbaker/assets/lightmap_neutral.texturec"
    test ! -e "${output}_lightmap_preview.texturec"
    test -s "$output.lightmapc"
    test -s "${output}_lightmap.texturec"
    test -s "${output}_lightmap_preview.png"
    grep -F '"overlap_texels":0' "${output}_lightmap_diagnostics.json"
    # Save both v1 resources through the editor codec, then rebuild from
    # scratch. Compare the HDR texture and each brick as well as the metadata.
    local ext
    for ext in lightmap probevolume; do
        java -cp "$classpath" com.defold.extension.pipeline.AuthoringVerifier \
            --convert "$base.$ext" > "$project/migrated"
        mv "$project/migrated" "$base.$ext"
    done
    mv "$project/build/default" "$project/v1-$name"
    bake_example "$name"
    local old="$project/v1-$name/examples/$name/$name"
    cmp "$old.lightmapc" "$output.lightmapc"
    cmp "${old}_lightmap.texturec" "${output}_lightmap.texturec"
    cmp "$old.probevolumec" "$output.probevolumec"
    if [[ "$name" == gallery ]]; then
        test -s "${output}_probe_sun.texturec"
        cmp "${old}_probe_sun.texturec" "${output}_probe_sun.texturec"
        # Switching off direct sunlight must leave the indirect probes identical.
        sed '/^sun_shadow_resolution:/d' "$base.probevolume" > "$project/no-sun"
        mv "$project/no-sun" "$base.probevolume"
        bake_example "$name"
        grep -F '"sun_shadow_resolution": 0' "${output}_probe_diagnostics.json"
    else
        test ! -e "${output}_probe_sun.texturec"
    fi
    local brick
    for brick in "${old}_probe_brick_"*.probebrickc; do
        cmp "$brick" "$(dirname "$output")/$(basename "$brick")"
    done
}

check_example cornell 128 3990
check_example gallery 512 3332

# Exercise an embedded buffer in text glTF and GLB as input to the UV command.
"$tool" --generate-uv "$project/examples/cornell/cornell.glb" "$project/roundtrip.gltf" --resolution 128
"$tool" --validate-uv "$project/roundtrip.gltf" --resolution 128 | grep -F '"status":"ok"'
echo "Gallery and Cornell UV round trips passed"
