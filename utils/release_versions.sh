# Sourced by the packaging scripts. The extension tag and the native build
# can advance independently of the already published download pins.
EXTENSION_VERSION="$(awk '
    { sub(/\r$/, "") }
    /^\[/ { project = ($1 == "[project]") }
    project && $1 == "version" && $2 == "=" { print $3; exit }
' "${REPO_ROOT}/game.project")"
TOOL_VERSION="$(sed -n 's/^project(lightmap_bake VERSION \([^ ]*\).*/\1/p' \
    "${REPO_ROOT}/tools/lightmap-bake/CMakeLists.txt" | head -n 1)"
for version in "${EXTENSION_VERSION}" "${TOOL_VERSION}"; do
    if [[ ! "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
        echo "Expected X.Y.Z versions in game.project and tools/lightmap-bake/CMakeLists.txt" >&2
        exit 2
    fi
done
