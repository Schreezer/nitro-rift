# Sourced by the tests that play the packaged game like a person: a virtual screen with a window manager, real key presses.
# The public game refuses to go online with any test flag, so this is the only honest way to test that.
screen() { # display number
  export DISPLAY=:$1; Xvfb ":$1" -screen 0 1280x720x24 >/dev/null 2>&1 & sleep 2; openbox >/dev/null 2>&1 & sleep 1
}
win() { xdotool search --onlyvisible --name 'N(eon|itro|EON|ITRO)' 2>/dev/null | head -1; }
waitwin() { for _ in $(seq 1 "$1"); do [[ -n "$(win)" ]] && return 0; sleep 2; done; return 1; }
press() { for k in "$@"; do xdotool windowfocus "$(win)" 2>/dev/null; xdotool keydown "$k"; sleep "${HOLD:-0.25}"; xdotool keyup "$k"; sleep "${GAP:-1}"; done; }
look() { import -window root "$PICS/$1.png" 2>/dev/null; }
