# Nitro Rift campaign

From the title screen choose **Campaign → Start Event**. Up/down selects a row. Use left/right on Start or Event to browse all 12 lessons, including locked events. On Ride, left/right switches between owned cars. Tap the arrows on touch. Confirm an upgrade twice within four seconds. Selecting a different row cancels confirmation.

**Finish to advance.** The first star opens the next race. The second rewards placement and the third rewards a driving skill. Collect them in any order across finishes, even on separate replays. Previously earned stars stay earned. Nothing requires a purchase, a particular car, a win, or a successful stunt. There is no entry fee, energy timer, paid currency or cash shop.

## A first drive

Start with the Sparrow RS, Bulldog V8 and 5,000 credits. These figures assume last place, no score, no optional stars and no level bonus.

| Event | Finish pay | First clear | Earned this race | Bank without spending |
| --- | ---: | ---: | ---: | ---: |
| First Lights, 3rd of 3 | 1,050 | 900 | 1,950 | 6,950 |
| Switchbacks, 4th of 4 | 510 | 1,100 | 1,610 | 8,560 |
| Pulse Timing, 5th of 5 | 510 | 1,300 | 1,810 | 10,370 |

The first clear alone covers a 900 CR engine. A Sparrow goes from 245 to 250 km/h and from 3.900 to 3.783 seconds to 100 km/h. The three finishes earn 5,370 CR and 650 XP. Buying both available engine tiers leaves 7,370 CR. Saving for the 8,000 CR Kestrel instead puts it within reach after two finishes.

## Three chapters

Odd events run in Neon Harbor and even events in Solar Canyon. The school card follows keyboard, gamepad and touch input. The HUD tracks the event target and yields to score callouts. The finish screen lists newly earned stars, skill progress, credits and chapter prizes. Restart replays the same event. Campaign returns to the next open event. Garage returns to car selection. Ordinary Race settings are retained separately.

| Event | Laps / rivals | Traffic | Place | Challenge | First clear |
| --- | --- | --- | --- | --- | ---: |
| 01 First Lights | 1 / 2 | Off | Top 2 | 500 points | 900 |
| 02 Switchbacks | 1 / 3 | Off | Top 3 | 250 drift points | 1,100 |
| 03 Pulse Timing | 1 / 4 | Off | Top 3 | 1 Perfect Nitro or Shockwave | 1,300 |
| 04 Split Decision | 1 / 4 | On | Top 2 | 2 overtakes | 1,600 + Hexrunner DR |
| 05 Above the Port | 1 / 5 | On | Top 3 | Big Air | 1,800 |
| 06 Corkscrew | 1 / 5 | Off | Top 3 | Barrel roll | 2,000 |
| 07 Close Quarters | 2 / 5 | On | Top 3 | 3 near misses | 2,200 |
| 08 The Long Way | 2 / 6 | On | Top 2 | Flat spin | 2,500 + Vanta |
| 09 Rival Territory | 2 / 7 | On | Top 2 | Takedown | 2,800 |
| 10 Dust Trail | 2 / 7 | Off | Top 2 | 1,200 drift points | 3,100 |
| 11 Overdrive | 2 / 7 | On | Win | 3 Perfect Nitros or Shockwaves | 3,500 |
| 12 Summit Cup | 3 / 7 | On | Win | 10,000 points | 4,000 + Nova Zero |

**Street School** pays 500 CR for place and 750 for skill. **Air Circuit** pays 750 and 1,250. **Rift Finals** pays 1,000 and 1,750. All 36 one-time goals total 50,800 CR plus three cars. Owning a prize already gives its catalog price once (9,500 / 18,000 / 40,000 CR). Other earnable cars cost 8,000 for Kestrel Spyder, 20,000 for Aurora GT, 22,000 for Ironclad Bastion, 50,000 for Umbra LT and 60,000 for Halcyon X.

## Repeatable offline rewards

- First through third pay 3,000 / 2,000 / 1,500 CR. Later places pay 600. Apply 70% for 2–3 drivers, 85% for 4–6 and 100% for 7–8, then add 650 per extra lap. Solo practice pays 450 plus 250 per extra lap.
- Each 10 score points adds 1 CR, capped at 1,400 CR per lap across the race. Partial tens round down.
- Earn one XP per five points up to 3,000 XP per race, plus 600 / 450 / 350 / 150 XP by place or 100 solo. The next level requires 1,000 more XP at level one, then 200 more than the last interval. Each level reached pays 250 times the new level, up to level 50.
- Engine, grip and nitro tiers cost 900 / 2,100 / 3,900 CR per part per car. They open at 0 / 3 / 7 clears. Engine adds 5 km/h and subtracts 3% of stock acceleration time per tier. Grip improves steering response and drift authority. Nitro increases boost acceleration and duration. Both add five percentage points per tier up to 100%. Capped parts cannot be purchased again. AI pace uses stock speed.
- The bank caps at 999,999,999 CR. A quit before finishing pays zero. A completed replay pays the normal race rewards and any missing stars. Reopening a profile or refreshing results awards nothing. Online races use stock cars and grant no progression.

### Balance checks

These are policy simulations with no spending or duplicate compensation. They are assumptions for tuning, not measured player outcomes.

| Twelve finishes | Stars | Level | Final bank |
| --- | ---: | ---: | ---: |
| Last, zero points | 12 | 2 | 43,960 |
| Third, 3,000 points per lap, no non-score challenges | 18 | 9 | 73,250 |
| First, 7,000 points per lap, all challenges | 36 | 15 | 135,800 |

A complete three-part tune costs at most 20,700 CR per car. Even the floor covers one full tune and the Aurora. A perfect run at the modeled pace still leaves a choice among the five non-prize cars, which together cost 160,000 CR.

## Persistence and verification

Profiles keep the existing ApexProfile slot. Version 3 adds per-event flags and per-car tiers. An integrity trailer covers the serialized profile. The game verifies a recovery copy before the first mutation and before replacing a legacy profile. It verifies new data in a temporary slot before committing to the primary. Successful writes refresh the recovery copy. The game tries recovery if the primary fails validation and protects unreadable or newer profiles against writes. Rejected purchases and failed race writes roll back in memory. Use a separate save slot when switching development branches. Older builds do not understand progression.

1. Run `scripts/test_career.sh` for freestanding policy checks. It uses the configured temporary directory.
2. Run a Development game on its normal menu map with `-ApexSaveSlot=CareerQACheck -ApexKeys=<absolute path to scripts/tests/career_check.keys>`. Look for `CareerCheck: PASS`. The console self-check uses a separate unique temporary slot for synthetic settlements and recovery checks.
3. Run the same game with `-ApexSaveSlot=CareerQATour -ApexFreshSave -ApexAutoplay -ApexKeys=<absolute path to scripts/tests/career.keys>`. Keep the log. Relaunch with the same slot, omit `-ApexFreshSave` and use `career_replay.keys`. Keep both logs and run `python3 scripts/tests/check_career.py first.log replay.log`.
4. For headless Development checks, add `-nullrhi -ApexHeadlessKeys` and use a slot beginning with `CareerQA`. This routes keys directly to the menu and results widgets and advances their transitions. It does not prove rendering, OS focus or touch behavior.

### Combined integration checks

Run the transaction check separately from the tour. The offline fixture in `apex.Career.Verify` equips both starters, selects the Bulldog, and activates the in-race flag on an isolated session without a socket. It verifies stock Sparrow stats, one lap in Neon Harbor, rejected settlement and spending, unchanged primary and recovery bytes, and restoration of the equipped offline ride. This does not exercise matchmaking, network transport, other clients, or device input.

For an actual AI-driven tour, generate chapter scripts with `python3 scripts/tests/career_tour.py keys 1 > chapter1.keys`, repeating for 2 and 3. Start each at the normal menu with `-game -nullrhi -ApexHeadlessKeys -ApexAutoplay -UseFixedTimeStep -FPS=60 -FixedSeed -NoSound -ApexNoMusic -ApexAudioMute -NoCrashReporter -ApexSaveSlot=CareerQAFull -ApexKeys=<absolute path>`. Add `-ApexFreshSave` **only for chapter one**. Keep logs from the three launches. Run `python3 scripts/tests/career_tour.py check chapter1.log chapter2.log chapter3.log`. The checker validates each actual race against the published payout rules, including partial stars, unlocks, changed rides and restored state. Fixed steps and the seed control inputs. AI positioning, physics and exact rewards can still vary.

For rendered inspection run `scripts/tests/career_layout.keys` through `-ApexKeys` on a different fresh test slot with the same silence flags, a normal rendered game viewport and no autoplay or headless key injection. Check the engine price and remaining credits, lesson text, car preview and garage return. The screenshot command is optional for platforms without an approved rendering session.
