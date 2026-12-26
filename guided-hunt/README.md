# Guided Hunt — a ReShade add-on for theHunter: Call of the Wild

Five live overlays for scoped shooting, all in one small ReShade add-on
(`cotw_guidedhunt.addon64`):

| # | Module | What it shows |
|---|--------|---------------|
| 1 | **Rangefinder** | big distance readout + bullet drop, time of flight and remaining energy |
| 2 | **Shot prediction** | a dot where the shot will land; a *latch* key freezes the range under the reticle |
| 3 | **Animal silhouette** | heart / lung outlines (plus the brain for the crocodilians) on the animal nearest the reticle |
| 4 | **Hit readback** | what the game itself registered for your shot: `VITAL: …` / `HIT: …` / `NO ORGANS HIT` |
| 5 | **Scope zoom indicator** | the current scope magnification, e.g. `X8` |

Everything is optional and adjustable in the **Guided Hunt** tab of the ReShade
overlay (on/off, colours, sizes, positions, key binds). Settings are stored in
`GuidedHunt.ini` next to the game executable, a log is written to
`GuidedHunt.log` in the same folder.

## Requirements

- ReShade **6.x** with add-on support (the standard ReShade install)
- theHunter: Call of the Wild — tested on the patch 9.4.1 build from
  10 December 2026

## Install

1. Copy `cotw_guidedhunt.addon64` into the game folder (next to
   `theHunterCotW_F.exe`).
2. Start the game, open the ReShade overlay (default key: **Home**) and select
   the **Guided Hunt** tab (under *Add-ons*).
3. Optional: bind keys of your own (see below). The defaults work without setup.

To uninstall simply delete `cotw_guidedhunt.addon64` (and the generated
`GuidedHunt.ini` / `GuidedHunt.log`).

## Default keys

| Action | Default | Notes |
|---|---|---|
| Latch range (shot prediction) | **F10** | freezes the current range; releases when you leave the scope or change weapon |
| Animal silhouette on/off | *unassigned* | bind any key or controller button |
| Shot prediction on/off | *unassigned* | |
| Hit readback on/off | *unassigned* | |
| Scope zoom indicator on/off | *unassigned* | |

Click a bind button in the tab, then press the key (or controller button) you
want. **Esc** cancels, **Delete** clears the bind.


## For code reviewers

- Single source file: [`guided-hunt/cotw_guidedhunt_addon.cpp`](guided-hunt/cotw_guidedhunt_addon.cpp)
  plus eight generated data headers (organ tables, ballistics tables).
- **Reads only.** Every memory access goes through SEH-guarded helpers
  (`try_read`, `rd32/rd64/…`); the three game functions it calls (bone count,
  bone local transform, current ammo) are wrapped in `__try/__except` too.
- **No writes, no hooks, no patches, no injection, no network.** It is a normal
  ReShade add-on: it draws with the ReShade ImGui overlay and keeps its state in
  its own `GuidedHunt.ini`.

## Build from source

MSVC x64 (Visual Studio 2022/2026). `guided-hunt/build.bat` compiles
`cotw_guidedhunt_addon.cpp` into `cotw_guidedhunt.addon64` using the
ReShade SDK headers (MIT — <https://github.com/crosire/reshade>, Dear ImGui
1.92.50) and `user32.lib`. Put the SDK headers in `reference/reshade-sdk`
(`include/reshade*.hpp`, `imgui/imgui.h`) or set the `SDK` environment variable.

## Optional files

Guided Hunt is the **optional file** of **Project armory**.

## Licence

See [LICENSE](LICENSE) in the main page. Not affiliated with or endorsed by Avalanche
Studios / Expansive Worlds; theHunter: Call of the Wild is their property. Use
in single-player at your own risk.
