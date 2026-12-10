#!/bin/sh
# usage: phone.sh <cmd> [args]
#   dev                       print the adb device id
#   shot <out.png> [scale%]   screenshot, 50% by default (full size at <out>.full.png)
#   tap X Y | swipe X1 Y1 X2 Y2 [ms] | hold X Y ms | key KEYCODE_BACK
#   mute <Game> / unmute <Game>   back up User/<Game>/Gothic.ini and turn sound off / restore it and verify
#   play <Game> "<args>"      start a game through the launcher, e.g. play Gothic2 "-save q1"
#   stop                      force-stop the launcher and the game
#   wake                      wake the screen and dismiss the keyguard (no settings change)
#   saves <Game>              list the saves of a game, newest first
#   log <Game>                print the game log
# <Game> is a folder name: Gothic1, Gothic2, Gothic2Classic, Archolos
set -e
PKG=org.opengothic.launcher
FILES=/sdcard/Android/data/$PKG/files
# A device passed in by the caller wins over machine.local.env, which may set it empty
caller_device=$OG_ADB_DEVICE
env="$(dirname "$0")/../../machine.local.env"
[ -f "$env" ] && . "$env"
OG_ADB_DEVICE=${caller_device:-$OG_ADB_DEVICE}
# Remote lab devices tunnel in as localhost:<port>; never pick one by accident
D=${OG_ADB_DEVICE:-$(adb devices | awk 'NR>1 && $2=="device" && $1!~/^localhost:/{print $1; exit}')}
[ -n "$D" ] || { echo "phone.sh: no adb device (wireless adb is found over mDNS, try again in a few seconds)"; exit 1; }
A="adb -s $D"
cmd=$1; shift || true
case "$cmd" in
  dev)    echo "$D" ;;
  shot)   out=$1; full="${out%.png}.full.png"
          $A exec-out screencap -p > "$full" && magick "$full" -resize "${2:-50}%" "$out" ;;
  tap)    $A shell input tap "$1" "$2" ;;
  swipe)  $A shell input swipe "$1" "$2" "$3" "$4" "${5:-300}" ;;
  hold)   $A shell input swipe "$1" "$2" "$1" "$2" "$3" ;;
  key)    $A shell input keyevent "$1" ;;
  wake)   $A shell input keyevent KEYCODE_WAKEUP; $A shell wm dismiss-keyguard ;;
  mute)   ini=$FILES/User/$1/Gothic.ini
          $A shell "test -f $ini.claude-bak" && { echo "phone.sh: backup exists already, unmute first"; exit 1; }
          $A shell "cp $ini $ini.claude-bak"
          # the game takes the first value of a key in a section, so the new lines go right after [SOUND]
          $A shell "grep -q '^\[SOUND\]' $ini || printf '\n[SOUND]\n' >> $ini; sed -i 's/^\[SOUND\]\$/[SOUND]\nsoundEnabled=0\nmusicEnabled=0/' $ini" ;;
  unmute) ini=$FILES/User/$1/Gothic.ini
          $A shell "test -f $ini.claude-bak" || { echo "phone.sh: no backup to restore"; exit 1; }
          $A shell "cp $ini.claude-bak $ini && cmp $ini $ini.claude-bak && rm $ini.claude-bak" && echo restored ;;
  play)   $A shell am start -n $PKG/org.opengothic.app.LauncherActivity --es game "$1" --es args "'$2'" >/dev/null ;;
  stop)   $A shell am force-stop $PKG ;;
  saves)  $A shell "ls -lt $FILES/User/$1/ | grep '\.sav'" ;;
  log)    $A shell "cat $FILES/User/$1/log.txt" ;;
  *)      sed -n '2,15p' "$0"; exit 1 ;;
esac
