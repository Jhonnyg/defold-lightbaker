# Sponza

The source project starts here. For a faster first test, use the
[small Cornell room](../minimal/README.md).

1. Right-click `sponza.lightmap` and choose
   **Bake Lightmaps**. This refreshes the editor preview and builds the
   HDR lightmap.
2. Right-click `sponza.probevolume` and choose **Bake Probe Volume**.
3. Build and run. Compare the stonework with the moving white sphere,
   especially as it crosses shadowed areas.

The scene uses a 2048 × 2048 atlas with three bounces and an 11 × 5 × 7
probe grid. For quicker iterations, reduce the lightmap samples from 32 to
8 and the probe samples from 96 to 24. Restore those settings before the
final bake. Sponza is one model component, so splitting by model count
still gives one atlas. See `fixtures/traversal` for a multiple-atlas example.

## Why the textures are separate

`main/sponza-avif-hi.glb` has embedded AVIF images. The model uses separate
`base_color_*.png` textures so both the baker and the game can read them.
Each material slot binds the lightmap first and the base-color map second.
Keep those bindings when replacing the model.
