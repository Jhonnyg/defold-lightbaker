# Cornell box

In `game.project`, set **Bootstrap → Main Collection** to
[`cornell.collection`](cornell.collection). The room,
box and textured sphere share a lightmap. The moving white sphere samples
the probe grid and stays out of both bakes.

1. Right-click `cornell.lightmap` and choose **Bake Lightmaps**.
2. Right-click `cornell.probevolume` and choose **Bake Probe Volume**.
3. Build and run. The white sphere should pick up red light near one wall
   and green light near the other. The lighting on the room should stay still.

The editor shows neutral lighting until you bake, then automatically
displays `cornell_lightmap_preview.png`. When the game runs, the
lightmap controller binds the HDR atlas from the same bake. If you change
the room or the lights, bake both resources again.

## Check the probes

Open `cornell.probevolume`. The 5 × 5 × 5 grid shows the light available
in the room. The outlined point previews the value between probes.
Turn on the grid and diagnostics under **Editor Preview** to inspect
placement. The bake also writes `cornell_probe_preview.png` and
`cornell_probe_report.json` alongside the volume.

The `probe_volume` and `lightmap_resource` game objects keep the resources
in the build. They stay at the origin. Only `probe_receiver` moves.
Its controller uses GPU sampling when supported. Clear `prefer_gpu_sampling`
on the receiver script to compare with CPU lighting at the object's center.
The white test material keeps dynamic specular highlights. Set `probe_params.y`
to 1 to try an authored base color instead.

## Compare noise reduction

The [denoising tests](../../utils/testdata/denoising/) use this room with the same seed,
256 × 256 atlas and one sample per texel. Select both `.lightmap` files
there and choose **Bake Lightmaps**. Compare the two previews to see the
effect of the filter. These tests leave the playable room's bake untouched.

## Try changing lights

[`cornell.surfacegi`](cornell.surfacegi) puts the point light into adjustable
group A. Follow the [Surface GI guide](../../tools/lightmap-bake/SURFACE_TRANSFER.md)
to bake the room for DRP. The sample's own HDR renderer displays the lightmap
and probes and does not load the `.giz` package.
