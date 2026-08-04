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
- Invalid-probe repair, geometry-aware filtering, and variance warnings.

Exactly one grid mode is valid: all three explicit dimensions with
`cell_spacing = 0`, or zero explicit dimensions with positive spacing. Bounds
must contain three finite values each. PV-021 performs these and the remaining
numeric validations before creating a bake task.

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
-- sample.sh_r, sample.sh_g, sample.sh_b are L1 coefficient vectors.
-- sample.inside and sample.fallback describe the lookup result.
```

`lightbaker/assets/probe_volume_receiver.script` applies those vectors to
`lightbaker/assets/probe_lit.material` each frame. Its model does not need
lightmap UVs. A `.probevolume` may also be attached to a game object as a
data-only component; this keeps the compiled metadata and bricks in the normal
collection build graph without adding per-frame component behavior.

See `fixtures/minimal/minimal.probevolume` for the Cornell-box example.
