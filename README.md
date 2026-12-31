<div align="center">

# The King of Fighters 2002 Unlimited Match
### Unofficial PS Vita port

![Platform](https://img.shields.io/badge/platform-PS%20Vita-003791)
![Game version](https://img.shields.io/badge/game-GOG%20(DRM--free)-c8102e)
![Game files](https://img.shields.io/badge/game%20files-not%20included-lightgrey)

The PC version of KOF 2002 UM running on the PS Vita.<br>
It is not emulated: the original Windows program is translated to C and compiled for the Vita.

</div>

> [!IMPORTANT]
> **This repository contains source code only.** There are no game files and no ready-made `.vpk`: you build it yourself from your own GOG copy of the game. Please don't ask for a compiled version.

> [!WARNING]
> **This port needs the GOG version of the game. The Steam version does not work.** Read [Which game version do I need?](#which-game-version-do-i-need) before anything else.

## Contents

- [Features](#features)
- [Where do the files go?](#where-do-the-files-go)
- [What you need](#what-you-need)
- [Which game version do I need?](#which-game-version-do-i-need)
- [Installation](#installation)
- [Controls](#controls)
- [Optional settings](#optional-settings)
- [Known issues](#known-issues)
- [Troubleshooting](#troubleshooting)
- [About the source code](#about-the-source-code)
- [How it works](#how-it-works)
- [Credits](#credits)
- [Legal](#legal)

## Features

- Runs smoothly in fights, menus and the victory screen.
- Completed from start to finish on a real PS Vita.
- Single-player modes, with music, voices and sound effects.
- Intro and ending videos, played by the Vita's own video player.
- Widescreen: menus fill the screen, and fights are 4:3 with the game's border art on the sides.
- D-pad or left stick, with button remapping from the game's own options.
- The original **KOF 2002** mode hidden inside the PC version: hold **L** while the game starts.

## Where do the files go?

Two files go in `ux0:data/kof2002um/` on the Vita's memory card. The steps below create both of them:

```
ux0:data/kof2002um/
├── kof.pak                                  (all the game data, about 1.2 GB)
└── KingOfFighters2002UM.exe
```

The `.vpk` is installed with VitaShell and can be deleted afterwards. The game adds its own files to this folder, such as settings and logs.

## What you need

| | |
|---|---|
| **Console** | PS Vita with HENkaku or Ensō, and VitaShell |
| **Shader compiler** | `libshacccg.suprx` in `ur0:data/`. If you don't have it, install it with [ShaRKBR33D](https://www.gamebrew.org/wiki/ShaRKBR33D_Vita) |
| **Free space** | About 1.3 GB on `ux0:` |
| **Game** | *The King of Fighters 2002 Unlimited Match* on **GOG** (DRM-free) |
| **PC** | Windows 10 or 11 with [WSL](https://learn.microsoft.com/windows/wsl/install) (Ubuntu), about 3 GB free |
| **PC tools** | [VitaSDK](https://vitasdk.org/) to compile (see step 1). Everything needed to prepare the game data is included |

## Which game version do I need?

You need the **GOG version**. It has no DRM, so its `.exe` is used as it is. The port is built from this exact file, so any other version will not work.

| File | MD5 | Works? |
|---|---|---|
| GOG `KingOfFighters2002UM.exe` (4,348,416 bytes) | `8f07db4701a6d3954d084e530059c213` | ✅ Used as it is |
| Any Steam version | anything else | ❌ |

To check yours, open PowerShell in the game folder and run:

```powershell
Get-FileHash -Algorithm MD5 KingOfFighters2002UM.exe
```

## Installation

### 1. Build the `.vpk`

Open Ubuntu (WSL) and install the tools:

```bash
sudo apt update && sudo apt install -y build-essential git curl python3
git clone https://github.com/vitasdk/vdpm && cd vdpm
export VITASDK=$HOME/vitasdk
export PATH=$VITASDK/bin:$PATH
./bootstrap-vitasdk.sh --install-dir $VITASDK
vdpm vitaGL vitaShaRK SceShaccCgExt libmathneon taihen
cd ..
```

Download this repository, copy your `KingOfFighters2002UM.exe` into its `in/` folder, and run this inside the repository:

```bash
make -j4
```

The game is translated to C and compiled into `kof2002um.vpk`. The generated code is large, so it takes a while. If you stop it, run `make -j4` again and it continues where it left off.

> [!CAUTION]
> Don't share the `.vpk`, the `gen/` folder or your `.exe`. They contain code from the game. The `.gitignore` already keeps them out of the repository.

### 2. Prepare the game data

1. Copy `prepare_data/KOF2002UM_PrepareData.exe` to any folder with about 1.5 GB free, such as the Desktop.
2. Open it and **drop the game folder on the window**. You can also click the window to choose the folder.
3. Wait until it says **Done!** It usually takes a few minutes.

The program creates the `kof2002um` folder right next to itself. It:

- checks that you have the right version;
- converts the `.wmv` videos to `.mp4`, because the Vita can't play `.wmv`;
- hides **2P VS** and **GRAPHIC SETTING** from the menus, because they don't work on the Vita;
- packs all the game data into one uncompressed file, `kof.pak`, which copies to the Vita much faster than 1,400 separate files.

Your original files are not modified. Windows may show a warning the first time, because the program is not digitally signed. Its source code is in `prepare_data/src/`.

### 3. Copy it to the Vita

1. Connect the Vita to the PC, open VitaShell and press **SELECT** to start the USB connection.
2. On the PC, open the memory card and go to its `data` folder. This is `ux0:data/`.
3. Copy the whole `kof2002um` folder there.

Check that you end up with `ux0:data/kof2002um/kof.pak`, and not `ux0:data/kof2002um/kof2002um/kof.pak`.

### 4. Install the port

Copy the `kof2002um.vpk` you built to the Vita, install it with VitaShell and start **KOF 2002 UM** from the home screen.

## Controls

The Vita is seen by the game as an Xbox controller:

| PS Vita | Game sees |
|---|---|
| D-pad / left stick | D-pad |
| ✕ | A |
| ○ | B |
| □ | X |
| △ | Y |
| L / R | LB / RB |
| START / SELECT | START / BACK |

Punches, kicks and button combinations can be changed in the game's control options. ✕, ○ or START skips a video.

## Optional settings

Create an **empty file** with one of these names (no extension) in `ux0:data/kof2002um/`. Delete it to go back.

| File | What it does |
|---|---|
| `modo_2002` | Always starts in the original KOF 2002 mode, without holding L |
| `pantalla_640x480` | Plain 4:3 picture without border art |
| `contorno_original` | Draws menu text outlines the original, slower way. Only useful if menu text looks wrong |
| `paginas_original` | Loads sprite pages the original, slower way. Only useful if characters or backgrounds look wrong |

The port raises the CPU to 444 MHz if it is running slower. If you use an overclocking plugin with a higher speed, it is left alone.

## Known issues

- Short frame rate drops while the game loads data from the memory card.
- One effect on the victory screen may be missing, because its shader doesn't compile on the Vita.
- Two-player versus and online play are not available.
- K9999 and Orochi Iori are not selectable in Unlimited Match mode.

## Troubleshooting

| Problem | Try this |
|---|---|
| The program says the game version doesn't work | You need the GOG version. See [Which game version do I need?](#which-game-version-do-i-need) |
| The game closes at startup or shows a black screen | Check that `libshacccg.suprx` is in `ur0:data/`, and that the folder matches [Where do the files go?](#where-do-the-files-go) |
| `make` says *Wrong game version* | The `.exe` in `in/` is not the GOG one. Check its MD5 |
| The log says `[pak] ERROR` | `kof.pak` was not copied completely. Copy it again |
| Videos don't play | Prepare the data again and copy the new `kof.pak` |

**Reporting a bug:** attach `ux0:data/kof2002um/log.txt` and say what you were doing. The logs of the four previous sessions are kept as `log_anterior.txt` to `log_anterior4.txt`, so copy them before starting the game many more times.

## About the source code

| Path | Contents |
|---|---|
| `recomp.py` | Static recompiler: 32-bit x86 Windows program → C |
| `extra_seeds.txt` | Function addresses the recompiler can't find by itself (`tools/find_seeds.py` lists candidates) |
| `native_fn.txt`, `rt/game_addr.h` | Addresses of the functions replaced by native versions |
| `rt/` | Runtime: Windows, Direct3D 9, XACT audio, video, input and GOG Galaxy replacements |
| `rt/fast.c` | Native versions of slow game functions, plus patches |
| `rt/outline.c` | Draws menu text outlines in one go instead of eight passes |
| `rt/pages.c` | Keeps sprite pages in memory instead of uploading them every frame |
| `rt/pak.c` | Reads the game data from `kof.pak`. Loose files in `Data/` also work and take priority |
| `rt/plat_pc.c`, `rt/sw.c` | Linux test platform and software renderer, not used in the Vita build |
| `prepare_data/` | Windows program that prepares the game data, with its source code in `src/` |
| `kof_glyphs.bin` | Menu font, generated by `tools/bakefont.py` from Liberation Sans Bold |

Comments in the source code are in Spanish.

## How it works

1. **Recompilation.** `recomp.py` disassembles the game and writes each x86 function as a C function that works on emulated registers and memory. The C code is then compiled for the Vita's ARM processor.
2. **Runtime.** The game still expects Windows, so `rt/` provides its own version of each function it calls: files, threads, timing, input and GOG Galaxy.
3. **Graphics.** Direct3D 9 calls are converted to vitaGL. The game's shaders are translated to Cg, compiled on the console and saved in `cache2/`.
4. **Audio.** A custom XACT mixer runs on its own CPU core and streams music from the memory card.
5. **Game data.** The original `.exe` is loaded at startup because it also holds tables and other data the game needs.

## Credits

- **SNK** and **Code Mystics**: the original game and its PC version.
- **Rinnegatamante**: vitaGL, vitaShaRK and ShaRKBR33D.
- **Bythos**: SceShaccCgExt.
- **TheFloW**: VitaShell and HENkaku/Ensō work.
- **The VitaSDK team**: toolchain and libraries.
- **FFmpeg** and **x264**: video conversion. `KOF2002UM_PrepareData.exe` includes a reduced build of FFmpeg 6.1.1 with x264 0.164, both under the GPL v2 or later. `prepare_data/src/build.sh` shows how it was built from the official sources of [FFmpeg](https://ffmpeg.org/releases/) and [x264](https://code.videolan.org/videolan/x264).

## Legal

This is a non-commercial fan project. It is not affiliated with or endorsed by SNK, Code Mystics, GOG or Sony. *The King of Fighters* and all related names, characters and art belong to SNK. Please buy the game on GOG to use this port.
