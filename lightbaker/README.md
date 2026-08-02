# Defold Lightbaker extension

This directory is the distributable Defold extension root. Its layout follows
the conventions used by the official Spine and Rive integrations:

- `ext.manifest` and `src/` contain the runtime extension.
- `plugins/bin/<host-platform>/` receives the host-side baker executable.
- `plugins/share/` is reserved for the Bob pipeline plugin JAR.

The runtime extension is intentionally a no-op during LB-002. Baking is a host
build operation and the heavy baking libraries must not be linked into the game
runtime.

Build the current host tool from the project root:

```sh
./utils/build_host_tool.sh
```

Verify the packaged executable:

```sh
./lightbaker/plugins/bin/arm64-macos/lightmap-bake --self-test
```

Replace `arm64-macos` with the host platform printed by the build script.
