#!/usr/bin/env bash
# Install Superbird as a self-contained app.
#
#   ./scripts/install.sh [Preset]            (or: make install)
#
# macOS: builds (unless SUPERBIRD_NO_BUILD=1), installs the runtime into a staging prefix, makes the bundle portable
# and re-signs it (scripts/macos-bundle.py), then replaces $SUPERBIRD_INSTALL_DIR/Superbird.app (default
# /Applications). Quit Superbird first. Linux: installs the runtime into $SUPERBIRD_INSTALL_PREFIX (default ~/.local).
#
# Works with macOS's stock bash 3.2.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PRESET="${1:-${BUILD_PRESET:-Release}}"
BUILD_DIR="$ROOT_DIR/upstream/Build/$(printf '%s' "$PRESET" | tr '[:upper:]' '[:lower:]')"

if [[ "${SUPERBIRD_NO_BUILD:-0}" != "1" ]]; then
    "$ROOT_DIR/scripts/build.sh" "$PRESET"
fi

# A test build that can skip passkey user verification must never become someone's browser.
if grep -Eiq '^SUPERBIRD_QA_PASSKEYS(:[A-Z]+)?=(ON|TRUE|YES|Y|[1-9][0-9]*)$' "$BUILD_DIR/CMakeCache.txt" 2>/dev/null; then
    echo "[superbird] This build has SUPERBIRD_QA_PASSKEYS=ON (test passkeys). Refusing to install it." >&2
    echo "[superbird] Reconfigure with -DSUPERBIRD_QA_PASSKEYS=OFF, or make a test bundle with scripts/macos-bundle.py." >&2
    exit 1
fi

if [[ "$(uname -s)" != "Darwin" ]]; then
    PREFIX="${SUPERBIRD_INSTALL_PREFIX:-$HOME/.local}"
    cmake --install "$BUILD_DIR" --strip --component ladybird_Runtime --prefix "$PREFIX"
    echo "[superbird] Installed into $PREFIX"
    exit 0
fi

DEST_DIR="${SUPERBIRD_INSTALL_DIR:-/Applications}"
STAGING="$(mktemp -d)"
trap 'rm -rf "$STAGING"' EXIT

echo "[superbird] Staging the runtime..."
cmake --install "$BUILD_DIR" --strip --component ladybird_Runtime --prefix "$STAGING" > "$STAGING/install.log"
APP="$STAGING/bundle/Superbird.app"
python3 "$ROOT_DIR/scripts/macos-bundle.py" "$APP" "$BUILD_DIR" "$ROOT_DIR/upstream/Meta/Entitlements.plist" > "$STAGING/bundle.log" 2>&1 || { cat "$STAGING/bundle.log" >&2; exit 1; }
tail -1 "$STAGING/bundle.log"

# Builds from before the Ladybird 27b814e37f5f bump named the executable Superbird.
if pgrep -f "$DEST_DIR/Superbird.app/Contents/MacOS/(Superbird|ladybird)" > /dev/null; then
    echo "Error: Superbird is running from $DEST_DIR; quit it first." >&2
    exit 1
fi
rm -rf "$DEST_DIR/Superbird.app"
ditto "$APP" "$DEST_DIR/Superbird.app"
codesign --verify --deep "$DEST_DIR/Superbird.app"
echo "[superbird] Installed $DEST_DIR/Superbird.app"
