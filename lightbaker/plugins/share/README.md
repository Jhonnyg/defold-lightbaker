# Bob pipeline plugins

`pluginLightbakerExt.jar` contains the LB-021 Bob pipeline plugin. Bob extracts
it from the extension and discovers
`com.defold.extension.pipeline.LightmapBuilder`, which registers the
`.lightmap` to `.lightmapc` resource mapping.

Rebuild and verify the plugin from the repository root:

```sh
DYNAMO_HOME=/path/to/dynamo_home ./utils/build_pipeline_plugin.sh
DYNAMO_HOME=/path/to/dynamo_home ./utils/test_pipeline_plugin.sh
```

The build script also refreshes an existing Editor plugin staging directory.
Restart or reload the project in the Editor after replacing the JAR.
