# Two-room gallery

Watch the white sphere travel from the sunlit entrance through the arch and
into the cooler light under the skylight. Press **Space** from the entrance
to send a ball through the arch and watch it bounce back.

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
| **Right drag** | Look around. Aim the center crosshair and press Space to shoot. |
| **W A S D** and **Q E** | Fly, strafe, descend and rise. Use V to return to a preset. |
| **Ball mode** or **B** | Switch between the moving sphere tour and physics balls. Returning to the tour clears the balls. |
| **Shoot** or **Space** | Launch a ball straight ahead. Space also enters ball mode from the tour. |
| **Click in the room** | Aim and launch in ball mode, or switch views during the tour. |
| **View** or **V** | Cycle through the entrance, windows and skylight cameras. |
| **Clear** or **R** | Remove the balls while keeping the current camera. |

The newest 24 balls stay in the room. They bounce off each other and the
gallery mesh. Invisible panes keep them inside the windows and skylight.

Each ball samples the baked probes as it moves. Near the floor and walls,
the nearest edge of the volume supplies the light. The balls receive the
room's lighting without casting new shadows or changing the bake.

## What to look for

- The window shadows and the light on the oak bench, prints and sculptures
  come from one lightmap. The sun shines through real openings in the mesh.
  A cool point light adds fill just under the skylight.
- The sphere uses the same model and movement script as the Cornell box.
  It samples one probe volume across both rooms and stays out of both bakes.
  Its color changes as it moves, while the shadows on the floor stay fixed.
- Open `gallery.probevolume` to inspect the grid. Try moving the preview
  point from the entrance through the arch to the far end of the sphere's
  path at `(-1.22, 1.23, -3.64)`.

To see how the two bakes work together, change the color of the
`skylight` light, then bake both resources again.
