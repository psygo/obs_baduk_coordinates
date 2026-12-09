# OBS Baduk Coordinates

![OBS Baduk Coordinates: the properties preview showing the board, with the coordinates overlaid on a camera feed](docs/screenshot.png)

An OBS Studio plugin that adds a **Baduk Coordinates** source: a configurable Go (baduk / weiqi) board grid with coordinates, for overlays, commentary and teaching streams.

## Features

+ Any board size, including rectangular boards (2–52 columns and rows).
+ Cut edges, for corner and side diagrams: only the sides you include are drawn as the real board edge.
+ Coordinate presets: Western (`A–T` / `1–19`), Sino (Chinese numerals) and more, with labels on any side.
+ Per-label overrides (hide, replace or recolor individual coordinates).
+ Custom font, colors, line widths, star points (hoshi), padding and a transparent background.

See [Docs.md](Docs.md) for every option.

## Install

Download the installer for your system from the [latest release](https://github.com/psygo/obs_baduk_coordinates/releases/latest), then restart OBS and add a source: **Baduk Coordinates**.

+ **Windows**: `obs-go-grid-<version>-windows-x64-setup.exe`
+ **macOS**: `obs-go-grid-<version>-macos-universal.pkg` (Apple silicon and Intel). The installer is not notarized: right-click it and choose Open, or allow it in System Settings → Privacy & Security.
+ **Linux**: `obs-go-grid-<version>-x86_64-linux-gnu.deb`, installed with `sudo apt install ./<file>.deb`. It targets the apt/PPA build of OBS, not Flatpak.

## Build from source

See [Docs.md](Docs.md#build-and-install-macos) for the macOS steps. The project is based on the official [obs-plugintemplate](https://github.com/obsproject/obs-plugintemplate).

## License

See [LICENSE](LICENSE).
