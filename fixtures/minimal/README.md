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
`minimal.collection` and the automated Bob pipeline test.

The Cornell geometry contains a logo-textured sphere at the front-right and a
tall, narrow white box at the back-left. Both have authored non-overlapping
lightmap UVs; rebake after changing the geometry to refresh the checked-in
preview textures.

## Irradiance-probe fixture (PV-001/PV-002)

`minimal.collection` also contains a small blue sphere named `probe_receiver`.
It moves across the front of the room and is intentionally excluded from
`minimal.lightmap`, making it a reference receiver for the future probe-volume
runtime. `minimal.probe_fixture.json` records the initial 5x5x5 probe bounds,
the receiver track, a deliberately invalid point inside the closed static
sphere, and inside/outside pairs for checking thin-wall leakage.

The host tool can bake the first temporary probe dataset and a tiled Z-slice
preview with:

```sh
./lightbaker/plugins/bin/arm64-macos/lightmap-bake \
  --bake-probes fixtures/minimal/minimal.gltf \
  --output build/minimal.probevol \
  --preview build/minimal-probes.png \
  --bounds-min -1.5,0.3,-3.5 \
  --bounds-max 1.5,3.3,-0.5 \
  --grid 5,5,5 --samples 64 --bounces 2 --seed 1 \
  --ambient 1,1,1,0.03 \
  --point -0.069322,3.280913,-1.976472,1,1,0.7019608,3,8
```

PV-003 stores the result as versioned binary `ProbeVolumeData`. The current
output is order-zero SH containing average incoming RGB radiance. PV-009 will
add the final L1 projection without changing the message. Inspect an output
with `lightmap-bake --inspect-probe-volume build/minimal.probevol`.
