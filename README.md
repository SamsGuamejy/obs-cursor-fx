# Cursor FX — OBS Studio plugin

A video **filter** for OBS Studio that draws an enhanced mouse cursor on top of a
screen capture, for tutorials and screencasts — in the spirit of Camtasia /
Screen Studio.

**Windows only.** (Built as a standalone plugin from the official
[obs-plugintemplate](https://github.com/obsproject/obs-plugintemplate).)

## Effects

- **Enlarged cursor** keeping its native shape (arrow, hand, text I-beam, move…)
- **Soft drop shadow** under the cursor
- **Click feedback**: a quick cursor *shrink* pulse on click (stronger on double-click)
- **Smoothed movement** (eased, frame-rate independent)
- **Directional tilt** toward the movement direction
- **Digital zoom-follow** (hotkey): smoothly zoom the captured image in and keep it centered on the cursor
- **Hide hotkey**: toggle the enhanced cursor on/off

Two hotkeys are exposed in *Settings → Hotkeys*: "Toggle cursor (show/hide)" and
"Toggle zoom (follow cursor)".

## Install

Grab the latest installer/zip from the [Releases](https://github.com/SamsGuamejy/obs-cursor-fx/releases)
(produced by CI), or copy the built files into your OBS install:

- `cursor-fx.dll` → `<OBS>\obs-plugins\64bit\`
- `data\obs-plugins\cursor-fx\` (the `.effect` + `locale`) → `<OBS>\data\obs-plugins\cursor-fx\`

## Usage

1. Add a **Display Capture** (Screen Capture) source.
2. **Uncheck "Capture Cursor"** on that source (otherwise you get two cursors).
3. Right-click the source → **Filters** → add **Cursor FX**.
4. Tune the settings; optionally bind the hotkeys.

For multiple monitors, the filter auto-detects the captured monitor; if needed,
set the **Captured monitor** index explicitly in the filter properties.

## Build

This is a standard obs-plugintemplate project (builds against OBS 31.1.1). Pushing
to GitHub runs the CI which produces Windows/macOS/Linux artifacts. To build
locally on Windows:

```sh
# downloads OBS + deps as pinned in buildspec.json
.github/scripts/Build-Windows.ps1 -Configuration RelWithDebInfo
```

(macOS/Linux compile a no-op stub; the plugin only functions on Windows.)

## License

GPLv2 — see [LICENSE](LICENSE).
