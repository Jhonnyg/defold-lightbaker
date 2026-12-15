# Third-party dependencies

The native baker uses the Defold SDK for its data definitions, dlib and
protobuf. Surface GI also uses zlib. The following dependencies are used
on the development machine. Their license files are included in each
applicable host package under `lightbaker/plugins/bin/<platform>/licenses`.

| Dependency | Use | License |
| --- | --- | --- |
| xatlas f700c7790aaa030e794b52ba7791a05c085faf0c | Lightmap UV generation and packing | MIT |
| Intel Embree 4.4.1 | CPU ray intersection | Apache-2.0 |
| tinygltf 2.9.6 | glTF/GLB import and export | MIT |
| Intel Open Image Denoise 2.4.1 | HDR RTLightmap denoising on supported hosts | Apache-2.0 |

Fetched source archives are checksum-verified by CMake. Distributed host-tool
packages must retain the installed upstream license files.
