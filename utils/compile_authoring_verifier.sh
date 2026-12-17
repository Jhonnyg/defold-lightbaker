#!/usr/bin/env bash
# Compile the migration checks and return a classpath for the native Java launcher.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
bob="${BOB:-${DYNAMO_HOME:?Set DYNAMO_HOME or BOB}/share/java/bob.jar}"
project="${1:?Pass the project containing the plugin}"
classes="${2:?Pass a verifier output directory}"
plugin="$project/lightbaker/plugins/share/pluginLightbakerExt.jar"
classpath="$bob:$plugin:$classes"
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*)
        classpath="$(cygpath -am "$bob");$(cygpath -am "$plugin");$(cygpath -am "$classes")"
        ;;
esac
javac --release 11 -cp "$classpath" -d "$classes" "$root/utils/pipeline_plugin/AuthoringVerifier.java"
printf '%s\n' "$classpath"
