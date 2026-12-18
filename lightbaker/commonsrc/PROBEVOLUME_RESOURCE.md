# Probe volume settings

A `.probevolume` file describes where to sample lighting. Bob stores the
results in a `.probevolumec` resource and one or more probe bricks.

## Bake settings

Version 1 keeps probe grid and sampling controls in `settings`. In version 2, the grid
and data layout stay there. Sampling, relocation and filtering move into
[`bake_options`](README.md#lightmap-and-probe-bake-options). Bob converts
either version to the same `ProbeBakeSettings` for the native baker.
The form lets you control the following.

- Collection-root-space bounds.
- Explicit `grid_x/grid_y/grid_z` dimensions or `cell_spacing`.
- Boundary margin, obstruction classification, and relocation.
- Samples, additional diffuse bounces, deterministic seed, and firefly clamp.
- Artistic indirect intensity and color-bleeding saturation.
- SH order 1 (four coefficients/channel) or order 2 (nine/channel).
- Invalid-probe repair, geometry-aware filtering, and variance warnings.

Enable `exclude_direct_emission` when runtime lights represent the scene's mesh emitters.
This skips the direct path from every emissive surface to a probe. Emission reflected from another
surface still contributes. Keep lights that approximate those same mesh emitters in the playable
collection and out of the bake. The default is `false` for scenes lit entirely by baked emission.

Exactly one grid mode is valid: all three explicit dimensions with
`cell_spacing = 0`, or zero explicit dimensions with positive spacing. Bounds
must contain three finite values each. Bob performs these and the remaining
numeric validations before creating a bake task.

`indirect_intensity` and `indirect_saturation` apply the same artistic
baked-light adjustment as their `.lightmap` counterparts before SH projection.
Their neutral values are `1.0`. Matching the values between a lightmap and an
overlapping probe volume keeps static surfaces and dynamic probe receivers
visually coherent; changing either value requires rebaking the probe volume.

## Static sun shadows

The optional top-level `sun_shadow_resolution` field accepts 0 (the default),
128, 256, 512, 1024 or 2048 in both source versions. A nonzero size requires
exactly one directional light. **Bake Probe Volume** fits the map to the full
authored bounds. It traces towards the volume from the sun, including blockers
outside the bounds and respecting alpha masks and shadow exclusions.

Bob stores the map in `<name>_probe_sun.texturec` beside the probe bricks.
The volume owns the texture and shares it across receivers. Linear RGBA8
uses four bytes per texel, with the high and low depth bytes in R and G.
Use nearest filtering and compare before blending the four adjacent samples.

`lightbaker.get_probe_volume(path).sun_shadow` is absent when disabled.
Otherwise it provides `texture`, `resolution`, `radiance` and three vector4 rows
(`u`, `v` and `depth`). Dot each row with the homogeneous world position to get
normalized texture coordinates and receiver depth. The negative normalized
XYZ part of the depth row points toward the sun. Direct sunlight is evaluated
in the receiver shader in mode 1. It is independent of the SH intensity and
the editor's probe preview. Modes 0 and 2 continue to use live direct light.

The sun and shadow casters must stay fixed. Rebuild the volume after changing
them and rebake any affected static lightmaps. Animated objects can receive
shadows, but they do not cast into this map.

## Contributors

`include_component_paths` and `exclude_component_paths` identify static model
components that contribute geometry, shadows, materials, and emissive light.
They use the same canonical collection-relative URLs and segment-aware `*` and
`**` patterns as `.lightmap`. Empty includes select every supported model;
excludes are applied afterward and always win. Dynamic receiver models should
normally be excluded from baked geometry.

The lightmap and probe bakers apply these filters through shared collection traversal
and reuse Defold's existing light components plus Bob's compiled model,
material, and model-component texture data. Probe contributors need positions
and indices, but do not require `TEXCOORD_1` lightmap UVs.

## Runtime policy

`runtime.fallback_irradiance` is linear RGB used when interpolation cannot
produce a value. The outside-volume mode either selects this fallback or clamps
the lookup to the nearest volume edge. `runtime.intensity` scales evaluated SH
and fallback lighting. Bob writes the validated values into compact runtime
metadata. Coefficients, relocation offsets, and validity values live in
independently cached `.probebrickc` Z slabs. The runtime loads those
bricks and performs relocation-aware, validity-filtered CPU interpolation.

The runtime API is:

```lua
local info = lightbaker.get_probe_volume("/level/room.probevolumec")
local sample = lightbaker.sample_probe_volume(
    "/level/room.probevolumec", go.get_world_position())
-- sample.sh_r, sample.sh_g, sample.sh_b contain coefficients 0..3.
-- For L2, sample.sh_*_l2 contain 4..7 and sample.sh_l2_last.xyz
-- contains coefficient 8 for RGB. sample.sh_order selects the layout.
-- sample.inside and sample.fallback describe the lookup result.
```

`lightbaker/assets/probe_volume_receiver.script` applies those vectors to the
Editor-safe `lightbaker/assets/probe_lit.material`. The receiver script switches to GPU sampling
when the device can create RGBA32F 3D textures. L1 requires three textures
and L2 requires seven. The script binds them starting at `texture5`
before it activates the GPU material. Each fragment samples the grid at its
world position and evaluates the coefficients against its world normal.

If binding fails or `prefer_gpu_sampling` is false, the script updates the
CPU material once per frame using the receiver position. Both materials
output linear HDR and work without lightmap UVs.

Attach `.probevolume` to a separate game object with an identity transform
to include the data in a build. The bounds use collection coordinates.
Reference the compiled path on the moving receiver.

## Editor authoring and diagnostics

The form exposes collection, bounds, explicit grid or spacing,
transport, placement, repair/filtering, contributor filters, runtime fallback,
and preview controls. The bounds section reports the resolved probe/brick count
and an estimated runtime memory footprint.

Create one with **New... > Probe Volume**. The supplied template starts with a
10-unit cube and one-unit cell spacing; select its Collection and adjust the
bounds before the first bake.

Select a descriptor in Assets and choose **Bake Probe Volume**. This explicit
operation runs Bob with normal Editor progress and cancellation, then publishes:

- `<name>_probe_preview.png`, containing irradiance, validity, relocation
  distance, and sample-variance panels.
- `<name>_probe_report.json`, containing per-probe placement data plus probe
  count, invalid percentage, relocation statistics, elapsed bake time, cache
  hits, brick sizes, receiver sample, and estimated runtime memory.

The first preview panel evaluates the authored L1 or L2 SH using the selected ambient, axis, or
custom-normal mode. In the scene editor, every usable baked probe is drawn with
an SH-shaded sphere: each sphere vertex evaluates the complete irradiance using its surface
normal, then applies the same 0.35-exposure ACES-style display mapping as the
bundled global HDR pass. This exposes all represented directions at once and avoids the
color quantization used by the earlier point preview. The white-rimmed receiver
sphere uses the runtime's relocation-aware, validity-filtered interpolation and
updates live when its XYZ fields change. The selected direction remains the
normal used by the generated 2D preview and report. Bounds and the density grid
are optional; diagnostic centers identify valid (green), relocated (cyan),
repaired (blue), unusable (red), and high-variance (yellow) probes without
replacing the larger irradiance spheres.

An ordinary Editor build intentionally does not start an expensive bake. It
packages the most recent explicit bake through `.probevolumec`,
`.probebrickc` and any sun shadow `.texturec` build targets. If the descriptor has never been baked, or its
grid now needs a different number of bricks, Build Errors asks the author to
run **Bake Probe Volume** first.

See `examples/cornell/cornell.probevolume` for the Cornell-box example.

An included model can emit light without blocking shadow rays. Add its collection-relative component path to `shadow_exclude_component_paths`, using the same path patterns as the contributor filters. This lets sunlight pass through an emissive sky dome during baking. Radiance rays can still hit the dome.
