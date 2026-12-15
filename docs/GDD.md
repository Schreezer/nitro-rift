# NITRO RIFT: game design doc (working code name NeonApex)

> An original arcade racer, made to feel like 300 km/h with your hair on fire.
> It draws on the energy of mobile-era arcade racers (big nitro, stunts, takedowns). Everything is original: no real cars, brands, tracks, UI or music.

## Pillars
1. **Speed you can feel.** FOV kick, camera shake, motion blur, speed lines, engine scream and a nitro shockwave. Top speed should feel dangerous.
2. **Always rewarded.** Every risky move (near miss, drift, airtime, barrel roll, takedown) pays out in nitro, so playing aggressively is how you go faster.
3. **Big moments every lap.** Every lap has a jump that clears something, a barrel-roll ramp, a shortcut and a pack of rivals to smash.
4. **Pick up and play.** Throttle is optional-feeling, steering is forgiving and wrecks recover in 2 seconds. No one is ever out of the race.

## Core loop
Garage (pick or buy a car, paint it) → Track select → Race (3 laps, 8 cars, traffic) → Results (position, takedowns, stunts → credits) → buy faster cars.

## Controls
| Action | Keyboard | Gamepad |
|---|---|---|
| Throttle | W / ↑ | RT |
| Brake / reverse | S / ↓ | LT |
| Steer | A D / ← → | Left stick |
| Drift (handbrake) | Space | RB / A |
| Nitro | Shift / N | LB / X |
| Air roll | Q / E | Right stick X |
| Respawn | R | Y |
| Camera | C | B |
| Pause | Esc / P | Start |

## Handling (arcade, not sim)
- Strong grip and snappy turn-in, with downforce growing with speed. The car always wants to point down the road (yaw assist and auto-straightening).
- **Drift**: tap the brake or handbrake while steering at speed. The car slides to a held angle with little speed loss, and steering changes the angle. While drifting the nitro bar fills, and a drift chain counts up and pays out when you straighten.
- **Air**: steer and roll in the air. Each full roll is a **Barrel Roll**, each full yaw is a **Flat Spin**, and long hang time is **Big Air**. The car lands softly when roughly upright.
- **Collisions**: hitting rivals or traffic from the side or rear at speed is a **Takedown**. A head-on hit with a wall, or landing on the roof, is a wreck. You respawn in 2 s with a ghost-flash.

## Nitro (tiers)
- **Bar**: 4 segments, filled by stunts and aggression.
- **Normal**: hold to burn for a steady boost and FOV kick.
- **Perfect Nitro**: release, then re-tap while the bar pulses (a ~0.35 s window that opens 0.4 s after release). Gives a stronger boost and a blue flame.
- **Shockwave**: fire a full bar. A huge boost, a screen blast, and nearby cars get knocked aside (they count as takedowns).
- **Refill**: Drift +6%/s · Near miss +8% · Airtime +5%/s · Barrel roll +20% · Flat spin +15% · Takedown +25% · Boost pad +15% · Slipstream +4%/s.

## Scoring popups
NEAR MISS +150 · TAKEDOWN! +500 (KNOCKDOWN x2, x3 combos) · BARREL ROLL +400 · FLAT SPIN +300 · BIG AIR +100/s · DRIFT (chain score) · PERFECT NITRO +100 · SHOCKWAVE +250 · OVERTAKE +50 · SHORTCUT +200.

## Cars (all original)
| Car | Class | Personality |
|---|---|---|
| Sparrow LX | D | tiny, twitchy hatch (starter) |
| Bulldog V8 | C | heavy muscle, wins collisions (starter) |
| Kestrel GT | B | balanced wedge |
| Hex Runner | B | drift king |
| Vanta Spectre | A | stealth hypercar |
| Ironclad Tempest | A | armoured bruiser |
| Nova Zero | S | prototype with a fin |
| Phantom Apex-X | S | the end-game monster |

Each car has top speed, acceleration, handling, nitro and mass. These drive the physics and the garage stat bars.

## Tracks
### Neon Harbor (night, ~5 km, 3 laps)
1. Start and finish under a glowing arch on the waterfront boulevard (boost pads).
2. A banked right-hand sweeper climbing onto an elevated expressway between towers.
3. **Harbor Jump**: the expressway ends at a ramp. Clear the water to the dock, a ~60 m gap.
4. **Container Yard shortcut** (left fork): tight, with a kicker over a container stack. Faster if you nail it.
5. A barrel-roll ramp at the dock crane gantry.
6. A tunnel under the bay, neon-lit, with a long straight and traffic.
7. A hairpin back up to the boulevard, then a banked left sweeper to the finish.

### Solar Canyon (sunset, ~6.5 km, 2 laps)
A wide desert run with mesa-top jumps, two twisted barrel-roll ramps, a cliffside shortcut along a ledge, and a long downhill straight into the finish.

## Camera and feel
- Chase cam, low and wide. FOV 90 at rest rises to 110 at top speed, with +12 on nitro.
- Shake: speed rumble, nitro shake, landing thump, takedown punch. Brief slow-mo on takedowns you cause and on wrecks you suffer.
- Post-process: motion blur by speed; chromatic aberration and vignette on nitro; a bloom burst on Shockwave.
- Particles: nitro flames, tire smoke, sparks, debris, landing dust, speed streaks.

## AI
7 rivals with names and skill levels. They follow a racing line, brake for corners, drift, use nitro on straights, sometimes take shortcuts and go after the player alongside. Rubber-banding is mild (±12%), so races stay tight without feeling rigged.

## Traffic
Civilian cars cruise in lanes in the race direction. They are targets for near misses and takedowns, which send them flying.

## Audio
- **Engine**: a procedural synth (saw stack and sub) with fake gear shifts, a turbo whine on nitro and tire squeal.
- **One-shots**: synthesized blips, whooshes and crashes.
- **Hooks**: every gameplay event goes through `ApexSfx`, so real sound assets can drop in later without touching gameplay.

## Visual identity
Neon synth-noir: deep navy and black world, cyan and magenta emissive accents, wet-looking dark asphalt, and bright car paints with underglow. The canyon track flips to a hot orange sunset with the same neon accents.

## Out of scope for v0.1
Online multiplayer, car upgrade trees, licensed anything, a photo mode, more than 2 tracks.
