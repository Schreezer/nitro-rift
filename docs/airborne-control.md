# Air rotation: agency without losing the arcade feel

This is a focused iteration on the existing racing physics, not a new driving model.
Grounded steering, drift, boost, jump trajectory, road guidance and camera are not
retuned. The one-time ramp spin and airborne orientation controller are the scope.

## What changed

- A barrel roll rotates about the physical car's longitudinal **X** axis. A
  gravity-relative frame reconstructed from its forward vector supplies **Y**
  (pitch) and **Z** (yaw), even while the shell is upside down. Near vertical,
  damp undefined axes instead of commanding an arbitrary heading.
- The dedicated roll input (or handbrake + steering in air) owns roll. Releasing
  a manual trick brakes its rotation; opposite input can reverse it. A
  partial roll no longer triggers an invisible completion motor.
- A real twisted ramp adds a one-time roll impulse about the actual car's
  long axis, accounting for shell drag at the lip. It carries existing
  momentum and can brake approaching upright, but does not accelerate a
  half-finished roll to meet an estimated landing time. Off-axis or insufficient
  takeoff, a collision, or late/wrong input can lead to a failed roll.
- An active roll suppresses yaw, with hysteresis and a neutral-to-rearm
  steering gate. Fresh steering when upright still deliberately performs a
  flat spin. Pitch gently follows the ballistic path on the stable lateral
  axis, not the axle of an inverted car.
- Descending, released, roughly upright cars get a bounded late alignment to
  the actual landing surface; held input, large attitude errors, and fast ramp
  rotation are not overridden. No pose teleport or forced completion.
- Barrel turns count provisionally; a near-full first ramp turn can include
  the real lip bank (not a generic 270-degree bonus). Complete turns pay the
  unchanged per-roll rewards only after at least 0.18 s of continuous
  wheels-down, upright, forward-travelling contact within a 0.45 s grace
  window measured from first wheel contact. One upright, forward one-wheel
  graze of up to 100 ms followed by a gap of up to 100 ms can retain turns
  observed before contact. Rebound above 200 cm/s along the surface normal,
  repeated separation, or lifting off after two wheels invalidates them.
  These thresholds need real ramp calibration. The game measures twist from
  successive body orientations. At 18–19 fps every frame exceeds
  50 ms. Two consecutive safe samples with frame times above 50 ms and up to
  60 ms earn 50 ms for the interval between them. First contact earns zero.
  This caps credit even at a steady slow cadence. An isolated 55 ms hitch
  earns zero, and its time is never added back. Intervals over 60 ms through
  100 ms spend grace without earning credit. Intervals over 100 ms or unsafe
  support reset stability. The separation clock runs
  from the first zero-wheel observation through the returning contact.
  Roof, side and backward landings and wrecks cannot pay. Multiple actual
  turns can each pay once. Flat-spin and other nitro rewards keep their
  payout semantics. Flat-spin
  angle now measures actual heading change instead of the rolling local up.

- The HUD and Big Air score use game time from the first unsupported sample
  through wheel contact. They exclude grounded intervals during a graze.
  A delay over 100 ms receives only the original capped step. Steering,
  suspension, air control and nitro rates keep the original physics clock.

## Verification

The portable test exercises the actual header included by the game:
```sh
bash scripts/test_air_control.sh
```
It checks the control frame through rotations, manual input/release/reversal,
yaw gating, bounded landing help, damped synthetic ramp integration at 30/60/120
Hz and left/right roll, complete/repeat/partial turn accounting and the stable
landing reward gate. It is not an Unreal/Chaos physics integration test.

### Native A/B gate before release

Build in Unreal Engine 5.9; keep the previous default air controller available
with `-ApexOldAirControl`. This switch does not change ramp geometry; it is
separate from the existing `-ApexOldLaunch` comparison. Use the same track,
car, scripted inputs and frame rate on each head.

Example, with `E` pointing at UnrealEditor:
```sh
"$E" "$PWD/Game/NeonApex.uproject" -game -windowed -ApexQuickRace \
  -ApexTrack=neon_harbor -ApexCar=vanta -ApexAirLog -UseFixedTimeStep -FPS=60 \
  "-ApexDrive=$PWD/scripts/tests/air_release.drive" \
  "-ApexDriveCsv=/tmp/nitro-air-new.csv"
# Repeat with -ApexOldAirControl and a separate CSV.
```

- The synthetic scripts start the car above the track on the longest straight
  (the extended `at` command's height and bank are test-only), use the same
  public vehicle input setters, and log roll command/rates and heading.
  Run `air_release.drive`, `air_reverse.drive`, `air_full.drive`,
  `air_failure.drive`, and `air_flatspin.drive` independently. Inspect both
  video/feel and CSV/logs. `ApexAirReward` indicates committed/rejected barrel
  rewards when a turn was provisional.
- Use `air_keys.drive` to send E/Q and Space+D press/release events through
  the player controller and Enhanced Input. The `player=1` segments preserve
  those inputs and log the resulting steer and roll commands. This bypasses
  hardware and platform event delivery. Run with `-ApexOpponents=0 -ApexNoTraffic`.
- Compare `air_hitch.drive` at `-UseFixedTimeStep -FPS=30` with the same run
  plus `-ApexDriveHitch`. The latter changes the entire engine timestep at
  frame boundaries to 33/33/33/33/55 ms. Check CSV dt and the player's
  `ApexAirContact` lines for wheel count, rebound along the road normal,
  forward alignment, age, observed stable time and terminal result. The
  CSV is recorded before suspension updates. Use the contact log for payouts.
  A wreck can trigger slow motion and shorten game deltas. Compare like
  contacts, since changing the step also changes actual impact physics.
- Replay the seven previously timed-out native landings at 18 and 19 fps.
  Check the same drops at 20, 30, 60 and 120 fps and compare actual contacts
  and rewards with the prior build. With continuous safe support from first
  contact, expect one payout after 4, 4, 4, 6, 11 and 22 intervals respectively.
  Recheck the 33/33/33/33/55 ms traces, graze, rebound and repeated separation.
  A frame longer than 100 ms must reset progress even on the payout frame.
- Sweep actual barrel ramp approaches on Neon Harbor and Solar Canyon on
  both sides at roughly 130, 200 and 280 km/h (and a nitro run); compare
  clean-landings/wrecks, apex height, time in air, trajectory and camera.
  Use keyboard Q/E, the handbrake shortcut, controller right-stick roll, and
  no input. Confirm release/reversal is responsive, tracking yaw doesn't
  abruptly become a pitch motion, real ramps remain fun and feasible, and
  sustained rolls can still fail or genuinely complete. The ramp physics
  must not be tuned just to make every test succeed.
- Check a short/low hop, a banked landing, a deliberately inverted impact,
  a clean single roll, repeated full rolls on a long flight, and failed
  attempts. Bonus must not be paid before a stable contact.
- Run a normal human race and compare standalone grounded turns, braking,
  drift, nitro and neutral ordinary jumps; compare frame time, camera
  steadiness and AI wreck/reset rates to baseline. Flat-spin deliberate
  controls and payout should remain playable.

Do not infer on-device feel or land-success rates from the portable helper.
The native cases above are a release gate, not claimed results.

### Mac gameplay regression cases

Run the following in UE 5.9 with the imported art available. Use the example
above with `-nullrhi -nosound -ApexOpponents=0 -ApexNoTraffic`, Vanta,
`-ApexTrack=solar_canyon -UseFixedTimeStep -FPS=30 -ApexAirLog` and
`scripts/tests/air_graze.drive`. These are physical drops at the ramp edge
with no injected wheel counts. Check the player contact log in order.

1. Wheels 1 → 0 → 1 → 1 → 2. After 0.20 s of stable support the roll paid
   once, 0.333 s after the first contact.
2. Wheels 1 → 0 → 0 → 1 → 0. The second separation rejected the roll.
3. A 258.5 cm/s outward rebound rejected the roll.

In a separate Canyon sweep at 33/33/33/33/55 ms, the old stability reset
rejected all 26 provisional rolls. The same contact sequences through the
decision yielded 14 awards, 11 excessive rebounds and one timeout with
interrupted support. This is a regression sample, not a success-rate target.
On Harbor's 2377 m ramp the 280 km/h approach logged 3.11 s for 3.52 s
without wheel support. The new hang-time clock recorded 3.52 s without
changing the car's trajectory. Rendering, physical controls and mobile
performance require separate checks.
