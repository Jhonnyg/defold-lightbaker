# Resource reference

Start with the [collection setup guide](../README.md) to create and bake resources in the editor.

| Resource | What it stores | Reference |
| --- | --- | --- |
| `.lightmap` | Static model selection, atlas size, UVs and lighting | [Lightmap settings](LIGHTMAP_RESOURCE.md) |
| `.probevolume` | Grid bounds, spacing, placement and sampling | [Probe settings and Lua API](PROBEVOLUME_RESOURCE.md) |
| `.surfacegi` | Static geometry, sky and rules for adjustable lights | [Surface GI setup](../README.md#surface-gi-for-changing-lights) |

## Surface GI settings

The editor shows the same controls for both versions. Version 2 uses the
same map type as Defold Data for five settings. The collection, component
paths, light rules, groups, bounds and sky stay in their original fields.

This example uses the transfer links for fixed lighting and turns off
smooth falloff. Omitting `fixed_rays` would select 256 rays.

```protobuf
format_version: 2
collection: "/examples/cornell/cornell.collection"
settings {
  fields { key: "fixed_rays" value { number: 0 } }
  fields { key: "smooth_falloff" value { bool: false } }
}
```

| Key | Value | Default |
| --- | --- | --- |
| `transfer_rays` | Whole number | 512 |
| `fixed_rays` | Whole number | 256 |
| `smooth_falloff` | Boolean | true |
| `exposed_receivers` | Boolean | false |
| `distant_bounce` | Boolean | false |

In version 1 these fields belong at the top level. In version 2 put them
only inside `settings`. The form preserves unknown settings during edits.
Preview and bake report unknown keys so a typo cannot silently change the
result. Check spelling or upgrade the extension if you see that message.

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
