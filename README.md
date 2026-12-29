# MediaFramework
API for flexible multimedia functionality. Primary usage is performing engine level texture swaps to mimic video playback. Includes audio decoder for audio playback. Pre-alpha build.

## Build

Release:
```bash
git clone --recurse-submodules https://github.com/JHayPro/MediaFramework
cd MediaFramework
xmake f -m release -a x64 -y
xmake -r
```

Debug:
```bash
git clone --recurse-submodules https://github.com/JHayPro/MediaFramework
cd MediaFramework
xmake f -m debug -a x64 -y
xmake -r
```

## Build in Visual Studio

Generate and build an xmake-backed Visual Studio solution:

```powershell
git clone --recurse-submodules https://github.com/JHayPro/MediaFramework
cd MediaFramework
xmake project -k vsxmake -m "debug,release" -y -a x64 build\VisualStudio
```

Release:
```powershell
git clone --recurse-submodules https://github.com/JHayPro/MediaFramework
cd MediaFramework
xmake f -m release -a x64 -y
xmake project -k vsxmake -m "release" -y -a x64 build\VisualStudio
xmake -r
```

Debug:
```powershell
git clone --recurse-submodules https://github.com/JHayPro/MediaFramework
cd MediaFramework
xmake f -m debug -a x64 -y
xmake project -k vsxmake -m "debug" -y -a x64 build\VisualStudio
xmake -r
```

## Deploy to Fallout 4

Set the `Fallout4Path` environment variable to your game folder (the one containing `Data`). Each build then copies the DLLs and everything under `Data\` into the game, and creates the media folders under `Data\F4SE\Plugins\MediaFramework_Media`. Files in the repo overwrite the game's copies.

License: Source-available. Redistribution of the mod or modified versions is not permitted without permission.
