# Sponza integration fixture

This fixture exercises the full lightbaker path on the high-resolution Sponza
asset already stored in `main/sponza-avif-hi.glb`:

- externally assigned PNG base-color textures for LB-050 material fidelity;
- generated, validated `TEXCOORD_1` geometry;
- a 2048x2048 HDR lightmap with three diffuse bounces and denoising;
- ambient, directional, point, and spot Defold light extraction;
- an 11x5x7 L2 irradiance probe volume with relocation, repair, and filtering;
- GPU 3D-texture probe sampling on a moving solid-white receiver sphere;
- the shared RGBA16F render target, exposure, and ACES tone mapping path.

## Bake and run

1. Select `sponza.lightmap` and choose **Bake Lightmaps**.
2. Select `sponza.probevolume` and choose **Bake Probe Volume**.
3. Build and run the project. `game.project` selects this fixture by default.

The checked-in lightmap preview is only a bootstrap texture. The first
lightmap bake replaces `sponza_lightmap_preview.png` with the reversible HDR
preview encoding used by the Editor material and emits the compiled HDR texture
used at runtime. Rebake after changing extension versions because legacy
tone-mapped preview PNGs cannot be decoded by the new material. The probe bake
must complete before a normal build can package its `.probevolumec` and brick
resources.

The model is a single Defold model component, so LB-052 component-level atlas
partitioning intentionally resolves to one atlas here. Use the traversal
fixture for the explicit multiple-atlas partition test.

The default bake settings favor a useful integration result over a fast smoke
test. For iteration, reduce lightmap samples to 8 and probe samples to 24; for
a final comparison, increase both from their authored 32/96 values.
