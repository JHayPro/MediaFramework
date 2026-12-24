# MediaFramework
API for flexible multimedia functionality. Primary usage is performing engine level texture swaps to mimic video playback. Includes audio decoder for audio playback. Pre-alpha build.

## Build

Release:
```bash
git clone --recurse-submodules https://github.com/JHayPro/MediaFramework
cd MediaFramework
xmake f -m release -y
xmake
```

Debug:
```bash
git clone --recurse-submodules https://github.com/JHayPro/MediaFramework
cd MediaFramework
xmake f -m debug -y
xmake
```

## Open in Visual Studio

Generate an xmake-backed Visual Studio solution from the repository root:

```powershell
git clone --recurse-submodules https://github.com/JHayPro/MediaFramework
cd MediaFramework
xmake project -k vsxmake -m "debug,release" -y -a x64 build\VisualStudio
```

Release:
```powershell
git clone --recurse-submodules https://github.com/JHayPro/MediaFramework
cd MediaFramework
xmake project -k vsxmake -m "release" -y -a x64 build\VisualStudio
xmake
```

Debug:
```powershell
git clone --recurse-submodules https://github.com/JHayPro/MediaFramework
cd MediaFramework
xmake f -m debug -y
xmake project -k vsxmake -m "debug" -y -a x64 build\VisualStudio
xmake
```

License: Source-available. Redistribution of the mod or modified versions is not permitted without permission.
