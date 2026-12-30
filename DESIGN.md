# Terrarium: design notes

A small world on your wrist, grown from the next six days of hourly weather.

## Research

General Pebble design guidance (official guidelines, components, the reflective display, the
techniques catalogue) lives in [../docs/pebble-design.md](../docs/pebble-design.md).

## Principles for this face (Paul's direction; not general Pebble guidance)

This face deliberately departs from parts of the official language. These rules apply here only.

- **Information density is the identity.** Unlike Pebble's one-thing-big guidance, the header keeps
  everything the 2016 original had: time, date, moon phase, temperature now, today's high/low,
  Bluetooth, battery. Don't thin it out.
- **Fit the data to the pixels.** Before drawing, do the arithmetic: samples vs. px, and what 1 px
  is worth (1 hour, 10% cover, 1 degree). The world is rasterized per pixel; textures are ordered
  dithers, never scatter.
- **Black & white first.** Ink on paper, with a light and an inverted dark theme. Color comes later,
  once the B&W drawing is settled.
- **Data keeps its shape.** Visual tricks may move a value by a pixel or two at most (e.g. cloud
  scallops, rounded high-cloud tops).
- **One plain 1 px line beats decoration.** No dotted lines that touch or cross outlines; no
  decorative bands (the colored ground surface, the frost line and the night marks were all removed).
- **Hide forecast noise:** cloud under 10%, rain from a clear sky.
- **Paul's original techniques over borrowed ones:** the oscillating wind line (not a gust band
  like another developer's face), precipitation shown by how far it falls (not by density).
- **Calm contrast.** Inversion is for the round core and the arc's hub only. A solid ink panel behind
  the arc's top-left quarter was tried (2026-12-30) and was too jarring; the quarter stays paper,
  its type a few px clear of the graph's 12 and 9 o'clock edges.
- **No motion** until the drawing is settled.
- Data labels win space; decoration (day names) only goes where it doesn't cover them. One high and
  one low for the whole graph, each shown once.

## The world

Everything is drawn from the same hourly series the original graph used, so it is still a chart:
every shape is a measurement. Ink on paper: black on white, or white on black (dark theme); color
comes back once the black & white design is settled.

| Layer | Data | Drawn as |
| --- | --- | --- |
| Ground | temperature | filled to the temperature's height, a single solid 1 px edge, 25% soil stipple |
| Frost line | 0°C / 32°F | no line: the ground below freezing is a denser 50% texture (25% above), so freezing hours dip into it |
| Hot line | 30°C / 90°F | no line: the ground above it is a sparse 12.5% texture, so hot hours poke up into it. The thresholds are each unit's own convention (Europe's "hot day" is 30°C, NOAA counts days at or above 90°F), as 0°C / 32°F are for frost |
| High / low | temperature | the warmest and the coldest hour on the whole graph (ties: the earliest), a 3x3 dot on the ground's edge; the high written above it, the low knocked out of the ground below it |
| Clouds | cover by layer: low, mid, high | a band 10 px tall (20 on emery, 6 on chalk). Low cloud stands on the band's flat floor, high cloud hangs from its flat ceiling, mid-level cloud floats in the middle with no flat side; each up to half the band at 100%, merging where they meet. Smoothed over about an hour, hidden below 10%, free edges scalloped into puffs (up to 2 px, anchored to the clock); no shading. High cloud's top corners are tucked in (3 px, then 2, then 1) so it never reads upside down or comes to a point, and a 1 px wisp of it is dotted. Where layers overlap, the lower one is in front and keeps its own outline (a paper gap in the dark theme; `CLOUD_LAYER_EDGES` 0 merges them). White with an ink edge; solid white in the dark theme. **Simple** clouds (a setting): the total cover (layers combined as random overlap) as one cloud standing on the band's floor, the full band at 100% |
| Rain / snow | chance, type | only under cloud (a chance of rain from a clear sky is forecast noise). The chance is how far it falls: from 2 px under the cloud toward the ground, reaching 2 px above it at 100%, halfway at 50%. Fixed dithers: rain = 2 px dashes straight down in every other column; snow = single dots, one in eight; mixed = rain and snow in alternate columns; storm = 3 px dashes. On round, columns are angular, so it falls toward the core |
| Wind | gusts | the original's oscillating line along the top, chunked the same way: gusts rounded to the nearest 10 mph and capped at 4 levels (35 mph and up), so it only swings its widest in the strongest gusts. 1 px per level (2 on emery; chalk 2 px max); calm is a straight line |
| Day marks (off by default) | midnight | a solid 1 px line through the sky at each midnight, stopping a pixel short of the ground and cloud outlines; a clear gap through the ground |
| Daily highs & lows (off by default) | daily forecast | "47,30" knocked out of the bottom of the graph, sitting on the rule over each day name, so the graph keeps its height (Gothic 9 on 144 px screens; on emery Gothic 14 bold, then 14, then 9 for three-digit days). With day names off, in the names' place under the rule. On round, inside the day chip ("MON 47,30"). Not for today (the header / core has it) or a partial day too short to name |
| Sun and moon (round) | sunrise / sunset, moon phase | on the rim where they are in the sky, seen facing north: rising at 3 o'clock, highest at 12, setting at 9 |
| Header / core | now, today, watch | time (LECO), date, moon phase, temperature now, today's forecast high/low, Bluetooth, battery. On round, the core is inverted: paper type on an ink disc |

Rectangular: the original's arrangement, a dense header over the world strip, read left to right.

Round: the ground is a little planet, in one of three dials (a setting):

- **Classic.** The core holds the time; the lap starts at 12 o'clock (a dotted seam) and one lap
  clockwise is the forecast (1 to 6 days).
- **One day.** The same planet, but the lap is today in the forecast location's time, midnight at
  12 o'clock to midnight, including the hours already past (the phone sends the last 24 hours too).
  A long hour hand (3 px ink over a 5 px paper halo) runs from the core to the rim at the time of
  day. No day names, daily highs & lows or day marks. The sun and moon stay on their own 12-hour
  sky dial, as in classic.
- **Arc.** The forecast covers three quarters of the dial, 12 o'clock clockwise to 9; its two
  straight ends are ordinary 1 px edges. The top-left quarter holds what the core holds, each line
  right-aligned 8 px from the 12 o'clock edge (7 px above the 9 o'clock edge) and sized to the quarter at its height: today's
  weather (dropping the temperature now if it won't fit), the time, the date, then Bluetooth and
  battery (above the date, or at the start of the weather line when the sun or moon is in the
  way). The core shrinks to a small ink hub (10% of the radius), so the world is deeper: the
  temperature band grows from 32 to 61 px on gabbro (21 to 42 on chalk), and the cloud band from 10 to 16 px (6 to
  10 on chalk).

## Pixels and data

The world is rasterized straight into the frame buffer: every pixel is classified from the forecast
at its column (rect) or angle (round), and edges are found from a three-row window of classes, so
every edge is exactly one pixel. Textures are patterns on the screen's own pixel grid.

| Screen | Graph | 1 slot = | Clouds |
| --- | --- | --- | --- |
| 144 x 168 (aplite, basalt, diorite, flint), 6 days | 144 columns, 24 per day | exactly 1 hour | 10 px |
| 200 x 228 (emery), 6 days | 198 columns (1 px margins), 33 per day | 43.6 minutes | 20 px |
| 180 round (chalk) | 432 angular slots, 3 per hour | ~1 px at mid-ring | 6 px (arc: 10) |
| 260 round (gabbro) | 576 angular slots, 4 per hour | ~1 px at mid-ring | 10 px (arc: 16) |

- Slot 0 starts at the top of the current hour, so on 144 px screens a column is a whole hour of
  data, never a blend of two.
- Every day gets the same whole number of columns; the remainder becomes equal side margins.
- Height: the week's range is stretched over the temperature band, but the band always spans at
  least 20°F / 11°C, so a steady week keeps some landscape without a degree of noise becoming a
  cliff, and a wild week (a desert's 40-110°F) is squeezed to fit and never leaves the band. A week
  with no change at all is a flat line mid-band. Hourly temperatures arrive in tenths of a degree
  (coarser only for a range over 25 degrees), so zooming in stays smooth instead of stair-stepped.
- Days are the forecast location's days: names come from its midnights and its UTC offset, not
  the watch's time zone.
- 144 x 168 vertical budget: header 52, wind 8, clouds 10, high label 12, temperature band 55,
  low label 12, day names 14 (the daily highs & lows sit inside the graph's bottom rows).
- Today is never named or given a daily high/low on the graph: the header (or the round core)
  already shows it.
- Labels never overlap: each is placed only if it clears everything placed before it (sun and
  moon, the daily highs & lows, then the high and low, then day names). The low label falls back
  to above the ground when its spot in the ground is taken.

## Testing against extreme weeks

PKJS has made-up weeks (`FIXTURES` in src/pkjs/index.js: constant, flat, tropical, desert, arctic,
front). From the settings page's console: `Pebble.sendMessage('pkjs', {type: 'fixture', name:
'desert'})`. A fixture shows until the next refresh.

## Motion

None for now: transitions come back once the drawing is settled.

## Code notes

- **Stack.** The app stack is small, and overflowing it reboots the watch rather than just killing
  the app. Chalk crash-looped when the one-day and arc dials grew `terrarium_draw`'s frame to 468
  bytes, with the day chips' text rendering on top of it. The geometry is now static (`s_geo`),
  and the big drawers (`layout`, `sample`, `round_finish`, `rect_header`, the arc cluster) are
  `noinline` so their frames never stack under the labels. Check with
  `arm-none-eabi-objdump -d build/chalk/pebble-app.elf` (look for `sub sp, #N`) after adding locals.
