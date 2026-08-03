# Third-party dependencies

LB-003 imports protobuf definitions supplied by the Defold SDK during
validation, but does not copy or commit generated SDK code. The host tool uses
the pinned dependencies below; none are linked into the Defold runtime
extension. Their complete license texts are installed beside the host binary in
`plugins/bin/<host-platform>/licenses`.

| Dependency | Planned use | License | Status |
| --- | --- | --- | --- |
| xatlas f700c7790aaa030e794b52ba7791a05c085faf0c | Lightmap UV generation and packing | MIT | Integrated |
| Intel Embree 4.4.1 | CPU ray intersection | Apache-2.0 | Integrated |
| tinygltf 2.9.6 | glTF/GLB import and export | MIT | Integrated |
| Built-in edge-aware filter | First Cut denoising and dilation | Project license | Integrated |
| Intel Open Image Denoise 2.4.1 | HDR RTLightmap denoising on supported hosts | Apache-2.0 | Integrated |

Fetched source archives are checksum-verified by CMake. Distributed host-tool
packages must retain the installed upstream license files.
