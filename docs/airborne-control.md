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
  successive body orientations. A sample gap over 50 ms spends grace and
  restarts the stable interval. A roof/side landing, backward landing, or wreck
  does not pay; multiple actual turns can each pay once. Existing flat-spin,
  airtime and other nitro rewards keep their payout semantics. Flat-spin
  angle now measures actual heading change instead of the rolling local up.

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
