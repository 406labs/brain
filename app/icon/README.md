# Brain app icon

The macOS bundle uses the checked-in Brain.icns. The source draws the home glyph with two memory nodes. Small sizes simplify the details.

To regenerate from the repository root on macOS with the Command Line Tools installed, run

```sh
mkdir -p build/Brain.iconset
swift app/icon/render.swift build/Brain.iconset
iconutil -c icns build/Brain.iconset -o app/icon/Brain.icns
```
