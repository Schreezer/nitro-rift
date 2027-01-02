"""Run muted Unreal games against staging, or use --local for isolated poor-link QA.
Run under editor_lock.sh after building NeonApexEditor. Does not access player saves.
"""
import argparse
import json
import os
from pathlib import Path
import re
import secrets
import subprocess
import time

p = argparse.ArgumentParser()
p.add_argument("output", type=Path)
p.add_argument("--local",action="store_true",help="One Unreal game and seven scripted rivals on loopback only")
p.add_argument("--field",action="store_true",help="One Unreal driver and seven Node staging peers")
p.add_argument("--live",action="store_true",help="Use the public service instead of staging, in an isolated matchmaking pool")
p.add_argument("--engine", type=Path, default=Path(os.getenv("ENGINE", "/Users/Shared/Epic Games/UE_5.9")))
args = p.parse_args()
root = Path(__file__).resolve().parent.parent
out = args.output.resolve()
out.mkdir(parents=True, exist_ok=True)
if args.live and args.local:
    p.error("--live and --local exclude each other")
pool = f"{secrets.randbelow(100000000):08d}"
keys = out / "duel.keys"
keys.write_text("wait online 20\nwait racing 90\nsave\n")
instances = 1 if args.field or args.local else 2
clients = []
peers = None
try:
    network="-ApexOnlineLive" if args.live else "-ApexOnlineStage"
    service="wss://nitro-rift-online.pages.dev" if args.live else "wss://nitro-rift-stage.pages.dev"
    if args.local:
        portfile=out/"fixture.port"
        if portfile.exists():
            raise RuntimeError("use a fresh test output directory")
        with (out/"peers.json").open("wb") as report:
            peers=subprocess.Popen(["node",root/"online/test/poor-link.mjs",portfile],
                env={**os.environ,"NITRO_TEST_POOL":pool},stdout=report)
        deadline=time.monotonic()+10
        while not portfile.exists() or not portfile.stat().st_size:
            if peers.poll() is not None or time.monotonic()>deadline:
                raise RuntimeError("local room did not start")
            time.sleep(.05)
        network=f"-ApexLoopback={int(portfile.read_text())}"
    for i in range(instances):
        log = out / f"client{i}.log"
        cmd = [args.engine/"Engine/Binaries/Mac/UnrealEditor-Cmd", root/"Game/NeonApex.uproject",
               "-game", "-nullrhi", "-unattended", "-nosound", "-ApexNoMusic", "-ApexAudioMute",
               "-NoSplash", "-NoP4", "-NoCrashDialog", "-notraceserver", "-traceautostart=0",
               # A windowless game is a background app to macOS, which then stretches the
               # frame limiter's sleeps. Below 20 fps physics runs slower than the room clock.
               "-NSAppSleepDisabled", "YES",
               "-corelimit=2", "-NoSaveConfig", "-NoWrite", "-NoLiveCoding", "-DisablePlugins=ModelContextProtocol",
               network, "-ApexPool="+pool, "-ApexMenuScreen=online",
               "-ApexTestQuickMatch", "-ApexAutoplay", "-ApexQuitAtFinish", "-ApexQuitAfter=360",
               f"-ApexSaveSlot=OnlineQA_{pool}_{i}", f"-ApexKeys={keys}",
               f"-abslog={log}", "-stdout", "-FullStdOutLogOutput", "-FORCELOGFLUSH"]
        with (out / f"client{i}.stdout").open("wb") as stream:
            clients.append(subprocess.Popen(cmd,stdout=stream,stderr=subprocess.STDOUT))
        if args.field and not args.local:
            # Open the scripted sockets only once Unreal actually has the first seat.
            deadline = time.monotonic() + 80
            while "ApexOnline: seat 0 connected" not in (out/"client0.stdout").read_text(errors="replace"):
                if time.monotonic()>deadline or clients[0].poll() is not None:
                    raise RuntimeError("native Quick Match failed to reserve a seat")
                time.sleep(.1)
            with (out/"peers.json").open("wb") as report:
                peers=subprocess.Popen(["node",root/"online/test/scale.mjs","--native"],
                    env={**os.environ,"NITRO_TEST_POOL":pool,"BASE":service},stdout=report)
        elif not i and not args.local:
            time.sleep(6)
            assert clients[0].poll() is None, "first game exited before pairing"
    start = time.monotonic()
    while any(c.poll() is None for c in clients):
        elapsed = time.monotonic()-start
        if peers and peers.poll() not in (None,0):
            raise RuntimeError("scripted peer failure")
        for i in range(instances):
            text = (out / f"client{i}.stdout").read_text(errors="replace")
            if elapsed > 100 and "ApexDuel: GO offset_ms" not in text:
                raise RuntimeError(f"client {i} did not start")
            if "ApexOnline: Could not connect" in text or "ApexOnline: Race session expired" in text:
                raise RuntimeError(f"client {i} network failure")
        if elapsed > 390:
            raise TimeoutError("duel did not settle")
        time.sleep(3)
    assert all(c.returncode == 0 for c in clients)
    if peers:
        assert peers.wait(timeout=20)==0
        report=json.loads((out/"peers.json").read_text())
        text=(out/"client0.stdout").read_text(errors="replace")
        if args.local:
            assert report["counters"]["resumed"]==2 and report["idle"]
            assert text.count("ApexOnline: seat 0 connected")==3
            before_go=text.split("ApexDuel: GO offset_ms=",1)
            assert len(before_go)==2
            assert any(1000 < int(t) < 1500 for t in re.findall(r"ApexOnline: RTT (\d+) ms",before_go[0])), "slow probe missed before GO"
            assert "ApexLink: t=" in text and "ApexLink: idle seat reserved" in text
        rivals=set(map(int,re.findall(r"ApexDuel: received rival transform .* slot=([1-7])",text)))
        assert len(rivals)==7 and "player=1 ghost=7" in text
        assert "ApexKeys: reached 'racing'" in text and "checkpoint lap completed" in text
        assert not re.search(r"Fatal error|Ensure condition failed|Assertion failed",text)
        result=re.search(r"ApexOnline: results slot=0 winner=(-?\d) times=([0-9.,-]+) places=([0-9,]+)",text)
        assert result and "ApexDuel: authoritative result slot=0 winner="+str(report["winner"]) in text
        assert int(result[1])==report["winner"]
        assert [round(float(t)*1000) for t in result[2].split(",")]==report["times"]
        assert list(map(int,result[3].split(",")))==report["places"]
        print("PASS native driver, all seven peers, shared lap times and places", report["places"])
        raise SystemExit(0)
    results = []
    times = []
    for i in range(instances):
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
    assert any("checkpoint lap completed" in (out/f"client{i}.stdout").read_text(errors="replace") for i in range(instances))
    print("PASS online lobby, both racers, ghost updates, shared outcome",results,times[0])
finally:
    if peers and peers.poll() is None:
        peers.terminate()
        peers.wait(timeout=5)
    for c in clients:
        if c.poll() is None:
            c.terminate()
            c.wait(timeout=25)
