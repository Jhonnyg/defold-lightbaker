# Two-room gallery

Fly through the gallery and shoot balls through the arch. Watch each ball
pick up warm light near the windows and cooler light under the skylight.

## Run in Defold

1. Open `game.project`, fetch libraries for Vantage 0.4.0, and set **Bootstrap → Main Collection** to
   [`gallery.collection`](gallery.collection).
2. In `examples/gallery`, right-click `gallery.lightmap` and choose **Bake Lightmaps**.
3. Right-click `gallery.probevolume` and choose **Bake Probe Volume**.
4. Build and run. To try the other example, choose [the Cornell box](../cornell/cornell.collection)
   as the main collection.

The editor starts with neutral lighting and displays the generated preview
after you bake. The preview and probe report stay local to your checkout.

If you build with Bob, add `--settings examples/gallery/gallery.settings` to
your build command from the project root to leave `game.project` unchanged.

## Play with the lighting

| Control | Action |
| --- | --- |
| **Right drag** | Look around. |
| **W A S D** and **Q E** | Fly, strafe, descend and rise. |
| **Left-click in the room** | Shoot a ball toward the pointer. |
| **Shoot** or **Space** | Launch a ball straight ahead. |
| **Clear** or **R** | Remove the balls while keeping the current camera. |

The newest 24 balls stay in the room. They bounce off each other and the
gallery mesh. Invisible panes keep them inside the windows and skylight.

Each ball samples bounced light from the probes. The same probe bake makes
one 1024 x 1024 shadow map for the fixed sun. The ball shader checks which
parts of the surface can see the sun through the windows. The balls receive
shadows from the room and do not cast new shadows.

## What to look for

- The window shadows and the light on the oak bench, prints and sculptures
  come from one lightmap. The sun shines through real openings in the mesh.
  A cool point light adds fill just under the skylight.
- Shoot a ball across the window beams. Watch the bright side disappear as
  it passes behind a window frame. The ball still picks up color from the room.
- To compare the probe lighting alone, set **Sun Shadow Resolution** to 0 in
  `gallery.probevolume`, rebake the volume and run again. Restore 1024 and
  rebake to re-enable sunlight.
- Open `gallery.probevolume` to inspect the grid. Try moving the preview
  point from the entrance through the arch to the second room at `(-1.22, 1.23, -3.64)`.

To change the sunlight, rotate the `sun` game object and rebake both the
lightmap and the probe volume. For live sun rotation and bounce, see
[Surface GI with DRP](../../tools/lightmap-bake/SURFACE_TRANSFER.md).
