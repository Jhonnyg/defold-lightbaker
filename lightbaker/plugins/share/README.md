# Bob pipeline plugins

`pluginLightbakerExt.jar` contains the Cut 2 Bob pipeline plugin. Bob extracts
it from the extension and discovers
`com.defold.extension.pipeline.LightmapBuilder`, which registers the
`.lightmap` to `.lightmapc` resource mapping.

The JAR also discovers `ProbeVolumeBuilder`, a cacheable `.probevolume` to
`.probevolumec` builder. It reuses collection/model/light/material extraction,
invokes the host baker per four-layer Z brick with boundary overlap, and emits
`.probebrickc` payloads plus combined diagnostics and runtime metadata.

The builder traverses the collection, reads Bob's compiled model data, invokes
the packaged host baker, compiles its HDR atlas with Defold's texture pipeline,
and emits runtime metadata, `<name>_lightmap.texturec`, a tone-mapped
`<name>_lightmap_preview.png`, and `<name>_lightmap_diagnostics.json`.
Host results are cached per atlas under the active Bob build directory's
`.lightbaker-cache`; diagnostics include `cache` and `cache_key` fields.

Rebuild and verify the plugin from the repository root:

```sh
DYNAMO_HOME=/path/to/dynamo_home ./utils/build_pipeline_plugin.sh
DYNAMO_HOME=/path/to/dynamo_home ./utils/test_pipeline_plugin.sh
```

The build script also refreshes an existing Editor plugin staging directory.
Restart or reload the project in the Editor after replacing the JAR.
