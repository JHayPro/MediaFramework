# MediaFramework
API for flexible multimedia functionality. Primary usage is performing engine level texture swaps to mimic video playback. Includes audio decoder for audio playback. Pre-alpha build.

## Loading-screen playback

`RepeatSetting = None` advances to the next queued video while loading continues or while `UntilKey` waits for the key, falling back to global videos. The same file is not picked twice in a row unless nothing else is queued. Once a video ends with nothing to follow, the screen goes black, keeping any continue prompt. With nothing to play at the start, the normal loading screen is shown. `Loop` repeats the current video; `PingPong` alternates forward and reverse, with audio only during forward playback. Configured video fades apply at each boundary.

`MaxSeconds` in `[Media]` limits how long one video (including `Loop` and `PingPong`) or image stays up before the next item, or black, replaces it. The default `0` is no limit. It is ignored if the only thing left to play is the same file.

With `HoldLoadScreen = UntilMediaEnds`, once loading finishes the current video plays to its next boundary. Its configured fade-out covers the whole loading screen and audio before that boundary. If the video duration is unknown or playback has already ended, the close fade starts afterward. Key-triggered holds retain their separate close fade.

After changing playback, build and deploy the framework, MediaLoadScreens, and both decoder executables together. The debug build can be checked with `python Tests\decoder_repeat.py` and `python Tests\decoder_pingpong_audio.py`; pass `--ffmpeg` with an FFmpeg executable path to test compressed video.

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
