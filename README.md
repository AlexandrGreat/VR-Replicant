# VR Replicant

First-person view and VR support for **NieR Replicant ver.1.22474487139...** (PC, Steam).

*Mod by S_K_DRILLIO, 2027*

## Features

- First-person view, optional hiding of the character model
- SteamVR head tracking (rotation and position) with the game picture sent straight to your eyes
- Frame shaped to the headset lenses for a sharper picture
- Three VR modes: mono, alternating-eye 3D (with an optional depth fix) and full 3D that renders both eyes every frame
- Interface (HUD, subtitles, crosshair, menus) on its own layer, adjustable in size
- VR motion controllers work as a gamepad
- Free look in cutscenes (VR)
- Free camera with character teleport
- The camera steps back on ladders so that it does not go through the rungs (adjustable)
- In-game settings panel, saved to `vr_replicant.ini`

This is **not** a native VR port. Read [Known limitations](#known-limitations) first.

## Requirements

- Windows 10/11 and the Steam version of the game. The mod checks the game code and does nothing if it differs
- For VR: SteamVR and a headset. Tested with Meta Quest 2 over Link only
- A gamepad or VR controllers (keyboard and mouse also work)

## Installation

1. Download [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases) (x64) and put its `dinput8.dll` next to `NieR Replicant ver.1.22474487139.exe`.
2. Copy `vr_replicant.asi` and `openvr_api.dll` into the same folder (after building, they are in `bin`).
3. For VR, start SteamVR **first**, then the game.
4. In game press **tilde** (`` ` ``) or hold the right stick, and turn on *First-person view*.
5. For 3D, change *VR mode* (it is *Mono* by default):

| VR mode | What it does |
|---|---|
| Mono | the same picture for both eyes, fastest |
| 3D alternating | one eye per frame: cheap, but each eye updates at half rate. *Depth fix* reduces the ghosting |
| 3D full | both eyes in every frame: the best 3D, noticeably lower frame rate |

To uninstall, delete `vr_replicant.asi`, `openvr_api.dll`, the `vr_replicant*.json`, `.ini` and `.log` files, and `dinput8.dll` (keep the loader if other mods use it).

## Controls

| Action | Keyboard | Gamepad (XInput) |
|---|---|---|
| Open / close the panel | `` ` `` | hold right stick click |
| Navigate / change | arrows | D-pad |
| Confirm | Enter | A |
| Free camera: move | WASD | left stick |
| Free camera: up / down | Space / Left Ctrl | right / left trigger |
| Free camera: faster | Left Shift | hold left stick click |

### VR controllers

Sticks, triggers, grips and face buttons act as on a gamepad. In addition:

- Menu button: tap for Start, hold for Back
- D-pad: press and hold the left stick, then move the right stick
- In the settings panel the left stick moves through the list

Layouts for Index, Vive and Windows Mixed Reality are included but **have not been tested**. Buttons can be changed in SteamVR's controller bindings.

## Known limitations

- The picture is rendered at the game's resolution (1920x1080 in testing), so it is softer than in native VR games, especially vertically.
- *3D alternating* renders one eye per frame. Each eye updates at half rate, and you may see ghosting or shimmering at object edges. The depth fix reduces it but does not remove it.
- *3D full* draws the picture twice and lowers the frame rate.
- Turning your head may show slight blur or double edges, most likely because the game renders fewer frames than the headset shows.
- Loading screens show a slight color shift.
- In places with a fixed camera, shots follow the stick or mouse, not your gaze, and turning your head also turns that direction.
- Enemy health bars and the item popup in the middle of the screen look narrower than in the flat game.
- Cutscene cameras move on their own, which may cause motion sickness.
- Distant shadows may flicker if the near clip distance is very small.

## Source layout

| Folder | Contents |
|---|---|
| `src` | the mod's code |
| `extern` | OpenVR header and MinHook |
| `tools` | development launchers |
| `bin` | build output and runtime files |

## Building from source

1. Install Visual Studio with **Desktop development with C++**.
2. Run `build.bat`. It produces `bin\vr_replicant.dll` and `bin\vr_replicant.asi`.
3. Take `openvr_api.dll` (x64) from [OpenVR](https://github.com/ValveSoftware/openvr/tree/master/bin/win64) or from `SteamVR\bin\win64`, and put it into `bin`.

For development, `tools\start_vr_replicant.bat` starts the game and loads the DLL with `tools\inject.py` (needs Python 3). Do not use it while the `.asi` is installed.

## Troubleshooting

See `vr_replicant.log` next to the mod (`bin` when started from the source folder). `Game code does not match` means another game version or another mod changes the same code.

## AI disclosure

The code was written mostly by an AI assistant (Claude); the author directed the work and tested it in the game.

## Credits and legal

- Memory layout information: [CapgrasDelusion](https://github.com/Martymoose98/CapgrasDelusion) by Martymoose98, a reverse-engineering project. No code from it is included.
- Approach reference: [NieR-Automata-in-VR](https://github.com/aracielVR/NieR-Automata-in-VR) by aracielVR. The code here is written separately.
- [OpenVR](https://github.com/ValveSoftware/openvr) © Valve Corporation, BSD 3-Clause (`LICENSE-openvr.txt`).
- [MinHook](https://github.com/TsudaKageyu/minhook) © Tsuda Kageyu, BSD 2-Clause (`extern/minhook/LICENSE.txt`).
- [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader) by ThirteenAG.

Unofficial fan project, not affiliated with or endorsed by Square Enix. NieR and related names are trademarks of their owners. No game files are included. Use at your own risk.
