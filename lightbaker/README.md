# Defold Lightbaker extension

This directory is the distributable Defold extension root. Its layout follows
the conventions used by the official Spine and Rive integrations:

- `ext.manifest` and `src/` contain the runtime extension.
- `commonsrc/lightbaker_ddf.proto` is the shared Bob-to-host bake-scene schema.
- `commonsrc/lightmap_ddf.proto` is the author-facing `.lightmap` source schema.
- `commonsrc/probevolume_ddf.proto` is the author-facing `.probevolume` schema.
- `plugins/bin/<host-platform>/` receives the host-side baker executable and
  dependency licenses.
- `plugins/share/pluginLightbakerExt.jar` contains the Bob pipeline plugin.
- `lightbaker.editor_script` contributes lightmap and probe-volume bake, UV,
  preview, and report commands; `editor/src/` registers typed `.lightmap` and
  `.probevolume` resources plus probe scene diagnostics.

The runtime extension registers compact `.lightmapc`, `.probevolumec`, and
`.probebrickc` resources. It exposes `lightbaker.get()`,
`lightbaker.get_probe_volume()`, `lightbaker.sample_probe_volume()`, and the
PV-050 coefficient-buffer API used by the reusable GPU receiver.
Baking is a host build operation and tinygltf, xatlas, Embree, and OIDN are
packaged only with the host executable, never with the game runtime.

Build the current host tool from the project root:

```sh
./utils/build_host_tool.sh
```

Verify the packaged executable:

```sh
./lightbaker/plugins/bin/arm64-macos/lightmap-bake --self-test
```

Replace `arm64-macos` with the host platform printed by the build script.

The First Cut host executable provides these stages:

- `--inspect-glb` flattens the static scene and reports geometry statistics.
- `--generate-uv` uses xatlas to write a GLB with a packed `TEXCOORD_1` set.
- `--validate-uv` detects missing UVs, zero-area UV triangles, and texel-space
  chart overlap.
- `--bake` rasterizes a UV-space G-buffer, traces direct and indirect diffuse
  visibility through Embree, post-processes the atlas, and writes HDR and PNG.

`utils/test_first_cut.sh` exercises the complete host pipeline on the minimal
fixture and verifies that two identical bakes are byte-for-byte deterministic.

LB-020 begins Cut 2 with versioned `.lightmap` resources. The minimal and
Sponza examples live at `fixtures/minimal/minimal.lightmap` and
`main/main.lightmap`. LB-021 registers a cacheable Bob builder.

LB-022 recursively traverses referenced and embedded game objects and nested
collections, evaluates hierarchy/component world transforms, and applies the
segment-aware include/exclude filters. LB-023 extracts point, directional,
spot, and ambient light component instances using the engine's existing `Data`
format and normalization rules. LB-024 parses Bob's compiled `Rig.MeshSet`
outputs and maps imported PBR factors, emissive properties, alpha settings and
double-sided state into the bake interchange material. LB-050 resolves
base-color and emissive images from each Defold model component's per-slot
texture assignments (or an explicit `.lightmap` override), decodes them to the
bake interchange, and samples UV0 during indirect lighting and alpha-mask
visibility. Imported glTF images are retained as metadata but are not treated
as runtime textures unless the model component assigns the image resource.
The minimal fixture demonstrates this path on its `TexturedSphere` material
slot: `minimal.model` assigns Defold's built-in logo to `base_color`, and the
sphere's sample material uses the same UV0 texture at runtime. Rebaking
`fixtures/minimal/minimal.lightmap` therefore includes the logo colors in
direct and bounced lighting without relying on an embedded glTF image.
LB-051 feeds the linear HDR atlas through OIDN 2.4.1's dedicated `RTLightmap`
filter before chart dilation. A `denoise_iterations` value of zero disables
denoising; any positive value enables one OIDN pass and controls the UV-aware
bilateral fallback passes. Host diagnostics report `oidn-rtlightmap`,
`bilateral-fallback`, or `disabled` so degraded bakes are visible.
The minimal fixture includes `minimal_oidn.lightmap` and
`minimal_no_denoise.lightmap` for a controlled one-sample A/B preview.

PV-003 adds versioned `ProbeBakeRequest` and `ProbeVolumeData` messages to the
existing bake interchange. Requests embed `BakeScene`, so Defold lights,
textures, materials, transforms, and canonical ordering remain shared with the
lightmap pipeline. PV-004 moves Embree geometry, material/alpha sampling,
visibility, direct-light evaluation, and recursive transport into a shared
`SceneIntegrator`. Probe requests therefore do not require `lightmap_uv` or
`TEXCOORD_1`; only surface-lightmap rasterization does. The precise V1 layout
is documented in `commonsrc/PROBE_VOLUME_FORMAT.md`.
PV-005 resolves an inclusive uniform lattice from explicit dimensions or cell
spacing and applies a configurable boundary margin. PV-006 combines Embree
nearest-surface distance with deterministic backface visibility classification.
PV-007 relocates obstructed probes within a bounded search while preserving
their logical positions; the output stores both offsets and initial/final
validity. `--inspect-probe-volume` reports the resulting validity counts.
PV-008 samples incoming direct radiance from the existing ambient,
directional, point, spot, emissive, and shadow paths. PV-009 projects that
radiance into a documented real L1 basis and analytically applies the
normalized cosine kernel, producing twelve color-major diffuse-irradiance
coefficients per probe. The stored irradiance is divided by pi so Defold's
direct albedo multiplication matches the surface-lightmap convention.
PV-010 treats `max_bounces` as additional diffuse-indirect bounces and reuses
the lightmap integrator's material, texture, alpha, emissive, seed, and
firefly-clamp behavior. PV-011 repairs unusable lattice points from neighboring
samples before running a visibility-aware 3D filter. PV-012 adds deterministic
JSON diagnostics and a four-panel irradiance/validity/relocation/variance PNG.
PV-020 defines a versioned `.probevolume` authoring resource. It selects a
collection, embeds the existing probe bake settings, filters static contributor
component paths, and defines outside-volume fallback/runtime intensity policy.
PV-021 through PV-029 compile it through shared collection, light, model,
material, and texture extraction; split its Z lattice into independently
cached four-layer bricks; invoke the host with one-layer brick borders; and emit
versioned float32 L1 payloads, combined diagnostics, and runtime metadata.
PV-030 and PV-031 register the native resources and perform relocation-aware,
validity-filtered CPU interpolation with fallback or edge clamping. PV-032 adds
the reusable probe receiver controller and textured model material. Its shader
evaluates three world-space L1 SH vectors while retaining Defold's dynamic
ambient and direct lighting. The Cornell example is
`fixtures/minimal/minimal.probevolume`.
PV-040 through PV-045 add the complete Editor authoring pass. `.probevolume`
has a typed settings form, is a buildable data-only component after an explicit
bake, and draws its bounds, density lattice, placement states, variance
warnings, and receiver marker in the scene. **Bake Probe Volume** publishes a
combined `_probe_preview.png` and `_probe_report.json`; **Bake and Show Probe
Volume Preview** opens the four-panel preview. Ambient, six axis directions,
and a custom normal can drive the SH irradiance panel. The report includes
per-probe data, cache/brick statistics, invalid ratio, bake time,
runtime-memory estimate, and the receiver preview sample.
The scene overlay renders each probe as a batched, low-poly sphere whose surface
evaluates the full L1 SH response. A white-rimmed sphere shows the interpolated
receiver sample; the smaller optional center markers retain placement and
variance diagnostics.
PV-050 adds three shared RGBA32F 3D textures containing the R/G/B L1 vectors.
The receiver shader maps fragment world positions to voxel centers and uses
hardware trilinear filtering before evaluating SH. The authored model keeps an
Editor-safe CPU material; the receiver switches to the `sampler3D` material
only in the running engine after capability checks. The controller falls back
to PV-031 CPU interpolation when 3D textures are unavailable or when its
`prefer_gpu_sampling` property is disabled.
PV-055 adds an opt-in L2 tier selected with `settings.sh_order: 2`. It projects,
filters, bricks, interpolates, previews, and shades nine real SH coefficients
per RGB channel. L1 remains the default and retains its three-texture GPU
layout; L2 uses seven coefficient textures and a dedicated runtime material
for stronger directional fidelity at roughly 2.25x the coefficient storage.
The bundled `hdr.render` keeps surface lightmaps, probes, dynamic lights, and
albedo evaluation linear in an `RGBA16F` render target (`RGBA32F` and LDR are
fallbacks), then applies the configured exposure and ACES display transform in
one fullscreen pass. Add `render = /lightbaker/assets/hdr.renderc` under
`[bootstrap]`, include one `tone_mapping.model` component in the collection,
and set `[lightbaker] exposure = 0.35`. Runtime changes can use
`msg.post("@render:", "set_exposure", { exposure = value })`.
LB-052 adds component-level multi-atlas partitioning through
`atlas.max_models_per_atlas`. The canonical model order is split into stable
batches, but every host bake retains all scene geometry for visibility. Atlas
zero keeps `_lightmap.texturec`; later textures and previews use indexed names
such as `_lightmap_1.texturec` and `_lightmap_1_preview.png`.
LB-053 exposes those atlas groups as `lightbaker.get(...).batches`. The native
resource retains every texture and the reusable controller applies mappings in
atlas order. Its UV transform is an instance vertex attribute rather than a
uniform, allowing single-render-item models with matching mesh/material/atlas
state to instance. Multi-render-item components use a correct uniform fallback
and do not instance when their transforms differ. The legacy flat Lua fields
continue to mirror atlas zero.
LB-054 caches each assembled atlas independently under the active Bob build
directory's `.lightbaker-cache`. The key includes the serialized scene and the
packaged host binaries. Entry publication is atomic and cross-process locked,
allowing interrupted jobs to resume and trusted CI workers to exchange the
project-local cache through their normal cache/artifact facility. Set
`LIGHTBAKER_FORCE_REBAKE=1` to replace entries or
`LIGHTBAKER_CACHE_DISABLE=1` to bypass caching. The generated diagnostics name
the cache result and content key.
LB-025 adds all traversed source resources and all
compiled model-descriptor dependencies to the cacheable lightmap task.

LB-026 through LB-028 flatten that data into the existing `BakeScene` protobuf,
invoke the host's `--bake-scene` mode, compile its HDR through Defold's texture
generator, and emit `.lightmapc` metadata plus `_lightmap.texturec`. Cut 3 also
retains the host's `_lightmap_preview.png` and `_lightmap_diagnostics.json`
build artifacts. LB-029
registers the native metadata resource and retains its texture dependency.
LB-030 adds `lightbaker.get()` and a reusable controller script; LB-031 provides
the reusable lightmapped model material; LB-032 validates and packages each
host executable together with its dependency licenses.

Build a lightmap explicitly with Bob:

```sh
java -jar "$DYNAMO_HOME/share/java/bob.jar" \
  --build-input fixtures/minimal/minimal.lightmap build
```

Attach a `.lightmap` to an identity-transform game object as a data-only
component to make its metadata and atlas reachable from an application build.
The supplied Cornell fixture does this, so `game.project` is sufficient:

```sh
java -jar "$DYNAMO_HOME/share/java/bob.jar" \
  --build-input game.project build
```

Attach `lightbaker/assets/lightmap_controller.script`, set its `lightmap` hash
to the compiled path (for example
`/fixtures/minimal/minimal.lightmapc`), and use
`lightbaker/assets/lightmapped.material` on included models. The controller
sets `texture0` and `lightmap_scale_offset` for every metadata mapping. Models
are grouped by shared atlas texture; they still require compatible model
materials and render state for Defold to combine their draw work.

In the Editor, `.lightmap` resources have a typed settings form for the
collection, atlas, bake, and UV policy. Ambient illumination is authored with
Defold Ambient Light components in the collection. The atlas controls follow
the selected sizing mode, invalid values are reported before baking, and reset
buttons restore protobuf defaults. Component filters and material overrides
remain editable in the text view. The Assets context menu
provides **Bake Lightmaps**, **Generate Lightmap UVs** for selected GLBs, and
**Bake and Show Lightmap Preview** for one descriptor. Generated UV geometry is
written to a sibling `_lightmapped.glb`; the source is never overwritten. A
bake also copies its HDR-preview atlas beside the descriptor as
`<name>_lightmap_preview.png`, allowing a model texture slot to show the latest
bake in the Editor build while the compiled HDR runtime path remains available.
The PNG reversibly encodes exposure-scaled irradiance. Bundled preview materials
decode it, apply albedo, and then use the same ACES curve as the runtime, keeping
the nonlinear display-transform order consistent. The runtime controller turns
off preview decoding when it installs the compiled HDR texture. Set
`lightbaker.exposure` to `0.35` to match the fixed Editor preview exposure.
Custom lightmapped materials can include
`/lightbaker/assets/lightmap_display.glsl`, default
`lightmap_display_params.x` to `1`, and let the controller switch it to `0`.
Preview PNGs made by older versions must be rebaked for this encoding.
The Bake section also exposes `Indirect Intensity` and `Indirect Saturation`.
Their neutral values are both `1.0`; larger values provide an intentional GI
and color-bleeding boost without altering direct illumination. The Sponza
fixture demonstrates a moderate `2.0` intensity and `1.15` saturation boost.
The probe-volume Transport section exposes matching controls, applied before
SH projection. Use the same values for overlapping static lightmaps and dynamic
probe receivers.

For probe volumes, open `fixtures/minimal/minimal.probevolume` to edit its typed
settings. Right-click it and select **Bake Probe Volume** before the first
normal project build. The explicit bake is cancellable through the Editor
progress UI; subsequent project builds package the baked metadata and bricks
without rebaking GI. Use **Bake and Show Probe Volume Preview** for the
irradiance/validity/relocation/variance panels. The scene view refreshes with
the latest color-coded probe states and receiver marker.

Package the current host after building it:

```sh
./utils/package_host_artifact.sh
```

This creates a reproducible ZIP, `.sha256` file, and JSON sidecar under
`build/releases`. LB-056's **Build lightbaker release artifacts** workflow runs
that packaging on all five supported editor hosts and assembles
`defold-lightbaker-<version>.zip`. It is manually dispatched and requires a
Defold SDK archive URL and checksum through the workflow inputs or the
`DEFOLD_SDK_URL`/`DEFOLD_SDK_SHA256` secrets or repository variables. Download
and inspect the resulting
`defold-lightbaker-release` workflow artifact before publishing it.

Build and verify the pipeline plugin with:

```sh
DYNAMO_HOME=/path/to/dynamo_home ./utils/test_pipeline_plugin.sh
DYNAMO_HOME=/path/to/dynamo_home ./utils/test_editor_plugin.sh
```
