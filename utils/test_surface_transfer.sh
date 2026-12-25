#!/usr/bin/env bash
# Build the Bob plugin and host first. Only the test fixture is written to the temporary project.
set -euo pipefail
# Keep Defold resource paths intact when Git Bash invokes Windows Java.
export MSYS2_ARG_CONV_EXCL="/room.transferscene;/gi/"
root="$(cd "$(dirname "$0")/.." && pwd)"
tool="${1:?Pass the path to the lightmap-bake executable}"
bob="${BOB:-${DYNAMO_HOME:?Set DYNAMO_HOME or BOB}/share/java/bob.jar}"
project="$(mktemp -d "${TMPDIR:-/tmp}/lightbaker-transfer.XXXXXXXX")"
trap 'rm -rf "$project"' EXIT
mkdir -p "$project/lightbaker/plugins/share"
cp "$root/lightbaker/ext.manifest" "$project/lightbaker/"
cp "$root/lightbaker/plugins/share/pluginLightbakerExt.jar" "$project/lightbaker/plugins/share/"
# Check authoring compatibility even when the previous plugin is unavailable.
classpath="$("$root/utils/compile_authoring_verifier.sh" "$project" "$project/classes")"
java -cp "$classpath" com.defold.extension.pipeline.AuthoringVerifier "$root"

cp "$root/examples/cornell/cornell.gltf" "$project/room.gltf"
printf '[project]\ntitle = Transfer test\n' > "$project/game.project"
printf 'mesh: "/room.gltf"\n' > "$project/room.model"
cat > "$project/room.collection" <<'SCENE'
name: "transfer"
embedded_instances {
  id: "room"
  data: "components { id: \"model\" component: \"/room.model\" }"
}
SCENE
printf '/room.collection\n' > "$project/room.transferscene"
java -jar "$bob" --root "$project" --build-input /room.transferscene build
scene="$project/build/default/room.bakescene"
"$tool" --bake-transfer "$scene" --output "$project/a.giz" --spacing 0.3
"$tool" --bake-transfer "$scene" --output "$project/b.giz" --spacing 0.3
cmp "$project/a.giz" "$project/b.giz"
java "$root/utils/pipeline_plugin/TransferPackageVerifier.java" "$project/a.giz" --adaptive
# Repeated ray hits must share a slot even when a row exceeds its 128-link budget.
"$tool" --bake-transfer "$scene" --output "$project/dense.giz" --spacing 0.3 --rays 1024
java "$root/utils/pipeline_plugin/TransferPackageVerifier.java" "$project/dense.giz" --distinct
# A failed bake must retain the previous valid output.
if "$tool" --bake-transfer "$scene" --output "$project/a.giz" --spacing 0.000001; then exit 1; fi
if "$tool" --bake-transfer "$scene" --output "$project/a.giz" --rays 3; then exit 1; fi
cmp "$project/a.giz" "$project/b.giz"

# A one-sided material must never receive a reverse patch. Splitting
# dense receivers must be deterministic and keep the original budget.
LIGHTBAKER_TRANSFER_EXPERIMENT=sides "$tool" --bake-transfer "$scene" --output "$project/sides.giz" --spacing 0.3
cmp "$project/a.giz" "$project/sides.giz"
for mode in adaptive combined; do
    LIGHTBAKER_TRANSFER_EXPERIMENT=$mode "$tool" --bake-transfer "$scene" --output "$project/$mode.giz" --spacing 0.3
done
cmp "$project/adaptive.giz" "$project/combined.giz"
java "$root/utils/pipeline_plugin/TransferPackageVerifier.java" "$project/adaptive.giz" --refined "$project/a.giz"

# The second room sees the outside of the first room's walls.
cp "$project/room.collection" "$project/original.collection"
echo 'embedded_instances { id: "room2" data: "components { id: \"model\" component: \"/room.model\" }" position { x: 4 } }' >> "$project/room.collection"
sed 's/"pbrMetallicRoughness":/"doubleSided":true, "pbrMetallicRoughness":/' "$root/examples/cornell/cornell.gltf" > "$project/room.gltf"
java -jar "$bob" --root "$project" --build-input /room.transferscene build
"$tool" --bake-transfer "$scene" --output "$project/rooms.giz" --spacing 0.3
LIGHTBAKER_TRANSFER_EXPERIMENT=sides "$tool" --bake-transfer "$scene" --output "$project/reverse.giz" --spacing 0.3
java "$root/utils/pipeline_plugin/TransferPackageVerifier.java" "$project/reverse.giz" --reverse "$project/rooms.giz"
LIGHTBAKER_TRANSFER_EXPERIMENT=transport-both "$tool" --bake-transfer "$scene" --output "$project/transport.giz" --spacing 0.3
java "$root/utils/pipeline_plugin/TransferPackageVerifier.java" "$project/transport.giz" --transport "$project/rooms.giz"
mv "$project/original.collection" "$project/room.collection"

# A metal map on the red wall and a fully transparent mask on the green wall.
verifier="$root/utils/pipeline_plugin/TransferPackageVerifier.java"
java "$verifier" --fixture "$project"
sed -e 's/"metallicFactor": 0,/"metallicFactor": 0.5,/' \
    -e 's/"name": "GreenWall",/"name": "GreenWall", "alphaMode": "MASK",/' \
    "$root/examples/cornell/cornell.gltf" > "$project/room.gltf"
cat >> "$project/room.model" <<'MODEL'
materials {
  name: "RedWall"
  material: ""
  textures { sampler: "PbrMetallicRoughness_metallicRoughnessTexture" texture: "/metal.png" }
}
materials {
  name: "GreenWall"
  material: ""
  textures { sampler: "PbrMetallicRoughness_baseColorTexture" texture: "/hole.png" }
}
MODEL
java -jar "$bob" --root "$project" --build-input /room.transferscene build
"$tool" --bake-transfer "$scene" --output "$project/materials.giz" --spacing 0.3 | tee "$project/result"
grep -Eq '[1-9][0-9]* without opaque samples' "$project/result"
java "$verifier" "$project/materials.giz" --materials

# Isolate each field with primary colors. Any mixing in storage or lookup
# will produce energy in a channel the verifier expects to be zero.
cat > "$project/rig.json" <<'RIG'
{
  "contact_range": 1,
  "sky": [0.2,0,0],
  "lights": [
    {"group":1,"type":"point","color":[0,1,0],"position":[0,2,-2],"range":7,"intensity":6},
    {"group":2,"type":"spot","color":[0,0,1],"position":[0,3,-2],"direction":[0,-1,0],
     "angle":0.8,"penumbra":0.2,"range":6,"intensity":8}
  ]
}
RIG
bake_rig() {
    "$tool" --bake-transfer "$scene" --output "$project/groups.giz" --spacing 0.3 --lighting "$1"
}
printf '{}\n' > "$project/contact.json"
bake_rig "$project/contact.json"
java "$verifier" "$project/groups.giz" --contact
bake_rig "$project/rig.json"
java "$verifier" "$project/groups.giz" --groups
sed '1a\
  "detail":{"min":[-1,0,-3],"max":[1,2,-1],"spacing":0.15},\
  "fixed_rays":64,"exposed_receivers":true,"distant_bounce":true,\
  "shadow_exclude":["RedWall"],"falloff":"hard",
' "$project/rig.json" > "$project/fixed.json"
# Fixed rays must advance past excluded triangles even when Embree rounds
# the intersection distance below the ray's lower bound on Intel macOS.
echo "Checking fixed-light rays through excluded materials"
bake_rig "$project/fixed.json"
java "$verifier" "$project/groups.giz" --groups
cp "$project/groups.giz" "$project/good.giz"
bake_rig "$project/fixed.json"
cmp "$project/good.giz" "$project/groups.giz"
for bad in '{"fixed_rays":3}' '{"distant_bounce":true}' '{"sky":[0,-1,1]}' \
           '{"shadow_exclude":["missing"]}' '{"lights":[{"group":3}]}' \
           '{"detail":{"min":[0,0,0],"max":[1,2,3],"spacing":2}}' \
           '{"sky":[1e10,0,0]}' 'null' '{'; do
    printf '%s\n' "$bad" > "$project/bad.json"
    if bake_rig "$project/bad.json"; then exit 1; fi
    cmp "$project/good.giz" "$project/groups.giz"
done

# Exercise the authored path with a nested, scaled point light, a rotated
# spotlight and two instances of the same prototype excluded from the bake.
mkdir -p "$project/gi"
cat > "$project/green.point_light" <<'LIGHT'
data { struct {
  fields { key: "color" value { list { values { number: 0 } values { number: 1 } values { number: 0 } } } }
  fields { key: "intensity" value { number: 6 } }
  fields { key: "range" value { number: 3.5 } }
} }
LIGHT
cat > "$project/blue.spot_light" <<'LIGHT'
data { struct {
  fields { key: "color" value { list { values { number: 0 } values { number: 0 } values { number: 1 } } } }
  fields { key: "intensity" value { number: 8 } }
  fields { key: "range" value { number: 6 } }
  fields { key: "inner_cone_angle" value { number: 60 } }
  fields { key: "outer_cone_angle" value { number: 90 } }
} }
LIGHT
cat > "$project/fixtures.collection" <<'COLLECTION'
name: "fixtures"
embedded_instances { id: "green" data: "components { id: \"light\" component: \"/green.point_light\" }"
  position { y: 2 } scale3 { x: 2 y: 2 z: 2 } }
embedded_instances { id: "blue" data: "components { id: \"light\" component: \"/blue.spot_light\" }"
  position { y: 3 } rotation { x: -0.70710678 w: 0.70710678 } }
embedded_instances { id: "live" data: "components { id: \"light\" component: \"/green.point_light\" }"
  position { y: 1 } }
embedded_instances { id: "off" data: "components { id: \"light\" component: \"/green.point_light\" }"
  position { y: 1 } }
COLLECTION
echo 'collection_instances { id: "rig" collection: "/fixtures.collection" position { z: -2 } }' >> "$project/room.collection"
desc="$project/gi/test.surfacegi"
cat > "$desc" <<'PROFILE'
format_version: 1
collection: "/room.collection"
spacing: 0.3
transfer_rays: 512
fixed_rays: 0
contact_range: 1
sky_red: 0.1
sky_intensity: 2
include_component_paths: "/room#model"
lights { component: "/rig/green#*" group: 1 }
lights { component: "/rig/blue#light" group: 2 mode: SURFACE_LIGHT_STATIC }
lights { component: "/rig/live#light" mode: SURFACE_LIGHT_DYNAMIC }
lights { component: "/rig/off#light" mode: SURFACE_LIGHT_DISABLED }
PROFILE
request="$project/build/default/gi/test.surfacegirequest"
authored="$project/gi/test.giz"
export_surface() {
    java -jar "$bob" --root "$project" --build-input /gi/test.surfacegi build
}
bake_surface() {
    "$tool" --bake-surface "$request" --output "$authored"
}
project_gi() {
    java -cp "$classpath" \
        com.defold.extension.pipeline.SurfaceGIBake "$@" "$project" /gi/test.surfacegi
}
# Preview uses the actual component addresses without requiring a host or exporting meshes.
cp "$desc" "$project/before-preview"
cp "$project/game.project" "$project/preview-settings"
project_gi --inspect > "$project/preview"
grep -Fq 'Models: 1 of 1 included' "$project/preview"
grep -Fq '/rig/green#light (point_light)  Static, baked into A' "$project/preview"
grep -Fq '/rig/blue#light (spot_light)  Static, baked into B' "$project/preview"
grep -Fq '/rig/live#light (point_light)  Live' "$project/preview"
grep -Fq '/rig/off#light (point_light)  Disabled' "$project/preview"
cmp "$desc" "$project/before-preview"
sed '/SURFACE_LIGHT_DYNAMIC/d' "$project/before-preview" > "$desc"
echo 'exclude_component_paths: "/typo#model"' >> "$desc"
project_gi --inspect > "$project/preview"
grep -Fq 'Live (no rule)' "$project/preview"
grep -Fq 'Exclude Models matched no model: /typo#model' "$project/preview"
echo 'exclude_component_paths: "/room#*"' >> "$desc"
echo 'lights { component: "/missing#light" }' >> "$desc"
if project_gi --inspect > "$project/preview" 2>&1; then exit 1; fi
grep -Fq '/room#model (excluded)' "$project/preview"
grep -Fq 'No models selected' "$project/preview"
grep -Fq '/rig/green#light' "$project/preview"
grep -Fq 'light rule matched no component: /missing#light' "$project/preview"
sed 's/fixed_rays: 0/fixed_rays: 3/' "$project/before-preview" > "$desc"
if project_gi --inspect > "$project/preview" 2>&1; then exit 1; fi
grep -Fq 'multiple of eight' "$project/preview"
cmp "$project/game.project" "$project/preview-settings"
test ! -e "$authored"
test ! -e "$request"
test ! -e "$project/gi/test_gi"
test ! -e "$project/build/surfacegi/gi/test.surfacegirequest"
cp "$project/before-preview" "$desc"

export_surface
test ! -f "$authored"
bake_surface | tee "$project/report"
grep -q 'Base=0, A=1, B=1 (0 bounce only), 1 dynamic, 1 disabled' "$project/report"
java "$verifier" "$authored" --groups
# The same controls in the dynamic source must yield the exact v1 host
# request and bake. Reading and baking either version must leave it untouched.
cmp "$desc" "$project/before-preview"
cp "$request" "$project/v1.request"
cp "$authored" "$project/v1.giz"
# Optional reflection links share the exact surface fingerprint and must
# leave existing resources untouched if validation or publication fails.
layout="$project/boxes.txt"
cat > "$layout" <<'BOXES'
probes 1
probe 3 0 1 0
box -4 -1 -4 4 4 4
influence -4 4 -4 4 1 1
BOXES
reflection_bake() {
    "$tool" --bake-surface "$request" --output "$authored" --reflection-layout "$layout" "$@"
}
reflection_bake --reflection-output "$project/rough.rpl"
reflection_bake --reflection-output "$project/sharp.rpl" --polished-side 32
cmp "$authored" "$project/v1.giz"
check_reflections() {
    java "$verifier" --reflections "$authored" "$project/$1.rpl" "$2" "$3" "$4" "${5:-32}"
}
check_reflections rough RPL4 1 0
check_reflections sharp RPL7 1 3
reflection_bake --reflection-output "$project/repeat.rpl" --polished-side 32
cmp "$project/sharp.rpl" "$project/repeat.rpl"
if reflection_bake --reflection-output "$project/sharp.rpl"; then exit 1; fi
cmp "$project/sharp.rpl" "$project/repeat.rpl"
if reflection_bake; then exit 1; fi
if reflection_bake --reflection-output "$authored"; then exit 1; fi
if reflection_bake --reflection-output "$project/bad.rpl" --polished-side 16; then exit 1; fi
for bad in 'probe 3 4 1 0' 'probe 0 0 1 0' 'probe 2 nan 1 0' 'probe 3 0 1 0 extra'; do
    sed "s/^probe .*/$bad/" "$layout" > "$project/bad.txt"
    if "$tool" --bake-surface "$request" --output "$authored" --reflection-layout "$project/bad.txt" \
        --reflection-output "$project/bad.rpl"; then exit 1; fi
done
if reflection_bake --reflection-output "$project/bad.rpl" --cover-gaps 8; then exit 1; fi
if "$tool" --bake-surface "$request" --output "$authored" --fit-eyes; then exit 1; fi
test ! -e "$project/bad.rpl"
# The red wall has a metallic-roughness map. Only the near probe
# overlaps it, so the second probe must have no polished data.
sed 's/probes 1/probes 2/' "$layout" > "$project/two.txt"
cat >> "$project/two.txt" <<'BOXES'
probe 2 12 1 0
box 8 -1 -4 16 4 4
influence 8 16 -4 4 1 1
BOXES
"$tool" --bake-surface "$request" --output "$authored" --reflection-layout "$project/two.txt" \
    --reflection-output "$project/sparse.rpl" --fit-eyes --material-aware
check_reflections sparse RPL8 2 3
# Keep the original box but deliberately leave the room outside the
# influence range. One added capture should cover the visible gap.
sed 's/^influence .*/influence -0.1 0.1 -0.1 0.1 1 1/' "$layout" > "$project/gap.txt"
"$tool" --bake-surface "$request" --output "$authored" --reflection-layout "$project/gap.txt" \
    --reflection-output "$project/gap.rpl" --cover-gaps 1
check_reflections gap RPL4 2 0
cmp "$authored" "$project/v1.giz"
echo "Relightable reflection links passed"

sed -e 's/format_version: 1/format_version: 2/' -e '/^transfer_rays:/d' -e '/^fixed_rays:/d' \
    "$project/before-preview" > "$desc"
cat >> "$desc" <<'OPTIONS'
settings {
  fields { key: "fixed_rays" value { number: 0 } }
  fields { key: "transfer_rays" value { number: 512 } }
}
OPTIONS
cp "$desc" "$project/v2.source"
export_surface
cmp "$request" "$project/v1.request"
bake_surface
cmp "$authored" "$project/v1.giz"
cmp "$desc" "$project/v2.source"
sed 's/"fixed_rays"/"fixed_rayz"/' "$project/v2.source" > "$desc"
if export_surface > "$project/unknown.log" 2>&1; then exit 1; fi
grep -Fq 'fixed_rayz' "$project/unknown.log"
cmp "$authored" "$project/v1.giz"
cp "$project/before-preview" "$desc"

# The point fixture is shared. Explicitly omitting the other instances must
# produce exactly the same package as removing them from the scene.
cp "$authored" "$project/static.giz"
cp "$desc" "$project/valid"
cp "$project/fixtures.collection" "$project/full.collection"
cp "$desc" "$project/full.surfacegi"
sed '/id: "live"/,$d' "$project/fixtures.collection" > "$project/no-extras"
mv "$project/no-extras" "$project/fixtures.collection"
sed '/SURFACE_LIGHT_DYNAMIC/d; /SURFACE_LIGHT_DISABLED/d' "$project/valid" > "$desc"
export_surface
bake_surface
cmp "$project/static.giz" "$authored"
# Mixed lights must still send bounce through both transport paths.
cp "$desc" "$project/valid"
for rays in 0 64; do
    sed -e 's/SURFACE_LIGHT_STATIC/SURFACE_LIGHT_MIXED/' -e "s/fixed_rays: 0/fixed_rays: $rays/" "$project/valid" > "$desc"
    export_surface
    bake_surface
    java "$verifier" "$authored" --mixed
done
# Bad rules or host options must leave the published package usable.
cp "$authored" "$project/previous.giz"
for rule in 'component: "/missing#light"' 'component: "/rig/*#light"' 'component: "/rig/blue#*" group: 3'; do
    cp "$project/valid" "$desc"
    echo "lights { $rule }" >> "$desc"
    if export_surface; then exit 1; fi
done
sed 's/fixed_rays: 0/fixed_rays: 3/' "$project/valid" > "$desc"
export_surface
if bake_surface; then exit 1; fi
if "$tool" --bake-surface "$scene" --output "$authored"; then exit 1; fi
cmp "$project/previous.giz" "$authored"

# Opt in to DRP and prove that the playable copy filters by component instance.
# The same point light resource is used by a baked, a live and a disabled light.
cp "$project/full.collection" "$project/fixtures.collection"
cp "$project/full.surfacegi" "$project/valid"
cp "$project/valid" "$desc"
printf 'custom_resources = /music\n[drp]\ngi_source = /gi/test.surfacegi\n' >> "$project/game.project"
mkdir -p "$project/lightbaker/plugins/bin"
cp -R "$(dirname "$tool")" "$project/lightbaker/plugins/bin/"
cp "$project/fixtures.collection" "$project/original"
runtime="$project/gi/test_gi"
project_gi
project_gi --check
cmp "$project/original" "$project/fixtures.collection"
grep -q 'collection: "/gi/test_gi/branch0.collection"' "$runtime/main.collection"
test "$(grep -c 'green.point_light' "$runtime/branch0.collection")" = 1
grep -q 'custom_resources = /music,/gi/test.giz' "$runtime/drp.settings"
grep -q 'gi_path = /gi/test.giz' "$runtime/drp.settings"
grep -q 'main_collection = /gi/test_gi/main.collectionc' "$runtime/drp.settings"
# Enabling in the editor should also work from an unconfigured game.
# Preserve other project settings and late edits when restoring.
cp "$project/game.project" "$project/configured"
echo 'group_a_name: "Warm lamp"' >> "$project/valid"
echo 'group_b_name: "Long label, with a separator"' >> "$project/valid"
cp "$project/valid" "$desc"
mkdir -p "$project/drp"
touch "$project/drp/drp.render"
cat > "$project/game.project" <<'SETTINGS'
[project]
title = Before
custom_resources = /music
[bootstrap]
main_collection = /fixtures.collectionc
render = /old.renderc
[drp]
default_profile = custom
gi_profile = ultra
SETTINGS
project_gi --enable
project_gi --check
grep -qx 'main_collection = /gi/test_gi/main.collectionc' "$project/game.project"
grep -qx 'render = /drp/drp.renderc' "$project/game.project"
grep -qx 'default_profile = medium' "$project/game.project"
grep -qx 'gi_source = /gi/test.surfacegi' "$project/game.project"
grep -qx 'gi_group_labels = Base,Warm lamp,B' "$project/game.project"
grep -qx 'custom_resources = /music,/gi/test.giz' "$project/game.project"
cp "$project/game.project" "$project/enabled"
# Older backups used the editor's reserved .settings extension.
mv "$runtime/previous.tsv" "$runtime/previous.settings"
project_gi --enable
test -s "$runtime/previous.tsv"
test ! -e "$runtime/previous.settings"
cmp "$project/enabled" "$project/game.project"
# Start diffuse-only, enable automatic reflections, then switch to an
# authored box. The two resources and the active settings must move together.
probes="$runtime/reflections.rpl"
test ! -e "$probes"
echo 'bake_reflections: true' >> "$desc"
if project_gi --enable; then exit 1; fi # old DRP
mkdir -p "$project/drp/features/gi"
touch "$project/drp/features/gi/relight.compute"
if project_gi; then exit 1; fi # plain bake cannot change game.project
project_gi --enable
project_gi --check
test -s "$probes"
project_gi --inspect > "$project/preview"
grep -Fq 'one automatic box' "$project/preview"
grep -Fq 'follow GI quality' "$project/preview"
grep -qx 'custom_resources = /music,/gi/test.giz,/gi/test_gi/reflections.rpl' "$project/game.project"
grep -qx 'gi_probe_path = /gi/test_gi/reflections.rpl' "$project/game.project"
grep -qx 'gi_profile = ultra' "$project/game.project"
grep -qx 'gi_reflections = auto' "$project/game.project"
if grep -Eq '^gi_(specular|specular_gain|reconstruction|surface) =' "$project/game.project"; then exit 1; fi
# A runtime reflection override needs neither a rebake nor another enable.
sed 's/^gi_reflections = auto/gi_reflections = off/' "$project/game.project" > "$project/override"
mv "$project/override" "$project/game.project"
project_gi --check
project_gi --enable
grep -qx 'gi_reflections = auto' "$project/game.project"
mv "$probes" "$project/automatic.rpl"
if project_gi --check; then exit 1; fi
cp "$project/automatic.rpl" "$probes"
printf 'corrupt' >> "$probes"
if project_gi --check; then exit 1; fi
cp "$project/automatic.rpl" "$probes"
cp "$authored" "$project/automatic.giz"
# A change in the surface fingerprint must reject the pair itself.
bytes=$(wc -c < "$authored")
printf 'bad!' | dd of="$authored" bs=1 seek=$((bytes - 4)) conv=notrunc 2>/dev/null
if project_gi --check > "$project/mismatch.log" 2>&1; then exit 1; fi
grep -Fq 'do not match the surface bake' "$project/mismatch.log"
cp "$project/automatic.giz" "$authored"
echo 'reflection_probes { name: "Outside" x: 8 }' >> "$desc"
if project_gi --enable; then exit 1; fi
cmp "$project/automatic.rpl" "$probes"
cmp "$project/automatic.giz" "$authored"
cp "$project/valid" "$desc"
cat >> "$desc" <<'REFLECTIONS'
bake_reflections: true
hybrid_reflections: false
reflection_gap_budget: 0
reflection_probes { name: "Room" x: 0.1 }
REFLECTIONS
project_gi --enable
project_gi --check
grep -qx 'gi_reflections = probes' "$project/game.project"
cp "$project/valid" "$desc"
if project_gi --check; then exit 1; fi
project_gi --enable
project_gi --check
test ! -e "$probes"
cmp "$project/enabled" "$project/game.project"
echo "Optional reflection bake, integrity and restore checks passed"
cp "$desc" "$project/gi/other.surfacegi"
if java -cp "$classpath" \
        com.defold.extension.pipeline.SurfaceGIBake --enable "$project" /gi/other.surfacegi; then exit 1; fi
test ! -e "$project/gi/other.giz"
cmp "$project/enabled" "$project/game.project"
printf '\n[custom]\nretain = 123\n' >> "$project/game.project"
project_gi --restore
grep -qx 'render = /old.renderc' "$project/game.project"
grep -qx 'custom_resources = /music' "$project/game.project"
grep -qx 'default_profile = custom' "$project/game.project"
grep -qx 'retain = 123' "$project/game.project"
if grep -Eq '^gi_(source|group_labels)' "$project/game.project"; then exit 1; fi
# A standalone bake needs neither a DRP source setting nor a text layout.
cp "$project/game.project" "$project/standalone"
echo 'bake_reflections: true' >> "$desc"
echo 'reflection_resolution: 64' >> "$desc"
project_gi
project_gi --check
test -s "$probes"
cmp "$project/standalone" "$project/game.project"
cp "$project/valid" "$desc"
cp "$project/configured" "$project/game.project"
project_gi
test ! -e "$probes"
cp "$authored" "$project/fresh"
printf 'corrupt' >> "$authored"
if project_gi --check; then exit 1; fi
cp "$project/fresh" "$authored"
sed 's/sky_intensity: 2/sky_intensity: 1/' "$project/valid" > "$desc"
if project_gi --check; then exit 1; fi
sed 's/SURFACE_LIGHT_STATIC/SURFACE_LIGHT_MIXED/' "$project/valid" > "$desc"
if project_gi; then exit 1; fi
cmp "$project/fresh" "$authored"
echo "DRP collection export and stale bake checks passed"

# A zero metallic factor must not hide a roughness map on a dielectric.
cp "$project/before-preview" "$desc"
cp "$root/examples/cornell/cornell.gltf" "$project/room.gltf"
export_surface
reflection_bake --material-aware --reflection-output "$project/mapped.rpl"
check_reflections mapped RPL7 1 3

# Removing the map leaves a matte room. A satin finish needs only the
# .20 lobe, even if the polished resolution is increased.
echo 'mesh: "/room.gltf"' > "$project/room.model"
export_surface
reflection_bake --material-aware --reflection-output "$project/matte.rpl"
check_reflections matte RPL5 1 0
sed 's/"roughnessFactor": 1/"roughnessFactor": 0.25/' "$root/examples/cornell/cornell.gltf" > "$project/room.gltf"
export_surface
reflection_bake --material-aware --polished-side 64 --reflection-output "$project/satin.rpl"
check_reflections satin RPL8 1 2 64
echo "Material-aware reflection placement and allocation passed"

# A reserved UV1 stays on the spatial path. Two eligible instances of
# the same nested collection need different UVs without changing the source.
# Bob hashes the JSON spelling of escaped names. Exercise the multi-node
# path with two named instances of the same mesh, including Unicode escapes.
sed -e '/"nodes": \[/,/]/s/^        0$/        0, 1/' \
    -e 's/"name": "RoomSphereAndBox"/"name": "Room\\u2022A"/g' \
    -e 's/"mesh": 0$/"mesh": 0 }, { "name": "Room\\u2022B", "translation": [0, 0, 6], "mesh": 0/' \
    "$root/examples/cornell/cornell.gltf" > "$project/room.gltf"
cp "$project/room.gltf" "$project/original.gltf"
echo 'mesh: "/room.gltf"' > "$project/room.model"
echo 'components { id: "model" component: "/room.model" }' > "$project/placed.go"
echo 'name: "wing" instances { id: "room" prototype: "/placed.go" }' > "$project/wing.collection"
cat > "$project/placed.collection" <<'COLLECTION'
name: "placements"
collection_instances { id: "west" collection: "/wing.collection" position { x: -8 } }
collection_instances { id: "protected" collection: "/wing.collection" }
collection_instances { id: "east" collection: "/wing.collection" position { x: 8 }
  rotation { y: 0.70710678 w: 0.70710678 } scale3 { x: 1.5 y: 1 z: 0.75 } }
COLLECTION
cat > "$desc" <<'PROFILE'
format_version: 1
collection: "/placed.collection"
spacing: 0.45
transfer_rays: 128
fixed_rays: 64
PROFILE
cat > "$project/game.project" <<'PROJECT'
[project]
title = Receiver placement test
[drp]
gi_source = /gi/test.surfacegi
gi_prebind = 1
gi_smooth_curves = 1
gi_prebind_uv1 = /west/room#model,/east/room#model
PROJECT
project_gi > "$project/placements.log"
grep -q '2 prebound, 1 spatial' "$project/placements.log"
grep -q 'collection: "/wing.collection"' "$runtime/main.collection"
grep -q 'TEXCOORD_1' "$runtime/receiver0.gltf"
grep -Fq 'Room\u2022A' "$runtime/receiver0.gltf"
grep -Fq 'Room\u2022B' "$runtime/receiver0.gltf"
if cmp -s "$runtime/receiver0.gltf" "$runtime/receiver1.gltf"; then exit 1; fi
cmp "$project/original.gltf" "$project/room.gltf"
project_gi --check
# A normal Bob import must accept both generated assets.
java -jar "$bob" --root "$project" --build-input /gi/test_gi/receiver0.gltf --build-input /gi/test_gi/receiver1.gltf build
# Generated artifacts participate in freshness, even if the request hasn't changed.
printf ' ' >> "$runtime/receiver1.gltf"
if project_gi --check; then exit 1; fi
# Disabling prebinding regenerates the original hierarchy and identical lighting.
cp "$authored" "$project/bound.giz"
sed 's/gi_prebind = 1/gi_prebind = 0/' "$project/game.project" > "$project/spatial"
cp "$project/spatial" "$project/game.project"
project_gi
cmp "$project/bound.giz" "$authored"
test "$(grep -c 'collection: "/wing.collection"' "$runtime/main.collection")" = 3
project_gi --check
# Curve fitting is a bake setting, including for a spatial-only package.
sed 's/gi_smooth_curves = 1/gi_smooth_curves = 0/' "$project/spatial" > "$project/game.project"
if project_gi --check; then exit 1; fi
echo "Surface receiver placement and fallback checks passed"
