"""Run two real, muted Unreal -game clients against a staging-only queue.
Run under editor_lock.sh after building NeonApexEditor. Does not access player saves.
"""
import argparse
import os
from pathlib import Path
import re
import secrets
import subprocess
import time

p = argparse.ArgumentParser()
p.add_argument("output", type=Path)
p.add_argument("--engine", type=Path, default=Path(os.getenv("ENGINE", "/Users/Shared/Epic Games/UE_5.9")))
args = p.parse_args()
root = Path(__file__).resolve().parent.parent
out = args.output.resolve()
out.mkdir(parents=True, exist_ok=True)
pool = f"{secrets.randbelow(100000000):08d}"
keys = out / "duel.keys"
keys.write_text("wait online 20\nwait racing 90\nsave\n")
clients = []
try:
    for i in range(2):
        log = out / f"client{i}.log"
        cmd = [args.engine/"Engine/Binaries/Mac/UnrealEditor-Cmd", root/"Game/NeonApex.uproject",
               "-game", "-nullrhi", "-unattended", "-nosound", "-ApexNoMusic", "-ApexAudioMute",
               "-NoSplash", "-NoP4", "-NoCrashDialog", "-notraceserver", "-traceautostart=0",
               "-corelimit=2", "-NoSaveConfig", "-NoWrite", "-NoLiveCoding", "-DisablePlugins=ModelContextProtocol",
               "-ApexOnlineStage", "-ApexPool="+pool, "-ApexMenuScreen=online",
               "-ApexTestQuickMatch", "-ApexAutoplay", "-ApexQuitAtFinish", "-ApexQuitAfter=360",
               f"-ApexSaveSlot=OnlineQA_{pool}_{i}", f"-ApexKeys={keys}",
               f"-abslog={log}", "-stdout", "-FullStdOutLogOutput", "-FORCELOGFLUSH"]
        with (out / f"client{i}.stdout").open("wb") as stream:
            clients.append(subprocess.Popen(cmd,stdout=stream,stderr=subprocess.STDOUT))
        if not i:
            time.sleep(6)
            assert clients[0].poll() is None, "first game exited before pairing"
    start = time.monotonic()
    while any(c.poll() is None for c in clients):
        elapsed = time.monotonic()-start
        for i in range(2):
            text = (out / f"client{i}.stdout").read_text(errors="replace")
            if elapsed > 100 and "ApexDuel: GO offset_ms" not in text:
                raise RuntimeError(f"client {i} did not start")
            if "ApexOnline: Could not connect" in text or "ApexOnline: Race session expired" in text:
                raise RuntimeError(f"client {i} network failure")
        if elapsed > 390:
            raise TimeoutError("duel did not settle")
        time.sleep(3)
    assert all(c.returncode == 0 for c in clients)
    results = []
    times = []
    for i in range(2):
        text = (out / f"client{i}.stdout").read_text(errors="replace")
        assert "ApexDuel: received rival transform" in text
        assert "ApexKeys: reached 'racing'" in text
        assert "ApexDuel: GO offset_ms" in text
        m = re.search(r"ApexDuel: authoritative result slot=(\d) winner=(-1|[01])", text)
        assert m and not re.search(r"Fatal error|Ensure condition failed|Assertion failed",text)
        results.append(m.groups())
        state = re.search(r"ApexOnline: results slot=([01]) winner=(-1|[01]) times=(-?[0-9.]+),(-?[0-9.]+)", text)
        assert state and state.groups()[:2] == m.groups()
        times.append(tuple(map(float, state.groups()[2:])))
    assert results[0][0] != results[1][0] and results[0][1] == results[1][1]
    assert times[0] == times[1]
    if results[0][1] == "-1":
        assert min(times[0]) > 0 and abs(times[0][0]-times[0][1]) < .180
    else:
        assert times[0][int(results[0][1])] > 0
    assert any("checkpoint lap completed" in (out/f"client{i}.stdout").read_text(errors="replace") for i in range(2))
    print("PASS online lobby, both racers, ghost updates, shared outcome",results,times[0])
finally:
    for c in clients:
        if c.poll() is None:
            c.terminate()
            c.wait(timeout=25)
