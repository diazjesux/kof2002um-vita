# KOF 2002 UM for PS Vita v1.1

The port now uses the **DRM-free GOG version** of the game.

> **Source code only.** There are no game files and no ready-made `.vpk`. You build it yourself from your own GOG copy of the game.

> **Steam is no longer supported.** v1.0 was the last version for the 2015 Steam build.

### New
- Uses the GOG `.exe` as it is. There is no protection to remove.
- `KOF2002UM_PrepareData.exe` now works with the GOG game folder.
- Faster main menu: from about 12 to 40 fps.
- Faster victory screen: sprites are no longer uploaded again on every frame.

### Updating from v1.0
You need the GOG version. Build the `.vpk` again, prepare the data again with the new `KOF2002UM_PrepareData.exe`, and copy the new `kof2002um` folder to `ux0:data/`.

**Found a bug?** Open an issue and attach `ux0:data/kof2002um/log.txt`.
