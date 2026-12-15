# Defold Lightbaker

Experimental host-side lightmap baker and Defold integration. The host baker can
import static GLB geometry, create or validate one `TEXCOORD_1` atlas, bake
direct and indirect diffuse lighting on the CPU, and display the result in the
sample Defold material.

For collection-based GI in the Defold Render Pipeline, see
[Surface GI authoring and native baking](tools/lightmap-bake/SURFACE_TRANSFER.md).

## Build and test

The host tool fetches pinned tinygltf, xatlas, and Embree sources plus the
official OIDN 2.4.1 host package during its first CMake configure. These
dependencies are used only by the host tool, never by the game runtime.

```sh
./utils/build_host_tool.sh
./utils/test_first_cut.sh
```

The executable and dependency licenses are installed under
`lightbaker/plugins/bin/<host-platform>/`. Set `SKIP_BUILD=1` to run the smoke
test against an already-built executable.

## Bake a GLB

Generate and validate a lightmap UV set when the source lacks `TEXCOORD_1`:

```sh
TOOL=./lightbaker/plugins/bin/arm64-macos/lightmap-bake
$TOOL --generate-uv input.glb build/input-lightmapped.glb --resolution 2048 --padding 4
$TOOL --validate-uv build/input-lightmapped.glb --resolution 2048
```

Bake a linear Radiance HDR atlas and a tone-mapped PNG preview:

```sh
$TOOL --bake build/input-lightmapped.glb \
    --output build/lightmap.hdr \
    --preview build/lightmap.png \
    --width 1024 --height 1024 \
    --samples 32 --bounces 2 --padding 4 \
    --indirect-intensity 1.5 --indirect-saturation 1.1 \
    --ambient 1,1,1,0.03 \
    --directional 0.4,-1,-0.2,1,0.95,0.9,1.5
```

Run `$TOOL --help` for point/spot light syntax and post-processing controls.
Commands print a machine-readable JSON summary and return non-zero for invalid
UVs or failed bakes.

The example runtime keeps these baked values linear. It selects
`/lightbaker/assets/hdr.renderc`, renders the world into a float HDR target, and
applies a single ACES tone-mapping pass at `lightbaker.exposure = 0.35`. Change
exposure at runtime with
`msg.post("@render:", "set_exposure", { exposure = value })`.

PV-002 adds an initial host-side probe bake command. PV-003 writes its regular
grid to the versioned `ProbeVolumeData` protobuf. The completed first cut uses
world-space L1 spherical harmonics for direct and diffuse-indirect irradiance,
repairs unusable lattice points, and applies a geometry-aware 3D filter.
PV-005 through PV-007 add spacing/margin placement, obstruction
classification, and bounded relocation. PV-012 writes deterministic JSON
diagnostics and a four-panel PNG showing irradiance, validity, relocation, and
sample variance:

```sh
$TOOL --bake-probes fixtures/minimal/minimal.gltf \
    --output build/minimal.probevol \
    --preview build/minimal-probes.png \
    --diagnostics build/minimal-probes.json \
    --bounds-min -1.5,0.3,-3.5 --bounds-max 1.5,3.3,-0.5 \
    --grid 5,5,5 --margin 0.1 --samples 64 --bounces 2 --sh-order 2 \
    --repair-iterations 4 --filter-iterations 1 --filter-strength 0.35
```

PV-020 adds the versioned author-facing
`fixtures/minimal/minimal.probevolume` descriptor. It references the source
collection, reuses the host probe settings above, excludes dynamic receivers
from baked contributor geometry, and defines runtime fallback irradiance.
PV-021 through PV-032 complete Cut 2: Bob reuses Defold collection, model,
material, texture, and light extraction, bakes independently cached Z bricks,
emits `.probevolumec` metadata plus `.probebrickc` coefficient payloads, and
ships native CPU interpolation with a reusable moving-model receiver shader.
PV-055 adds optional L2 SH end to end. Set `sh_order: 2` in a `.probevolume`
for nine coefficients per color channel; omit it or use `1` for the portable
L1 default.

## Test scenes

- `/fixtures/minimal/minimal.collection` is the deterministic development
  fixture. It contains an open room, a tall narrow box, a textured sphere,
  a moving probe-receiver sphere, point and ambient lights, authored
  `TEXCOORD_1`, and a checked-in First Cut lightmap. The static sphere assigns
  Defold's built-in logo to the `base_color` sampler,
  demonstrating that the runtime shader and LB-050 baker use the same explicit
  Defold texture assignment instead of an image embedded in the glTF.
- `/fixtures/sponza/sponza.collection` is the full Sponza integration fixture.
  It uses the generated-UV copy of the high-resolution GLB, 25 external PNG
  base-color assignments, four Defold light types, a denoised HDR lightmap,
  an L2 probe grid, a moving white receiver, and the shared HDR display pass.
  See `fixtures/sponza/README.md` for the two explicit bake actions.
- `/main/main.collection` retains the original Sponza import scene. Its source
  GLB intentionally lacks `TEXCOORD_1`, making it the UV-generation stress case.

To view the baked minimal fixture, temporarily set the bootstrap collection in
`game.project` to:

```ini
[bootstrap]
main_collection = /fixtures/minimal/minimal.collectionc
```

The sample material defaults to baked-only mode. Its `lightmap_params.x` value
selects dynamic-only (`0`), baked-only (`1`), or additive dynamic+baked (`2`).
Rebake `fixtures/minimal/minimal.lightmap` to compare the logo-colored sphere and
its texture-driven indirect color bleeding against the red and green walls.
For an intentionally noisy OIDN A/B test, bake both
`fixtures/minimal/minimal_oidn.lightmap` and
`fixtures/minimal/minimal_no_denoise.lightmap`. They use the same 256×256
atlas, seed, one sample per texel, and three bounces; only denoising differs.

## First Cut scope and limitations

Implemented work covers LB-001 through LB-013: fixtures and extension layout,
the versioned bake-scene contract, pinned host dependencies, static GLB import,
xatlas UV generation, validation, one atlas, a UV-space G-buffer, ambient plus
directional/point/spot direct lighting, Embree visibility, diffuse bounces,
denoise/firefly clamp/dilation, HDR+PNG output, and temporary shader sampling.
LB-051 replaces the primary denoise stage with OIDN's HDR `RTLightmap` filter;
the original UV-aware bilateral pass remains as a reported fallback.

This cut intentionally supports static, indexed triangle primitives only. Its
standalone `--bake` path still uses material factors; the Bob `BakeScene` path
added in LB-050 also supports PNG/JPEG base-color and emissive textures plus
masked alpha from Defold model-component assignments. Skinned meshes, morph
targets, blended/transmissive materials, primitive-level atlas splitting,
instanced lightmap reuse, and the full metallic-roughness material model remain
outside this pass. The Bob/editor orchestration
that emits the LB-003 bake-scene and invokes this executable belongs to the next
cut; First Cut light data is supplied through the command line.

See `lightbaker/README.md` for the distributable extension layout and
`lightbaker/commonsrc/README.md` for the V1 interchange invariants.

## Cut 2 integration

LB-020 defines the versioned `.lightmap` source resource in
`lightbaker/commonsrc/lightmap_ddf.proto`. It selects a collection and describes
atlas sizing, bake settings, component filters, material overrides, and
UV-generation policy. Ambient illumination comes from Defold Ambient Light
components in the selected collection, just like the other engine light types.
Checked-in examples are available for the minimal fixture and Sponza. LB-021
makes these resources buildable through the packaged Bob pipeline plugin.
Run `DYNAMO_HOME=/path/to/dynamo_home ./utils/test_pipeline_plugin.sh` to rebuild
the JAR and verify Bob discovery without invoking a remote engine build.

LB-022 adds deterministic recursive collection traversal, model include/exclude
filtering, and world-transform evaluation. LB-023 extracts point, directional,
spot, and ambient light components using the engine's existing `Data` protobuf
and normalization semantics. LB-024 reuses Bob's compiled `Rig.MeshSet` output
for geometry and imported PBR material factors, applying `.lightmap` overrides
after import. LB-025 tracks every traversed source plus every compiled resource
referenced by included model descriptors.

LB-026 through LB-032 complete the Cut 2 path: Bob emits the existing
`BakeScene` interchange, invokes the packaged host executable, compiles the HDR
atlas with Defold's texture pipeline, writes runtime model mappings, and ships a
native `.lightmapc` resource, Lua controller, reusable lightmapped material,
and host-artifact packaging script.

LB-052 partitions the canonical model-component list with the Atlas form's
**Models Per Atlas** setting. Zero keeps one atlas; positive values emit one
compiled texture, preview, and diagnostics file per batch. Atlas zero retains
the existing filenames, while later atlases use `_lightmap_1`, `_lightmap_2`,
and so on. LB-053 stores those groups as runtime batches, preloads all atlas
textures, and applies each shared texture to its model mappings together. The
reusable lightmapped material moves the UV scale/offset into a per-instance
vertex attribute, so it does not split otherwise-compatible model render
batches. Multi-render-item model components use a uniform fallback because the
engine currently applies dynamic instance attributes only to the first render
item.

LB-054 adds an atlas-level content cache at
`<bob-build-directory>/.lightbaker-cache`. The key covers the complete
`BakeScene`, host platform, and every packaged baker/runtime binary. Unchanged
atlases are therefore reused even when another atlas in the same `.lightmap`
changes. Cache entries use a cross-process lock and publish a completion marker
last, so an interrupted bake is safely resumed instead of consuming partial
HDR data. Diagnostics report `cache` as `hit`, `miss`, `forced`, `disabled`, or
`unavailable`, plus the stable `cache_key`.

Set `LIGHTBAKER_FORCE_REBAKE=1` for a one-off fresh bake that replaces the cache
entry, or `LIGHTBAKER_CACHE_DISABLE=1` to bypass it entirely. A trusted build
farm can distribute completed work by restoring and saving the project-local
`.lightbaker-cache` directory with its CI cache mechanism. The cache contains
scene-derived HDR and previews, so it should not be uploaded to a public cache.

LB-056 adds a manually dispatched five-host GitHub Actions matrix for
arm64/x86_64 macOS, arm64/x86_64 Linux, and x86_64 Windows. Each native runner
builds and self-tests its host tool, emits a reproducible host ZIP with SHA-256
and JSON metadata, and the final job assembles a combined extension ZIP plus a
release manifest. The workflow only uploads inspectable workflow artifacts; it
does not publish a GitHub Release. Configure `DEFOLD_SDK_URL` and
`DEFOLD_SDK_SHA256` as repository secrets/variables, or supply both when
dispatching the workflow. A single optional top-level SDK directory is
detected automatically.

Build and verify the complete Bob bake path with:

```sh
DYNAMO_HOME=/path/to/dynamo_home ./utils/test_pipeline_plugin.sh
```

The Cornell lightmap and probe volume are attached to identity-transform game
objects as data-only components. Their metadata, atlas, and brick resources are
therefore reachable from `game.project` during a normal Bob application build:

```sh
java -jar "$DYNAMO_HOME/share/java/bob.jar" \
  --build-input game.project build
```

The 5×5×5 Cornell grid emits two four-layer/one-layer bricks.
`lightbaker.sample_probe_volume()` interpolates their world-space L1 SH on the
CPU and the reusable probe material combines the result with dynamic Defold
lighting.

PV-050 makes the reusable receiver prefer GPU sampling on adapters that expose
3D RGBA32F textures. It uploads three shared coefficient volumes and evaluates
L1 SH per fragment; unsupported adapters, texture-creation failures, or a
receiver with `prefer_gpu_sampling` disabled retain the CPU path.

## Probe Volume Cut 3 Editor workflow

PV-040 through PV-045 are implemented as an explicit authoring workflow:

- Create a descriptor from **New... > Probe Volume**, then select the source
  collection before baking.
- Open a `.probevolume` for typed collection, bounds/density, transport,
  placement/filtering, contributor, fallback, and preview settings.
- The scene view draws a tone-mapped irradiance field from the baked L1 SH,
  plus bounds, an optional lattice, five optional diagnostic probe classes,
  and a configurable receiver marker sampled with runtime-equivalent
  interpolation. Changing Irradiance Direction or the receiver position updates
  the scene immediately without rebaking. The form reports probe/brick count
  and estimated runtime memory.
- Right-click one or more descriptors and choose **Bake Probe Volume**. Bob's
  progress dialog supplies progress and cancellation. Errors appear in Build
  Errors or the Console.
- Right-click one descriptor and choose **Bake and Show Probe Volume Preview**
  to open its combined irradiance, validity, relocation, and variance image.
- The bake publishes `<name>_probe_preview.png` and
  `<name>_probe_report.json` beside the descriptor. The report includes
  per-probe states, invalid percentage, relocation distances, elapsed time,
  cache hits, brick sizes, receiver irradiance, and runtime-memory estimate.

Probe baking remains explicit by design. A normal Editor build consumes the
last successful `.probevolumec`/`.probebrickc` artifacts and never launches a
long bake unexpectedly. On a fresh checkout—or after changing the grid's brick
count—run **Bake Probe Volume** once before Build.

To manually verify incremental baking, bake once, change a model in only one
multi-atlas batch, and bake again. Open the generated
`*_lightmap_diagnostics.json` files: unchanged atlases should say
`"cache":"hit"`; the affected atlas should say `"cache":"miss"`.

The minimal fixture uses `lightbaker/assets/lightmapped.material`. Add the
reusable controller script to a game object, set its `lightmap` property to
`hash("/fixtures/minimal/minimal.lightmapc")`, and it will assign the compiled
atlas plus each model's UV scale/offset at runtime.

## Cut 3 Editor integration

LB-040 through LB-044 provide the first complete Editor workflow:

- Open a `.lightmap` to edit its collection, atlas, bake, and UV
  settings in a typed form. Atlas fields follow the selected fixed-size or
  texel-density mode, numeric constraints are validated before baking, and
  optional values can be reset to their protobuf defaults. The text view
  remains available for component filters and material overrides.
- Select one or more `.lightmap` resources and choose **Bake Lightmaps**.
- Select one or more source `.glb` resources and choose **Generate Lightmap
  UVs**. This writes sibling `_lightmapped.glb` files without overwriting the
  sources, using a 2048 resolution and four-texel padding in this first pass.
- Select one `.lightmap` and choose **Bake and Show Lightmap Preview** to run
  Bob, print the JSON diagnostics, and open the tone-mapped PNG in the system
  image viewer.

Each bake also publishes the preview beside the descriptor as
`<name>_lightmap_preview.png`. Models can reference this project texture for
immediate Editor Build & Run feedback. The compiled HDR atlas remains the
preferred runtime output when `.lightmapc` is present.

The commands use the Editor's Bob and process APIs, so pending edits are saved,
long-running work has cancellable progress, and build failures appear in Build
Errors. Each Bob bake now emits stable `_lightmap_preview.png` and
`_lightmap_diagnostics.json` artifacts next to the compiled outputs under
`build/default`.

Validate the Editor command without launching the Editor:

```sh
DYNAMO_HOME=/path/to/dynamo_home ./utils/test_editor_plugin.sh
```
