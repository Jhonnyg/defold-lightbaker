# `.lightmap` source resource

`lightmap_ddf.proto` defines both the author-facing resource consumed by the
Cut 2 Bob pipeline and the compact runtime metadata emitted by LB-028. It is
intentionally separate from `lightbaker_ddf.proto`, which is the flattened
Bob-to-baker interchange.

## Paths and filtering

Component paths are canonical, collection-relative Defold URLs. A component on
game object `fixture` is written `/fixture#model`; nested collection instances
add their instance path before the game object path.

Filters support exact paths plus two segment-aware wildcards:

- `*` matches characters within one path segment.
- `**` matches across path segments.

An empty include list includes every supported model component. Exclusions are
applied after inclusions and always win. LB-022 implements traversal and these
matching rules. Traversal covers referenced and embedded game objects, nested
collection instances, parent/child game-object transforms, and component-local
transforms. Collection and hierarchy cycles are reported as build errors.

LB-023 extracts point, directional, spot, and ambient light components from the
traversed scene. Lights retain the existing engine `Data` payload with the same
normalization and tags as `LightBuilder`; no parallel light representation is
introduced. Ambient illumination must therefore be authored with a Defold
Ambient Light component in the collection; `.lightmap` has no duplicate
environment setting. LB-024 resolves filtered models through Bob's compiled
`Rig.MeshSet`, preserving mesh/material indices and mapping PBR material factors
into `BakeMaterial`. LB-050 combines those factors with texture resources
assigned by the Defold model component. LB-025
records every traversed source and compiled model dependency. Results are sorted
by canonical component path.

## Atlas sizing

Fixed mode uses `width` and `height`. Texel-density mode derives requested chart
area from world-space surface area and `texels_per_world_unit`, then packs one
atlas no larger than `max_width` by `max_height`. Both modes apply
`padding_texels` after chart packing.

`max_models_per_atlas` enables LB-052 partitioning. Zero preserves the original
single-atlas behavior. A positive value partitions the canonical component-path
order into batches of at most that many model components. Every bake retains
the complete scene as shadow/indirect occluders, while only the models assigned
to that atlas are rasterized as receivers. The current partition unit is a
model component; splitting one component's primitives across atlases remains a
future packing improvement.

## Materials

Material overrides select a component path and optionally one material slot.
Omitted override properties inherit values extracted from the model. Colors are
linear; base color has four components and emissive color has three. A builder
must reject malformed vector lengths and multiple overrides that target the
same component and slot. Imported opaque and masked materials map directly to
the V1 bake schema. Blended materials require an override to opaque or masked.
LB-050 gives an explicit `base_color_texture` override highest priority, then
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

- `REQUIRE_EXISTING` reports every included primitive without `TEXCOORD_1`.
- `GENERATE_MISSING` preserves authored UV1 and generates only missing sets.
- `REGENERATE_ALL` replaces UV1 for all included meshes.

Generated UV geometry is written to generated build outputs. Source GLBs are
never overwritten.

The Bob assembler currently implements `REQUIRE_EXISTING`. If an included
model lacks `TEXCOORD_1`, select its source GLB in Assets and choose **Generate
Lightmap UVs**, then point the model at the generated sibling
`_lightmapped.glb`. The first Editor pass uses a 2048 resolution and four-texel
padding. Applying the descriptor's `GENERATE_MISSING` and `REGENERATE_ALL`
policies automatically during Bob assembly remains follow-up work.

## Artistic indirect-light controls

`bake.indirect_intensity` multiplies diffuse-indirect illumination without
changing direct light. `1.0` preserves the physically based result, `0.0`
removes bounced illumination, and values above one boost GI. The baker applies
`bake.indirect_saturation` in linear space around indirect luminance: `0.0`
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
texture and its models. LB-053's controller applies mappings batch-by-batch so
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

See `fixtures/minimal/minimal.lightmap` for a fixed-atlas example and
`main/main.lightmap` for a texel-density Sponza configuration.
`fixtures/traversal/multi_atlas.lightmap` forces two model components into two
64×64 atlases for a fast pipeline test.
