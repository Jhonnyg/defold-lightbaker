# Defold Lightbaker

Experimental lightmap baking extension and integration project for Defold.

## Test scenes

- `/fixtures/minimal/minimal.collection` is the deterministic development
  fixture. It contains an open room, a blocking box, one point light, and a
  model with non-overlapping `TEXCOORD_1` charts.
- `/main/main.collection` contains the larger Sponza integration scene. Its GLB
  intentionally has no `TEXCOORD_1`, making it the UV-generation stress case.

To run the minimal fixture, temporarily set the bootstrap collection in
`game.project` to:

```ini
[bootstrap]
main_collection = /fixtures/minimal/minimal.collectionc
```

## Extension

The extension root is `/lightbaker`. Build and package the dependency-free host
tool scaffold with:

```sh
./utils/build_host_tool.sh
```

See `/lightbaker/README.md` for the extension layout. Baking functionality and
the Bob pipeline plugin will be added in subsequent LB work items.
