# Lightmap settings

The `.lightmap` file describes what to bake. Bob compiles it into a
`.lightmapc` resource that maps models to textures.

Use the editor form for both source versions. If you edit files directly,
version 1 keeps sampling and denoising controls in `bake`. Version 2 puts
them in [`bake_options`](README.md#lightmap-and-probe-bake-options).

## Paths and filtering

Component paths are canonical, collection-relative Defold URLs. A component on
game object `fixture` is written `/fixture#model`; nested collection instances
add their instance path before the game object path.

Filters support exact paths plus two segment-aware wildcards:

- `*` matches characters within one path segment.
- `**` matches across path segments.

An empty include list includes every supported model component. Exclusions are
applied after inclusions and always win. Bob follows referenced and embedded game objects, nested
collection instances, parent/child game-object transforms, and component-local
transforms. Collection and hierarchy cycles are reported as build errors.

Bob reads point, directional, spot and ambient lights from the collection.
Use an Ambient Light component to change the environment contribution.
Bob combines the compiled mesh and glTF material factors with the textures
assigned on the model component. It tracks those inputs as build dependencies
and sorts models by component path.

## Atlas sizing

Fixed mode uses `width` and `height`. Texel-density mode derives requested chart
area from world-space surface area and `texels_per_world_unit`, then packs one
atlas no larger than `max_width` by `max_height`. Both modes apply
`padding_texels` after chart packing.

`max_models_per_atlas` enables atlas splitting. Zero preserves the original
single-atlas behavior. A positive value partitions the canonical component-path
order into batches of at most that many model components. Every bake retains
the complete scene as shadow/indirect occluders, while only the models assigned
to that atlas are rasterized as receivers. All primitives in one model component stay on the same atlas.

## Materials

Material overrides select a component path and optionally one material slot.
Omitted override properties inherit values extracted from the model. Colors are
linear; base color has four components and emissive color has three. A builder
must reject malformed vector lengths and multiple overrides that target the
same component and slot. Imported opaque and masked materials map directly to
the V1 bake schema. Blended materials require an override to opaque or masked.
The baker gives an explicit `base_color_texture` override highest priority, then
uses per-material-slot model component texture assignments. Base-color sampler
names containing `base`, `albedo`, `diffuse`, or `color` are preferred; when no
semantic name exists, the first texture that is not a lightmap, normal,
metallic/roughness, occlusion, or emissive map is used. Emissive assignments use
sampler names containing `emissive` or `emission`. Embedded glTF images are not
used automatically because Defold does not bind them at runtime. PNG and JPEG
resources are decoded to RGBA8, sampled through `TEXCOORD_0` in sRGB space, and
use the matching Defold material sampler's repeat, mirrored-repeat, or clamp
address mode. They participate in diffuse bounces. Masked alpha also affects
receiver coverage and ray visibility. Blended materials remain unsupported.

## UV generation

Supply a non-overlapping second UV set (`TEXCOORD_1`) on each lightmap
receiver. To create one, right-click the source GLB in Assets and select
**Generate Lightmap UVs**. Assign the sibling `_lightmapped.glb` to the
model. The editor uses a 2048-pixel atlas and four texels of padding.
Automatic generation during collection builds is unavailable, including
when `GENERATE_MISSING` or `REGENERATE_ALL` is selected.

## Indirect lighting

`indirect_intensity` multiplies diffuse-indirect illumination without
changing direct light. `1.0` preserves the physically based result, `0.0`
removes bounced illumination, and values above one boost GI. The baker applies
`indirect_saturation` in linear space around indirect luminance: `0.0`
removes color bleeding, `1.0` preserves it, and values above one exaggerate it.
Both controls are applied after the ordinary firefly clamp, so intentional GI
boosts are not silently capped. They affect the baked HDR atlas and therefore
require a rebake.

## Compiled outputs

Building a single-atlas `scene.lightmap` emits:

- `scene.lightmapc`, containing the atlas path, dimensions, canonical model
  component paths, and per-model UV scale/offset values.
- `scene_lightmap.texturec`, compiled from the baker's linear HDR output using
  Defold's normal texture pipeline.
- `scene_lightmap_preview.png`, exposure-scaled HDR irradiance stored with a
  reversible Reinhard encoding for Editor inspection. The bundled material
  decodes it, applies albedo, and then runs ACES in the same order as runtime.
  The runtime controller disables preview decoding after binding the compiled
  HDR atlas. Legacy preview PNGs must be rebaked after this format change.
- `scene_lightmap_diagnostics.json`, including triangle, covered-texel,
  overlap-texel, traced-ray, and selected denoiser information reported by the
  host baker.

For multiple atlases, atlas zero keeps those names. Subsequent batches append
their zero-based atlas index: `scene_lightmap_1.texturec`,
`scene_lightmap_1_preview.png`, and `scene_lightmap_1_diagnostics.json`.
`scene.lightmapc` contains an ordered `atlases` list, and each atlas owns its
texture, dimensions, and model mappings. The original flat fields mirror atlas
zero for compatibility.

The native `lightmapc` resource preloads and retains every compiled texture.
Lua `lightbaker.get(path_or_hash)` returns `batches`, each containing one atlas
texture and its models. The controller applies mappings batch-by-batch so
models sharing an atlas retain coherent texture/material state. The reusable
material carries world/normal matrices and `lightmap_scale_offset` as instance
vertex attributes. Defold therefore excludes the per-model UV transform from
the render batch hash; single-render-item models with the same mesh, material,
atlas, and remaining render state can use instanced rendering. Defold currently
updates dynamic model attributes only on the first render item, so multi-render-
item components use a component-wide uniform fallback and remain correct but
split their batches when transforms differ. The original `texture`, `width`,
`height`, and `models` keys mirror atlas zero.

A controller hash is a runtime lookup and does not itself make the resource
reachable. Attach the source `.lightmap` to an identity-transform game object
as a data-only component. Standalone Bob then follows and builds it from the
collection graph. The Editor resource type instead republishes the metadata
and all atlas textures from the most recent explicit **Bake Lightmaps** result,
so an ordinary Build never starts a long bake unexpectedly.

See `examples/cornell/cornell.lightmap` for a fixed-atlas example and
`utils/testdata/traversal/traversal.lightmap` for a texel-density example.
`utils/testdata/traversal/multi_atlas.lightmap` forces two model components into two
64×64 atlases for a fast pipeline test.
