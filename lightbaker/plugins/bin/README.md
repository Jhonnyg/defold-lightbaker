# Host executables

`utils/build_host_tool.sh` installs the baker into a platform directory here.
Generated executables and OIDN runtime libraries are ignored by Git.
`utils/package_host_artifact.sh` checks the executable, OIDN initialization,
and all third-party license files before creating
`build/releases/lightbaker-host-<platform>.zip`. Official OIDN 2.4.1 packages
cover arm64/x86_64 macOS, x86_64 Linux, and x86_64 Windows; arm64 Linux keeps
the bilateral fallback until a native OIDN artifact is available. Run the
build and packaging scripts on each supported editor host; cross-platform
release automation remains LB-056.
