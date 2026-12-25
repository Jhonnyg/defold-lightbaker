# Building Defold Lightbaker

Use this guide if you are working from source. For a game using the
assembled extension, follow the [installation steps](../README.md).

## Try the examples without an SDK

Start a bake or generate lightmap UVs. If the editor cannot find a baker,
choose **Install and Continue**. The download includes the executable,
its libraries and licenses. The installer verifies the pinned SHA-256
digest before extracting files. You can cancel before anything is saved
or downloaded.

The editor checks for a local build in `lightbaker/plugins/bin/<platform>` first.
A packaged dependency normally supplies its own tool through **Fetch Libraries**.
If neither provides a baker, the installer uses
`.internal/lightbaker/<platform>/<tool-version>/` in the project. Each successful
install has an `install.properties` receipt with its platform, native version and
archive checksum.

When a required native version is missing, **Update and Continue** shows the
last installed version and the required one. The installer checks the new
archive before publishing it in its own folder. Old versions stay available
if you switch branches. Delete unused version folders to reclaim space.
If the requested version has an incomplete folder, move it aside and retry.

The previous installer used the same directory as local builds and left no
receipt. Lightbaker treats those files as local. To switch to managed updates,
move the old `lightbaker/plugins/bin/<platform>` directory aside and start a bake.
For an old tool extracted into `build/plugins`, clear that generated copy and
fetch the dependency again.

For offline use, right-click **game.project** in Assets in the source checkout
and choose **Install Lightbaker Host Tool** while connected. Ordinary Bob
builds never download the baker. CI should provision it before building.

## Build locally

Use a full Defold SDK for your computer. It must include Bob, protoc,
protobuf, dmSDK headers and host dlib. Use a matching JDK (tested with
JDK 25), CMake, a C++17 compiler and zlib development files. The scripts
run in Bash. The first build gets Defold’s modelc glTF parser, xatlas,
Embree and, on supported hosts, Open Image Denoise (OIDN).
There is no Python step in the baker.

```sh
export DYNAMO_HOME=/path/to/dynamo_home
./utils/build_pipeline_plugin.sh
./utils/build_host_tool.sh
```

The first command rebuilds `lightbaker/plugins/share/pluginLightbakerExt.jar`.
The second installs and tests the native baker in `lightbaker/plugins/bin/<platform>`.
To use an existing Defold source checkout for the parser, set
`DEFOLD_CGLTF_DIR` to its `engine/modelc/src/cgltf` directory. The default
uses the pinned Defold source and checks its SHA-256 digest.
Reopen the Defold project after replacing a plugin. Fetch the sample
libraries in the editor or run `java -jar "$DYNAMO_HOME/share/java/bob.jar" resolve`
from the repository root before testing the full pipeline.

## Check a change

Run the following from the repository root. Replace `arm64-macos` with your
platform. The full pipeline test uses the sample's cached libraries.

```sh
./utils/validate_schema.sh "$DYNAMO_HOME"
./utils/test_editor_plugin.sh "$DYNAMO_HOME"
SKIP_BUILD=1 ./utils/test_first_cut.sh arm64-macos
SKIP_BUILD=1 ./utils/test_pipeline_plugin.sh "$DYNAMO_HOME"
./utils/test_uv_pipeline.sh lightbaker/plugins/bin/arm64-macos/lightmap-bake
./utils/test_surface_transfer.sh lightbaker/plugins/bin/arm64-macos/lightmap-bake
```

The editor script test checks commands with a simulated editor. For a visual
check, run the [Cornell room](../examples/cornell/README.md) in Defold.
The [Surface GI reference](../tools/lightmap-bake/SURFACE_TRANSFER.md)
describes the local bake command, lighting groups and package format.

To check the Surface GI menus, run the following in a Defold editor
development REPL with the editor tests on the classpath. Use an absolute
path to this checkout. The test edits the Cornell room in memory and checks
both menus, model filters, light groups, wildcard rules and undo. It also
stages a temporary Gallery project to check reflection probe editing and
restoration of the normal scene controls.

```clojure
(load-file "/path/to/defold-lightbaker/utils/editor_plugin/verify_surface_gi.clj.test")
(clojure.test/run-tests 'verify-surface-gi)
```

To check the lightmap preview, run the following in the same REPL. The test
uses a temporary Cornell project and checks that adding, replacing and
removing a preview updates the scene without changing the model or its
build targets.

```clojure
(load-file "/path/to/defold-lightbaker/utils/editor_plugin/verify_lightmap_preview.clj.test")
(clojure.test/run-tests 'verify-lightmap-preview)
```

These tests use the `.clj.test` suffix because Defold loads every `.clj` in
a game project as an editor plugin.

## Changing a source format

[BakeAuthoring.java](../lightbaker/pluginsrc/com/defold/extension/pipeline/BakeAuthoring.java)
is shared by Bob and the editor. It converts source files to typed settings
in memory. The editor writes the current source format when saving edits.
The native request and the compiled resources have independent versions.

Keep existing field names, numbers, types, enum values and defaults stable.
Use a new source version and an explicit conversion for a change in meaning.
For new projects you can change the editor template without changing how
older projects interpret omitted fields. See the [version 2 examples](../lightbaker/commonsrc/README.md#lightmap-and-probe-bake-options).

The surface transfer test checks the original plugin's schema in
`utils/pipeline_plugin/authoring-v1.txt`, round-trips the example files and
compares the two versions' requests and baked packages byte for byte.
The UV test also bakes Gallery and Cornell from both source versions with
the lighting cache disabled. It compares compiled metadata, HDR textures
and every probe brick. Keep the baseline fixed and add a regression test
for each migration.

## Reuse a bake

Bob caches results under `.lightbaker-cache` in the active build directory.
Check `cache` and `cache_key` in the diagnostics if a bake seems stale.
Set `LIGHTBAKER_FORCE_REBAKE=1` to replace an entry or
`LIGHTBAKER_CACHE_DISABLE=1` to bypass the cache. Keep shared caches
private because they contain lighting and previews from the scene.

## Where the code lives

| Change | Start here |
| --- | --- |
| Editor forms and context menus | [Editor](../lightbaker/editor/src/) and [commands](../lightbaker/lightbaker.editor_script) |
| Collection traversal, model extraction and bake requests | [Bob plugin](../lightbaker/pluginsrc/com/defold/extension/pipeline/) |
| File formats and settings | [Resource reference](../lightbaker/commonsrc/README.md) |
| CPU ray tracing and light transport | [Native baker](../tools/lightmap-bake/src/) |
| Game resources and Lua functions | [Runtime](../lightbaker/src/) |
| Materials, controllers and HDR display | [Assets](../lightbaker/assets/) |

The host uses dmSDK for jobs and surface transfer storage. It uses
specialized libraries for ray intersection, unwrapping, denoising and
file formats. Keep those dependencies out of the game extension.
Workers own their counters and write to independent output ranges.
Keep random seeds tied to the sample being baked so scheduling doesn't
affect the result.

## Custom materials

Start with Defold's `/builtins/materials/gltf.fp`. Include
`/lightbaker/assets/baked_lighting.glsl` to get the built-in glTF sampling
and lighting helpers. Pass the sampled material, surface, irradiance and
lighting mode to `lightbaker_shade`. It returns linear HDR with live
highlights. Leave display conversion to the final pass.

Probe receivers use `/builtins/materials/gltf_instanced.vp`. The lightmap
variant adds the atlas transform to UV1. Its custom sampler checks which
maps the model binds and supports two-channel normal maps.

For lightmaps, include `/lightbaker/assets/lightmap_display.glsl` and
default `lightmap_display_params.x` to 1. The controller switches it to
0 after binding the compiled HDR atlas. Decode the editor PNG before
applying the material color and display transform.

## Where glTF is read

Bob imports the collection models. The plugin reads their compiled
`Rig.MeshSet` data and passes a bake scene to the host. The standalone
UV and preview commands use the same cgltf parser as Bob’s modelc.
They run without starting Java. The writer uses the SDK’s protobuf JSON
utilities to preserve the scene and remaps vertex attributes through
xatlas. External texture URIs stay relative to the output file.

The UV tool accepts static, indexed triangles with float positions and
dense, uncompressed attributes. Unwrap before compressing a mesh. Keep
the output next to the original when it references external images.
The UV pipeline test compares both example meshes through Bob, checks
repeatable output and bakes the generated models in temporary collections.

## Bake individual files

For a standalone GLB, generate the second UV set and check it before baking.
The commands below write to `build/` and keep the original file intact.

```sh
mkdir -p build
TOOL=./lightbaker/plugins/bin/arm64-macos/lightmap-bake
"$TOOL" --generate-uv input.glb build/input-lightmapped.glb --resolution 2048 --padding 4
"$TOOL" --validate-uv build/input-lightmapped.glb --resolution 2048
"$TOOL" --bake build/input-lightmapped.glb \
    --output build/lightmap.hdr --preview build/lightmap.png \
    --width 1024 --height 1024 --samples 32 --bounces 2 --padding 4 \
    --ambient 1,1,1,0.03 --directional 0.4,-1,-0.2,1,0.95,0.9,1.5
```

For probes, use the original mesh. The preview shows light, validity,
relocation distance and variance in four panels.

```sh
"$TOOL" --bake-probes examples/cornell/cornell.gltf \
    --output build/cornell.probevol --preview build/cornell-probes.png \
    --diagnostics build/cornell-probes.json \
    --bounds-min -1.5,0.3,-3.5 --bounds-max 1.5,3.3,-0.5 \
    --grid 5,5,5 --margin 0.1 --samples 64 --bounces 2 --sh-order 2 \
    --repair-iterations 4 --filter-iterations 1 --filter-strength 0.35
```

These commands exercise the host directly. To generate game resources,
bake the collection through the [editor](../lightbaker/README.md).

### Bake relightable reflection probes from a surface request

The experimental DRP MVP2 renderer can relight reflections when lights
change. This is separate from the diffuse `.probevol` workflow. It uses
the same static triangles and surface patch IDs as the diffuse bake.

For the [editor workflow](../tools/lightmap-bake/SURFACE_TRANSFER.md#optional-reflections),
enable **Bake Reflections** in `.surfacegi`. The plugin passes the settings
and boxes in the same `.surfacegirequest` as the geometry. The host reads
them when invoked with `--reflection-output` alone. The editor and
`SurfaceGIBake` CLI stage the surface package, reflection file and receiver
bindings together and check the surface fingerprint before publishing.

For a separate layout override, start with a `.surfacegirequest` from Bob.
For one room, save the
following as `probes.txt` in the project directory.

```text
probes 1
probe 3 0 1.65 0
box -4 0 -5 4 4 5
influence -5 5 -6 6 1 1
```

Use one to eight groups of three lines. The mask selects room probes
(1), local probes (2) or both (3). The next three numbers give the eye
position in world space. The box gives its minimum and maximum XYZ
corners. Keep the eye strictly inside it. Influence lists the X range,
the Z range and two positive fade widths. The older layout's optional
leading sun line is ignored because DRP supplies live lighting.

Use fresh output paths for this command. Pass the same curve and receiver
binding options used for the scene. The example uses a Gallery export.

```sh
"$TOOL" --bake-surface build/surfacegi/gallery/gallery.surfacegirequest \
    --output build/gallery.giz --reflection-layout probes.txt \
    --reflection-output build/gallery.rpl --smooth-curves \
    --material-aware --fit-eyes --cover-gaps 1
```

Copy the matching `.giz` and `.rpl` into the project as custom resources.
Configure `drp.gi_path` and `drp.gi_probe_path` with their resource paths.
Set `drp.gi_reflections` to `auto` to follow the GI quality profile,
`probes` for probes alone or `hybrid` to add screen-space detail.
Use `off` to compare diffuse lighting alone without removing the file.
If the scene uses prebound meshes, regenerate
their bindings with the same bake. DRP checks the surface fingerprint
before loading a reflection file.

The three options on the last line work independently.

- `--fit-eyes` moves each capture a short distance toward visible glossy
  surfaces in its influence area. It keeps the eye inside the projection
  box and checks for obstructions.
- `--cover-gaps 1` adds at most one local probe for visible surfaces
  beyond the authored local influence areas. Use a budget from 0 to 7.
  The total stays at eight or fewer. Rooms hidden from the original
  probes still need their own starting points.
- `--material-aware` exports glossy bounds for screen-space reflections
  and chooses polished levels per probe. It reserves both polished levels
  for roughness below 0.20 and only the 0.20 level below 0.40. Roughness
  textures can contain polished areas even on nonmetallic materials, so
  the baker keeps both levels for those surfaces. Use a fresh Bob export
  to include the material information.

Every probe has three rough levels, sky visibility, depth and links to
the surface bake. With material selection, the file has bounds only
(RPL5), both polished levels everywhere (RPL7), or a subset (RPL8).
Polished faces default to 32 pixels. Pass `--polished-side 64` for more
detail. Without material selection, use `--polished-side 32` or `64` to
force both levels on all probes, or omit it for the original RPL4 output.

The low-level host expects a new reflection file each time. If you omit
`--reflection-output`, it writes only the diffuse bake. The editor supplies
a fresh path for each enabled bake.

## Verify all five hosts

Push a branch named `ci-*` or run [Verify Lightbaker hosts](../.github/workflows/verify-hosts.yml)
from Actions. It uses public, checksum-pinned Defold downloads and needs no SDK secret.
Each host builds the Bob plugin and baker, then compares the original and migrated
Cornell and Gallery bakes byte for byte on that machine. It also checks Surface GI
requests, packages and stale inputs. Linux ARM64 uses the bilateral filter.

Verification does not publish binaries. Use the release workflow below for packaging.

## Prepare a release

Push a `package-*` branch or run [Package Lightbaker](../.github/workflows/release-host-tools.yml)
from Actions to build a candidate. Pushes to `master` also run this workflow.
It reuses the five-host verification workflow
and downloads the pinned SDK and Bob automatically. Each runner extracts and
tests its own package. Linux x86-64 then checks the hashes, combines all five
hosts with the new Bob plugin and fetches the assembled ZIP in a clean project.
It bakes Cornell lightmaps and probes, then bakes Gallery surface lighting and
reflections and checks that the two files belong together.

Download the `defold-lightbaker-release` artifact and extract it. The game
dependency is `defold-lightbaker-<version>.zip`. The other ZIPs contain the
individual tools for macOS and Linux on ARM64 and x86-64, and Windows x86-64.
The manifest lists their sizes, SHA-256 checksums and denoisers.

The [project version](../game.project) names the extension ZIP and Git tag.
The [CMake version](../tools/lightmap-bake/CMakeLists.txt) identifies the native
baker in the host artifacts. The manifest records both. Bump the native
version when the baker or its bundled libraries need to change.

For an editor-only release, change the project version and leave the installer
pins alone. To adopt a new published baker, update `tool_version`, `release_tag`
and the five archive digests in [the host pins](../lightbaker/editor/resources/install.lightbakerhost).
Use the tag that actually published those archives. Rebuild the checked-in
plugin with `./utils/build_pipeline_plugin.sh` so Bob embeds the same pins as the
editor. While developing an unpublished native change, use a local build.

To publish, push a `vX.Y.Z` tag matching the extension version on the tested commit.
Only a matching tag push creates a GitHub Release, after rebuilding and
checking the packages. A branch push or manual run never publishes a release.

To test a host package locally, run `./utils/package_host_artifact.sh`.
The script extracts the archive and starts the packaged tool. After collecting
all five host packages in `build/releases/`, run these commands on Linux or macOS.

```sh
./utils/build_pipeline_plugin.sh
./utils/generate_release_manifest.sh
./utils/assemble_extension_release.sh
./utils/generate_release_manifest.sh
./utils/test_extension_release.sh build/releases/defold-lightbaker-*.zip
```

The combined ZIP's root `game.project` exposes only `lightbaker/`. The sample project,
test data and Java source stay out of the game dependency. Keep the
[third-party notices](../THIRD_PARTY_NOTICES.md) and host licenses with
the release.
