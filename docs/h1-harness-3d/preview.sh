#!/usr/bin/env bash
# Copy the 3D harness pages and their model files to /tmp/h1-harness-3d-preview, which the "h1-harness-3d" entry
# in .claude/launch.json serves on http://localhost:8765. The preview server can't read ~/Documents (macOS privacy
# blocks it), so it serves this copy instead. Re-run after every change to a page; then reload the browser.
set -euo pipefail
S=$(cd "$(dirname "$0")" && pwd); D=/tmp/h1-harness-3d-preview
mkdir -p "$D" && cp "$S"/*.html "$S"/*.glb.txt "$D"/ && echo "copied to $D"
