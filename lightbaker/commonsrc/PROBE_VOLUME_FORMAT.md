# Probe-volume interchange

`lightbaker_ddf.proto` defines two versioned messages.

- `ProbeBakeRequest` embeds the existing `BakeScene` and probe settings.
  The first brick may also request a `sun_shadow` with the full receiver bounds
  and resolution. The host reuses the scene's directional light and casters.
- `ProbeVolumeData` is the host result that Bob packages for the game.
  Its optional `sun_shadow` contains three affine projection rows, linear RGB
  radiance and row-major UNORM16 depth with the high byte first. Unoccluded
  texels store 65535. Rows advance in texture V order. The map is independent
  of the per-probe visibility cube faces and the SH coefficients.

Version 1 uses an axis-aligned, X-fastest regular grid. Authors specify either
three explicit dimensions or a maximum cell spacing. A boundary margin is
applied before the inclusive end points are generated. Every `ProbeData`
contains a nominal grid position, a relocation offset, final validity, initial
validity, and real
spherical-harmonic coefficients. Coefficients are color-major: all red
coefficients, followed by green and blue. The coefficient count for each color
is `(sh_order + 1)^2`.

L1 emits `sh_order = 1` and twelve coefficients. For each color channel the
order is `[L00, L1x, L1y, L1z]`, using the orthonormal real basis

```
Y00 = 0.2820947918
L1x = 0.4886025119 * world_direction.x
L1y = 0.4886025119 * world_direction.y
L1z = 0.4886025119 * world_direction.z
```

The stored coefficients are normalized diffuse irradiance (`irradiance/pi`),
not raw incoming radiance. Defold's diffuse materials multiply lighting
directly by albedo, so this convention includes the Lambert `1/pi` term in the
baked data and matches the surface-lightmap integrator. The host projects
uniformly distributed sphere samples, then applies normalized clamped-cosine
factors `1` to L0 and `2/3` to L1. Runtime evaluation uses the same basis with
a world-space receiver normal. A direct sample is always evaluated;
`max_bounces` is the number of additional diffuse-indirect bounces.

The baker optionally emits `sh_order = 2` and twenty-seven coefficients. It
appends `[L2xy, L2yz, L2zz, L2xz, L2xx-yy]` to every channel:

```
L2xy    = 1.0925484306 * x * y
L2yz    = 1.0925484306 * y * z
L2zz    = 0.3153915653 * (3*z*z - 1)
L2xz    = 1.0925484306 * x * z
L2xx-yy = 0.5462742153 * (x*x - y*y)
```

The L2 band uses the normalized clamped-cosine factor `1/4`. Consumers must
reject unsupported orders rather than inferring a layout from byte length.

The baker uses an Embree closest-point query for exact surface clearance and a
deterministic spherical ray set for backface classification. A probe is inside
geometry only when at least `backface_threshold` of all classification rays
first hit backfaces; a lone thin wall therefore cannot classify the point as
inside. It searches for a valid point within `max_relocation_distance`.
The nominal position never changes: the actual trace origin is
`grid_position + relocation_offset`. A successfully moved probe has final
validity `PROBE_VALIDITY_RELOCATED`, while `initial_validity` records whether
the nominal position was inside or too close. Unusable probes contain zero
radiance and use `PROBE_VALIDITY_NO_VALID_RELOCATION`.

The repair pass can replace a still-unusable probe from usable 26-connected lattice
neighbors. Such probes use `PROBE_VALIDITY_REPAIRED` while preserving their
obstructed `initial_validity`. The subsequent six-neighbor filter accepts only
neighbors connected by an unobstructed segment. Repair/filter iteration counts
and strength are stored with the output for reproducibility.

`sample_variance` is the unbiased variance of sampled incoming luminance at a
probe (before lattice filtering). The output stores aggregate variance counts,
and the diagnostics writer exports the per-probe values to deterministic JSON. Its PNG preview
contains four vertically stacked slice atlases in this order: ambient SH
irradiance, validity, relocation distance, and sample variance. If
`--diagnostics` is omitted, the JSON path is derived from the binary output as
`<output-stem>_diagnostics.json`.

The host accepts binary requests and text-format requests for fixtures and
debugging. Production producers should use deterministic binary protobufs.
