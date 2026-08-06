# Minimal lightbaker fixture

The fixture includes an intentionally noisy A/B comparison for LB-051:

- `minimal_oidn.lightmap` uses one sample per texel and OIDN `RTLightmap`.
- `minimal_no_denoise.lightmap` has identical bake settings but disables
  denoising.

In the Editor, select both resources and choose **Bake Lightmaps**. Open
`minimal_oidn_lightmap_preview.png` and
`minimal_no_denoise_lightmap_preview.png` side by side. The diagnostics files
under `build/default/fixtures/minimal/` should report `oidn-rtlightmap` and
`disabled`, respectively.

The original `minimal.lightmap` remains the runtime fixture used by
`minimal.collection` and the automated Bob pipeline test. It is attached to a
separate identity-transform `lightmap_resource` game object as a data-only
component, keeping its compiled metadata and atlas reachable during Build.

The Cornell geometry contains a logo-textured sphere at the front-right and a
tall, narrow white box at the back-left. Both have authored non-overlapping
lightmap UVs; rebake after changing the geometry to refresh the checked-in
preview textures.

## Irradiance-probe fixture (PV-001 through PV-055)

`minimal.collection` also contains a small matte-white sphere named
`probe_receiver`.
It moves across the front of the room and is intentionally excluded from both
static bake inputs. The model uses `probe_lit.material`, and
`probe_volume_receiver.script` samples `/fixtures/minimal/minimal.probevolumec`
at its world position. The descriptor uses `sh_order: 2`, so it exercises all
nine PV-055 coefficients per channel. PV-050 keeps that material Editor-safe,
then switches to `probe_lit_gpu_l2.material` in the running engine when seven
shared RGBA32F 3D coefficient textures are supported. The GPU material evaluates
L2 SH per fragment;
adapters without that support retain the per-frame CPU sampler. Disable the receiver script's
`prefer_gpu_sampling` property to compare both paths manually. The material uses probe-only lighting and a
solid white albedo, making the red/green color bleeding easy to inspect without
double-counting the dynamic lights. Both surface and probe materials output
linear HDR. The project's `hdr.render` performs the 0.35 exposure and
ACES-style tone mapping once after the entire world has been rendered, preserving
bright gradients without applying different display transforms per material.
It therefore demonstrates smooth indirect lighting
without `TEXCOORD_1`. The Editor draws the 5x5x5 grid as SH-shaded spheres: red
and green should appear
on the sphere sides facing the corresponding Cornell walls. The white-rimmed
receiver sphere shows the runtime-equivalent interpolated result.
`minimal.probe_fixture.json` records the probe bounds,
the receiver track, a deliberately invalid point inside the closed static
sphere, and inside/outside pairs for checking thin-wall leakage.

The data-only `.probevolume` component is attached to the separate
`probe_volume` game object at identity transform. Its authored bounds are in
collection-root space, so attaching it to the moving/scaled receiver would
also transform the Editor gizmo and make the preview misleading.

Open `minimal.probevolume` to see the baked SH directly in the collection view.
Large points show tone-mapped irradiance for the selected surface direction;
the outlined point shows the interpolated receiver value. The Cornell fixture
hides the lattice and state diagnostics by default so the red/green spatial
gradient remains legible. Both overlays can be enabled under **Editor Preview**.

The host tool can bake the first temporary probe dataset and a tiled Z-slice
preview with:

```sh
./lightbaker/plugins/bin/arm64-macos/lightmap-bake \
  --bake-probes fixtures/minimal/minimal.gltf \
  --output build/minimal.probevol \
  --preview build/minimal-probes.png \
  --diagnostics build/minimal-probes.json \
  --bounds-min -1.5,0.3,-3.5 \
  --bounds-max 1.5,3.3,-0.5 \
  --grid 5,5,5 --margin 0.1 --samples 64 --bounces 2 --seed 1 \
  --ambient 1,1,1,0.03 \
  --point -0.069322,3.280913,-1.976472,1,1,0.7019608,3,8
```

PV-003 stores the result as versioned binary `ProbeVolumeData`. The completed
first-cut output contains normalized cosine-convolved, world-space L1
irradiance. The coefficients store `irradiance/pi`, matching Defold materials
that multiply diffuse lighting directly by albedo. A bake always captures
direct light; `--bounces` selects the number of additional diffuse-indirect
bounces. Invalid samples are repaired from lattice neighbors and a
visibility-aware 3D filter smooths the result without crossing detected
geometry.

Inspect an output with
`lightmap-bake --inspect-probe-volume build/minimal.probevol`. The inspector
reports lighting energy, valid/relocated/repaired counts, initial obstruction
counts, relocation failures, sample variance, and filter visibility rays. The
four vertically stacked preview panels are irradiance, validity, relocation
distance, and sample variance. The focused
`fixtures/schema/obstructed_probe_request.textproto` fixture places one probe
inside a closed cube and two directly on its surface.

Compile the complete Bob probe pipeline with:

```sh
DYNAMO_HOME=/path/to/dynamo_home ./utils/test_pipeline_plugin.sh
```

The verifier emits `minimal.probevolumec`, two `.probebrickc` resources, and
`minimal_probe_diagnostics.json` in its temporary build tree. The first run
reports per-brick cache misses; an unchanged second run reports hits. The
descriptor is attached to the separate identity game object as a data-only
component, making
the compiled volume and its bricks reachable from the normal collection graph:

```sh
java -jar "$DYNAMO_HOME/share/java/bob.jar" \
  --build-input game.project build
```

For the Cut 3 Editor workflow, open `minimal.probevolume` to see the typed
settings and bounds/density/receiver gizmos. Right-click it and choose **Bake
Probe Volume** before the first project build. This publishes
`minimal_probe_preview.png` and `minimal_probe_report.json` beside the
descriptor and makes the `.probevolumec` plus two `.probebrickc` artifacts
available to normal Editor builds. **Bake and Show Probe Volume Preview** opens
the four-panel image. Change **Irradiance Direction** to inspect ambient, an
axis, or a custom normal; move the Receiver X/Y/Z fields to inspect a different
point in the generated report and scene marker.
