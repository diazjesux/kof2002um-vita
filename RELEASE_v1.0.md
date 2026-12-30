# KOF 2002 UM for PS Vita v1.0

First public release of the source code of the unofficial PS Vita port of **The King of Fighters 2002 Unlimited Match**.

> **Source code only.** There are no game files and no ready-made `.vpk`. You build it yourself from your own Steam copy of the game, in its **2015 version**. The build Steam installs today does not work.

### How to get it running
1. Get the 2015 version of the game.
2. Prepare its `.exe` without the Steam protection.
3. Build the `.vpk` with VitaSDK.
4. Open `KOF2002UM_PrepareData.exe` and drop the game folder on it to create `kof.pak`.
5. Copy the `kof2002um` folder to `ux0:data/`, install the `.vpk` and play.

Every step is explained in the README.

### Included
- Single-player modes with music, voices and videos
- Widescreen menus, and fights with border art
- Hidden original KOF 2002 mode (hold **L** while the game starts)

### Known issues
- Short frame rate drops while loading
- One effect on the victory screen may be missing
- No two-player versus or online play

**Found a bug?** Open an issue and attach `ux0:data/kof2002um/log.txt`.
