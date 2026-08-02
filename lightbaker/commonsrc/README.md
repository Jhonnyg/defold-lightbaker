# Lightbaker interchange schema

`lightbaker_ddf.proto` is the versioned wire contract between the Bob pipeline
plugin and the host-side `lightmap-bake` executable. It deliberately contains
only backend-neutral bake input and does not expose a particular baking
library's data structures.

## Version 1 invariants

- All colors and texture pixels are linear-space values.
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
trips `fixtures/schema/minimal_bake_scene.textproto`. Generated sources are
build artifacts and are not committed.
