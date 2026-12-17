# Third-party dependencies

The native baker uses the Defold SDK for its data definitions, dlib,
protobuf and stb_image_write (public domain). Surface GI also uses zlib.
The dependencies below run on the development machine. Their licenses
are included in the applicable host packages under
`lightbaker/plugins/bin/<platform>/licenses`.

| Dependency | Use | License |
| --- | --- | --- |
| xatlas f700c7790aaa030e794b52ba7791a05c085faf0c | Lightmap UV generation and packing | MIT |
| Intel Embree 4.4.1 | CPU ray intersection | Apache-2.0 |
| Defold modelc cgltf 1.15 (7ba07cd) | glTF/GLB import | MIT |
| Intel Open Image Denoise 2.4.1 | HDR RTLightmap denoising on supported hosts | Apache-2.0 |

Fetched source archives are checksum-verified by CMake. Distributed host-tool
packages must retain the installed upstream license files.
