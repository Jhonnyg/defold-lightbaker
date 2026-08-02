# Defold Lightbaker extension

This directory is the distributable Defold extension root. Its layout follows
the conventions used by the official Spine and Rive integrations:

- `ext.manifest` and `src/` contain the runtime extension.
- `commonsrc/lightbaker_ddf.proto` is the shared Bob-to-host bake-scene schema.
- `commonsrc/lightmap_ddf.proto` is the author-facing `.lightmap` source schema.
- `plugins/bin/<host-platform>/` receives the host-side baker executable and
  dependency licenses.
- `plugins/share/` is reserved for the Bob pipeline plugin JAR.

The runtime extension remains intentionally minimal. Baking is a host build
operation and tinygltf, xatlas, and Embree are linked only into the packaged
host executable, never into the game runtime.

Build the current host tool from the project root:

```sh
./utils/build_host_tool.sh
```

Verify the packaged executable:

```sh
./lightbaker/plugins/bin/arm64-macos/lightmap-bake --self-test
```

Replace `arm64-macos` with the host platform printed by the build script.

The First Cut host executable provides these stages:

- `--inspect-glb` flattens the static scene and reports geometry statistics.
- `--generate-uv` uses xatlas to write a GLB with a packed `TEXCOORD_1` set.
- `--validate-uv` detects missing UVs, zero-area UV triangles, and texel-space
  chart overlap.
- `--bake` rasterizes a UV-space G-buffer, traces direct and indirect diffuse
  visibility through Embree, post-processes the atlas, and writes HDR and PNG.

`utils/test_first_cut.sh` exercises the complete pipeline on the minimal
fixture and verifies that two identical bakes are byte-for-byte deterministic.

The Bob plugin and editor UI are not part of this cut. Until those are added,
the tool accepts a GLB plus explicit light arguments. The shared LB-003 schema
already defines the eventual Bob-to-host handoff without duplicating Defold's
light protobuf definitions.

LB-020 begins Cut 2 with versioned `.lightmap` resources. The minimal and
Sponza examples live at `fixtures/minimal/minimal.lightmap` and
`main/main.lightmap`. LB-021 will register their Bob builder and compiled
extension.
