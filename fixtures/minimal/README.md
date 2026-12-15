# Cornell room

This small scene uses a lightmap for the room and probes for a white sphere
that moves between the red and green walls. The sphere is excluded from
both bakes so it never leaves a fixed shadow.

1. In the source project, choose `minimal.collection` as the main collection.
2. Right-click `minimal.lightmap` and choose **Bake Lightmaps**.
3. Right-click `minimal.probevolume` and choose **Bake Probe Volume**.
4. Build and run. Look for red and green light on opposite sides of the
   moving sphere. The light on the walls should stay still.

## Check the probes

Open `minimal.probevolume`. The 5 × 5 × 5 grid shows the light available
in the room. The outlined point previews the value between probes.
Turn on the grid and diagnostics under **Editor Preview** to inspect
placement. The bake also writes `minimal_probe_preview.png` and
`minimal_probe_report.json` alongside the volume.

The `probe_volume` and `lightmap_resource` game objects keep the resources
in the build. They stay at the origin. Only `probe_receiver` moves.
Its controller uses GPU sampling when supported. Clear `prefer_gpu_sampling`
on the receiver script to compare with CPU lighting at the object's center.
The white test material keeps dynamic specular highlights. Set `probe_params.y`
to 1 to try an authored base color instead.

## Compare noise reduction

Select `minimal_oidn.lightmap` and `minimal_no_denoise.lightmap` together
and choose **Bake Lightmaps**. Both use one sample per texel to make the
difference easy to see. Compare their `_lightmap_preview.png` files.
The diagnostics in `build/default/fixtures/minimal/` identify the active
filter. These two bakes leave the running scene's `minimal.lightmap` alone.

## Try changing lights

[`minimal.surfacegi`](minimal.surfacegi) puts the point light into adjustable
group A. Follow the [Surface GI guide](../../tools/lightmap-bake/SURFACE_TRANSFER.md)
to bake the room for DRP. The sample's own HDR renderer displays the lightmap
and probes and does not load the `.giz` package.
