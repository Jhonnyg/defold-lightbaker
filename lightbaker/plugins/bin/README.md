# Host executables

`utils/build_host_tool.sh` installs the baker into a platform directory here.
Generated executables are ignored by Git. `utils/package_host_artifact.sh`
checks the executable, its self-test, and all third-party license files before
creating `build/releases/lightbaker-host-<platform>.zip`. Run the build and
packaging scripts on each supported editor host; cross-platform release
automation remains LB-056.
