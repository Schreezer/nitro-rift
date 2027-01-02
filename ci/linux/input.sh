# Sourced by the tests that play the packaged game like a person: a virtual screen with a window manager, real key presses.
# The public game refuses to go online with any test flag, so this is the only honest way to test that.
screen() { # display number
  export DISPLAY=:$1; Xvfb ":$1" -screen 0 1280x720x24 >/dev/null 2>&1 & sleep 2; openbox >/dev/null 2>&1 & sleep 1
}
win() { xdotool search --onlyvisible --name 'N(eon|itro|EON|ITRO)' 2>/dev/null | head -1; }
waitwin() { for _ in $(seq 1 "$1"); do [[ -n "$(win)" ]] && return 0; sleep 2; done; return 1; }
# Short taps: a key held for half a second repeats and moves the menu twice. Taps queue up, so a slow frame does not lose them.
press() { for k in "$@"; do xdotool windowfocus "$(win)" 2>/dev/null; xdotool keydown "$k"; sleep "${HOLD:-0.08}"; xdotool keyup "$k"; sleep "${GAP:-1}"; done; }
look() { import -window root "$PICS/$1.png" 2>/dev/null; }
# The settings a player with a weak computer would choose, written before the first start: everything low, no mirrored water.
low() { # home folder
  local c="$1/.config/Epic/NeonApex/Saved/Config/Linux"; mkdir -p "$c"
  { echo '[ScalabilityGroups]'; echo 'sg.ResolutionQuality=50'
    for q in ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape; do echo "sg.${q}Quality=0"; done; } >"$c/GameUserSettings.ini"
  printf '[SystemSettings]\napex.World.WaterReflections=0\napex.World.SunBeams=0\nr.VolumetricFog=0\n' >"$c/Engine.ini"
}
# Which race server address does the game itself open? Only the server name in the first packet of a connection is kept.
names() { sudo tcpdump -i any -U -s 0 -A 'tcp dst port 443 and (tcp[((tcp[12]&0xf0)>>2)] = 0x16)' 2>/dev/null | grep -aoE --line-buffered 'nitro-rift[a-z0-9.-]*\.(dev|com)' >"$1" & }
