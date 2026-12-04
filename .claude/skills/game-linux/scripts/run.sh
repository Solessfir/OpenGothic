#!/bin/sh
# usage: run.sh <Gothic2Notr executable> <test dir> [game args...]
# Starts the game with cwd = test dir (Gothic.ini and saves are read from there). On Hyprland it goes to a hidden
# workspace without focus. Prints the game pid once its window exists. The log goes to <test dir>/log.txt.
env="$(dirname "$0")/../../machine.local.env"
[ -f "$env" ] && . "$env"
ws=${OG_HIDDEN_WORKSPACE:-9}
exe=$(realpath "$1"); dir=$(realpath "$2"); shift 2
[ -x "$exe" ] || { echo "run.sh: no executable $exe"; exit 1; }
[ -f "$dir/Gothic.ini" ] || { echo "run.sh: $dir/Gothic.ini missing (copy the muted one from the skill)"; exit 1; }
if [ -n "$(ps -eo pid=,args= | awk -v e="$exe" '$2==e {print $1}')" ]; then
  echo "run.sh: $exe is already running, close it first (kill.sh)"; exit 1
fi

hypr=0
command -v hyprctl >/dev/null && [ -n "$HYPRLAND_INSTANCE_SIGNATURE" ] && hypr=1
if [ $hypr = 1 ]; then
  # Hyprland stops drawing hidden windows, and the game only simulates while it draws.
  # Runtime-only rule, gone after a Hyprland reload. Never write it into the user's config.
  hyprctl eval 'hl.window_rule({ name = "opengothic-test-render", match = { title = "^(Gothic|Gothic II|OpenGothic)$" }, render_unfocused = true })' >/dev/null
else
  echo "run.sh: not Hyprland, the game starts visible and focused" >&2
fi

launcher="$dir/.launch.sh"
args=""
for a in "$@"; do args="$args '$a'"; done
cat > "$launcher" <<EOF
#!/bin/sh
cd '$dir' && exec '$exe'$args > '$dir/log.txt' 2>&1
EOF
chmod +x "$launcher"
if [ $hypr = 1 ]; then
  hyprctl dispatch "hl.dsp.exec_cmd('$launcher', { workspace = '$ws silent' })" >/dev/null
else
  setsid "$launcher" >/dev/null 2>&1 &
fi

i=0
while [ $i -lt 60 ]; do
  pid=$(ps -eo pid=,args= | awk -v e="$exe" '$2==e {print $1}')
  if [ -n "$pid" ]; then
    if [ $hypr = 0 ] || hyprctl clients -j | grep -q "\"pid\": $pid,"; then echo "$pid"; exit 0; fi
  fi
  i=$((i+1)); sleep 1
done
echo "run.sh: window did not appear, see $dir/log.txt"; exit 1
