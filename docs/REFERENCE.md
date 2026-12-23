# Visual reference and scorecard

Observations from openly licensed photos of real places and cars (Openverse, Wikimedia Commons). The photos are for
study only: none of them, and nothing in them (signs, brands, liveries), goes into the game. Everything in NITRO RIFT
stays original.

## What the real thing does, and where we differ (2026-12-23 baseline)

### Cars on the road
| Real | Ours at the start of round 6 |
|---|---|
| The darkest pixels in the frame are the strip where tyre and sill meet the road, even on an overcast day. The shadow under a car has a dense core and a soft edge a hand's width outside the body. | No shadow at all at night. The underglow lights the road exactly there. Cars read as hovering. |
| At speed the car body, livery and calipers are sharp. Rims are smeared around the hub, the tyre's edge stays a clean circle, and the background streaks sideways. | The reverse: rims nearly frozen, body smeared, scenery smeared. |
| Paint is read through what it reflects: a bright sky or sign band along the shoulder line, a dark ground band below it. The two bands describe the shape. | Flat tint, few legible reflections. |
| Tail lamps are small, saturated and detailed, with a hot core. On wet road they become a long, broken, vertical streak that starts at the tyres. | A hard-edged red ball a car length behind. |

### Night city
| Real | Ours |
|---|---|
| Most of the frame is dark. Light comes in small, very bright, warm pools at street level, and it falls off fast going up. | Purple and cyan everywhere at a similar brightness, so nothing leads the eye. |
| Warm light dominates (sodium, tungsten, shop interiors), with cyan and magenta as accents. The mix makes the neon look saturated. | Almost no warm light or neutral white. |
| Shopfronts are deep: a lit interior with shelves, people, menus and hanging lamps behind glass; frames, wear, cables and AC units around it; sign boxes with bulbs and lettering. | Flat pastel panels and blank glowing rectangles. |
| Signs carry readable lettering with a frame and a mount. | Several signs are empty white or pink boxes. |
| Wet ground is mostly black. Reflections are long vertical streaks, broken by joints, patches and puddle edges. Only puddles mirror. | Closer, but broad areas have an even sheen. |
| Night trees are dark shapes. Light catches a few leaves near a lamp, and light passes through the leaf edges. | Pale, evenly lit cream and mint cut-outs with large flat leaf clumps. The most obvious fake in the frame. |

### Canyon
| Real | Ours |
|---|---|
| Cliffs have three parts: a vertical, columnar cap; ledges; then a long sloping apron of fallen rock at about 35 degrees. They grow out of the ground. | Walls meet flat ground at a hard line. |
| Vertical cracks and erosion flutes are as strong as the horizontal bands. | Mostly horizontal bands, so walls look like stacked slabs. |
| The ground is busy: dry grass, sage clumps, pebbles, dark patches. Density rises towards the road shoulder, where water runs off. | Large empty smooth brown areas. |
| Sunlit rock is orange, shadow is blue-violet, and the sky is a cool blue going to warm only near the sun. | The whole frame, shadow included, is one brown-orange or purple tint. |
| Asphalt is a cool mid-grey, visibly lighter than shadow, with coarse grain, tar patches and a soft gravel edge. | Near-black brown with hard barrier edges. |
| Distant buttes lose contrast and turn blue in clear steps. | Close to right with the new sky. |

## Genre bar: what Asphalt 8 and 9 do well (asked for by Chirag, study only)
Observed in their public store screenshots. We learn the craft and copy nothing: no tracks, landmarks, cars, HUD layout, icons,
names or art.

| Craft | Theirs | Ours at the start of round 6 |
|---|---|---|
| Camera | Low (about roof height) and close. The car fills 40-50% of the frame width when drifting and about 30% on a straight. Tyres, flank and rear are all visible. The horizon sits 40-45% down from the top. | High and far. The car fills about 14% and is seen from above, so its tyres are hidden. Likely a big part of the "flying" look. |
| Focus | The hero car is the brightest, most saturated, sharpest thing on screen. The world is more muted. | The world outshines the car. Neon is the brightest thing. |
| Night | Still legible: a cool, light-grey wet road, pools of white light, a pale or bright car with clean accents, dark trees against a dark sky. | Purple over everything, with a dark car on a dark road. |
| Day | Big, sculpted clouds with a bright rim near the sun, warm light against blue shadow, a mid-tone road with visible grain. | Better since the sky dome, but the road and shadows are too dark and one colour. |
| Road blur | The road smears near the bottom corners only. Car, horizon and rivals stay sharp. | Smear on the whole side of the frame. |
| Boost | One or two long, textured flame jets with a bright core, leaving the real exhausts, plus sparks and light on the road. | White sticks. |
| Tyres | Thin smoke at the contact patch whenever the car works hard, thick and lit in drifts. | Rarely visible. |
| Rivals | Clear position tags, readable at a distance. | Hard to spot. |
| HUD | Small, in the corners; the middle stays clear. | Large round dials at the bottom cover the road. |

## Speed
- Speed comes from detail near the road passing quickly, field of view, camera behaviour and sound. Simulated motion blur did not
  improve player experience in a [Disney Research study](https://studios.disneyresearch.com/2013/11/06/simulated-motion-blur-does-not-improve-player-experience-in-racing-game/).
- Wet roads look real when shine is uneven ([MotoGP road reflections](https://www.shawnhargreaves.com/blog/motogp-road-reflections.html)).
- An all-night, all-wet game gets monotonous and hard to read ([review of Need for Speed 2015](https://www.popmatters.com/?p=479457)): keep the racing line, rivals and corners legible.

## Scorecard (0-10 each; 8 is the bar)
Judge gameplay frames from the chase camera at 1:1, plus sequences of consecutive frames. Beauty cameras do not count on their own.

1. **Grounded:** tyres touch, a dark contact core, no ball, no hover, in every light.
2. **Sharp:** at 200+ km/h the player car, rivals, signs and the road out to 150 m are crisp. No jagged edges or halos.
3. **Stable:** no flicker, shimmer, ghosting, popping LODs or crawling reflections across 60 consecutive frames.
4. **Wheels:** correct spin, blurred rims, still calipers, visible steering and suspension.
5. **Paint and lamps:** shape readable in a one-second glance on both tracks.
6. **Light and colour:** clear focal point, dark-to-bright range, warm against cool.
7. **Close detail:** nothing within 30 m of the road looks like a blank box, a flat card or a stretched texture.
8. **Nature:** trees, scrub, rock, water and sky hold up when you pause and look.
9. **Speed and effects:** boost feels violent while the road stays readable.
10. **HUD and menus:** crisp, aligned, legible at a glance.
11. **Play:** starts fast, steers predictably, no unfair crashes, rivals fight, and the finish works.
12. **Performance:** 60 fps average and a 45 fps 1% low at the shipping settings.
