#!/bin/bash
# Exercise a relocated development bundle with a fresh, isolated user profile.
set -euo pipefail
profile=$(mktemp -d)
trap 'rm -rf "$profile"' EXIT
export HOME="$profile" CODEX_HOME="$profile/codex" CLAUDE_CONFIG_DIR="$profile/claude"
export BRAIN_DATA_DIR="$profile/Brain Data" BRAIN_CACHE_DIR="$profile/Brain Cache"
export QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software
bundle="$profile/Test Install/Brain.app"
mkdir -p "$profile/Test Install"
ditto "$1" "$bundle"
bin="$bundle/Contents/MacOS"
icon=$(plutil -extract CFBundleIconFile raw "$bundle/Contents/Info.plist")
test "$icon" = Brain.icns
iconutil -c iconset "$bundle/Contents/Resources/$icon" -o "$profile/Brain.iconset"
for size in 16 32 128 256 512; do
    test -s "$profile/Brain.iconset/icon_${size}x${size}.png"
    test -s "$profile/Brain.iconset/icon_${size}x${size}@2x.png"
done
test -x "$bin/brain-embed"
test -x "$bin/brain-cli"
"$bin/Brain" --smoke
test -s "$BRAIN_DATA_DIR/brain.db"
"$bin/brain-cli" user add "Orchard milestone" --area general --json >/dev/null
"$bin/Brain" --smoke
"$bin/brain-cli" search Orchard --json | grep -q 'Orchard milestone'
test ! -e "$CODEX_HOME/hooks.json"
test ! -e "$CLAUDE_CONFIG_DIR/settings.json"
