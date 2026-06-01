# Icons

`cargo tauri dev` runs without app icons. Bundling (`cargo tauri build`)
needs the files referenced by `bundle.icon` in `tauri.conf.json`.

Generate the full set from any 1024×1024 PNG source:

```sh
cargo tauri icon path/to/source.png
```

This produces `32x32.png`, `128x128.png`, `128x128@2x.png`, `icon.icns`
(macOS), `icon.ico` (Windows) — all in this directory.
