# World generator

Generates whole planets for any game. It is a C++20 library with a command-line
tool. It knows no game and has no economy: no prices, wages, firms or taxes.

## What it makes today

For every cell of the planet, and then for the ground beneath it:

| Step | Result | File |
|---|---|---|
| Plates | Shape, rotation axis and speed of each plate | `src/plates.cpp` |
| Crust | Continental or oceanic | `src/plates.cpp` |
| Boundaries | Parting, sliding, colliding or diving, from the plates' relative motion | `src/plates.cpp` |
| Sea floor age | Distance to the plate's own ridge, over its opening rate | `src/plates.cpp` |
| Relief | Crust thickness and height, with mountains, rifts, trenches, island arcs, hot-spot chains, plateaus and sediment | `src/relief.cpp` |
| Sea level | Solved to leave the requested share of land | `src/relief.cpp` |
| Sunlight | Yearly mean from star, distance and tilt | `src/insolation.cpp` |
| Temperature | Yearly mean from sunlight, latitude and height | `src/climate.cpp` |
| Rain | Moist air followed around the planet by wind belts, wrung out by mountains | `src/climate.cpp` |
| Rivers | Where water runs, how much, and the valleys it cuts | `src/rivers.cpp` |
| Lakes | Hollows filled to the brim, or salt lakes where the air takes more than flows in | `src/rivers.cpp` |
| Rock | Kind and age of the rock, depth of layered rock, and what shaped the ground | `src/geology.cpp` |
| Deposits | Ore, coal, oil, gas, salt and more, each with place, tonnage, grade and depth | `src/geology.cpp` |

Not here yet: seasons, ice sheets that move, soils, people, settlements,
roads, time periods, and magic fields.

## Use

```
worldgen spec > my_planet.json            # the settings, with their defaults
worldgen generate --spec my_planet.json --seed 42 --out world
worldgen map world --layer natural --out map.png
worldgen info world
worldgen view world --at 27.3,-79.6 --across 400 --out region.png
worldgen csv world --out cells.csv
worldgen deposits world --out deposits.csv
```

From C++, link `worldgen` and call `worldgen::generate(spec)`
(`include/worldgen/generator.h`).

## Zooming in

`Terrain` (`include/worldgen/terrain.h`) gives the ground at any point and any
level of detail: height, water, temperature, rain and the nearest river. It draws
a smooth surface through the atlas cells and adds what is smaller than a cell:

- valleys along the atlas's own rivers, with width and depth from their flow;
- fractal hills;
- gullies that run down each slope, with smaller ones branching off their sides.

All of it follows from the seed, the place and the atlas, so a region can be made
alone and always comes out the same. It is not stored in the atlas. Gullies are a
pattern that looks like erosion, not water followed downhill: below the size of a
cell only the rivers are certain to reach the sea.

The `natural` map colours the ground by climate and slope. Its woods and trees are
part of the picture and are not stored either.

## Resources

Where a deposit lies follows from the ground alone: what the plates did there, the
rock and its age, water, climate, and when life appeared. No setting about people
or money exists that could move one.

The kinds of deposit are data, in `data/deposit_types.csv`. A game adds its own kind
with one more line, and passes the list with `--deposit-types` or as the second
argument of `generate`. Adding a kind leaves every other deposit where it was. The
same list decides the amounts, so it is also where to make a world scarcer.

Sizes, grades and numbers of deposits are round typical values, not each traced to a
source. The totals of four commodities were checked against the USGS Mineral Commodity
Summaries 2026. The numbers of deposits were chosen to come near them, so this is a
calibration and not a prediction. Means of seeds 1 to 6 at resolution 4:

| Commodity | Planet, tonnes | Earth, tonnes |
|---|---|---|
| Iron | 198 billion | over 260 billion |
| Copper | 3.2 billion | 1.5 billion found, 3.5 billion more expected |
| Bauxite ore | 80 billion | 55 to 75 billion |
| Phosphate rock | 398 billion | over 300 billion |

The amounts of all other commodities are unchecked.

## Viewer

`viewer/` runs the generator in a web page, with a globe, a seed box and a few
settings. `viewer/build.sh` builds it with Emscripten; see the top of that file.
It is a tool for looking at planets, not part of any game.

## Settings

| Setting | Default | Effect |
|---|---|---|
| `seed` | 1 | Which planet |
| `base_resolution` | 3 | H3 resolution, 2 to 5. 3 has 41,162 cells and 4 has 288,122 |
| `planet.radius_km` | 6371 | Size, and so the number of mountain ranges that fit |
| `planet.surface_gravity_ms2` | 9.81 | Lower gravity carries higher mountains |
| `planet.axial_tilt_degrees` | 23.44 | How sunlight is shared between equator and poles |
| `planet.solar_distance_au` | 1 | Sunlight, by the inverse square |
| `planet.star_luminosity_solar` | 1 | Sunlight |
| `surface.plate_count` | 0 | 0 draws 10 to 20 from the seed |
| `surface.land_fraction` | 0.29 | Share of the surface that is not ocean |
| `life.photosynthesis_myr_ago` | 3000 | Needed for iron and manganese beds. 0 = never, here and below |
| `life.sea_life_myr_ago` | 600 | Needed for oil, gas and phosphate |
| `life.land_plants_myr_ago` | 400 | Needed for coal, peat, bauxite and everything green |
| `resources.richness` | 1 | Scales every tonnage. Never adds or moves a deposit |

A setting that no step reads is an error, never ignored.

## World files

`manifest.json` lists every column with its type, and the meaning of the codes.
Each column is one little-endian array in `physical/<name>.bin` or
`deposits/<name>.bin`. `deposit_types.csv` holds the list the world was made with. In `physical/`, entry *i* of every column describes entry *i* of `cell`, which holds H3 indexes in ascending
order. The content hash is checked on loading.

## Rules for contributors

- Nothing from `simulation/` or `ui/`. CI checks this.
- Random values are addressed by seed, stage and cell (`src/random.h`), never
  drawn from a shared sequence. Stage numbers are part of the world format.
- Constants are physical, with units and a source or a reason.
- A new column goes in `for_each_column` in `src/atlas_io.cpp`. Saving, loading,
  hashing and CSV follow from it.

## Known limits

- The same spec gives the same bytes on the same platform. Across platforms the
  bytes differ: a Linux build and the browser build agree on the figures shown
  for seed 1 but not on the content hash, because `sin` and `cos` round
  differently. Don't compare hashes between platforms.
- Oceans hold about 1.6 billion km3 with Earth's settings; Earth has 1.33.
- Peaks are averages over a cell. At resolution 3 a cell is about 12,400 km2, so
  the highest value is a plateau, not a summit.
- Three wind belts on each side of the equator are assumed, as on Earth. How fast
  a planet turns is not a setting yet.
- Different resolutions of one seed are not the same planet in every detail: a
  finer grid can open or close a strait.
- Rain on land averages about 650 to 900 mm a year with Earth's settings, close to
  Earth. The wind speed and drying distance in `climate.cpp` were chosen for that.
- The continents have not drifted: rock laid down long ago is placed by today's
  coasts and mountains. Coal and limestone don't show where the tropics once were.
- A finer grid of one seed moves some deposits, because it moves some coasts and
  rock borders.
- A rift inside a continent can lie up to about 3 km below sea level and is marked
  `basin`. In a wet climate it holds a very deep lake.
