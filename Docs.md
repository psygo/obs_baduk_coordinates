# OBS Baduk Coordinates

A native OBS Studio plugin that adds a **Baduk Coordinates** video source: a configurable Go (baduk / weiqi) board grid with coordinates.

## Build and install (macOS)

+ `cmake --preset macos -DPLUGIN_BUILD_NUMBER=1`
+ `cmake --build build_macos --config RelWithDebInfo`
+ `cp -R build_macos/RelWithDebInfo/obs-go-grid.plugin ~/Library/Application\ Support/obs-studio/plugins/`
+ Restart OBS, then add a source: **Baduk Coordinates**.

The build scaffolding comes from the official `obs-plugintemplate` (it downloads the matching libobs on first configure). Windows and Linux presets exist in `CMakePresets.json` but are untested.

## Source options

+ **Board**: number of columns and rows (2–52), so 19×19, 13×13, 9×9 and rectangular boards all work.
+ **Sides to include**: top/bottom/left/right edge. An included side is drawn as the real board edge (thicker line). A side that is not included is "cut": lines bleed off that side, like in a corner or side joseki diagram. For a cut axis, "Columns/Rows shown when cut" sets how many lines are visible, anchored to the included side (or centered if neither side is included).
+ **Coordinate presets**: one dropdown that fills in the options below (you can tweak them afterwards): *Western* (`A–T` bottom, `1–19` left), *Sino* (`1–19` on top, Chinese numerals `一–十九` on the left, counted from the top), *Sino full* (Chinese numerals on both axes).
+ **Coordinates**: independently on top/bottom/left/right. Column labels: `A B C…` skipping I (Go standard), all letters, numbers, SGF `a b c…`, or Chinese numerals `一 二 … 十 十一 … 二十`. Row labels: the same styles; numbered from the bottom (default) or the top. Labels always show true board coordinates, even on a cropped board.
+ **Font, color, gaps**: font uses the standard OBS font dialog (face, size, style); color supports alpha. The gap between the board and the coordinates is set separately for the top, bottom, left and right sides.
+ **Edit specific coordinates**: an editable list of rules, one per entry, in the form `<where> <label> = <new text> [#RRGGBB]`.
  + `<where>` is `col`, `row` (both sides of that axis), or `top`, `bottom`, `left`, `right` (one side only).
  + `<label>` is the default label as it appears (`D`, `4`; case-insensitive).
  + Empty text hides the label. A trailing `#RRGGBB` recolors it. Later rules win.
  + Examples: `top D = X #ff0000`, `row 10 =`, `col K = ★`.
+ **Preview Grid Appearance**: cell width and cell height separately (so cells can be non-square, e.g. to fit a board into a stretched region; combine with independent columns/rows for rectangular boards), line width, edge line width, star points (hoshi) and radius, outer padding, line color, background color (alpha for a transparent board), and a preview background color. The preview background is drawn only when the source is rendered letterboxed inside an editing display, such as the properties window preview, never in scenes, streams or recordings, so a transparent board with dark lines stays visible while editing. Set its alpha to 0 to turn it off.
+ **Show the grid in the preview**: on by default. Turn it off to hide the board and grid lines in editing previews too, leaving only the coordinates (and the preview background color, if set). It never affects the output.
+ **Grid in output**: by default the board background, grid lines and star points are drawn only in editing previews like the properties window, so the output (scene, stream, recording) contains just the coordinates, for overlaying on a real board. Turn on "Also draw the board and grid lines in the output" to render the grid there too.

Chinese numerals need a font with CJK glyphs; if they show as boxes, pick one in the coordinate font option (e.g. PingFang SC on macOS).

## Design notes

+ Source: [src/go-grid-source.c](src/go-grid-source.c). Lines, star points and background are drawn with libobs graphics; labels are rendered by private child text sources (`text_ft2_source_v2`, or GDI+ on Windows), one per distinct (text, color) pair, rebuilt on every settings change.
+ Source size depends on the label sizes, which OBS text sources only report after their first tick, so the size can settle one frame after a settings change.
+ Star points follow the usual rule: 4th line for boards ≥ 13, 3rd line for 7–12, plus center/mid-edges on odd boards ≥ 9.

## Status

+ Builds and loads in OBS 33.0.3 on macOS (arm64 + x86_64, ad-hoc signed). Visual output has not been checked in a scene yet.
+ Not done: stones, localization beyond en-US, Windows/Linux builds.
