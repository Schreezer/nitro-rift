# Nitro Rift online duels

This branch adds a two-driver, one-lap race on Neon Harbor. Both drivers get the Sparrow RS. The rival car is a non-contact visual proxy. Your driving, crashes, ramps and nitro run locally. The clock keeps running when you open the race menu. Results do not change credits, XP or records.

## Play

Use two clients from this branch against the same environment. The previously published desktop downloads and iPhone 0.1.0 build 61469031.0.4 do not contain Online. For staging, launch a Development build with `-ApexOnlineStage`.

1. From the main menu open **Online**. Choose **Quick Match** for a public match or **Create Room** to get an eight-digit invitation.
2. For a private race the second driver picks **Join Room**, enters the code, and confirms. Share codes only with your opponent.
3. Both clients load the course before the server sets a six-second start deadline. The final three seconds are the driving countdown. Both mobile steering layouts use the same controls as offline races.
4. If the server verifies both finishes less than 180 ms apart, the race is a draw. Otherwise the first verified lap wins and the other driver receives DNF. A driver who leaves after the countdown is scheduled forfeits. A dropped connection has a 30-second reconnect window while the process retains its seat. Leaving before the countdown cancels the pairing.

The regular **Race** button, garage and settings work without a connection. A network interruption does not convert an online race into an offline reward.

## How it runs

- Cloudflare Workers accepts WebSocket upgrades and applies an edge connection limit. The SQLite Queue Durable Object assigns one public waiting seat or routes a private invitation. The queue handles admission only. Each race has a separate Room Durable Object, so the host machine can be offline.
- A new room uses Cloudflare's [automatic placement](https://developers.cloudflare.com/durable-objects/reference/data-location/) near the initiating edge. Quick Match gives a waiting driver up to two seconds to find someone from the same coarse region before matching worldwide. The original invitation and reconnect always route to the same room. Physical object placement cannot be inferred from the ingress airport code alone.
- Room state survives hibernation using SQLite state and socket attachments. The server owns seat assignment, readiness, deadlines, elapsed time, disconnections, forfeits, validation and settlement. It checks incoming transforms against the track and a motion budget. It cannot certify wheel contacts, controller input or a fully honest lap. This is casual play with no ranked or transferable reward. Network delay can influence close finishes.
- The game sends up to ten poses per second plus an immediate first finish. It estimates server time from short ping round trips and filters opponent motion. Horizontal prediction stops at 80 ms or four metres, whichever comes first. A stale opponent disappears until fresh data arrives. It keeps reconnect credentials in memory. Do not include them in URLs, logs, saved games or telemetry. See [protocol and caps](PROTOCOL.md).

## Build and verify

Use Node 24 with the local Cloudflare CLI and Vite plugin. In this directory run `npm ci`, `npm test`, then `npx cf deploy --mode staging --dry-run`. Confirm the intended existing account and separate service name before deploying. The config declares the two SQLite classes, per-location handshake limit, sampled application logs with automatic invocation logs and traces disabled and separate staging and production names. No API key belongs in this tree. The game endpoints in ApexOnline.cpp must match the verified workers.dev domain.

Use `BASE=wss://nitro-rift-races-stage.chiragmgg.workers.dev QUICK=1 node test/smoke.mjs` to exercise staging. The smoke creates actual rooms and uses a synthetic lap. The isolated Quick Match pool is only accepted on staging. Omit QUICK when doing a private production check. Set `LIFECYCLE=1` to test a mid-race outage and real 30-second server expiry separately. The health endpoint is `GET /health`.

From the repository root, use a Development editor build with imported art. Run `bash scripts/editor_lock.sh python3 scripts/test_online_pair.py /path/to/test-output` with room for two headless game processes. This drives the Online menu selection through its navigation handler without a focused Slate window. Both clients use the game's autopilot and separate save slots. Verify both clients received rival transforms and the same winning seat, at least one legal lap completed, and both exited cleanly. This test cannot verify rendered HUD, phone sensors, touch feel or device performance.

For a bounded staging placement comparison run `node test/profile.mjs auto geo geo auto`. Each trial creates a new private room. Both peers measure TCP connection time, application ping and cross-client relay. Staging includes three warm edge-to-room RPC timings, excluding queue work, connection setup and client transit. The legacy geography arm forces a hint based on the initiating IP. The normal arm leaves placement to Cloudflare. These calls cost real requests and consume the same staging room budget. Use the edge codes to group the samples. Paired clients on one Mac cannot stand in for two distant devices.

Before releasing a client, check real handheld UI and background/foreground recovery, physical controls, latency on distinct networks, offline races, the exact Shipping module list, signing and bundled notices. Public production requires independent review and matching deployment and health checks.

## Usage bounds

New room allocations stop at 200 per UTC day and 50 per rolling 16 minutes in each environment. The per-IP handshake limiter allows 24 per 60 seconds per Cloudflare location. These bounds do not cap all requests, attacks, storage or account billing. No paid add-on or plan change is required for the SQLite design.

At 10 Hz per player, a 120-second duel sends about 2,400 movement messages. The [Durable Objects pricing rules](https://developers.cloudflare.com/durable-objects/platform/pricing/) count these as approximately 120 request units, plus session, heartbeat, queue and lifecycle work. Two minutes continuously active at 128 MB cost about 15 GB-s of duration before any included allowance. A 200-race day at that length would be around 24,000 movement request units and 3,000 GB-s, excluding waiting time, retries, storage and other services. [Worker upgrades and quotas](https://developers.cloudflare.com/workers/platform/pricing/) are separate. Check actual shared account usage before increasing caps.
