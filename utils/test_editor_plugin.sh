#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." >/dev/null 2>&1 && pwd)"
SDK_ROOT="${1:-${DYNAMO_HOME:-}}"

if [[ -n "${LUA:-}" ]]; then
    LUA_BIN="${LUA}"
elif [[ -n "${SDK_ROOT}" && -x "${SDK_ROOT}/bin/arm64-macos/lua" ]]; then
    LUA_BIN="${SDK_ROOT}/bin/arm64-macos/lua"
elif [[ -n "${SDK_ROOT}" && -x "${SDK_ROOT}/bin/x86_64-macos/lua" ]]; then
    LUA_BIN="${SDK_ROOT}/bin/x86_64-macos/lua"
elif command -v lua >/dev/null 2>&1; then
    LUA_BIN="$(command -v lua)"
else
    echo "Lua not found. Set LUA or pass a Defold SDK path as the first argument." >&2
    exit 2
fi

"${LUA_BIN}" \
    "${SCRIPT_DIR}/editor_plugin/verify_lightbaker_editor_script.lua" \
    "${REPO_ROOT}/lightbaker/lightbaker.editor_script"
