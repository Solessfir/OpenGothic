# Gothic Launcher

Gothic Launcher is a fork of [OpenGothic](https://github.com/Try/OpenGothic), the open source re-implementation of the Gothic engine.
It plays Gothic, Gothic II: Night of the Raven and The Chronicles of Myrtana: Archolos with modern graphics on PC,
and brings all three to Android phones as one app that downloads, updates and runs them.

You need your own copy of the games: Gothic Launcher contains no game assets or scripts.

[![Latest release](https://img.shields.io/github/v/release/Solessfir/OpenGothic?style=for-the-badge&label=Gothic%20Launcher)](https://github.com/Solessfir/OpenGothic/releases/latest)

## Screenshots

| | |
|---|---|
| ![Launcher](docs/screenshots/launcher.jpg) | ![Touch controls](docs/screenshots/controls-touch.jpg) |
| ![Gamepad controls](docs/screenshots/controls-gamepad.jpg) | ![Khorinis](docs/screenshots/khorinis.jpg) |
| ![Combat with target lock](docs/screenshots/combat.jpg) | ![HUD editor](docs/screenshots/hud-editor.jpg) |

## Videos

[![Gothic on Android - Gothic Launcher Trailer](https://img.youtube.com/vi/l3LG_LJXi9k/hqdefault.jpg)](https://youtu.be/l3LG_LJXi9k)
[![Gothic II Running Natively on Android](https://img.youtube.com/vi/-U6La__NiqI/hqdefault.jpg)](https://youtu.be/-U6La__NiqI)

## PC features

On top of upstream OpenGothic:

- **Global illumination:** a world-space probe grid for bounced light (`GI` in the video settings, or `-gi 3`). Needs a GPU with ray tracing.
- **Anti-aliasing and upscaling:** one setting for SMAA, TAA, FSR 2 and DLSS. DLSS is available in Windows builds made with the NVIDIA DLSS SDK.
- **Ray traced sun shadows** (`RT shadows` in the video settings), screen-space sun rays and optional HDR output.
- **Distant detail:** progressive-mesh LODs for far objects and their shadows.
- **Archolos:** Ikarus/LeGo compatibility for The Chronicles of Myrtana, including its crafting, map, music and cutscenes.
- **Controls:** mouse in menus, dialogues, inventories and the journal; gamepad support with rebinding; auto run; target lock and auto lock; damage numbers; rotating quicksaves.

## Android features

- **One app for three games:** Gothic, Gothic II: Gold Edition and Archolos side by side, each with its own saves and settings.
- **Steam downloads:** sign in with Steam and download the games you own. Archolos is free and is added to your library.
- **Import without Steam:** a game folder, a ZIP or GOG's offline installer.
- **Touch controls:** an invisible movement stick, gestures for potions, sneaking, first person, quicksave and quickload, target lock by dragging Attack, and a HUD editor.
- **Gamepads:** full controller support with rebinding and equipment, character and system wheels.
- **Launcher:** self-updates, save backup and restore, bug reports from the app, and English, German, Polish, Russian and Spanish.

Requires an ARM64 phone with Vulkan 1.1.

## How to install

### Android

1. Install `GothicLauncher-arm64.apk` from the [latest release](https://github.com/Solessfir/OpenGothic/releases/latest).
2. Sign in with Steam and download a game, or import your own copy under **Import game files**.

See the [Android guide](android/README.md) for importing game files, [touch controls](android/TOUCH.md), [gamepad controls](android/CONTROLLER.md), [settings](android/CONFIGURATION.md) and save transfer.
Use clean game files without Union or Windows DLL plugins, which are unsupported and can break the game.
Never redistribute APKs containing the game's copyrighted files.

### PC

Releases carry only the Android app. On PC, [build Gothic Launcher from source](#build-instructions) and start it with the path to your game:

- **Windows:** `Gothic2Notr.exe -g "C:\Program Files (x86)\Steam\steamapps\common\Gothic II"`. Common install paths are detected automatically.
- **Linux:** `Gothic2Notr -g "~/.local/share/Steam/steamapps/common/Gothic II"`
- **MacOS:** `Gothic2Notr.sh -g "<path to Gothic II>"`, or put the game in `~/Library/Application Support/OpenGothic`.

If nothing happens, look for `invalid gothic path` in `log.txt` and check the `-g` path.
Add `-g1` for Gothic 1 and `-game:<modfile.ini>` for mods (see [Modifications](#modifications)).

Supported systems are Windows (DX12, Vulkan), Linux (Vulkan) and MacOS (Metal).
OpenGothic is built for modern graphics hardware; don't expect it to run well on low-end or outdated GPUs.

## Modifications
Mods can be installed as usual. Provide the `modfile.ini` to OpenGothic via the `-game:` parameter to play. Example:

`Gothic2Notr.exe -game:Karibik.ini`

### What's working?
Content mods (retexture/reworld/animations) that only rely on regular scripting.
Ikarus/LeGo is supported as far as The Chronicles of Myrtana: Archolos needs it; other mods that use it may still break.

### What's not?
- Union (32 bit and Windows only, [not possible](https://github.com/Try/OpenGothic/issues/195))
- DX11 Renderer - same as Union, but don't worry - OpenGothic has nice graphics out of the box
- AST sdk
- Ninja

## Build Instructions
### Windows
Install the [Vulkan SDK](https://vulkan.lunarg.com/sdk/home#windows) and [MSYS2](https://www.msys2.org/), then in the **MSYS2 MINGW64** shell:
```bash
pacman -S git mingw-w64-x86_64-gcc mingw-w64-x86_64-cmake mingw-w64-x86_64-ninja mingw-w64-x86_64-glslang
git clone --recurse-submodules https://github.com/Solessfir/OpenGothic.git
cd OpenGothic
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build --target Gothic2Notr
cp "$MINGW_PREFIX/bin/libgcc_s_seh-1.dll" "$MINGW_PREFIX/bin/libstdc++-6.dll" "$MINGW_PREFIX/bin/libwinpthread-1.dll" build/opengothic/
```
Executables can be located at `OpenGothic/build/opengothic`. This is the setup the CI uses.

Visual Studio 2022 with the C++ workload can open the folder directly (`CMakeSettings.json`); the Vulkan SDK provides `glslangValidator`.
For DLSS, build with Visual Studio and pass `-DOPENGOTHIC_DLSS_SDK=<path to the NVIDIA DLSS SDK>`.

### Linux
Install dependencies:
* Ubuntu 20.04/22.04 and their derived distros
```bash
source <(cat /etc/os-release | grep UBUNTU_CODENAME)
# latest Vulkan SDK provided externally as Ubuntu packages are usually older
wget -qO - http://packages.lunarg.com/lunarg-signing-key-pub.asc | sudo apt-key add -
sudo wget -qO /etc/apt/sources.list.d/lunarg-vulkan-${UBUNTU_CODENAME}.list http://packages.lunarg.com/vulkan/lunarg-vulkan-${UBUNTU_CODENAME}.list
sudo apt update
sudo apt install vulkan-sdk

# distro-provided packages
sudo apt install git cmake g++ glslang-tools libvulkan-dev libasound2-dev libx11-dev libxcursor-dev
```

* Arch
```bash
sudo pacman -S git cmake gcc glslang vulkan-devel alsa-lib libx11 libxcursor vulkan-icd-loader libglvnd
```

* Fedora
```bash
sudo dnf install git cmake gcc-c++ glslang vulkan-loader-devel alsa-lib-devel libX11-devel libXcursor-devel vulkan-validation-layers-devel libglvnd-devel
```

* NixOS
```bash
# use the dev flake
cd linux/flake   
nix develop
```

#### Compilation
```bash
# 1st time build:
git clone --recurse-submodules https://github.com/Solessfir/OpenGothic.git
cd OpenGothic
cmake -B build -DBUILD_SHARED_LIBS=ON -DCMAKE_BUILD_TYPE:STRING=RelWithDebInfo
make -C build -j $(nproc)

# following builds:
git pull --recurse-submodules
make -C build -j $(nproc)
```
Executables can be located at `OpenGothic/build/opengothic`.

### MacOS
```bash
brew install glslang
git clone --recurse-submodules https://github.com/Solessfir/OpenGothic.git
cd OpenGothic
cmake -H. -Bbuild -DCMAKE_BUILD_TYPE:STRING=RelWithDebInfo
cmake --build ./build --target Gothic2Notr
```
Executables can be located at `OpenGothic/build/opengothic`.

### Android
Install dependencies: JDK 17, Gradle 8.9, CMake 3.22.1 or newer, Ninja and the Android SDK with SDK 35, build-tools 35.0.0, NDK 27.0.12077973 and SDK CMake 3.22.1.
Set `JAVA_HOME`, `ANDROID_HOME` and `VULKAN_SDK`. Put Gradle, Ninja and the host Vulkan SDK's `glslangValidator` on `PATH`. 
Vulkan headers come from the host SDK; Android links the NDK's Vulkan loader.
```bash
cmake -S . -B build/android -G Ninja -DCMAKE_TOOLCHAIN_FILE=/path/to/ndk/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24 -DCMAKE_BUILD_TYPE=Release
cmake --build build/android --target OpenGothic-apk
```
Details on APK build and ADB game-file setup are documented in [android/README.md](android/README.md).


## Available Graphic options

The game menu in Gothic 2 is done by scripting. While the original graphics settings do not apply to current-gen graphics, the engine redefines meaning for some tweakables:

* `Settings` -> `Extended configuration`
  *  `Cloud Shadows` mapped to SSAO
  *  `Radial Fog` mapped to volumetric fog and sun rays
  *  `Reflections` reused, for screen space reflections
* `Settings` -> `Video settings`
  *  Internal rendering resolution for 3D: 100%, 75% or 50%. UI and text are always rendered at full resolution.
  *  `Show FPS`: the frame rate in the top left corner
  *  `Anti-aliasing`: Off, SMAA Medium, SMAA Ultra, TAA, FSR or DLSS. FSR and DLSS also upscale; TAA, FSR and DLSS need a restart.
  *  `GI` and `RT shadows`: bounced light and traced sun shadows, on GPUs with ray tracing
* Application command line:
  *  Ray tracing: setting affects only capable hardware, off by default for igpu's, add `-rt 1` to enable
  *  Shadows: software ray-traced shadows are the default on discrete GPUs with mesh shaders and ray tracing; `-rtsm 0` turns them off

Rendering distance is not customizable. Android settings are listed in [android/CONFIGURATION.md](android/CONFIGURATION.md).

## Command line arguments
| Argument(s)                    | Description                                                                        |
| ------------------------------ | -------                                                                            |
| `-g <path>`                    | path containing the Gothic game data                                               |
| `-game:<modfile.ini>`          | game modification manifest (GothicStarter compatibility)                           |
| `-nomenu`                      | skip the main menu                                                                 |
| `-devmode`                     | enable marvin mode at the start of the game                                        |
| `-w <worldname.zen>`           | startup world; newworld.zen is the default                                         |
| `-save <number>`               | load save_slot_<number>.sav on start                                               |
| `-save q`                      | load the quicksave (save_slot_0.sav) on start                                      |
| `-save q<number>`              | load the rotating quicksave save_quick_<number>.sav on start                       |
| `-lastSave`                    | load the newest save on start, or show the main menu if there is none              |
| `-window`                      | windowed mode                                                                      |
| `-camera <pitch> <yaw> <zoom>` | camera after loading: degrees, yaw relative to the player, zoom 0..1               |
| `-time <hh:mm>`                | time of day after the first load                                                   |
| `-benchmark`                   | run the benchmark                                                                  |
| `-v`, `-validation`            | enable validation layers for the graphics API                                      |
| `-dx12`                        | use DirectX 12 instead of Vulkan (Windows only)                                    |
| `-g1`, `-g2c`, `-g2`           | assume a Gothic 1, Gothic 2 classic or Gothic 2 Night of the Raven installation    |
| `-rt <boolean>`                | enable or disable ray queries                                                      |
| `-gi <number>`                 | ray-traced global illumination method, 0 is off, 3 is the world-space probe grid   |
| `-ms <boolean>`                | enable or disable meshlets                                                         |
| `-vsm <boolean>`, `-rtsm <boolean>` | enable or disable virtual shadow maps or software ray-traced shadows          |
| `-aa <number>`                 | anti-aliasing: 0 off, 1 medium, 2 ultra; overrides the game setting                |
| `-taa <0\|1>`                  | temporal anti-aliasing instead of SMAA (experimental)                              |
| `-dlss <0\|1>`                 | upscale with DLSS when available, FSR2 otherwise (with `-taa 1` and a reduced resolution) |
| `-rtshadows <0\|1>`            | ray traced sun shadows, characters from the shadow maps (ray query)                |
| `-scale <50..100>`             | render resolution in percent, overrides the game setting                           |
| `-help`, `-h`, `-?`            | show this help                                                                     |

## License

Licensed under the [MIT License](LICENSE).
