# CLAUDE.md

## Project

OBS Studio plugin (native C, libobs) adding a **Baduk Coordinates** video source: configurable Go board grid with coordinates. Source lives in `src/go-grid-source.c`; user-facing strings in `data/locale/en-US.ini`.

## Documentation

+ Documentation goes in `Docs.md`. `README.md` is owned by the user: never edit it.
+ Don't hard-wrap Markdown: one paragraph or list item per line. Use `+` for bullets.
+ Keep `Docs.md` in sync with option changes.

## Versioning

+ The version lives in two places that must match: `buildspec.json` and `data/manifest.json` (OBS's plugin manager reads the latter). The release workflow fails if they differ or if the tag is not `v<version>`.

## Build and install (macOS)

+ `cmake --preset macos -DPLUGIN_BUILD_NUMBER=1` (the build number is required outside CI)
+ `cmake --build build_macos --config RelWithDebInfo` (warnings are errors)
+ Install: copy `build_macos/RelWithDebInfo/obs-go-grid.plugin` into `~/Library/Application Support/obs-studio/plugins/`, quitting OBS first. Check the newest file in `~/Library/Application Support/obs-studio/logs/` for `[obs-go-grid] plugin loaded`.

## Git

+ Claude handles all commits and pushes for this project, without being asked each time: commit as work is completed, and push after every commit.
+ Commit messages: imperative subject line, wrapped at 72 columns, ending with the Co-Authored-By attribution line.
+ This folder is inside the home dotfiles repo (`/Users/phili`), which must not receive this project's commits. The project has its own repository in this folder; if it has no `origin` remote yet, commit locally and ask the user for the remote URL before the first push.
+ Never commit `build_macos/` or `cmake/.CMakeBuildNumber` (already in `.gitignore`).
