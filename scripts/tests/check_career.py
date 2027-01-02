"""Check the native logs from career.keys and optionally career_replay.keys, in order."""
from pathlib import Path
import re
import sys


def load(filename):
    log = Path(filename).read_text(errors="replace")
    for bad in ("NEVER reached", "Fatal error:", "Assertion failed:", "Ensure condition failed:", "ApexDuel: connecting"):
        assert bad not in log, bad
    assert "ApexDirector: autopilot attached" in log
    assert "ApexMenu: title -> main" in log and "ApexMenu: main -> campaign" in log
    assert "ApexTour: offline event=0 track=neon_harbor laps=1 rivals=2 traffic=0 ride=sparrow" in log
    assert log.count("ApexSave: race result") == 1
    assert log.count("ApexTour: event=0 ") == 1 and "saved=1" in log
    states = []
    for line in log.splitlines():
        if "ApexKeys: credits=" in line:
            states.append({k: int(v) if v.isdigit() else v for k, v in re.findall(r"(\w+)=([\w]+)", line)})
    return log, states


first, saves = load(sys.argv[1])
start, finish, confirm, paid, gated, back = saves
assert (start["credits"], start["clears"], start["parts"], start["races"]) == (5000, 0, 0, 0)
assert "ApexTour: view=1 clears=0" in first and "ApexTour: view=1 clears=1" in first
assert finish["clears"] == 1 and finish["races"] == 1 and 1 <= finish["stars"] <= 3
# The results snapshot reports the active campaign lap count. Returning to the
# menu must restore the player's original setup without changing the balance.
assert finish["laps"] == 1 and start["laps"] == confirm["laps"] == 3
assert finish["credits"] >= 6950 and dict(finish, laps=start["laps"]) == confirm
assert paid["credits"] == finish["credits"] - 900 and paid["parts"] == 1
assert paid == gated == back and first.count("ApexTour: fitted sparrow_engine tier=1") == 1
assert "ApexMenu: campaign -> garage" in first and "ApexMenu: garage -> campaign" in first
print("PASS locked event, actual finish, settlement, confirmation, tier gate, garage return", back)
if len(sys.argv) == 3:
    replay, (restored, result, menu, quick) = load(sys.argv[2])
    assert restored == back and result["laps"] == 1
    assert dict(result, laps=restored["laps"]) == menu == quick
    assert "speed=250.0 accel=3.783" in replay
    assert result["races"] == 2 and result["clears"] == 1 and result["credits"] > restored["credits"]
    new, cr = map(int, re.search(r"newStars=(\d+) eventCR=(\d+)", replay).groups())
    assert new == result["stars"] - restored["stars"]
    assert cr in ({0}, {500, 750}, {1250})[new]
    print("PASS persisted upgrade and replay without duplicate awards, quick race setup restored", quick)
