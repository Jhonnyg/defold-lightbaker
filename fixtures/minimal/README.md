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
