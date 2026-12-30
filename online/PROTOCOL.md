# Nitro Rift · v1 two-player ghost races

Use WSS. Each connection represents exactly one seat. UTF-8 JSON text frames, maximum 1024 bytes, no user names or chat. These are unranked, non-contact duels. One lap on `neon_harbor`. The server measures progress against a movement envelope, not a simulation of the vehicle.

## Open

- `/v1/quick` joins the worldwide public queue. Quick seats are never offered by join code.
- `/v1/create` creates a private room. Share its 8 decimal digits with the second driver.
- `/v1/join` with the eight digits in the `X-Nitro-Room` upgrade header takes the remaining private seat.
- `/v1/resume` with the same header must send `{"type":"resume","token":"..."}` immediately. Other paths need no initial client frame. Save the token in memory only and never print or put it in URLs. A valid resume replaces the earlier connection. Sequence numbers reset per socket.

Rooms start in `waiting`. Two seats trigger `loading`. Load the race then send `{"type":"ready"}` from each loaded client. Both ready starts a 6-second `countdown`. Use server time to release controls at `startAt` even before `racing` arrives. Never pause the shared clock. A reconnect retains its race and remaining time. The lobby expires after 120 s, loading after 120 s, race after 600 s. Disconnected seats have 30 s to return. Results remain for 60 s. Send `{"type":"leave"}` to abandon explicitly. A player leaving before countdown cancels the room.

## Server frames

- `{"type":"welcome","code":"01234567","slot":0,"token":"...","colo":"BOM","region":"auto","now":123}` on every successful connection, followed by state. Slot is 0 or 1. Colo is the ingress edge, region is the room placement policy. Neither identifies the physical host.
- `{"type":"state","phase":"loading","now":123,"startAt":0,"connected":[true,true],"ready":[false,false],"times":[0,0],"winner":-1}` at transitions. Times and clocks in ms, server timestamps Unix epoch. 0 unfinished, -1 DNF, positive elapsed finish time. The first accepted finish opens a 180 ms server window. Two verified finishes in the window draw with two positive times and winner -1. Otherwise the other seat gets DNF. The invalid field identifies a driver whose frozen finish was rejected for 2.5 seconds, or -1. Winner -1 until results or no winner. A forfeit can award a win without a finish.
- `{"type":"pong","id":1,"now":123}` for `{"type":"ping","id":1}` (number). Send at least every 5 s, including in menus. Use RTT and midpoint clock offset. Connections idle for 20 s time out (120 s while loading the map).
- `{"type":"error","reason":"..."}` terminal, e.g. room_unavailable, expired, invalid_resume, cancelled, timeout, protocol. Handle transport failures separately and retry resume only while eligible.

## Movement

Starting at GO, send `{"type":"pose","seq":1,"x":0,"y":0,"z":0,"pitch":0,"yaw":0,"roll":0,"progress":0}` up to 10 Hz. UE cm, angles degrees normalized to ±360. Sequence is an increasing nonnegative integer. Progress is a fraction [0,1], initially 0, 1 only when the game validates the entire lap. Send the first crossing immediately and retry at the normal cadence until results. Server relays accepted frames to the rival only with extra fields `slot` and `now`. Invalid, impossible, stale and premature samples cannot award a win. Repeated invalid finish attempts end the race as a loss. Never send identities or results. Only the room decides the outcome.

## Limits and trust boundary

The entire environment admits up to 200 new rooms per UTC day and 50 in any 16-minute window. Quick and private admission share this budget. One global broker handles only admission, issues unpredictable numeric invitations and allocates a random object ID for each race. A cap hit returns HTTP 429. The edge binding additionally limits handshakes per source IP, per Cloudflare location. All clients must handle rejected upgrades. A private invitation is a bearer code for the one remaining seat, never a resume credential. Never put the token in diagnostics. Existing seats remain resumable when the creation budget fills.

The room accepts at most 15 incoming frames/s per connection with a 10-frame burst. The server checks course bounds, time, sequence, cumulative distance, plausible displacement and finish-line position. It cannot know how a driver generated the samples. This is casual play with no ranked or monetary stakes. Room creation caps are not a billing ceiling or global DDoS protection.
