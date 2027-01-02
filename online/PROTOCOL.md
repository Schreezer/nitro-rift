# Nitro Rift race protocol v2

Use secure WebSockets with subprotocol `nitrorift.v2`. A room holds 2–8 drivers for one non-contact lap on Neon Harbor. Incoming JSON text frames are limited to 1,024 bytes. Server state fits in 2,048 characters. No player names or chat. The public service speaks only v2.

## Admission

- `/v2/quick` searches the worldwide queue. The broker prefers a driver's coarse region. It allows a new ticket two seconds to attract nearby players before filling from elsewhere. An eight-digit `?pool=` isolates test matchmaking.
- `/v2/create` gives the creator an eight-digit private code. Other drivers use `/v2/join` with that code in the `X-Nitro-Room` upgrade header. No invitations in v2 URLs. Treat the code as a secret until entry closes.
- A refused quick, create or join completes the handshake, sends one `{"type":"error","reason":...}` frame and closes with 4000. Reasons are `daily_limit` with `retryIn` seconds, `busy`, `rate_limit` (also too many rooms from one network), `room_unavailable`, `closed` (paused) and `update` (the `X-Nitro-Client` revision is too old). A refused resume keeps its HTTP status.
- `/v2/resume` takes the same header. Send `{"type":"resume","token":"..."}` within five seconds. A valid credential replaces that seat's earlier connection and resets sequence numbers. Keep credentials in memory only and exclude them from diagnostics.
- `welcome` carries code, slot, token, now, colo and region. Colo is the ingress edge. Region denotes placement policy. Neither is proof of the physical room location.
- After a grid locks, the room may close sockets with code 4001 (`moved`) and no error frame. Resume at once with the same code and token. It happens at most once, before anyone is told to load, and never during a countdown or race. Existing clients that treat it as a lost connection also recover.
- The assigned index can change when someone leaves a waiting lobby. Read the personalized slot in every state. The grid is immutable from loading onward. Only the bound connection can control that driver.
- v1 never shipped and is off unless a staging deployment sets `V1=1`. Its two-driver sessions use their own routes, protocol and ticket pool. They retain their original ready and 180 ms settlement rules. v1 rooms are not metered. No format migration is required.

## Timing and lifecycle

Server timestamps are milliseconds since the Unix epoch. Use application `ping` frames with numeric id every four seconds and estimate clock offset from the shortest recent round trips. `pong` echoes id and adds now. Idle connections time out after 20 seconds, extended to 120 seconds during loading.

1. Waiting expires after 120 seconds. The second connected driver starts a 10-second Quick Match or 25-second private window, bounded by that deadline. Eight connected drivers lock immediately. Falling below two resets the window. A lone driver never starts.
2. Load the map when phase is loading. Send `{"type":"ready"}` on grid readiness. When every active driver is ready the server sets startAt six seconds ahead. Loading expires after 120 seconds. At least two ready drivers are needed to continue without slow loaders.
3. Release controls at startAt. Menus cannot pause the shared clock. The race ends after all drivers finish or withdraw, 30 seconds after the first accepted crossing, or ten minutes after GO, whichever is earliest.
4. Disconnected seats have 30 seconds to resume within the current phase deadlines. An explicit leave withdraws just that driver. A confirmed finish survives departure. Before countdown, loss of quorum on a locked grid cancels the start. During the race the last active driver wins by forfeit if nobody has finished. Equal disconnect deadlines are processed together. Results persist for one minute.
5. A terminal error includes reason, such as timeout, cancelled or invalid_resume. A rejected upgrade is a transport failure. Resume only a previously confirmed session.

## Race data

State contains phase, now, startAt, deadline, lockAt, slot, winner and equal-length arrays connected, ready, times, places and out, indexed by slot. An unfinished time is 0. A positive time is server-measured elapsed milliseconds. A non-finisher has time -1. Place 0 is unclassified. A unique leader wins, otherwise winner is -1. The out field distinguishes leave, disconnect, load, invalid, timeout and last driver wins.

Send poses at 10 Hz, starting at GO. Send the first crossing immediately, then retry at the normal cadence until a positive time or final outcome. An example frame is `{"type":"pose","seq":1,"x":0,"y":0,"z":0,"pitch":0,"yaw":0,"roll":0,"progress":0}`. Use centimetres, normalized degrees within ±360, an increasing sequence number and progress between zero and one. Only the final checkpoint lap can send 1.

A pose may add `at`, `vx`, `vy` and `vz`: the sender's estimate of the server clock in milliseconds when it sampled the car, and velocity in centimetres per second. All four or none. The room relays them as `age` (milliseconds before `now`, limited to 0–1,000 and never earlier than that driver's previous sample) and rounded velocity. They only help other clients draw the car. Validation, timing and places never read them. Clients without them interoperate in both directions.

The room checks the course, sequence, elapsed time, displacement budget and observed sectors. It relays accepted poses to the other seats with the server time and authenticated slot. A frozen crossing without sufficient evidence for 2.5 seconds disqualifies that driver. Client clocks cannot set results. A finish less than 180 ms after the first time in its group shares that place. Groups do not chain. Tied leaders take places 1, 1, 3. Course checks do not prove honest vehicle simulation. No ranked or career rewards.

## Limits

At most 15 incoming frames per second with a burst of ten per connection. During v2 racing, the room drops excess pose or ping frames, up to a reserve of 240 that refills at 12 a second, before disconnecting. After 1.5 s of silence it also skips poses already over a second old on arrival, so the current position is not rejected as impossible. Dropped frames earn no distance credit or idle extension. New rooms stop when the daily or monthly allowance in `src/budget.js` is spent, or at 50 open rooms. The handshake limiter permits 24 attempts per IP per edge per minute. These limits do not stop raw HTTP traffic.
