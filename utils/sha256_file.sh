#!/usr/bin/env bash

set -euo pipefail
if [[ "$#" -ne 1 || ! -f "$1" ]]; then
    echo "Usage: $0 <file>" >&2
    exit 2
fi
if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$1" | awk '{print $1}'
elif command -v shasum >/dev/null 2>&1; then
    shasum -a 256 "$1" | awk '{print $1}'
elif command -v certutil >/dev/null 2>&1; then
    certutil -hashfile "$1" SHA256 | awk 'NR == 2 {gsub(/[[:space:]]/, ""); print tolower($0)}'
else
    echo "No SHA-256 implementation found" >&2
    exit 2
fi
