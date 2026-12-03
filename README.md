# UNI2 GekkoNet Addon

Native add-on for **UNDER NIGHT IN-BIRTH II Sys:Celes** (loaded via UNI2 Improvement Mod) that replaces UNI2's built-in GGPO backend with **GekkoNet** rollback netcode when both players have the add-on installed, with automatic fallback to vanilla GGPO otherwise.

## Features

- Peer-to-peer GekkoNet rollback netcode over Steam P2P
- Automatic fallback to vanilla GGPO when the opponent does not have GekkoNet.

## Building (Windows, x86 / Win32)

Requires Visual Studio (MSVC x86 toolset), CMake 3.24+, and Git (CMake fetches FreeType and RmlUi automatically on first configure).

- **Visual Studio:** open `UNI2-GekkoNet.slnx` and build `Release | Win32`.
- **Command line:**
  ```bat
  build.bat Release
  ```

The compiled DLL is written to `bin\Release\GekkoNet.dll`.

## Installation

Copy `addon.ini` and `bin\Release\GekkoNet.dll` into:

```text
<UNI2 install folder>\UNI2-IM\Addons\GekkoNet\
```
