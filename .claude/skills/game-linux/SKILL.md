---
name: game-linux
description: Run, drive and screenshot an OpenGothic desktop build on Linux (Gothic 1, Gothic II, mods) without disturbing the person at the screen - hidden window, no focus, no audio, X11 key input, window capture, Marvin console, saves. Use for any live in-game check of a desktop build.
---

# OpenGothic on Linux

First read `.claude/skills/machine.local.md` (machine-specific: game dirs, prepared saves, desktop) if it exists. Scripts read `.claude/skills/machine.local.env`; create it from `machine.env.example` when it is missing.

**Self-improving:** this skill is maintained by whoever uses it. When a step fails, a workaround is found, or something takes more than one try, fix this file or the scripts right away, without asking. Machine-specific facts go to `machine.local.md`, everything general goes here. Remove what turns out to be wrong.

## Scripts (`.claude/skills/game-linux/scripts/`, call them by absolute path)

| Script | Does |
|---|---|
| `run.sh <exe> <testdir> [args]` | starts the game with cwd = testdir, prints the pid. On Hyprland: hidden workspace, no focus |
| `xkey.py <cmd>...` | keys, chords, text and clicks into the game window (see its header) |
| `shot.sh <out.png> [scale%]` | screenshot of the game window, 40% by default, full size at `<out>.full.png` |
| `kill.sh <exe>` | closes the game started from that executable |

Hiding and capturing a hidden window need Hyprland (`hyprctl`, `grim -T`). On another compositor `run.sh` starts the game normally and `shot.sh` says capture is unsupported. Extend the scripts for that compositor and note it here.

Read screenshots at 40% or smaller. To read small text (console, HUD bars), crop the `.full.png` with `magick in.full.png -crop WxH+X+Y out.png`.

## Flow

1. Build `Gothic2Notr`. Keep agent builds apart from the user's. For a PR branch, use a worktree with its own `build/`.
2. Test dir: a folder with `Gothic.ini` from this skill folder (sound and music off). Saves are read from and written to the test dir.
3. `run.sh <exe> <testdir> -g <game dir> -devmode -window -nomenu [-save N | -w world.zen]`
   - `-nomenu -w world.zen` starts a new game. Without `-nomenu` the game waits in the main menu.
   - `-save N` loads `save_slot_N.sav`. `-save q` loads `save_slot_0.sav`.
4. Wait for the world. The fork's builds log `Memory after load or save` when loading finishes: wait for that line in `log.txt`. Upstream and PR branches never write it, so a wait on it hangs there: always bound the wait with a timeout. Without it, loop `shot.sh` and look. The color count (`magick x.png -format %k info:`) also passes on the loading screen and the intro video, so it alone is not enough. Console commands sent during loading fail with "Unknown command".
5. Drive the game with `xkey.py` and check it with `shot.sh`.
6. `kill.sh <exe>` before editing or rebuilding. Never leave a stale game running.

## Input

- `xkey.py` picks the backend from the window:
  - Upstream Tempest gives an XWayland window. Hyprland `send_shortcut` does not reach it, so `xkey.py` sends X11 events directly.
  - The fork's Tempest (`wayland-input`) gives a native Wayland window. `xkey.py` uses Hyprland `send_shortcut` and `send_key_state` there. Keys and text work, mouse clicks do not. Since Hyprland 0.57.2 `send_key_state` needs `mods`, and a failed dispatch is silent: run it by hand with `hyprctl` to read the error. Even with `mods` set, held keys do not reach the game on Hyprland 0.57.2 (the dispatch answers `ok`, the game sees nothing). Drive movement on the phone (game-android) until this is solved.
  - Both work without focus.
- The process cannot be found with `pgrep -x Gothic2Notr`, because its main thread is named "Main thread". Use `kill.sh`, or match the full command line with `ps -eo pid,args`. Never use `pkill -f`, which also matches the calling shell.
- Movement is WASD: `w` forward, `s` back, `a`/`d` turn. Arrow keys do nothing with the default bindings.
- Action is `Control_L`. A spell cast or a melee swing needs Action held together with forward: `hold:Control_L+w:6000`.
- A background `xkey.py hold:...` is killed when the calling shell command ends, and the keys stay pressed. Shortcuts like F2 then stop working. Run the hold in the foreground, or `&` it and `wait` in the same command. To recover, send `up:Control_L+w`.
- Inventory: `Tab`. `Return` uses or equips the selected item. Opening the inventory puts the readied weapon or spell away.
- Weapon slots: `1` melee, `2` ranged, `3` and up for spells.
- Dialogue: `Escape` skips a line. Choices use `Down` and `Return`. The last option is usually END.
- Skip a video: `Escape`.

## Console (Marvin, needs `-devmode`)

- `F2` opens the console. It is modal: `Escape` closes it, and F2 does not. If F2 seems to do nothing, take a screenshot. A stuck key or an open menu is the usual reason.
- `give <INSTANCE>` puts an item in the hero's inventory. It exists on the fork's `android` branch, not upstream. On an upstream worktree, apply it uncommitted and remove it before committing:
  `git -C <android checkout> show 91c3ae32 -- common/marvin.cpp common/marvin.h | git apply -3 && git restore --staged common/marvin.*`
- `insert <INSTANCE>` spawns an item or NPC in the world at the hero's feet. Step back with `hold:s:1000` to see it.
- Other commands:
  - `cheat god`, `cheat full` (full HP only, not mana)
  - `goto waypoint <WP>`, `set time H M`
  - on `android` only: `toggle fly`, `save pos <name>`, `load pos <name>`
- Instance names are the uppercase script symbols. List them with `strings <game>/_work/DATA/scripts/_compiled/GOTHIC.DAT | grep -i <part>`.
- With `-devmode`, F5 freezes the camera instead of quicksaving.

## Saving

- In-game menu: `Escape` (it opens with Save Game selected), `Return`, `Return` on the slot, `text:<name>`, `Return`. The file `save_slot_N.sav` appears in the test dir.
- Every save stores a screenshot of the game, which can also serve as evidence.

## Gothic 1 items

- `ITARSCROLLTELEKINESIS` (scroll, needs no magic circle)
- `ITARRUNETELEKINESIS` (rune, needs the magic circle)
- `ITFO_POTION_MANA_PERMA_03` (+15 max mana; does not refill current mana)
- `ITFO_POTION_MANA_03` (refills mana)
- `ITMINUGGET`
