#!/bin/sh
# usage: shot.sh <out.png> [scale%]   (default scale 40)
# Captures the game window even on a hidden workspace (grim -T with the window's foreign-toplevel id),
# then writes a downscaled copy to <out.png> and the full-size capture to <out>.full.png for crops.
out=$1; scale=${2:-40}
command -v hyprctl >/dev/null && [ -n "$HYPRLAND_INSTANCE_SIGNATURE" ] || {
  echo "shot.sh: window capture is only implemented for Hyprland (grim -T); extend it for this compositor"; exit 1; }
id=$(hyprctl clients -j | python3 -c "
import json,sys
for c in json.load(sys.stdin):
    if c['title'] in ('Gothic','Gothic II','OpenGothic'): print(c['stableId']); break")
[ -n "$id" ] || { echo "shot.sh: game window not found"; exit 1; }
full="${out%.png}.full.png"
grim -T "$id" "$full" && magick "$full" -resize "$scale%" "$out"
