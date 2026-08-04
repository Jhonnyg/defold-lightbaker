# Lightbaker schemas

`lightbaker_ddf.proto` is the versioned wire contract between the Bob pipeline
plugin and the host-side `lightmap-bake` executable. It deliberately contains
only backend-neutral bake input and does not expose a particular baking
library's data structures.

`lightmap_ddf.proto` defines the author-facing `.lightmap` source resource for
LB-020. Its settings drive collection traversal and baking but are not shipped
as runtime atlas metadata. See `LIGHTMAP_RESOURCE.md` for its path matching,
atlas sizing, material override, and UV-generation semantics.

`probevolume_ddf.proto` defines the author-facing `.probevolume` source
resource for PV-020. It embeds `ProbeBakeSettings` from the interchange schema
so bounds, placement, transport, repair, and filtering cannot drift between
authoring and host requests. See `PROBEVOLUME_RESOURCE.md` for contributor and
runtime fallback semantics.

## Version 1 invariants

- Material color factors are linear. Texture RGB carries its declared transfer
  function (`srgb` for base-color and emissive resources) and is converted to
  linear by the host; alpha is always linear.
- Geometry uses Defold's right-handed coordinate system, with +Y up and local
  forward along -Z.
- Matrices contain 16 column-major floats.
- Each `BakeMesh` is one indexed triangle primitive with one material.
- `lightmap_uv` is required and contains non-overlapping UV charts.
- Mesh-instance lightmap scale/offset values place those charts into the single
  V1 lightmap atlas; an omitted transform means `(1, 1, 0, 0)`.
- Table indices are zero-based and must refer to an existing entry.
- Producers sort resources and component paths by ascending UTF-8 bytes, then
  preserve source-local primitive order. This makes equivalent scene exports
  byte-stable when the embedded Defold data is also serialized deterministically.

## Lights

`BakeLightInstance.light` embeds Defold's existing
`dmGameSystemDDF.Data` message from `gamesys/data_ddf.proto`. The Bob producer
must use the normalized `.lightc` payload, including the `light` and concrete
light-type tags. The wrapper adds only the component path and world transform
that belong to the scene instance.

Do not add a light enum or parallel point/directional/spot/ambient property
messages to this schema. The Defold light resource remains authoritative.

## Validation

Run the schema check against a built Defold SDK:

```sh
DYNAMO_HOME=/path/to/dynamo_home ./utils/validate_schema.sh
```

The check resolves all Defold imports, generates temporary protobuf C++ and
Java bindings, generates and compiles Defold's native DDF C++, and binary-round-
trips the bake-scene, probe-request, `.lightmap`, and `.probevolume` fixtures.
Generated sources are build artifacts and are not committed.
