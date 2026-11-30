# `.probevolume` authoring resource

PV-020 defines `ProbeVolumeDesc`, the versioned source resource consumed by the
Cut 2 Bob and runtime pipeline. It is separate from `ProbeVolumeData`, which is
the host baker's sampled output.

## Shared bake settings

The descriptor embeds `ProbeBakeSettings` from `lightbaker_ddf.proto` rather
than defining another placement or transport message. This keeps the
authoring resource and `ProbeBakeRequest` aligned. It covers:

- Collection-root-space bounds.
- Explicit `grid_x/grid_y/grid_z` dimensions or `cell_spacing`.
- Boundary margin, obstruction classification, and relocation.
- Samples, additional diffuse bounces, deterministic seed, and firefly clamp.
- Artistic indirect intensity and color-bleeding saturation.
- SH order 1 (four coefficients/channel) or order 2 (nine/channel).
- Invalid-probe repair, geometry-aware filtering, and variance warnings.

Set `settings.exclude_direct_emission = true` when runtime lights represent the scene's mesh emitters.
This skips the direct path from every emissive surface to a probe. Emission reflected from another
surface still contributes. Keep lights that approximate those same mesh emitters in the playable
collection and out of the bake. The default is `false` for scenes lit entirely by baked emission.

Exactly one grid mode is valid: all three explicit dimensions with
`cell_spacing = 0`, or zero explicit dimensions with positive spacing. Bounds
must contain three finite values each. PV-021 performs these and the remaining
numeric validations before creating a bake task.

`indirect_intensity` and `indirect_saturation` apply the same artistic
baked-light adjustment as their `.lightmap` counterparts before SH projection.
Their neutral values are `1.0`. Matching the values between a lightmap and an
overlapping probe volume keeps static surfaces and dynamic probe receivers
visually coherent; changing either value requires rebaking the probe volume.

## Contributors

`include_component_paths` and `exclude_component_paths` identify static model
components that contribute geometry, shadows, materials, and emissive light.
They use the same canonical collection-relative URLs and segment-aware `*` and
`**` patterns as `.lightmap`. Empty includes select every supported model;
excludes are applied afterward and always win. Dynamic receiver models should
normally be excluded from baked geometry.

PV-022 through PV-024 apply these filters through shared collection traversal
and reuse Defold's existing light components plus Bob's compiled model,
material, and model-component texture data. Probe contributors need positions
and indices, but do not require `TEXCOORD_1` lightmap UVs.

## Runtime policy

`runtime.fallback_irradiance` is linear RGB used when interpolation cannot
produce a value. The outside-volume mode either selects this fallback or clamps
the lookup to the nearest volume edge. `runtime.intensity` scales evaluated SH
and fallback lighting. PV-029 emits the validated values into compact runtime
metadata. Coefficients, relocation offsets, and validity values live in
independently cached `.probebrickc` Z slabs. PV-030 and PV-031 preload those
bricks and perform relocation-aware, validity-filtered CPU interpolation.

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
Editor-safe `lightbaker/assets/probe_lit.material`. PV-050 makes the script
switch to an L1 or L2 GPU material at runtime when the adapter supports shared
RGBA32F 3D textures. L1 uses three grids; L2 uses seven, adding three grids for
coefficients 4..7 and one RGB grid for coefficient 8. Keeping `sampler3D` out of the model's
authored material also avoids the Defold 1.13.2 Editor preview reflection error
for `GL_SAMPLER_3D`. At runtime the model binds those sampler units through its
`texture1` onward overrides before activating the matching GPU
material; a failed bind retains the CPU material. Each voxel stores one color
channel's `[L00, L1x, L1y, L1z]` vector; the shader trilinearly samples the
three grids at each fragment's world position and evaluates SH against its
world normal. Grid texels are prepared through the existing validity- and
relocation-aware sampler before upload. Set `prefer_gpu_sampling` to false for
debug comparisons. If 3D textures or RGBA32F are unavailable—or texture
creation fails—the script updates the original CPU-interpolated constants each
frame. Its model does not need lightmap UVs. All probe materials output linear
HDR lighting. `lightbaker/assets/hdr.render` draws the world into a float render
target and applies exposure plus ACES tone mapping once with the bundled
fullscreen model. Configure the default multiplier with `lightbaker.exposure`
in `game.project`, or post `set_exposure` to `@render:` at runtime. A
`.probevolume` may also be attached to a game object as a
data-only component; this keeps the compiled metadata and bricks in the normal
collection build graph without adding per-frame component behavior. Because
Cut 2 stores bounds in collection-root space and emits an identity volume
transform, attach that data-only component to an identity-transform game
object. Receiver objects should only reference the compiled resource.

## Editor authoring and diagnostics

PV-040 through PV-045 register `.probevolume` as a typed Editor component
resource. The form exposes collection, bounds, explicit grid or spacing,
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
packages the most recent explicit bake through `.probevolumec` and
`.probebrickc` build targets. If the descriptor has never been baked, or its
grid now needs a different number of bricks, Build Errors asks the author to
run **Bake Probe Volume** first.

See `fixtures/minimal/minimal.probevolume` for the Cornell-box example.

An included model can emit light without blocking shadow rays. Add its collection-relative component path to `shadow_exclude_component_paths`, using the same path patterns as the contributor filters. This lets sunlight pass through an emissive sky dome during baking. Radiance rays can still hit the dome.
