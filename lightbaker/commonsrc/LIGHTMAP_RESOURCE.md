# `.lightmap` source resource

`lightmap_ddf.proto` defines the author-facing resource consumed by the Cut 2
Bob pipeline. It is intentionally separate from `lightbaker_ddf.proto`, which
is the flattened Bob-to-baker interchange. Runtime atlas metadata will be a
separate compiled representation introduced by LB-028.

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
introduced. LB-024 resolves filtered models through Bob's compiled
`Rig.MeshSet`, preserving mesh/material indices and mapping PBR material factors
into `BakeMaterial`; source texture indices remain deferred to LB-050. LB-025
records every traversed source and compiled model dependency. Results are sorted
by canonical component path.

## Atlas sizing

Fixed mode uses `width` and `height`. Texel-density mode derives requested chart
area from world-space surface area and `texels_per_world_unit`, then packs one
atlas no larger than `max_width` by `max_height`. Both modes apply
`padding_texels` after chart packing.

## Materials

Material overrides select a component path and optionally one material slot.
Omitted override properties inherit values extracted from the model. Colors are
linear; base color has four components and emissive color has three. A builder
must reject malformed vector lengths and multiple overrides that target the
same component and slot. Imported opaque and masked materials map directly to
the V1 bake schema. Blended materials require an override to opaque or masked.
Texture indices and external paths are retained, but texture pixel extraction
remains LB-050 work.

## UV generation

- `REQUIRE_EXISTING` reports every included primitive without `TEXCOORD_1`.
- `GENERATE_MISSING` preserves authored UV1 and generates only missing sets.
- `REGENERATE_ALL` replaces UV1 for all included meshes.

Generated UV geometry is written to generated build outputs. Source GLBs are
never overwritten.

See `fixtures/minimal/minimal.lightmap` for a fixed-atlas example and
`main/main.lightmap` for a texel-density Sponza configuration.
