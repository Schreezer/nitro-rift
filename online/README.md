# Nitro Rift online races

Two to eight drivers race a single lap on Neon Harbor in identical Sparrow RS cars. Opponents are non-contact visual models. Steering, crashes, ramps and nitro run locally. Online results leave credits, XP and records untouched.

## Play

Online is in every build from v0.2.0 on Mac, Linux and iPhone. Downloads up to v0.1.1 do not include it. Development builds can use `-ApexOnlineStage` for the staging service, or `-ApexOnlineLive` to allow scripted test driving against the public one. Shipping builds ignore both.

1. Open **Online** and choose **Quick Match** or **Create Room**. Friends pick **Join Room** and enter the eight digits. Share the code privately.
2. After driver two joins, Quick Match waits up to 10 seconds for more players. Private rooms allow 25 seconds. A full grid locks immediately. Each driver loads the track before the server starts a six-second countdown.
3. Use either mobile steering layout or the usual desktop controls. Opening the menu keeps the clock running. A dropped connection can resume for 30 seconds while the process retains the seat.
4. Finish within 30 seconds of the leader. Verified finishes less than 180 ms apart from the start of a group share a place. Leaving after your time is confirmed keeps the result. A driver who withdraws cannot end the race for the others while at least two remain.

The regular **Race** button, garage and settings work offline. A network interruption cannot convert an online race into an offline reward.

## How it runs

- Cloudflare Workers accepts WebSocket upgrades and applies an edge connection limit. The SQLite Queue Durable Object routes drivers to an open public lobby or routes a private invitation. The queue handles admission only. Each race has a separate Room Durable Object, so the host machine can be offline.
- Staging clients connect to `nitro-rift-stage.pages.dev`, a [free Pages front](edge/README.md) for the same Worker, and fall back to its `workers.dev` name if the handshake fails. The two names use different Cloudflare address ranges, and some ISPs carry the second to another continent.
- When a grid of three or more locks, [home.js](src/home.js) compares the average relay distance from the opener's region with the alternatives. If another region saves at least 40 ms, the room hands the roster to a new room there and every driver resumes with the same token. Two drivers never move, because the opener's room already lies on the path between them. A definite failure leaves the race where it is. If the broker's reply is lost, the old room still closes, so two rooms can never run the same race; if the broker stays unreachable the race is void.
- A new room uses Cloudflare's [automatic placement](https://developers.cloudflare.com/durable-objects/reference/data-location/) near the initiating edge. Quick Match gives a waiting driver up to two seconds to find someone from the same coarse region before matching worldwide. The original invitation and reconnect always route to the same room. Physical object placement cannot be inferred from the ingress airport code alone.
- Room state survives hibernation using SQLite state and socket attachments. The server owns seat assignment, readiness, deadlines, elapsed time, disconnections, forfeits, validation and settlement. It checks incoming transforms against the track and a motion budget. It cannot certify wheel contacts, controller input or a fully honest lap. This is casual play with no ranked or transferable reward. Network delay can influence close finishes.
- The game sends up to ten poses per second plus an immediate first finish. It estimates server time from the shortest of its recent ping round trips. Each pose carries its capture time and velocity, so a rival is drawn where it should be now rather than where it was one journey ago. Projection stops at 350 ms. Poses from older clients keep the earlier limit of 80 ms or four metres. A stale opponent disappears until fresh data arrives. It keeps reconnect credentials in memory. Do not include them in URLs, logs, saved games or telemetry. See [protocol and caps](PROTOCOL.md).

## Build and verify

Use Node 24 with the local Cloudflare CLI and Vite plugin. In this directory run `npm ci`, `npm test`, then `npx cf deploy --mode staging --dry-run`. Confirm the intended existing account and separate service name before deploying. The config declares the two SQLite classes, per-location handshake limit, sampled application logs with automatic invocation logs and traces disabled and separate staging and production names. No API key belongs in this tree. Released games use protocol v2 on the public service. Deploy the public service with `npx cf deploy --mode production`, then its front from `edge-live` as described in [edge/README.md](edge/README.md). Staging and production have separate rooms, limits and storage.

To compare entry hostnames, run `node test/latency.mjs nitro-rift-stage.pages.dev nitro-rift-races-stage.chiragmgg.workers.dev -n 8 -s 30`. All arms run in the same window and report round trip, relay, both halves of the relay, percentiles and bytes per driver. `scripts/tests/net_replay.cpp` replays a recorded drive through such timings with the game's own prediction header.

To run the staging scale check, use `node test/scale.mjs 2 4 8`. It uses real sockets and synthetic positions on a single clock. It records payload sizes, RTT, application relay latency, all directed seat pairs and the shared results. Use `GRID=1 BASE=wss://nitro-rift-races-stage.chiragmgg.workers.dev node test/smoke.mjs` for a private roster change, resume and disconnect expiry.

For v1 compatibility use `BASE=wss://nitro-rift-races-stage.chiragmgg.workers.dev QUICK=1 node test/smoke.mjs` to exercise staging. The smoke creates actual rooms and uses a synthetic lap. The isolated Quick Match pool is only accepted on staging. Set `LIFECYCLE=1` to test a mid-race outage and real 30-second server expiry separately. The health endpoint is `GET /health`.

From the repository root, use a Development editor build with imported art. Run `bash scripts/editor_lock.sh python3 scripts/test_online_pair.py /path/to/test-output` with room for two headless game processes. Add `--field` for one native host and seven Node drivers with the staging dependencies installed. This drives the Online menu selection through its navigation handler without a focused Slate window. Both clients use the game's autopilot and separate save slots. Verify both clients received rival transforms and the same times and places, at least one legal lap completed, and both exited cleanly. This test cannot verify rendered HUD, phone sensors, touch feel or device performance.

For a bounded staging placement comparison run `node test/profile.mjs auto geo geo auto`. Each trial creates a new private room. Both peers measure TCP connection time, application ping and cross-client relay. Staging includes three warm edge-to-room RPC timings, excluding queue work, connection setup and client transit. The legacy geography arm forces a hint based on the initiating IP. The normal arm leaves placement to Cloudflare. These calls cost real requests and consume the same staging room budget. Use the edge codes to group the samples. Paired clients on one Mac cannot stand in for two distant devices.

Before releasing a client, check real handheld UI and background/foreground recovery, physical controls, latency on distinct networks, offline races, the exact Shipping module list, signing and bundled notices. Public production requires independent review and matching deployment and health checks.

## Usage bounds

[budget.js](src/budget.js) keeps public races inside the allowance the account already pays for. Rooms report measured use as running totals: incoming messages (20 bill as one), calls, alarms and open time. A new room opens only while the day stays under 25,000 request units and 11,000 GB-s. A lobby reserves 60 units and a locked grid 700, and when reservations alone fill the day the game says busy rather than sold out. The month, which starts on the 4th, counts every broker call as well and stops new rooms at 800,000 units. At 900,000, with no room open, the service stops asking the broker until the month ends. Races under way are never cut off for the allowance.

One network may hold six open rooms and open 60 a day. That also covers several players behind one shared address, who usually join each other's rooms. IPv6 visitors count by /64. Ten wrong codes in ten minutes stop reaching the broker. The broker keeps only a short hash of the network, for at most a day or so. At most 50 rooms are open at once. `DAY_UNITS` in the config sets the daily figure. A room closes after 3,000 units, more than an honest full grid uses even at the ten-minute limit.

When the allowance is spent the game says so and when new races open. To pause new races, set `ONLINE` to `"0"` in `cloudflare.config.ts` and deploy. To require an update, raise `ClientRevision` in the game and later `MIN_CLIENT` here. None of this limits a flood of raw HTTP requests to the public address, which bill as Worker requests. The plan includes ten million of those a month.

An eight-driver, two-minute lap at 10 Hz sends 9,600 poses to the room and at most 67,200 relays. At the [Durable Objects 20:1 incoming WebSocket ratio](https://developers.cloudflare.com/durable-objects/platform/pricing/) that is 480 request units for movement, about 12 for four-second heartbeats and 16 for the eight admissions and upgrades, plus readiness, alarms and reconnects. Outgoing frames still consume bandwidth and processing. Allow roughly 520 request units and 15 GB-s at 128 MB per continuously active two-minute room, before the lobby, storage and retries.

That allows about 45 full grids or 150 two-driver races a day. In December 2026 everything else on the account used about 30,000 of its 1,000,000 monthly units. Check again before raising the cap.

## Isolated poor-link check

Build the Development editor with the imported assets. From the repository root, run `bash scripts/editor_lock.sh python3 scripts/test_online_pair.py --local /path/to/fresh-output`. This test binds one ephemeral port on 127.0.0.1. It uses the real room handler with in-memory socket, alarm and storage adapters. No matchmaking service, credentials, network shaping or public traffic is required. The editor runs the Quick Match menu handler on the game entry point with no audio or rendering. Seven scripted drivers and one Unreal autopilot must agree on all eight times and places.

The fixture delays initial ping replies, introduces ordered jitter at 10–30 seconds, drops approximately one in five ordinary position samples at 30–45 seconds, then holds and drains queued messages during three 1.1-second stalls. It breaks the connection at 60 seconds and rejects early reconnect attempts. A 21-second outbound outage at 68 seconds exercises the room's idle timeout and a second authenticated return. From 92–100 seconds the fixture groups deliveries at 15 Hz. The controller does not slow the rest of the Mac.

Compile `scripts/tests/poor_link.cpp` as C++17 for deterministic baseline and candidate comparisons. Its CSV separates modeled ping and movement transit from the age of the last pose, bounded prediction, smoothing error and total visible position lag at 45 m/s. Hidden stale frames are counted separately. This is a model, not screen latency. The native ApexLink log compares both filters against identical live targets in centimetres. It is enabled only on the local Development editor path.
