# Lighting your collection

Start with the collection containing your static models and Defold lights.
Exclude moving characters, effects and screen quads from the bake. A baked
character would leave its shadow behind when it moves.

**Upgrading an existing project?** You can open and bake version 1
lightmaps, probe volumes and Surface GI resources without converting them.
The editor writes version 2 when you create a resource or save edits to it.
Update Lightbaker for the whole team before sharing those changes. Older
plugins cannot read version 2. See [source formats](commonsrc/README.md)
if you edit these files by hand.

## Lightmaps for static surfaces

1. Give each model a second, non-overlapping set of texture coordinates
   (`TEXCOORD_1`). Right-click a static .glb or .gltf file in Assets,
   choose **Generate Lightmap UVs**, then point the model at the new
   `_lightmapped.glb`. The original stays untouched.
2. Create a **Lightmap** resource beside the model, select the collection
   and save. Start with a small atlas and low sample count while placing lights.
3. Assign `/lightbaker/assets/lightmapped.material` to the models. Set the
   `lightmap` sampler to `/lightbaker/assets/lightmap_neutral.png` and save.
   Right-click the `.lightmap` file and choose **Bake Lightmaps**.
4. Add the `.lightmap` as a component on a separate game object in the
   collection. This keeps the compiled lighting in the build. Add
   `/lightbaker/assets/lightmap_controller.script` and set its `lightmap`
   hash to the compiled path, for example `/level/room.lightmapc`.
5. Build and run. The controller binds the HDR atlas and sets the texture
   coordinates for each model.

The neutral texture gives the model even lighting before the first bake.
When loading a model, the editor looks for a `.lightmap` with the same base
name in its folder, then for a single `.lightmap` in that folder. If the
choice is ambiguous, it keeps neutral lighting. Baking updates the scene
view without changing the model or adding the preview to the game.

To migrate a model that references `*_lightmap_preview.png` directly, replace
that binding with `lightmap_neutral.png` and reload the project. Explicit
texture assignments still work. Generated previews and probe reports can
stay local.

## Probes for moving objects

1. Create a **Probe Volume** for the same collection. Set its bounds to
   cover the area your objects can reach. Start with a sparse grid. Check
   that probes sit in open space on both sides of doorways.
2. Exclude the moving model, for example `/player#model`. Attach the
   `.probevolume` component to a stationary game object with an identity
   transform. The grid uses the collection's coordinates.
3. Right-click the resource and choose **Bake Probe Volume**. Open it to
   inspect the grid. If many points are red, adjust the bounds or spacing
   before increasing the sample count.
4. Give the moving model `/lightbaker/assets/probe_lit.material`. Attach
   `/lightbaker/assets/probe_volume_receiver.script` to its game object.
   Set `probevolume` to the compiled path, for example `/level/room.probevolumec`,
   and `model_component` to the model's component ID.
5. Move the object through the room. On supported devices the script
   samples the volume across the model on the GPU. Turn off `prefer_gpu_sampling`
   to compare with the CPU fallback, which samples at the object's position.

Probes require no second UV set. The object receives baked light. Moving it
doesn't change the light on other objects.

### Sunlight on moving models

For a fixed sun, set **Sun Shadow Resolution** under **Transport** on
the probe volume, then choose **Bake Probe Volume**. Start with 1024.
The bake requires one directional light. The probe receiver samples the
shared depth map on each fragment to light only the parts that see the sun.
This works with CPU and GPU probe sampling in the default material mode (1).

Zero disables the map and preserves the original probe lighting. The 1024
map costs 4 MiB per volume. Moving objects receive shadows from static
geometry and cannot cast shadows into this map. Rebake when the sun or
the shadow casters change. See [probe settings](commonsrc/PROBEVOLUME_RESOURCE.md#static-sun-shadows).

## Surface GI for changing lights

Use this option with a compatible **Defold Render Pipeline** project.
It stores how light travels between small pieces of static geometry.
It needs neither a lightmap nor a probe volume.

1. Create a **Surface GI** resource and select your collection. Leave
   spacing at zero to start. Add rules for any fixed point or spot lights.
   Leave a rotating sun under runtime control.
2. Right-click the `.surfacegi` file and select **Bake Surface GI**.
   A successful bake writes a `.giz` package next to the file.
3. Add that package to **Project → Custom Resources**. In `game.project`,
   set these values under `[drp]`, substituting your package path.

```ini
[drp]
gi_enabled = 1
gi_surface = 1
gi_path = /level/room.giz
```

A **Static** rule bakes direct light and bounce. Remove that light from
the runtime light list. A **Mixed** rule bakes only bounce, so supply
direct light once at runtime. Use **Dynamic** for live lights. The **Disabled**
rule skips a light during the bake. Disable it in your game as well if needed.
After editing the scene or settings, explicitly rebake. A normal build
doesn't update the package.

## Materials and exposure

The supplied materials use Defold's built-in glTF shaders.
Assign textures on the Defold model, including `PbrMetallicRoughness_baseColorTexture`.
The default lightmap material expects only a base-color map. In a material
variant, set `lightbaker_pbr_map_mask` for the maps you actually bind
(X base color, Y metallic-roughness, Z normal, W occlusion). Use
`lightbaker_pbr_extra_map_mask.x` for emissive. Scalar glTF factors still apply.

| `lightmap_params.x` or `probe_params.x` | Diffuse lighting |
| --- | --- |
| 0 | Live lights only |
| 1 | Baked diffuse with live PBR highlights |
| 2 | Baked plus live diffuse. Use this with a bounce-only bake to avoid counting light twice. |

Set `probe_params.y` to 0 for a white test surface or 1 for the model's
own color. For matching bounce on a floor and a character, keep
`indirect_intensity` and `indirect_saturation` the same in both bakes.

The samples use `/lightbaker/assets/hdr.render` and a game object with
`/lightbaker/assets/tone_mapping.model`. The renderer applies ACES tone
mapping once at the end of the frame. Set `lightbaker.exposure` to `0.35`
to match the editor preview. Adjust it in game with
`msg.post("@render:", "set_exposure", { exposure = 0.5 })`.

## Troubleshooting

| Symptom | First check |
| --- | --- |
| No bake command | Fetch libraries and reopen the project. Verify that the extension includes the host tool for your computer. |
| Build reports a different probe grid | Save the volume, then choose **Bake Probe Volume** again. |
| Model looks flat or unexpectedly bright | Check the material mode and whether the same light contributes twice. |
| Preview differs from the game | Rebake old preview textures and check that exposure and tone mapping are applied once. |
| Light bleeds through a wall | Inspect the grid and the probe report. Try closer spacing around thin walls. |

For the full set of filters, atlas options and probe settings, see the
[resource reference](commonsrc/README.md).
