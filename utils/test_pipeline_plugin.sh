#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." >/dev/null 2>&1 && pwd)"
SDK_ROOT="${1:-${DYNAMO_HOME:-}}"

if [[ -z "${SDK_ROOT}" ]]; then
    echo "Usage: DYNAMO_HOME=/path/to/dynamo_home $0" >&2
    echo "   or: $0 /path/to/dynamo_home" >&2
    exit 2
fi

BOB_JAR="${BOB:-${SDK_ROOT}/share/java/bob.jar}"
if [[ "${SKIP_BUILD:-0}" != "1" ]]; then
    "${SCRIPT_DIR}/build_pipeline_plugin.sh" "${SDK_ROOT}"
fi

VERIFY_CLASSES="${REPO_ROOT}/build/pipeline-plugin/verifier-classes"
mkdir -p "${VERIFY_CLASSES}"
javac \
    --release 11 \
    -encoding UTF-8 \
    -classpath "${BOB_JAR}" \
    -d "${VERIFY_CLASSES}" \
    "${SCRIPT_DIR}/pipeline_plugin/LightmapPluginVerifier.java"

CLASSPATH_SEPARATOR=":"
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) CLASSPATH_SEPARATOR=";" ;;
esac
PLUGIN_JAR="$REPO_ROOT/lightbaker/plugins/share/pluginLightbakerExt.jar"
javac --release 11 -encoding UTF-8 -classpath "$PLUGIN_JAR" -d "$VERIFY_CLASSES" \
    "$SCRIPT_DIR/pipeline_plugin/HostInstallerVerifier.java"
java -classpath "$PLUGIN_JAR$CLASSPATH_SEPARATOR$VERIFY_CLASSES" \
    com.defold.extension.pipeline.HostInstallerVerifier "$REPO_ROOT/lightbaker/editor/resources/install.lightbakerhost"

# Deliberately omit the extension JAR from the class path. Bob must extract it
# from lightbaker/plugins/share and discover it through its plugin scanner.
java -Djava.awt.headless=true \
    -classpath "${BOB_JAR}${CLASSPATH_SEPARATOR}${VERIFY_CLASSES}" \
    com.defold.lightbaker.verify.LightmapPluginVerifier \
    "${REPO_ROOT}"

classes="$(jar --list --file "${REPO_ROOT}/lightbaker/plugins/share/pluginLightbakerExt.jar")"
for class in HostInstallBuilder HostInstaller LightmapBuilder ProbeVolumeBuilder TransferSceneBuilder SurfaceGIBuilder SurfaceGIBake; do
    grep -Fxq "com/defold/extension/pipeline/${class}.class" <<< "${classes}"
done
for descriptor in 'ProbeVolumeDDF$ProbeVolumeDesc' 'LightbakerDDF$SurfaceGIDesc'; do
    grep -Fxq "com/defold/lightbaker/proto/${descriptor}.class" <<< "${classes}"
done

echo "Verified the pipeline plugin, runtime assets and editor integration"
