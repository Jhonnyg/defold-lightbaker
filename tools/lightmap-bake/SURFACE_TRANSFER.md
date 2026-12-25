# Surface GI for changing lights

The baker divides the static surfaces into small patches. Each patch keeps
up to 128 links to other patches it can see. Defold Render Pipeline (DRP)
uses those links to update one diffuse bounce as the sun and lights change.
You can change the lighting without baking every sun angle. Moving a wall
or changing the static materials requires another bake.

## Bake in the Defold editor

[Install Lightbaker](../../README.md#install-in-your-game) and fetch your
project's libraries. If working from source, [build the tools](../../docs/DEVELOPMENT.md)
before opening Defold. You do not need a lightmap UV set or probes.

1. Open the **source collection** in Defold. Select a model, light or game object in the Scene or Outline. Right-click the selection and choose **Surface GI**. If this is your first bake, choose **Create Surface GI for Collection…**, save the file, then open the menu again.
2. Choose which models to bake and which lights to keep live. You can select several objects at once. See [Configure a selection](#configure-a-selection) below.
3. Choose **Open** in the same menu to adjust the sky, group names and patch spacing in the `.surfacegi` file. Zero spacing lets the baker choose. Transfer Rays controls sampling quality. Each patch keeps up to 128 links. For glossy materials, you can also [bake reflections](#optional-reflections).
4. Right-click the `.surfacegi` file in Assets and choose **Preview Surface GI Setup**. This saves pending edits and lists the included models, skipped models and light groups in the Console. Check the list before baking.
5. With a compatible DRP installed, right-click the file and choose **Bake and Enable Surface GI in DRP**. This saves the project, runs the native bake and connects the result to your game. Wait for the Console to confirm success, then build and play.

Keep editing the source collection. After changing it, a material or a
light rule, use **Check Surface GI Bake** to check freshness or **Bake
Surface GI** to refresh the data. A normal build skips both operations.

### Configure a selection

The DRP repository includes a standalone Cornell project in
`examples/cornell` on the `feature-global-illumination` branch. In that
project, right-click `point_light` and choose **Surface GI → Bake into B**.
Preview `cornell/cornell.surfacegi` to check that the light moved from
**Warm lamp** to **B**. Undo restores the previous group.

| Selection | What the menu changes |
| --- | --- |
| Models | **Include** adds to the current selection of models. An empty Include Models list already includes everything. **Exclude** skips models such as moving actors. **Bake Only Selected Models** replaces the include list. |
| Point or spot lights | **Bake into** assigns the selected lights to a named group. **Keep Lights Live** leaves them under runtime control. **Disable Lights** omits them from the bake and DRP’s playable copy. **Remove Light Rules** restores the live default. |
| Sun or ambient lights | These can stay live or be disabled. Only point and spot lights can go into a baked group. |

Selecting a game object targets its own components. Select child objects
separately. For a nested collection, select the instance’s components in
the parent collection to change just that instance. If several GI files
target the collection, choose one from the submenu.

**(current)** marks a setting shared by the selection. Each edit changes
only the GI file and takes one Undo step. Changes take effect on the next
bake. If a wildcard light rule or model exclusion covers your selection,
the menu opens the setup for review so you can edit the shared pattern
without inadvertently changing other instances.

### Read the preview

For the DRP Cornell scene, look for `/fixture#model` under **Bake** and
`/point_light#light` in **Warm lamp**. **Skip** explains which models fell
outside the include list or matched an exclusion. Exclusions take priority.
**Live (no rule)** means the light stays in the game and contributes no
fixed lighting. The totals at the end help check large groups.

A model filter that matches nothing gives a warning. Selecting no models,
overlapping light rules or naming a missing light gives an error. Check
the listed addresses, including the path through any nested collections.
Objects created during play do not appear in the preview.

Preview only reads the setup. It skips mesh import and ray tracing.
The bake still checks material slots, geometry and the patch limit.

## Optional reflections

**Bake Reflections** is off by default. Existing scenes keep their diffuse
lighting. To try reflections, use a Lightbaker host built with reflection
support and a DRP build with relightable probes (currently the MVP2 branch).
These probes are separate from a diffuse `.probevolume`.

1. Open the `.surfacegi` file and turn on **Reflections → Bake Reflections**.
2. In a single room, leave **Reflection Probes** empty. Lightbaker uses the
   scene bounds. For several rooms or a street, add a box per area. Set
   the box corners in world units and put the capture point strictly inside
   the box, in open air. Use **Room and local** to start.
3. Choose **Preview Surface GI Setup** to review the capture positions.
   Run **Bake and Enable Surface GI in DRP** and build your game.

For `main/room.surfacegi`, the bake produces `main/room.giz` and
`main/room_gi/reflections.rpl`. Keep the files together. **Check Surface GI
Bake** checks that the probes belong to that surface bake and that neither
file has changed. **Bake Surface GI** refreshes both files without changing
`game.project`. Use **Bake and Enable Surface GI in DRP** again after changing
the sky, group labels, **Follow GI Quality** or **Bake Reflections**.
Disabling the bake keeps your boxes for later and removes the unmodified
generated probe file. To compare modes while playing, use **F1 → Surface GI**
in DRP. Changing quality or turning reflections off there needs no bake.

### Place probes in the collection

With **Bake Reflections** on, open the original collection. Right-click in
the Scene or Outline and choose **Surface GI → Reflection Probes**. Pick a
numbered probe or choose **Add at Editor Camera**. In an orthographic view
the new capture starts at the camera's focus point. Use **Frame Selected
Probe** to see its box.

- Click a diamond to select a capture. Drag it in the view or use an arrow
  to move along one axis. Hold **Shift** as you start dragging to move the
  capture, projection box and influence area together.
- Drag a square on the gold box to move that face. To match a room model,
  select the model and choose **Fit Box to Selection**. The capture stays
  inside the box. Check that it sits in open space.
- The cyan shading shows the influence area in X and Z. Adjust its fade
  widths or custom bounds in the `.surfacegi` file.
- **Show Last Bake** draws purple rings at the last baked positions, including
  any extra probes. These are read-only. Turn off **Refine Capture Positions**
  if you want the baker to keep the exact positions you placed.

Press **Esc** to cancel a drag or finish editing. You can undo each edit.
Save the `.surfacegi` file and bake again to update the game. The collection
itself stays unchanged.

### Adjust the reflections

- **Follow GI Quality** starts DRP with `gi_reflections = auto`. Standard
  uses probes. High and Ultra add screen-space detail. Uncheck this option
  to start with probes alone on every profile.
- **Polished Face Size** defaults to 32 pixels. Try 64 if a polished surface
  needs more detail. **Use Material Roughness** saves space by skipping
  sharp levels where nearby materials do not need them.
- **Refine Capture Positions** lets the baker adjust each capture inside its
  box. **Extra Probes** lets it fill visible gaps, up to eight probes total.
  A closed room that other probes cannot see needs its own box.
- The projection box approximates walls, floors and ceilings. **Fade Width**
  controls the blend at each edge in X and Z. **Custom Influence Area**
  lets you change the blend region without moving the walls of the box.

## Connect a collection to DRP

**Bake and Enable Surface GI in DRP** selects a playable copy of the
collection and the DRP renderer in `game.project`. It includes the sibling
`.giz` file in custom resources and selects the medium renderer profile
unless high or ultra is active. It leaves the separate `drp.gi_profile`
choice alone. Short group names appear on the DRP sliders. Use up to
20 letters, digits, spaces, underscores, dots or hyphens. Other names
keep their generic slider labels. The copy keeps live lights and omits
Static and Disabled lights, including those in nested collections.

Use **Restore Previous Project Settings** on the same resource to switch
back before connecting another collection. The previous renderer and
bootstrap settings are saved in the generated folder alongside the playable
copy. Keep that folder until you restore. Unrelated project edits and
the baked files remain available. Existing effects implemented in your
own render script are only active when using that renderer.

## Command line and CI

Run these commands from your game project after fetching libraries.
Set `LIGHTBAKER` to a Lightbaker checkout with the matching plugin built.
Replace `/main/room.surfacegi` with your own setup path. The preview
requires no native baker.

```sh
java -cp "$DYNAMO_HOME/share/java/bob.jar:$LIGHTBAKER/lightbaker/plugins/share/pluginLightbakerExt.jar" \
    com.defold.extension.pipeline.SurfaceGIBake --inspect . /main/room.surfacegi
```

Use `--enable` and `--restore` for the corresponding editor commands.
To keep project settings under manual control, set only `gi_source` inside
`[drp]` to the descriptor path, for example `/main/room.surfacegi`. Use
**Bake Surface GI** to generate `main/room_gi/main.collection` and the Bob
settings file. Check the bake and apply the overlay when building.

```sh
java -cp "$DYNAMO_HOME/share/java/bob.jar:$LIGHTBAKER/lightbaker/plugins/share/pluginLightbakerExt.jar" \
    com.defold.extension.pipeline.SurfaceGIBake --check . /main/room.surfacegi
java -jar "$DYNAMO_HOME/share/java/bob.jar" --settings main/room_gi/drp.settings build
```

The check re-exports the collection without tracing rays. It fails if the
request, package or generated resources differ from the last bake.
Run it before building in CI. Skip the overlay when the project already
uses **Bake and Enable Surface GI in DRP**.

The integrated mode supports one bootstrap collection and rejects Mixed
fixtures because DRP cannot yet separate their live direct light from bounce.
For manual setup, leave `gi_source` unset and use the light rules below.

## Prebind static receivers (experimental)

To let DRP read a surface binding directly from each vertex, add this setting
to `game.project` and run **Bake and Enable Surface GI in DRP** again.
Use matching builds of the Lightbaker plugin, host baker and DRP.

```ini
[drp]
gi_prebind = 1
```

Lightbaker writes generated glTF copies under `<name>_gi/` for eligible static
`.gltf` and `.glb` models. Each placement gets its own vertex data, including
instances in nested collections. The authored meshes stay intact. The bake
report counts prebound and spatial placements. Use `--check` to verify the
generated files after a change.

The stream uses the second UV set (`TEXCOORD_1`). Models with an existing
second UV set use spatial lookup by default. If you have checked that the
material and shader do not use that channel, you can list exact component
paths in the same section, for example `gi_prebind_uv1 = /gallery#model`.
Separate multiple paths with commas. A glTF material that explicitly selects
UV1 still prevents replacement. Animated and unsupported meshes keep their
original asset.

Rebake after changing geometry or transforms. The GI package retains the
spatial index for unbound or stale vertices. Generated meshes can increase
build size, especially for repeated models. To restore the original model
references, turn off `gi_prebind` and bake again.

For small triangles on curved objects such as the Gallery ring,
`gi_smooth_curves = 1` in the same section enables an optional fit to up to
four neighboring patches. It follows connected triangles and weights nearby
patches by distance and normal alignment. It works with either lookup mode.
Changing this setting requires a rebake. After the 65,536-row limit, further
vertices use their original single patch.

## Adaptive receivers in DRP

New native bakes automatically mark dense static surfaces where DRP can
interpolate lighting between vertices. To try it, rebake once, enable
**Adaptive receivers** in DRP and open **GI receivers**. Yellow shows
where the shader skips the full surface lookup. Older bakes continue to
work without this optimization.

The baker records the longest edge touching each vertex in units of local
patch spacing, rounded up to 1/32 of a cell. It rejects vertices with
mismatched normals or missing local support. The high byte of the packed
vertex normal stores 255 minus the number of steps for lengths from 1 to
127 steps. Zero requests the full lookup. This keeps the package layout,
lighting samples and link counts unchanged.

## Manual light setup

Light rules use addresses like `/rig/lamp#light`. A single `*` stays within a path segment and `**` spans nested instances. Overlapping rules and rules matching nothing fail the bake. Only point and spot lights can be baked. Group 0 includes the sky. Groups 1 and 2 correspond to DRP's adjustable A and B gains. Names are editor labels.

| Mode | Baked contribution | Runtime responsibility |
| --- | --- | --- |
| Static | Direct and bounce | Keep these fixtures out of the live light list. |
| Mixed | Bounce only | Supply direct lighting and exclude the same light from live bounce. |
| Dynamic or unmatched | None | Supply live lighting. |
| Disabled | None | Disable the component separately in the game. |

With manual setup these settings only affect the bake. DRP can inject bounce from live lights automatically. To avoid double counting, use a bake collection that references the static scene and adds a separate static light rig. Load the static scene alone at runtime. Use mixed lights only if your runtime can provide direct lighting independently.

For CI, invoke the same local bake from the project root. It uses cached dependencies and does not request an engine build. On Windows use `;` between classpath entries.

```sh
java -cp "$DYNAMO_HOME/share/java/bob.jar:$LIGHTBAKER/lightbaker/plugins/share/pluginLightbakerExt.jar" \
    com.defold.extension.pipeline.SurfaceGIBake . /main/room.surfacegi
```

## Export a transfer scene separately

Install the Lightbaker extension in the project with its matching pipeline plugin and host executable. Put one project resource path in a text file named `level.transferscene`, for example `/main/level.collection`. From the game project root, run these commands with a matching Defold SDK and Lightbaker checkout.

```sh
java -jar "$DYNAMO_HOME/share/java/bob.jar" --build-input /level.transferscene build
"$LIGHTBAKER/lightbaker/plugins/bin/arm64-macos/lightmap-bake" \
    --bake-transfer build/default/level.bakescene --output level.giz --rays 512
```

Use the host directory for your platform. If the scene already exists, you can rerun the second command with another output name, ray count or spacing. Use the resulting file with the DRP collection GI renderer, include it in custom resources and set `drp.gi_path` to `/level.giz`. Existing lightmap and probe commands are independent.

* Each receiver has eight surface samples. `--rays` selects 128, 256, 512 (default) or 1024 cosine-weighted rays per patch. They are compressed into 128 link slots regardless of ray count. Misses preserve the loss of energy to open space.
* In the experimental baker each source patch uses at most one slot per receiver. When more than 128 distinct sources are visible, strong connections keep their full weight. The remaining slots sample equal portions of the remaining weight. A 2×2 tile of receivers staggers its choices across quarters of each portion. The layout stays the same, but rebaking changes the selected links. Regenerate prebound receivers and reflection data together with the bake.
* The default cell spacing is derived from total surface area and scene extent. Use `--spacing` in world units to override it. With automatic spacing, the solver can widen the cells in 30% steps to stay within the package limit of 65,535 patches. This retains the initial sampling density. Increase the spacing explicitly if the scene requires more than 12 million initial area samples or exceeds the grid limit at a fixed spacing.
* The importer targets static model components with indexed triangles and normals. Bind textures explicitly in the Defold model and use UV0. The transfer pass uses nearest texel sampling with the material's wrap modes. Lightmaps and probes retain their existing filters.
* The diffuse coefficient is linear base color times `1 − metallicFactor × metallicTexture.b`, divided by π. A missing map defaults to white when the source has no metallic texture. Bind packed maps as `PbrMetallicRoughness_metallicRoughnessTexture`. Bob stores the linear blue channel in R8.
* glTF MASK materials and shaders tagged `drp_cluster_mask` use the alpha cutoff for both patch placement and ray visibility. Masked faces get at least 12 samples. If none pass, the solver retries with 256 samples before skipping the face. The log reports both recovered and empty faces.
* Exclude actors from the input collection. There is no script execution, standalone mesh import or proxy fitting in this mode.
* The DGI2 payload contains an ST03 graph with half-precision weights, source spans, vertex fallbacks, sparse surface stencils and float32 samples. The DGZ1 wrapper uses independent 256 KiB zlib blocks. Output is staged before publication.

## Adjustable lighting

Pass a lighting rig to the same executable to generate DGI4. The Bob export, rig and native tool are sufficient. There is no Python step. Without `--lighting`, the tool still writes DGI2.

```sh
"$LIGHTBAKER/lightbaker/plugins/bin/arm64-macos/lightmap-bake" \
    --bake-transfer build/default/level.bakescene --output level.giz \
    --rays 512 --lighting rig.json
```

A rig describes bake-only fixtures in world space. This example uses a sky and one fixture in each adjustable group.

```json
{
  "sky": [0.025, 0.032, 0.045],
  "contact_range": 4,
  "lights": [
    {"type":"point", "group":1, "position":[-2,2,-3], "color":[1,0.35,0.15], "intensity":14, "range":7},
    {"type":"spot", "group":2, "position":[2,3,-4], "color":[0.12,0.42,1], "intensity":18, "range":6,
     "direction":[0,-1,0], "angle":0.8, "penumbra":0.25}
  ]
}
```

Group 0 includes sky and any fixtures assigned to it. Groups 1 and 2 have independent gains. With the DRP collection GI renderer, send `msg.post("@render:", "gi_lighting", {base=1, a=1, b=0})` to disable group 2. Changing gains requires no rebake. Changing fixture positions, material properties or static geometry does. Keep baked fixtures out of the live light list to avoid double counting.

* Colors and sky radiance are nonnegative linear RGB. Intensity uses inverse-square attenuation. The spot angle is the outer half angle in radians. Penumbra ranges from zero to one. The shadow endpoint uses `near_clip` (default 0.01). Set `falloff` to `"hard"` to disable smooth range attenuation.
* `contact_range` controls depth precision and defaults to 4 world units. The 10 × 10 visibility tile uses the first sample on each patch. Sky visibility still accounts for blockers beyond this distance. An empty object `{}` bakes contact data without static lighting.
* `shadow_exclude` accepts an array of model material slot names. It removes fixture shells from fixed-light paths only. Contact depth and live transfer include those shells. Re-export older scenes to preserve distinct names on slots with identical properties.
* By default fixed bounce uses the 128 links. Set `fixed_rays` to a positive multiple of eight up to 4096 to trace additional cosine-weighted rays per patch and evaluate fixed lighting at each hit. This keeps 128 links for live lighting. The native solver seeds each receiver independently, so changing worker scheduling leaves the result unchanged.
* With at least 64 fixed rays, `exposed_receivers` can favor unobstructed samples and `distant_bounce` can store the far part of the bounce for moving receivers. Both are optional booleans. The far RGB uses the spare half words in the three lighting fields.
* An optional `detail` object accepts world-space `min` and `max` triples and a `spacing` finer than the initial outer spacing. The box snaps outward to fine cell boundaries. Both grids share the 65,535 patch limit. Keep the longest scene dimension below 8,191 fine cells. Automatic coarsening only affects the outer grid.

Each DGI4 tile occupies 172 bytes per patch. It stores 100 depth bytes and three groups of direct, bounced and outgoing light as padded half-precision RGB. The package also stores one contact range. The existing surface links and sample block remain available to the renderer.

## Development

Use a full Defold SDK with host dlib, dmSDK headers, protoc, protobuf and Bob, plus a C++17 toolchain, CMake, zlib development files and a JDK. From the Lightbaker repository on Apple silicon, run the following.

```sh
./utils/build_pipeline_plugin.sh
./utils/build_host_tool.sh arm64-macos
./utils/test_surface_transfer.sh lightbaker/plugins/bin/arm64-macos/lightmap-bake
```

The regression test exports a small room through Bob, compares two native runs, verifies the encoded graph, tests transparent and metallic walls, isolates the three groups by color, checks both lighting paths and verifies that invalid bakes leave the prior package intact. To check a separate file, run `java utils/pipeline_plugin/TransferPackageVerifier.java level.giz` on a scene with nonzero bounce. Configure CMake with `-DLIGHTBAKER_SURFACE_TRANSFER=OFF` to omit the surface transfer solver and its zlib dependency. The UV tool still requires the host SDK and dlib.
