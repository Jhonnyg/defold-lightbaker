# Resource reference

Start with the [collection setup guide](../README.md) to create and bake resources in the editor.

| Resource | What it stores | Reference |
| --- | --- | --- |
| `.lightmap` | Static model selection, atlas size, UVs and lighting | [Lightmap settings](LIGHTMAP_RESOURCE.md) |
| `.probevolume` | Grid bounds, spacing, placement and sampling | [Probe settings and Lua API](PROBEVOLUME_RESOURCE.md) |
| `.surfacegi` | Static geometry, sky and rules for adjustable lights | [Surface GI setup](../README.md#surface-gi-for-changing-lights) |

## For tool developers

`lightbaker_ddf.proto` defines the scene that Bob sends to the native
baker. `lightmap_ddf.proto` and `probevolume_ddf.proto` define their
respective settings and compiled runtime data. See the [probe format](PROBE_VOLUME_FORMAT.md)
for coefficient order, units and relocation.

- Positions use Defold's right-handed coordinates, with +Y up and −Z forward.
  Matrices contain 16 column-major floats.
- Material factors and alpha are linear. Decode texture RGB according to its
  declared color space before multiplying by the factor.
- Each `BakeMesh` represents one indexed triangle primitive with one material.
  Only lightmap receivers require non-overlapping `lightmap_uv` charts.
  The default scale and offset are `(1, 1, 0, 0)`.
- Table indices start at zero. Sort resource and component paths by UTF-8 bytes
  and preserve primitive order within each source for repeatable exports.
- `BakeLightInstance.light` embeds Defold's normalized `dmGameSystemDDF.Data`,
  including its light tags. The wrapper supplies the component path and
  world transform. Keep the Defold light resource as the source of truth.

From the source repository, run `./utils/validate_schema.sh "$DYNAMO_HOME"`
to verify the generated bindings and round-trip the example resources.
