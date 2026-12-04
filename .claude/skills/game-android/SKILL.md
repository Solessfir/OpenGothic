---
name: game-android
description: Build, install, launch, drive and screenshot the OpenGothic Android launcher and games on a phone over adb - muted, without losing saves or changing settings. Use for any check on a phone or of the Android build.
---

# OpenGothic on Android

First read `.claude/skills/machine.local.md` (machine-specific: phone, screen coordinates) if it exists. `phone.sh` and the build read `.claude/skills/machine.local.env`; create it from `machine.env.example` when it is missing.

**Self-improving:** this skill is maintained by whoever uses it. When a step fails, a coordinate is off, or something takes more than one try, fix this file or `scripts/phone.sh` right away, without asking. Device-specific facts go to `machine.local.md`, everything general goes here. Remove what turns out to be wrong.

`P=<repo>/.claude/skills/game-android/scripts/phone.sh` (run it without arguments for usage)

## Hard rules

- **Never uninstall the app.** Uninstalling deletes the game data and the saves. Signature mismatches are fixed by signing with the right key, not by uninstalling.
- Install only when a batch of work is done, after the review rounds, not after every fix. Build in between to check that it compiles.
- **Never press Quicksave or Quickload** in tests. They overwrite or replace the player's progress.
- Test muted: `$P mute <Game>` before playing and `$P unmute <Game>` after it. Unmute restores the backup byte for byte and checks it.
- Never change a phone setting (screen timeout and similar) without reading it first and restoring it afterwards. To wake the screen, use `$P wake` instead.
- Close the game after testing: `$P stop`.

## Build and install

From the repo root, in bash:

```bash
set -a; . .claude/skills/machine.local.env; set +a
export PATH="$ANDROID_HOME/cmake/3.22.1/bin:$PATH"
cmake --build build/android-launcher --target OpenGothic-apk
```

- The APK must be signed with the key the installed app was signed with, or the phone refuses the update.
- Install with `adb -s $($P dev) install -r <apk>`.
- An install restarts the launcher in the background, so start it with `am start` before tapping anything.

## Launching

- Game folders: `Gothic1`, `Gothic2`, `Gothic2Classic`, `Archolos`.
- `$P play Gothic2 "-save 1"` loads `save_slot_1.sav`, and `-save q3` loads `save_quick_3.sav`. Pick an existing save with `$P saves Gothic2`.
- Data lives in `/sdcard/Android/data/org.opengothic.launcher/files/`. Game files are in `<Game>/`, while saves, `Gothic.ini` and `log.txt` are in `User/<Game>/`.
- Read the game log with `$P log <Game>`.

## Screen

- `$P shot out.png` saves a 50% copy to read; a full-size phone shot costs about 4x the tokens. Crop `out.full.png` to read small text.
- Tap and swipe coordinates are screencap pixels in landscape. They are device-specific and listed in `machine.local.md`. Check them with a screenshot before tapping, and fix the list when something moved.

## Profiling

See `android/tools/README.md`: the Perfetto config, the capture, and `trace_processor` with `android/tools/performance.sql`.
