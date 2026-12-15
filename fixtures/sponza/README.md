# Sponza

The source project starts here. For a faster first test, use the
[small Cornell room](../minimal/README.md).

1. Fetch the project libraries. Right-click `sponza.lightmap` and choose
   **Bake Lightmaps**. This refreshes the editor preview and builds the
   HDR lightmap.
2. Right-click `sponza.probevolume` and choose **Bake Probe Volume**.
3. Build and run. Compare the stonework with the moving white sphere,
   especially as it crosses shadowed areas.

The scene uses a 4096 × 4096 atlas with three bounces and an 11 × 5 × 7
probe grid. For quicker iterations, reduce the lightmap samples from 32 to
8 and the probe samples from 96 to 24. Restore those settings before the
final bake. Sponza is one model component, so splitting by model count
still gives one atlas. See `fixtures/traversal` for a multiple-atlas example.

## Why the textures are separate

`main/sponza-avif-hi.glb` has embedded AVIF images. The model component
uses the external PNGs in `pbr/` for its base color, metallic-roughness
and normal maps. `sponza_pbr.material` reconstructs the third normal
component from X and Y. Material 2 has only a base-color texture and uses
the shared material. Keep these bindings when replacing the model.

The bake stores diffuse lighting. Defold's built-in glTF lighting uses
the roughness map to shape live highlights.
The sample's HDR renderer applies exposure and ACES once for the whole scene.
