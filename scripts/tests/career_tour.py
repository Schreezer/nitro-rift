"""Drive the tour in three game launches, then verify native logs against an independent payout schedule.

Generate one chapter with 'python3 scripts/tests/career_tour.py keys 1 > first.keys'.
Verify with 'python3 scripts/tests/career_tour.py check first.log second.log third.log'.
Use one clean CareerQA slot and reopen it across chapters. No grants or synthetic finishes.
"""
import argparse
from pathlib import Path
import re

# Laps, rivals, traffic, place target, skill threshold, first-clear CR.
EVENTS = [
    (1, 2, 0, 2, 500, 900), (1, 3, 0, 3, 250, 1100),
    (1, 4, 0, 3, 1, 1300), (1, 4, 1, 2, 2, 1600),
    (1, 5, 1, 3, 1, 1800), (1, 5, 0, 3, 1, 2000),
    (2, 5, 1, 3, 3, 2200), (2, 6, 1, 2, 1, 2500),
    (2, 7, 1, 2, 1, 2800), (2, 7, 0, 2, 1200, 3100),
    (2, 7, 1, 1, 3, 3500), (3, 7, 1, 1, 10000, 4000),
]
RIDES = ("sparrow", "hexrunner", "vanta", "novazero")


def keys(chapter):
    print("wait title 60\nsleep 1\nkey Enter\nwait main 8\nsleep 0.5\nkey Enter\nwait campaign 8\nsleep 0.5\nsave")
    if chapter == 1:
        # Equip a real upgrade. The two chapter cars must still spawn with stock stats.
        print("key Down\nkey Down\nkey Down\nkey Enter\nkey Enter\nkey Up\nkey Up\nkey Up\nsave")
    for _ in range(4):
        print("key Enter\nwait racing 70\nwait results 240\nsleep 1\nsave")
        print("key Enter\nwait campaign 35\nsleep 0.4\nsave")
    # The previous ride from the first owned car is the newest chapter prize.
    # For subsequent chapters, move right from the last prize to the new one.
    print("key Down\nkey Down\nkey " + ("Left" if chapter == 1 else "Right"))
    print("key Down\nkey Down\nkey Down\nkey Down\nkey Enter\nwait garage 8\nsleep 0.4")
    print("key Escape\nwait campaign 8\nsleep 0.4\nsave\nquit")


def snapshot(line):
    return {k: int(v) if v.isdigit() else v for k, v in re.findall(r"(\w+)=([\w]+)", line)}


def verify(paths):
    previous = None
    for chapter, path in enumerate(paths):
        log = path.read_text(errors="replace")
        for bad in ("NEVER reached", "Fatal error:", "Assertion failed:", "Ensure condition failed:",
                    "CareerCheck:", "ApexDuel:", "ApexGrantCredits", "ApexQuickRace", "ApexRestartTest"):
            assert bad not in log, (path, bad)
        for route in ("title -> main", "main -> campaign", "campaign -> garage", "garage -> campaign"):
            assert "ApexMenu: " + route in log, (path, route)
        assert log.count("ApexSave: race result") == log.count("ApexTour: event=") == 4
        blocks = log.split("ApexTour: offline event=")
        assert len(blocks) == 5
        states = [snapshot(line) for line in log.splitlines() if "ApexKeys: credits=" in line]
        initial = states.pop(0)
        if previous is None:
            assert (initial["credits"], initial["races"], initial["parts"], initial["clears"]) == (5000, 0, 0, 0)
            previous = states.pop(0)
            assert previous == dict(initial, credits=4100, parts=1)
        else:
            assert initial == previous, ("reopen changed the profile", previous, initial)
        assert len(states) == 9
        for offset, block in enumerate(blocks[1:]):
            i = chapter * 4 + offset
            laps, rivals, traffic, target, goal, clear = EVENTS[i]
            track = "solar_canyon" if i % 2 else "neon_harbor"
            ride = RIDES[chapter]
            assert block.startswith(f"{i} track={track} laps={laps} rivals={rivals} traffic={traffic} ride={ride} ")
            assert ("speed=250.0 accel=3.783", "speed=290.0 accel=3.200", "speed=335.0 accel=2.600")[chapter] in block.splitlines()[0]
            assert "ApexDirector: autopilot attached" in block and "ApexAI: PACK t " in block
            assert "reached 'racing'" in block and "reached 'results'" in block and "reached 'campaign'" in block
            awards = re.findall(r"ApexTour: event=(\d+) skill=(\d+) newStars=(\d+) eventCR=(\d+) prize=(.*?) saved=1", block)
            results = re.findall(r"ApexSave: race result P(\d+)/(\d+) score=(\d+) credits=\+(\d+)", block)
            assert len(awards) == len(results) == 1
            event, skill, stars, bonus, prize = awards[0]
            place, field, score, earned = map(int, results[0])
            assert int(event) == i and field == rivals+1 and 1 <= place <= field
            if i in (0, 11):
                assert int(skill) == score
            placed, skilled = place <= target, int(skill) >= goal
            assert int(stars) == 1 + placed + skilled
            assert int(bonus) == clear + placed*(500 + 250*chapter) + skilled*(750 + 500*chapter)
            assert prize == (("HEXRUNNER DR", "VANTA", "NOVA ZERO")[chapter] + " UNLOCKED" if offset == 3 else "")
            finish, menu = states.pop(0), states.pop(0)
            assert finish["laps"] == laps and dict(finish, laps=3) == menu
            assert menu["races"] == menu["clears"] == i+1 and menu["parts"] == 1
            assert menu["stars"] == previous["stars"] + int(stars)
            assert menu["car"] == ride and menu["track"] == "neon_harbor"
            assert menu["opponents"] == 7 and menu["traffic"] == 1
            base = {1: 3000, 2: 2000, 3: 1500}.get(place, 600)
            pay = base*(70 if field < 4 else 85 if field < 7 else 100)//100 + 650*(laps-1)
            xp = previous["xp"] + min(score, 15000)//5 + {1: 600, 2: 450, 3: 350}.get(place, 150)
            level = previous["level"]
            while xp >= 1000*level + 100*level*(level-1):
                level += 1
                pay += level*250
            assert menu["xp"] == xp and menu["level"] == level
            assert earned == pay + min(score//10, 1400*laps) + int(bonus)
            assert menu["credits"] == previous["credits"] + earned
            print(f"{i+1:02d} {ride:10} P{place}/{field} score={score} skill={skill}/{goal} stars={stars} "
                  f"event={bonus} earned={earned} bank={menu['credits']} level={level} {prize}")
            previous = menu
        assert states[0] == dict(previous, car=RIDES[chapter+1])
        previous = states[0]
    print(f"PASS {4*len(paths)} real race settlements, {previous['stars']} stars, {len(paths)} chapter cars")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(required=True, dest="mode")
    actions.add_parser("keys").add_argument("chapter", type=int, choices=(1, 2, 3))
    actions.add_parser("check").add_argument("logs", type=Path, nargs="+")
    args = parser.parse_args()
    if args.mode == "keys":
        keys(args.chapter)
    else:
        if len(args.logs) > 3 or not __debug__:
            parser.error("supply up to three logs in order and enable Python assertions")
        verify(args.logs)
