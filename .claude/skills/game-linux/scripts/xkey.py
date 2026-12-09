# Sends key and mouse events to the OpenGothic window without focus, even on a hidden workspace.
# - X11/XWayland window (upstream Tempest): XSendEvent. Hyprland's send_shortcut does not reach it.
# - native Wayland window (the fork's Tempest with Wayland input): Hyprland send_shortcut / send_key_state.
#   Mouse clicks are not supported there.
#
# usage: python3 -I xkey.py <cmd> [<cmd> ...]
#   Escape | Return | F2 | Tab | w | 3 ...   tap one key (X keysym names; letters are lowercase)
#   a,b,c                                    tap several keys in order
#   text:give ITFO_POTION_MANA_03            type a string (console, save names)
#   hold:w:1500                              hold a key for 1500 ms
#   hold:Control_L+w:6000                    hold a chord, released in reverse order
#   down:Control_L+w                         press keys and keep them pressed (pair with up:)
#   up:Control_L+w                           release keys (unstick them after an interrupted hold)
#   click:1:500                              hold mouse button 1 for 500 ms at the window center
#   sleep:800                                wait 800 ms
# env OG_TITLE selects the window title (default: Gothic, Gothic II or OpenGothic)
import json, os, subprocess, sys, time
from Xlib import display, X, XK, protocol

titles = [os.environ['OG_TITLE']] if 'OG_TITLE' in os.environ else ['Gothic', 'Gothic II', 'OpenGothic']

def hypr_window():
    try:
        clients = json.loads(subprocess.run(['hyprctl', 'clients', '-j'], capture_output=True, text=True).stdout)
    except Exception:
        return None
    for c in clients:
        if c['title'] in titles:
            return c
    return None

hw = hypr_window()
if hw is not None and not hw['xwayland']:
    target = 'pid:%d' % hw['pid']
    def hypr(lua):
        subprocess.run(['hyprctl', 'dispatch', lua], capture_output=True)
    def key(name, press, shift=False):
        hypr("hl.dsp.send_key_state({ mods = '%s', key = '%s', state = '%s', window = '%s' })" % ('SHIFT' if shift else '', name, 'down' if press else 'up', target))
    def tap(name, shift=False):
        hypr("hl.dsp.send_shortcut({ mods = '%s', key = '%s', window = '%s' })" % ('SHIFT' if shift else '', name, target))
        time.sleep(0.04)
    def click(btn, ms):
        sys.exit("xkey: mouse clicks are not supported for native Wayland windows")
    wayland = True
else:
    wayland = False

d    = display.Display()
root = d.screen().root

def find(w):
    try:
        if w.get_wm_name() in titles and w.get_attributes().map_state==X.IsViewable:
            return w
    except Exception:
        pass
    for c in w.query_tree().children:
        r = find(c)
        if r:
            return r

win = None if wayland else find(root)
if win is None and not wayland:
    sys.exit("xkey: game window not found")

def xkey_(name, press, shift=False):
    kc  = d.keysym_to_keycode(XK.string_to_keysym(name))
    cls = protocol.event.KeyPress if press else protocol.event.KeyRelease
    ev  = cls(time=X.CurrentTime, root=root, window=win, same_screen=1, child=X.NONE,
              root_x=0, root_y=0, event_x=0, event_y=0, state=X.ShiftMask if shift else 0, detail=kc)
    win.send_event(ev, propagate=False, event_mask=X.KeyPressMask if press else X.KeyReleaseMask)
    d.sync()

def xtap_(name, shift=False):
    xkey_(name, True, shift); time.sleep(0.04); xkey_(name, False, shift); time.sleep(0.04)

def xclick_(btn, ms):
    g = win.get_geometry(); x, y = g.width//2, g.height//2
    for press in (True, False):
        cls = protocol.event.ButtonPress if press else protocol.event.ButtonRelease
        ev  = cls(time=X.CurrentTime, root=root, window=win, same_screen=1, child=X.NONE,
                  root_x=x, root_y=y, event_x=x, event_y=y, state=0, detail=btn)
        win.send_event(ev, propagate=False, event_mask=X.ButtonPressMask if press else X.ButtonReleaseMask)
        d.sync()
        if press:
            time.sleep(ms/1000)

if not wayland:
    key, tap, click = xkey_, xtap_, xclick_

CHARS = {' ':'space', '_':'underscore', '.':'period', '-':'minus', ':':'colon', '/':'slash'}

for cmd in sys.argv[1:]:
    if cmd.startswith('text:'):
        for ch in cmd[5:]:
            tap(CHARS.get(ch, ch), shift=ch.isupper() or ch in '_:')
    elif cmd.startswith('hold:'):
        _, keys, ms = cmd.split(':')
        ks = keys.split('+')
        for k in ks:
            key(k, True); time.sleep(0.05)
        time.sleep(int(ms)/1000)
        for k in reversed(ks):
            key(k, False)
    elif cmd.startswith('down:'):
        for k in cmd[5:].split('+'):
            key(k, True); time.sleep(0.05)
    elif cmd.startswith('up:'):
        for k in cmd[3:].split('+'):
            key(k, False)
    elif cmd.startswith('click:'):
        _, b, ms = cmd.split(':')
        click(int(b), int(ms))
    elif cmd.startswith('sleep:'):
        time.sleep(int(cmd[6:])/1000)
    else:
        for k in cmd.split(','):
            tap(k)
