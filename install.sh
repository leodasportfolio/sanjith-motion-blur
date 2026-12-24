#!/bin/bash
# Installs Sanjith Motion Blur for the current user. DEST can be overridden for testing.
set -euo pipefail
cd "$(dirname "$0")"
NAME="Sanjith Motion Blur.plugin"
DEST="${DEST:-$HOME/Library/Application Support/Adobe/Common/Plug-ins/7.0/MediaCore}"
[ "$(uname)" = Darwin ] || { echo "This plugin is Mac only."; exit 1; }
mkdir -p "$DEST"
rm -rf "$DEST/$NAME"
cp -R "dist/$NAME" "$DEST/"
echo "Installed. Restart Premiere Pro, then search \"Sanjith\" in the Effects panel."
