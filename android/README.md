# OpenGothic for Android

Native Android port of OpenGothic for Gothic 1, Gothic II Classic, Gothic II: Night of the Raven and Archolos.
Requires an ARM64 device with Vulkan 1.1 and a legally owned game installation.
The normal APK contains no game files.

## Launcher

The default build is **Gothic Launcher** (`org.opengothic.launcher`): one app for Gothic, Gothic II: Gold Edition and The Chronicles of Myrtana: Archolos side by side.

1. Download `GothicLauncher-arm64.apk` from the [latest release](https://github.com/Solessfir/OpenGothic/releases/latest), install it and open it.
2. Sign in with Steam: your password, then approve the sign-in in the Steam app (or type the Steam Guard code). A QR code for the Steam app on another device works too.
3. Pick a game on the left and tap **Download**. Gothic and Gothic II need to be in your Steam library; Archolos is free and is added to it when you download.

Downloads continue in the background with a notification and can be paused. Only the files the engine reads are kept: `Data`, `_work` and the game's own ini files, never executables or Windows plugins.
Without a Steam account, **Import game files** takes the game folder as it is on Windows, either copied to the phone or as a ZIP, GOG's offline installer, or a `game-data.zip` from the setup scripts (see below); the launcher keeps only what the engine reads and detects which game it holds.
The library art comes from Steam's image servers and is kept for offline use. Steam needs Android 8; ZIP import works on Android 7.

The launcher supports English, German, Polish, Russian and Spanish. It follows German, Polish and Russian game installations; otherwise it uses the phone's language.

The launcher updates itself: when it starts, and every six hours while it stays open, it checks the fork's GitHub releases, shows **Update to x.y** in its header when a newer one exists, and opens Android's installer for it. Android asks once to allow installing apps from the launcher. Problem reports need the current version: an outdated launcher offers the update instead, since the problem may already be fixed. Suggestions can be sent from any version.

To publish an update, raise `OPENGOTHIC_LAUNCHER_VERSION` in `android/CMakeLists.txt`, build the APK on the same computer as before, and attach it to a release tagged `launcher-<version>` under the name `GothicLauncher-arm64.apk`:

```powershell
Copy-Item build/android-launcher/android/OpenGothic-apk/build/outputs/apk/release/OpenGothic-apk-release.apk build/GothicLauncher-arm64.apk
gh release create launcher-X.Y build/GothicLauncher-arm64.apk --title 'Gothic Launcher X.Y' --notes 'What changed'
```

`gh release upload launcher-X.Y build/GothicLauncher-arm64.apk --clobber` replaces the APK of an existing release. Android installs an update only when it is signed with the same key as the installed app: keep the signing key (`~/.android/debug.keystore` for local builds, or the `OPENGOTHIC_*` signing variables) and back it up.

The launcher also reads [`launcher-config.json`](launcher-config.json) from the `android` branch with the update check, so these change without a release:

- `unsupported`: phones that get a warning with **Try anyway** before Play or Download. `match` is a case-insensitive regular expression searched in "manufacturer model hardware chip" (for example `SM-M346` or `s5e8825`), `reason` is what the player reads.
- `reports`: the address of the report relay in [`tools/report-relay`](tools/report-relay). It files each report as an issue in the private `Solessfir/opengothic-reports` repository and keeps the GitHub token out of the app. A save the player attaches goes to that repository's `saves` release and is linked from the issue. To set it up, create a fine-grained token with only **Issues: Read and write** and **Contents: Read and write** on that repository, create a release with the tag `saves` there, then in `tools/report-relay` run `npx wrangler login`, `npx wrangler secret put GITHUB_TOKEN` and `npx wrangler deploy`. `node check.mjs` tests the Worker.

Each game has its own folder in `Android/data/org.opengothic.launcher/files`: game data in `Gothic1`, `Gothic2` or `Archolos`, and saves, settings and logs in `User/<game>`. Uninstalling a game from the **⋯** menu keeps its saves.
The Steam sign-in is kept as a token encrypted with an Android Keystore key; the password is never stored.

## Single-game apps

1. Build and install your game's APK: run `setup-android.bat` on Windows or `bash setup-android.sh` on Linux and follow the prompts ([setup guide](SETUP.md)). Both scripts detect installed games and ask which edition to install. Releases carry only Gothic Launcher.
2. Run `setup-android.bat --package-only` on Windows or `bash setup-android.sh --package-only` on Linux. Choose the game and its installation, then copy `build/android-setup/game-data.zip` to your phone.
3. Open the app, tap **Choose game archive**, and select the archive.
4. Wait for the import to finish and the game to start. You can then delete the ZIP from your phone.

The script collects the required files and adds an import index. Zipping only `Data`, or manually zipping the installation, will not work. No USB is needed.
The game apps can be installed together, with separate game files, saves and settings.

Use a clean installation without Union or Windows DLL plugins: they are unsupported, and their script/asset changes can break the game.
Classic needs actual Classic files; removing NotR's addon archives or selecting a different APK does not convert the installation.

Archolos is also available as a separate build. Select **The Chronicles of Myrtana: Archolos** in the setup script, using its Steam installation. Packaging preserves the installed text language and voice DLC; choose these in Steam before packaging. Mod compatibility is incomplete, so issues may still occur beyond the opening scene.

- [Setup options and installation without USB](SETUP.md)
- [Touch controls](TOUCH.md)
- [Gamepad controls and remapping](CONTROLLER.md)
- [Graphics, camera, UI size and other settings](CONFIGURATION.md)

Android defaults include landscape gameplay, full render resolution, half-resolution fog, SSAO off, SDR output, and a 60 FPS cap. Video settings include a 50-100% resolution slider and SSAO and shadow quality controls; ray tracing and mesh shaders are off.
Audio pauses in the background, gameplay keeps the screen awake, and volume buttons control media volume.

**Update rather than uninstall:** uninstalling also removes game files, settings and saves.
Back up saves first. Never redistribute packages containing Gothic assets.

## Manual build

Requires JDK 17, Gradle 8.9, Android SDK 35, Build Tools 35.0.0, NDK 27.0.12077973 and CMake 3.22.1.
Without a Vulkan SDK, CMake downloads pinned Khronos Vulkan headers and uses the NDK shader compiler.
The setup scripts can install these dependencies automatically.

From the repository root in PowerShell:

```powershell
git submodule update --init --recursive
$env:JAVA_HOME = 'C:/Path/To/jdk-17'
$env:ANDROID_HOME = 'C:/Path/To/Android/Sdk'
$env:ANDROID_SDK_ROOT = $env:ANDROID_HOME
& "$env:ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager.bat" 'platform-tools' 'platforms;android-35' 'build-tools;35.0.0' 'ndk;27.0.12077973' 'cmake;3.22.1'
& "$env:ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager.bat" --licenses
& "$env:ANDROID_HOME/cmake/3.22.1/bin/cmake.exe" -S . -B build/android -G Ninja "-DCMAKE_MAKE_PROGRAM=$env:ANDROID_HOME/cmake/3.22.1/bin/ninja.exe" `
  "-DCMAKE_TOOLCHAIN_FILE=$env:ANDROID_HOME/ndk/27.0.12077973/build/cmake/android.toolchain.cmake" `
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24 -DCMAKE_BUILD_TYPE=Release `
  "-DTEMPEST_ANDROID_GRADLE_EXECUTABLE=C:/Path/To/gradle-8.9/bin/gradle.bat"
& "$env:ANDROID_HOME/cmake/3.22.1/bin/cmake.exe" --build build/android --target OpenGothic-apk
```

Output: `build/android/android/OpenGothic-apk/build/outputs/apk/release/OpenGothic-apk-release.apk` (ARM64, no Gothic assets).
The launcher is the default build. For a single-game app, configure a separate directory with `-DOPENGOTHIC_ANDROID_GAME=gothic2notr`.
For Gothic 1, configure with `-B build/android-g1 -DOPENGOTHIC_ANDROID_GAME=gothic1`; for Classic, use `-B build/android-g2-classic -DOPENGOTHIC_ANDROID_GAME=gothic2`.
For Archolos, use `-B build/android-archolos -DOPENGOTHIC_ANDROID_GAME=archolos`.
Build that directory instead; its APK is under `android/OpenGothic-apk/build/outputs/apk/release/OpenGothic-apk-release.apk`.
The setup scripts copy APKs into `build/android-setup` using the edition-specific names above.
On Linux, set `JAVA_HOME`/`ANDROID_HOME` and use the same CMake arguments with CMake 3.22+ and Ninja on PATH.
Tempest generates the Gradle project under `build/android/android/OpenGothic-apk`; do not edit generated files.

Release uses native `-O3` and ThinLTO, Java/resource shrinking, and disables debugger support.
For native debugging, configure with `-DCMAKE_BUILD_TYPE=Debug`.
The APK is then under `build/android/android/OpenGothic-apk/build/outputs/apk/debug/OpenGothic-apk-debug.apk`.
Both use the same local signing key by default. See [custom signing](SETUP.md#signing) for distribution.

## Connect and install with ADB

Enable Developer options and USB debugging, connect the phone and approve its authorization prompt:

```powershell
$adb = "$env:ANDROID_HOME/platform-tools/adb.exe"
& $adb devices -l
$device = 'YOUR_DEVICE_SERIAL'
& $adb -s $device shell am force-stop org.opengothic.gothic2notr
& $adb -s $device install --no-streaming -r build/android/android/OpenGothic-apk/build/outputs/apk/release/OpenGothic-apk-release.apk
if ($LASTEXITCODE -ne 0) { throw 'APK installation failed' }
& $adb -s $device shell am start -W -n org.opengothic.gothic2notr/org.opengothic.app.SetupActivity
```

Keep the same debug signing key (`~/.android/debug.keystore`) for updates.
If installation reports `INSTALL_FAILED_UPDATE_INCOMPATIBLE`, restore the original key; do not uninstall without backing up app data.

### Wireless debugging

On Android 11+, put both devices on the same trusted Wi-Fi network.
Enable **Developer options → Wireless debugging → Pair device with pairing code**.

```powershell
& $adb pair 'PHONE_IP:PAIRING_PORT'
# Enter the code shown on the phone.
& $adb mdns services
& $adb connect 'PHONE_IP:CONNECTION_PORT'
& $adb devices -l
$device = 'PHONE_IP:CONNECTION_PORT'
```

The pairing port and connection port are different.
Use the `_adb-tls-connect._tcp` address from discovery, or **IP address & port** on the main Wireless debugging screen.
Pairing is retained, but the connection port can change after reconnecting. Then use the same install commands above.

If available, **Disable adb authorization timeout** keeps a trusted computer authorized.
Use it only with trusted computers; remove old pairings from the phone when no longer needed.

## Import game files

For [APK + ZIP installation](SETUP.md#install-without-usb),
install the APK, launch it, choose `game-data.zip`, and wait for extraction.
Existing installations can reopen import through the launcher icon's **Import files** shortcut.
No ZArchiver or manual access to `Android/data` is needed.

To install from GOG's offline installer, copy its download folder with the `setup_*.exe` and `setup_*-1.bin` files to the phone and pick it under **Import game files** > **Game folder or GOG installer**.
When the folder holds installers for several languages, the launcher asks which one to install.
Installers made with Inno Setup 5.2.5 or newer are supported; Wine or Winlator is not needed.

For a direct ADB copy, launch once, close the app, and copy your installation:

```powershell
& $adb -s $device shell am force-stop org.opengothic.gothic2notr
& $adb -s $device shell mkdir -p /sdcard/Android/data/org.opengothic.gothic2notr/files/Gothic2
& $adb -s $device push 'C:/Path/To/Gothic II/.' /sdcard/Android/data/org.opengothic.gothic2notr/files/Gothic2/
& $adb -s $device shell am start -W -n org.opengothic.gothic2notr/org.tempest.TempestNativeActivity
```

`Gothic2` must directly contain `Data`, `_work` and `System` (or `system`).
The same folder is used for Gothic 1; the game is detected from its world files, not the folder name or language.
Use each game's own app and do not mix assets or saves; see [game editions and storage](SETUP.md#game-editions-and-storage).
If your device restricts direct access, use the archive importer.
Windows plugins such as Union DLLs do not run on Android.

## Transfer saves from PC

Only **OpenGothic** `save_slot_N.sav` and `save_quick_N.sav` files transfer; original Gothic 1 or Gothic II saves cannot be converted by renaming.
Use matching OpenGothic versions and game/mod data. Keep backups until the imported save loads successfully.

PC saves are in OpenGothic's working directory, usually beside `log.txt`.
Android saves are in `/sdcard/Android/data/org.opengothic.gothic2notr/files/`, not its `Gothic2` subfolder.
For Gothic 1 or Classic, substitute the corresponding app ID from the [edition table](SETUP.md#game-editions-and-storage).
Slot `0` is the original single quicksave; `save_quick_1.sav` through `save_quick_20.sav` hold optional rotating quicksaves. Close both games and choose an empty destination slot:

```powershell
$pcSave = 'C:/Path/To/OpenGothic/save_slot_1.sav'
$phoneSave = '/sdcard/Android/data/org.opengothic.gothic2notr/files/save_slot_1.sav'
if (!(Test-Path -LiteralPath $pcSave -PathType Leaf)) { throw 'PC save not found' }
& $adb -s $device shell am force-stop org.opengothic.gothic2notr
if ($LASTEXITCODE -ne 0) { throw 'Could not stop the game' }
& $adb -s $device shell test ! -e $phoneSave
if ($LASTEXITCODE -ne 0) { throw 'Slot exists or ADB failed; choose an empty slot' }
& $adb -s $device push $pcSave $phoneSave
if ($LASTEXITCODE -ne 0) { throw 'Save transfer failed' }
& $adb -s $device shell am start -W -n org.opengothic.gothic2notr/org.tempest.TempestNativeActivity
```

For phone-to-PC backups, use `setup-android.bat --backup-saves` (or the `.sh` equivalent).
Copy the backed-up files into PC OpenGothic's working directory without overwriting existing slots.
The setup scripts can also include PC OpenGothic saves in an archive for transfer without USB.

## Troubleshooting

- Missing game files: check the directory layout above or import a ZIP produced by the setup guide.
- Controls: release fingers/center sticks after closing menus or reconnecting a controller.
- Low FPS or heat: lower render quality or set a 30 FPS cap in [configuration](CONFIGURATION.md).
- Save names: use the Android keyboard and press **Done**.
- ADB offline/unauthorized: reconnect and accept the phone prompt; for Wi-Fi, check the current connection port.

In Gothic Launcher, **⋯** > **Report bug / feedback** > **Problem** sends the developer the game's logs, how Android ended the game and the device details. The launcher offers it by itself after a game crashes. **Suggestion** sends only your text, the launcher version and the device details.

To collect logs over ADB:

```powershell
& $adb -s $device pull /sdcard/Android/data/org.opengothic.gothic2notr/files/log.txt ./opengothic-android-log.txt
& $adb -s $device logcat -d -v threadtime 'app:I' 'Tempest:I' 'AndroidRuntime:E' 'libc:F' '*:S'
```

Include the OpenGothic revision, device/Android version, control mode and reproduction steps in a bug report.
Review logs for personal data before sharing. [Build checks and profiling](tools/README.md) are for contributors.
