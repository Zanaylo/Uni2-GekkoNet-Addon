# UNI2 GekkoNet Addon

Native add-on for **UNDER NIGHT IN-BIRTH II Sys:Celes** (UNI2 Improvement Mod) and **MELTY BLOOD: TYPE LUMINA** (MBTL Improvement Mod) that replaces the game's built-in GGPO backend with **GekkoNet** rollback netcode when both players have the add-on installed, with automatic fallback to vanilla GGPO otherwise.

## Features

- Peer-to-peer GekkoNet rollback over Steam P2P.
- Automatic tuning: both sides ping each other for about half a second when the match starts and agree on the worse of the two measurements. Input delay and the rollback window come from that round trip; the delay can be fixed at 0-4 frames in the settings.
- Frame pacing: the side running ahead stretches its frame wait by up to 1.5 ms per frame instead of stalling.
- Automatic fallback to vanilla GGPO when the opponent has no add-on, has it disabled, does not answer, or the room has spectators.
- A small status line at the bottom right during online battles, drawn with the game's own font: `GEKKONET  2F  RB 3` (effective input delay, optional runahead `(RA N)`, and the largest rollback of the last second). It needs UNI2 Improvement Mod with add-on API 6; older versions run the netcode without the line.

Each match writes a summary to the mod log (frames, rollbacks, stalls, stretched frames, delay, window, round trip).

## Settings

Found in the mod's Add-ons tab, stored in `Config\Mod.ini` under `[Addon.gekkonet]`.

| Setting | Default | |
|---|---|---|
| Enable GekkoNet | on | Off makes every match use GGPO. |
| Input delay | Auto | `Auto` or a fixed 0-4 frames. |
| Runahead | 2 | Local runahead frames (0-4) to hide extra input delay and cut rollbacks, at extra CPU cost per frame. |
| Show status line | on | The line at the bottom right of the battle screen. |
| Show notifications | on | Toast saying whether the match uses GekkoNet or GGPO. |

## Games

The same `GekkoNet.dll` runs on both games. It asks the mod which game it is in and where the game's functions are, so it needs MBTL Improvement Mod with add-on API 8 on MELTY BLOOD. UNI2 Improvement Mod needs no update.

## Building (Windows, x86 / Win32)

Requires Visual Studio (MSVC x86 toolset) and CMake 3.24+.

- **Visual Studio:** open `UNI2-GekkoNet.slnx` and build `Release | Win32`.
- **Command line:**
  ```bat
  build.bat Release
  build.bat Release test
  ```

The compiled DLL is written to `bin\Release\GekkoNet.dll`; `test` builds and runs `bin\Release\GekkoNetTests.exe`.

## Installation

Copy `addon.ini` and `bin\Release\GekkoNet.dll` into:

```text
<UNI2 install folder>\UNI2-IM\Addons\GekkoNet\
<MELTY BLOOD install folder>\MBTL-IM\Addons\GekkoNet\
```
