# Defold Lightbaker

Bake diffuse lighting for a Defold collection in the editor. Choose how you
want the light to behave in your game.

| What you want | What to create | What changes while you play |
| --- | --- | --- |
| Detailed lighting on walls, floors and props | **Lightmap** (`.lightmap`) | Lighting stays fixed on each surface. |
| A character that picks up the color of the room | **Probe Volume** (`.probevolume`) | The character samples nearby baked light as it moves. |
| Sunlight or lamps that change during play | **Surface GI** (`.surfacegi`) | A compatible Defold Render Pipeline (DRP) renderer updates the bounce on baked geometry. |

Lightmaps and probes work well together. Surface GI is an experimental
alternative that needs a separate renderer.

## Install in your game

1. Copy the **`defold-lightbaker-<version>.zip`** asset URL from
   [Releases](https://github.com/Jhonnyg/defold-lightbaker/releases) and add it
   to **Project → Dependencies** in `game.project`. The ZIP includes all five
   host tools. GitHub's automatic source archives omit the native baker.
2. Choose **Project → Fetch Libraries**, then reopen the project.
   Right-click a supported resource in Assets to see its bake commands.

The materials use Defold's built-in glTF shaders. No separate shader library
is required. Use the same Defold version for Bob, the editor and the engine.
The baker runs on your development machine. Games using lightmaps or probes
also need a Defold engine built with the included native extension.

## Run the examples from source

Open this repository's `game.project` in Defold and start a bake or generate
lightmap UVs. If the native baker is missing, choose **Install and Continue**.
Lightbaker downloads the tool for your computer from GitHub, checks its
SHA-256 digest and resumes the command.

If a later extension needs a different baker, the editor offers **Update and
Continue** on the next bake or UV command. You can cancel and try again later.
Editor-only updates reuse the same baker. Local builds take priority and
the installer leaves them untouched.

To prepare for offline work, right-click **game.project** in Assets and
choose **Install Lightbaker Host Tool**. You can also [build the tool locally](docs/DEVELOPMENT.md).

## Try the two-room gallery

Fetch libraries for the official Vantage 0.4.0 camera. Hold the right mouse button to look around, use WASD to fly and Q/E to descend or rise.

The project opens [the gallery](examples/gallery/gallery.collection).
In `examples/gallery`, right-click `gallery.lightmap` and choose **Bake Lightmaps**.
Then right-click `gallery.probevolume`, choose **Bake Probe Volume**, and run the game.
Left-click to shoot a ball toward the pointer, or press **Space** to shoot
straight ahead. Press **R** to clear the balls. The [gallery walkthrough](examples/gallery/README.md)
covers aiming, controls and selecting the scene from Bob.

## Try the Cornell box

In `game.project`, set **Bootstrap → Main Collection** to
[the Cornell box](examples/cornell/cornell.collection).
The walls, floor and props use a baked lightmap. A white sphere moves across
the same room and samples the baked probes along its path.

1. In `examples/cornell`, right-click `cornell.lightmap` and choose **Bake Lightmaps**.
2. Right-click `cornell.probevolume` and choose **Bake Probe Volume**.
3. Build and run. Watch the moving white sphere pick up red and green light
   as it crosses the room.

See the [room walkthrough](examples/cornell/README.md) to compare denoising
and probe sampling, or [set up your own collection](lightbaker/README.md).
For a rotating sun, start with the [Surface GI guide](tools/lightmap-bake/SURFACE_TRANSFER.md).

## Working on the extension

[Build, test and package the tools](docs/DEVELOPMENT.md) ·
[Resource reference](lightbaker/commonsrc/README.md) ·
[Third-party notices](THIRD_PARTY_NOTICES.md)
