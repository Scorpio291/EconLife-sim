# World generator

Generates whole planets for any game. It is a C++20 library with a command-line
tool. It knows no game and has no economy: no prices, wages, firms or taxes.
People, with their towns, roads and railways, are an optional layer on a finished
planet, for the time period a game chooses. A planet is whole without them.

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
| Seasons | Warmth by month: land follows the sun quickly, the sea slowly, a stormy sea slowest | `src/seasons.cpp` |
| Winds | By month, from pressure belts that follow the sun and from warm and cold land | `src/seasons.cpp` |
| Day and air | How the length of the day and the thickness of the air set those belts, and warmth and rain with them | `src/air.cpp` |
| Ocean currents | Warm ones along the western shores of oceans, cold water drawn up along the eastern | `src/seasons.cpp` |
| Rain | By month: water leaves sea and soil, travels with the wind, and falls where air is full or rises | `src/rain.cpp` |
| Craters | What comes down from space, how large a hole it leaves and what time has left of it | `src/craters.cpp` |
| Climate zones | Köppen's, from warmth and rain by month | `src/climate.cpp` |
| Rivers | Where water runs, its flow by month, and the valleys it cuts | `src/rivers.cpp` |
| Lakes | Hollows filled to the brim, or salt lakes where the air takes more than flows in; small ones where ice has been | `src/rivers.cpp`, `src/streams.cpp` |
| Rock | Kind and age of the rock, depth of layered rock, and what shaped the ground | `src/geology.cpp` |
| Deposits | Ore, coal, oil, gas, salt and more, each with place, tonnage, grade and depth | `src/geology.cpp` |

Then, as often as you like, on the same planet:

| Step | Result | File |
|---|---|---|
| Farmland | The best land first, as much as the period tills | `src/habitation.cpp` |
| Towns | Where spare food can be carried to, by land, river and sea | `src/habitation.cpp` |
| Places | The spot, name and size of every village, market town, mine and city | `src/places.cpp` |
| Roads and railways | Which towns are joined, and by what | `src/network.cpp` |
| Routes | The way over the real ground, with bridges, and lanes to every village | `src/ways.cpp` |
| Close up | Fields, streets, blocks, houses and parks, only as a picture | `src/town_picture.cpp` |

Not here yet: soils.

## Use

```
worldgen spec > my_planet.json            # the settings, with their defaults
worldgen generate --spec my_planet.json --seed 42 --out world
worldgen map world --layer natural --out map.png
worldgen info world
worldgen view world --at 27.3,-79.6 --across 400 --out region.png
worldgen csv world --out cells.csv
worldgen deposits world --out deposits.csv
worldgen export world --at 27.3,-79.6 --across 60 --engine unity --out land
worldgen export world --out globe
worldgen people world --period medieval --out cities.csv
worldgen map world --layer people --period modern --out people.png
worldgen map world --layer roads --period modern --out roads.png
```

From C++, link `worldgen` and call `worldgen::generate(spec)`
(`include/worldgen/generator.h`).

## Zooming in

`Terrain` (`include/worldgen/terrain.h`) gives the ground at any point and any
level of detail: height, water, temperature, rain and the nearest river. It draws
a smooth surface through the atlas cells and adds what is smaller than a cell:

- valleys along the atlas's own rivers, with width and depth from their flow;
- fractal hills;
- gorges, where a river has cut down through land that was rising (see below);
- troughs that ice has carved, with fjords and long lakes in them (see below);
- small valleys, down to about a hundred metres wide, that branch, join and run into those
  rivers, with brooks in the larger ones (`src/streams.h`).

All of it follows from the seed, the place and the atlas, so a region can be made
alone and always comes out the same. It is not stored in the atlas. In the small
valleys water runs from point to point to the lowest neighbour. Where hills close a hollow
it ends there, and no pond is drawn: below the size of a cell only the rivers are certain
to reach the sea. About one in thirteen of the widest small valleys ends like that, and
fewer of the others.

How high hills stand for their width, how steep slopes are and how little valleys repeat
was compared with elevation maps of eight regions of Earth, at 200 m, 500 m and 2 km a
point (Terrain Tiles on AWS, from SRTM and GMTED2010 among others). The maps are not part
of the library.

### The length of the day and the thickness of the air

Both are settings. Nothing is drawn for them: they change numbers that the winds, the
warmth and the rain already follow.

- **Belts of wind.** Air that rises at the equator keeps its spin on the way to the pole and
  gets ahead of the ground, until storms break up the wind (Held 2000). Where the ground turns
  faster that happens sooner. So a short day makes deserts close to the equator and many narrow
  belts, and on a day of 240 hours the air goes nearly to the pole and there are no deserts
  between. In summer the rising air strays further from the equator on a slow planet (Hill,
  Bordoni and Mitchell 2021).
- **Cold poles.** Storms carry warmth poleward better on a slow planet, in thick air and on a
  small planet (Komacek and others 2019). The poles are cold where the day is short or the air
  is thin.
- **Warmth.** Twice the nitrogen warms a planet by 4.4 K, because carbon dioxide and vapour
  catch more light under pressure (Goldblatt and others 2009). Thick air also cools faster with
  height, so its mountains are colder.
- **Rain.** The sun's heat lifts the water, so winds move rain about but cannot make more of
  it. How much of the heat goes into vapour depends on warmth and on the weight of the air
  (Priestley and Taylor 1972). Thick air carries off heat by itself, and makes a planet dry.
- **Craters.** Thin air stops fewer of the small bodies.

### Seas that open

Where two plates move apart, `src/plates.cpp` follows every piece of them back along its way. If it
came from the edge between them since they began to move as they do, it is sea floor and not
continent. So a sea is as wide as its plates are fast and as their motion is old, it narrows
to where they only turn against each other, and its two coasts fit together as those of the South
Atlantic do. A continent first thins to a quarter over some 260 km, which makes a rift valley, and
breaks after that. When each pair of plates began is drawn from the seed, up to 180 million years
ago, about when Pangaea broke.

Plates are always grown on cells of some 120 km, whatever the resolution, so a finer planet has the
same plates and seas as a coarse one.

On a planet that is to have more continent than the old parts of the plates can hold, some of it
still lies where sea floor should.

### Gorges and canyons

No canyon is placed. `src/gorges.cpp` follows the last ten million years, and a gorge is left
where these meet:

- **Land that rises.** Mountain belts do, and so does any land that drifts over the hot rock
  of a mantle plume: by 0.5 to 1.2 km, 1000 to 1500 km wide (Crough 1983).
- **A river with the water to cut.** Rivers cut in proportion to slope and the square root of
  flow. What the land gained and the river has not yet cut away makes it steeper, first near
  the mouth and later upstream.
- **Rock whose walls stand.** They wear back by 0.2 to 1 mm a year, depending on the rock. So
  granite gives narrow gorges and soft layers wide ones, and a cut older than that is a
  broad valley.

Streams beside a gorge follow it down if they carry enough water. In wet country they cut up
the land between; in dry country it stays a high plain. Where layers of rock lie flat and
little rain falls, hard layers stand as cliffs and soft ones as slopes. The atlas keeps the
depth of each cell's gorge and how far its rim is (`gorge_depth_m`, `gorge_side_km`).

Real valleys were used as a check, not as a model to copy: seven gorges, from the Rhine to the
Grand Canyon and Colca, are 200 to 1700 m deep and 6 to 12 km from rim to rim.

Lakes do not yet empty when a river cuts through their rim.

### Ice ages, fjords and long lakes

No fjord is placed. `src/ice.cpp` follows nine ice ages of 100,000 years, as Earth has had
them, and ice carves what its own weight and the weather lead it to:

- **A colder climate.** The climate is worked out once more, 6.1 K colder and with the axis
  leaning 1.2 degrees less (Tierney and others 2020), and then again with the ice in place,
  which is high and white. The sea falls by 130 m.
- **Ice that flows.** Snow that outlasts the summer piles up and flows by Glen's law, half of
  it by sliding. It melts where it gets warm and breaks up in deep water, and the ground
  sinks under it.
- **Ice that carves.** Sliding ice wears its bed by 1e-4 m a year times its speed, in m a year,
  to the power 0.65 (Cook and others 2020), divided by 3.5, as today's shrinking glaciers wear
  that much faster than over a whole ice age (Koppes 2007). Ice frozen to the ground wears
  nothing.
- **Valleys that were there before.** Ice moves with the fourth power of its thickness, so it is
  fastest in the valleys. What counts is how much more it wears them than the land beside
  them: much in mountains, next to nothing under a sheet on a plain.
- **Rock.** Soft rock gives wider troughs, not deeper ones
  ([Bernard and others 2021](https://pure.au.dk/portal/en/publications/the-impact-of-lithology-on-fjord-morphology/)).
  How much wider is a guess that stays within the forms measured by Hirano and Aniya (1988).
- **Water that stands.** Ice can dig below the sea and below the ground farther down, as long
  as its bed climbs no more than 1.45 times as steeply as its surface falls (Hooke 1991). The
  sea and the rivers then fill the trough: a fjord, or a long lake.

A lesser glacier carves less, so its trough ends high on the wall of the larger one. The atlas
keeps the thickest ice (`ice_age_ice_m`) and, along the cell's river, the trough and its water
(`trough_depth_m`, `trough_bed_m`, `trough_water_m`).

On Earth's own map, at resolution 3, Antarctica gets 30 million km3 of ice (27 today) and the
whole planet 80, where estimates for the last ice age are 75 to 82. Eastern Siberia gets too
much ice, southern Canada and Scandinavia too little, and the Alps none, as a cell is wider
than they are. Fjords come out some hundreds of metres deep, and the deepest 2,200 to 2,900 m, where
Earth's deepest are about 2,000 and the deepest trough under Antarctica's ice 3,500.

Not here yet: what the ice leaves behind, such as moraines, and land that still rises after it.

The `natural` map colours the ground by climate and slope. Its woods and trees are
part of the picture and are not stored either.

### Land that rises after the ice

Ice 3 km thick presses the ground down by hundreds of metres. It rises again for thousands of
years after the ice is gone, partly fast and partly slowly. Three figures for the Gulf of Bothnia
settle how (`kGround` in `src/ice.h`): some 500 m down when the ice left 10,500 years ago, 90 to
130 m still to come, and 10 mm a year today
([Poutanen and Steffen 2014](https://archive.geophysica.fi/pdf/geophysica_2015_50_2_049_poutanen.pdf)).

- **Land that is still low** (`still_low_m`): the sea lies over it as shallow bays full of islands,
  and rivers run over the ground as it is now.
- **Old shores** (`old_shore_m`): once the ice was gone, the sea came in farther than today, until
  the land had risen. The atlas tells how high it stood.
- **Old beaches:** every great storm leaves a bank of gravel, and the next one a little lower. On
  gentle ground they show as fine lines, 45 years apart (Fairbridge and Hillaire-Marcel 1977).

Written from memory and still to be checked: the 45 years. Not here yet: clay that settled while
the sea stood there, and rivers that find another way while the land tilts.

### Lakes that the ice has left

Lakes as wide as a cell come with the rivers. Smaller ones, which are nearly all lakes, are
found while zooming in, like the small valleys (`src/streams.cpp`). HydroLAKES counts 1.42
million natural lakes of 0.1 km2 or more on Earth, 1.8% of the land, and two thirds of all
lakes lie in Canada and Alaska
([Messager and others 2016](https://link.springer.com/10.1038/ncomms13603)). The reason is ice:

- **Hollows.** Rivers fill hollows or cut them open. Ice digs below its own way out, deeper
  where rock is weak: 120 m over all ice ages, the mean for North America
  ([Bell and Laine 1985](https://pubs.usgs.gov/publication/70013007)), shared among patches of
  every size as the heights of hills are. Thin ice lies in the valleys only, so it leaves fewer.
- **Thaw.** Where the year is colder than about -2 C ground stays frozen in patches, and colder
  than about -8 C everywhere. It sinks by up to 3 m where its ice melts.
- **Water** rises to the lowest place from which it does not come back, and leaves there.
- **Mud.** What the land around has shed in the 11,700 years since fills the shallow ones. Land
  wears down by 0.15 mm a year for each km between ridges and valleys (Ahnert 1970).
- **Dry air.** A lake that loses more than it gets shrinks, and has no way out.
- **Shape.** Shores are ragged at every size, and lakes longer the way that the ice went. By how
  much (1.8 times) is a guess.

On seed 711707 3.7% of the land that had ice is small lakes, at points 300 m apart, and 0.03%
of the rest. Written from memory and still to be checked: Ahnert's figure, the two temperatures
and the 3 m. Not here yet: lakes behind landslides, and lakes between a cell's width and about
200 km2, of which there are too few.

### Winding rivers

No bend is placed. `src/meanders.cpp` lets a river wander over a flat plain for a long time
when the planet is made:

- **The outer bank gives way, and the bends upstream push along.** The bank moves with the
  bend right there and, more strongly, with all bends upstream, which fade with the friction of
  the bed (Howard and Knutson 1984). From an almost straight line come bends that grow, lean
  downstream and close in on themselves.
- **Cut-offs.** Where two bends come closer than 1.3 widths the river breaks through. What it
  leaves is an oxbow lake, which slowly fills up, or is washed away when the river comes back.

The plain is 600 river widths long and kept in the atlas, in widths, in `meanders` and
`oxbows`. Every river follows it from a place of its own and in its own width, from cell to cell
without a break. How far its bends have grown depends on where it runs:

- **Room.** Steep land crowds the valley floor; where the valley turns sharply, the bends on
  both sides of the turn share its inside. With less room the bends are smaller, but none is
  sharper than 1.5 widths, and where they then meet, the river has cut through.
- **Size.** All ground is uneven and turns small streams this way and that. A wide river cuts off
  the bends that are too small for it, those shorter than some eleven of its widths.
- **Slope.** Above a certain slope for its flow a river splits around bars instead of winding
  (Leopold and Wolman 1957). Roots hold banks together and raise that limit up to 3.4 times
  (after Millar 2000); under a desert or ice they don't.

A lesser river meets a larger one on the outside of a bend, a little downstream, and the large
one is wider from there on. Small streams end where they come to a river or a larger stream.

Not here yet: braided rivers with their many channels (they are drawn as one straight river),
and the ridges and mud that winding rivers leave on their plains.

### River deltas

No delta is placed or drawn. `src/delta_stage.cpp` works out what each river brings to the sea
and what the sea does to it, and `src/deltas.cpp` lets the land grow from that:

- **Mud and sand** from the flow, the area, height and warmth of the land that the river
  drains, its rock, its ice and the lakes that hold mud back (Syvitski and Milliman 2007).
  Planets get 8 to 10 billion tonnes a year, where Earth gets 12 to 19. Half of it is taken
  to stay near the mouth; that is a round figure.
- **Time**: the 7,000 years since the sea came to rest at its height.
- **A mouth that moves out.** The load fills the sea around the mouth, deep water slowly and
  shallow water fast. The longer way makes the river run less steeply and lifts its bed, until
  it breaks out and takes a shorter way, about where still water reaches up its bed (Ganti and
  others 2019). It cannot climb older land that is higher than its floods. In calm water a
  mouth also splits around its own bar, after ten widths (Jerolmack and Swenson 2007). Water
  has to reach the sea: a branch goes on through mud that others have laid in front of it, and
  silts up if it finds no way.
- **Waves**, from the wind and the open water it blows over. They carry away what sticks out
  more sharply than the river can keep up with (Nienhuis and others 2015), so a delta on a
  stormy coast is smooth and small, or not there at all.

So a large river in a sheltered sea makes a bird's foot, a steady swell makes an arc, and a
river in a deep or stormy sea makes little. A planet gets some 240 deltas at resolution 4. The
largest are 10,000 to 20,000 km2, like the Nile's and the Mississippi's. The atlas keeps them
in `deltas` (one row each), `delta_ground` (the height of their land) and `delta_channels`
(their branches with flow and level), and `river_ends` tells where a cell's river comes to one.
Lesser rivers that come to a channel of a larger one end in it, and where they come to its land
they run on to the nearest channel.

Not here yet: tides, and the funnels that they make of river mouths, deltas in lakes, and
land that sinks under its own weight. An arm of the sea that is narrow for its river stays as
it is. A cell that a delta has covered whole is still `ocean` in the table of cells.

### Craters

Comets and asteroids fall anywhere, at any time, and nothing is placed by hand.

- **How often:** somewhere on Earth one of energy *E* (in megatonnes) falls every
  109 *E*^0.78 years (Collins, Melosh and Marcus 2005). A larger or heavier planet gets more.
  One in twenty is iron, the rest stone.
- **Through the air:** they slow down, and weak ones break up and burst, so that stones under
  some 100 m rarely reach the ground. Deep sea slows them further.
- **The hole:** its width follows from size, speed, angle and gravity. Small ones are bowls.
  From 3.2 km on (on Earth; more where gravity is weaker) the walls slide in and a hill springs
  up in the middle, which becomes a ring in the largest. What is thrown out lies around it as a
  blanket that thins with the cube of the distance.
- **Time:** land wears down by a share of its relief, 0.13 to 0.62 in a million years by
  climate (Hergarten and Kenkmann 2019). Small ones in wet mountains are gone within a million
  years, and large ones on flat cold land last a hundred million. Mud covers those in the sea,
  and none is older than its sea floor.
- **Water:** rain gathers in them until as much dries as falls, or until the lake spills. A
  river that runs in fills them with its mud and cuts through the rim. Gullies cut the walls.
- **The land around:** the blast wipes out valleys narrower than half the crater's width, and the
  crater lies as high as the wider ones have left the land. `Terrain::crater_place` works out
  that height and the level of the lake.

With Earth's settings a planet has some 3,000 on land that still show, most of them 1 to 4 km
wide, and about a hundred wider than 6 km. From two cells wide on, they are part of
`elevation_m` (`crater_m` tells how much) and turn rivers. The atlas keeps them all in
`craters`.

Smaller ones than 300 m are left out. Not here yet: the melted rock and ore that large ones
leave, and craters drawn out long by a grazing blow.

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
| Iron | 189 billion | over 260 billion |
| Copper | 3.2 billion | 1.5 billion found, 3.5 billion more expected |
| Bauxite ore | 90 billion | 55 to 75 billion |
| Phosphate rock | 402 billion | over 300 billion |

The amounts of all other commodities are unchecked.

## People and time periods

`settle(atlas, period)` (`include/worldgen/habitation.h`) reads a planet and changes
nothing in it, so one planet can be seen in any period. A game that wants no people
never calls it.

1. Farmland goes to the land with the best warmth, rain, level ground and rock. A
   large river waters a dry valley.
2. Farm families live on it. What they can spare feeds everyone else.
3. Carriers eat part of each load, so food goes farther by river than by cart, and
   farthest by sea.
4. Towns form at the points that the most food can reach. Each size of market is
   twice as far apart as the last, and each size gets an equal part.
5. No town is wider than people can cross in about an hour on each side.

A place has the same spot, name and id in every period. Periods have names and no dates,
as each world has its own history. They are data, in
`data/periods.csv`. A game adds its own, such as one with elves, with one more line,
and passes the list with `--periods`.

Population, in millions, with Earth's settings at resolution 4. Earth's figures are
the ranges that the [US Census Bureau](https://www.census.gov/data/tables/time-series/demo/international-programs/historical-est-worldpop.html)
collects, for the nearest year it lists:

| Period, and the year it is compared with | Planet, mean of seeds 1 to 6 | Earth | In towns over 10,000 | Largest town |
|---|---|---|---|---|
| Neolithic, 4000 BC | 7 | 7 | 0% | about 1,000 |
| Bronze Age, 1500 BC | 41 | 27 to 50 | 0.4% | 18,000 to 30,000 |
| Iron Age, 800 BC | 70 | 50, two centuries earlier | 2% | 63,000 to 97,000 |
| Classical, AD 100 | 256 | 170 to 400 | 5% | 310,000 to 470,000 |
| Medieval, 1300 | 418 | 360 to 432 | 7% | 540,000 to 770,000 |
| Early Modern, 1700 | 673 | 600 to 679 | 16% | 0.9 to 1.1 million |
| Industrial, 1900 | 1,689 | 1,550 to 1,762 | 30% | 5.3 to 5.4 million |
| Modern, 2000 | 7,893 | not in the table | 54% | 26 to 28 million |

How sure the numbers in `data/periods.csv` are:

- **From a source.** Farmland for 1700 and 1900 to 2000 follows the HYDE 3.2 history of
  [cropland](https://essd.copernicus.org/articles/9/927/2017/essd-9-927-2017.html). The
  medieval and 1700 grain yields follow
  [English accounts](https://warwick.ac.uk/fac/soc/economics/seminars/seminars/conferences/venice3/programme/english_economic_growth_1270-1700.pdf),
  after seed and fodder.
- **Chosen to fit.** Farmland before 1700 was set so that the population comes near the
  estimates above. Total population is therefore a calibration, not a prediction.
- **Round typical values without a source.** Haulage distances, town densities, mine
  depths, ore per miner, walking distances and street patterns.

Sizes of towns were not fitted to anything. They follow from the steps above.

## Roads and railways

`connect(atlas, people)` (`include/worldgen/network.h`) joins the towns of a period, and
`Ways` finds where each road and railway runs when it is asked for.

1. Travel between two towns grows with the size of both and falls with the square of the
   effort between them. Slopes cost effort; oceans, lakes and ice are not crossed.
2. The largest towns are joined first, then smaller ones. A new road joins an old one
   where it can, and none is built that saves less than about a quarter of the way.
3. The busiest links become main roads, motorways and railways, until the period has
   built its length for every million people. All others are lanes.
4. Each link is laid over the ground at the lowest cost, with slopes, curves, rivers and
   bad ground counted. Railways take the gentlest slopes and widest curves. Rivers wider
   than `bridge_m` have a gap, where a ferry would go.

How sure the numbers are: the Classical period has 1,000 km of main road for every million people.
That is set below the Roman empire's, about 103,000 km for 55 million people in the
[Itiner-e survey](https://www.eurekalert.org/news-releases/1104412), because the rest of
the world built less. The lengths of other periods, and all of the building costs in
`src/ways.cpp`, are round typical values without a source that was looked up.

## Hexagons

For games that are played on hexagons, `include/worldgen/hexagons.h` lays H3's grid over a
planet. There are sixteen sizes, from sides of about 1,300 km to less than a metre, and each
hexagon splits into seven of the next size. Twelve of every size are pentagons and split into
six, as no ball can be covered by hexagons alone.

`look_at_hexagon(terrain, cell)` tells what is in one of any size: its share of land, heights,
warmth, rain, climate, rock, largest river and deposits. It reads the ground at some 340 places
all over the hexagon, so the finer it is, the finer what it sees. `hexagon_lines` gives the sides
to draw, each once, and the largest size of hexagons that each of them parts.

Seven small hexagons do not make a large one with straight sides: some of their corners stick out
and some fall short. So a hexagon here is the ground of all the small ones in it, its sides are
crinkled as theirs are, and its corners stay where they are. A line that has come into view lies
still however near the view comes, smaller hexagons only appear between the lines, and a place is
never in a small hexagon and outside the large one that it came from. `hexagon_lines` and
`hexagon_outline` take how many splits `finer` to look; 0 gives straight sides.

## Magic fields and anomalous zones

Optional, and off unless a game asks for it. `enchant(atlas, rules)`
(`include/worldgen/magic.h`) reads a finished planet and changes nothing in it.

- A **field** fills the world more in some places than in others. It comes from plate
  boundaries, a kind of ground, deposits of a commodity, or another field.
- A **zone** is a bounded place with a rough edge. It can need a field of some strength,
  a kind of ground, and land or sea.

Both are data: `data/magic_fields.csv` and `data/magic_zones.csv` explain their columns
and hold examples, which are made up. A game brings its own with
`magic_rules_from_csv`, which refuses unknown sources and a field that uses a later one.

Magic can change two things: what land yields, and the effort of travel. Give it to
`settle(atlas, period, magic)` and the rest follows. Where nothing grows there are no farms
or towns, and roads go round when that is less effort. Ore stays where it is, so a mine can
still lie in a dead zone. Everything else about a zone is a `tag`, a word such as `time_loop`
that only the game gives a meaning.

```
worldgen magic seed1 --out zones.csv
worldgen people seed1 --period medieval --magic on
worldgen map seed1 --layer magic --magic on --out magic.png
worldgen map seed1 --layer magic --magic-fields my_fields.csv --magic-zones my_zones.csv \
    --out mine.png
```

Zones don't move or change with time, and the same ones are there in every period.

## Export to game engines

`worldgen export` and `include/worldgen/export.h` write a square of land, or the whole planet, as
files that other programs read. `README.txt` among them has the numbers to type in for the chosen
`--engine`, and `export.json` the same for programs.

| File | Holds |
|---|---|
| `height.r16`, `height.png` | The ground, and the bed under water, in 16 bits. 0 is `lowest_m` and 65535 `highest_m` of `export.json` |
| `surface.r16`, `surface.png` | The same with the water on top, so lakes stand at their own height |
| `water.png` | White where there is water |
| `color.png` | The land from above, without light and shade. Also `--layer ground` of `map` and `view` |
| `ground_TYPE.png` | Share of each place that is bed, sand, dry_grass, grass, tundra, forest, rock or snow. Together 255. Types that don't occur have no file |
| `deposits.csv` | Ore, fuel and salt, with their place in the pictures |
| `blender_import.py` | For Blender: makes the land and the water |

The first row is the north edge and the first column the west edge.

| Engine | `--points` a side | Default | Tested |
|---|---|---|---|
| `unity` | 33, 65 and so on to 4097 | 1025 | No. Written from the source of Unity's importer |
| `unreal` | 127, 253, 505, 1009, 2017, 4033, 8129 | 1009 | No. Written from Epic's guide |
| `godot` | 33 to 8129, at most 100 m apart | 1024 | Terrain3D 1.1.0 in Godot 4.5: heights and colours come out the same |
| `blender` | 33 to 8129 | 1025 | Blender 5.3 |

- Land is laid flat as seen from above the middle. It is at most half a planet radius across,
  where the corners are stretched by 7%. Heights count from sea level and not from the flat.
- Finer than some 10 m between points there is little more to see.
- Rivers narrower than the distance between points are in `color.png` only.
- One square at a time: there are no tiles that fit together over a larger land yet.
- People, roads and magic are not in the export.
- The whole planet is equirectangular, for a ball seen from space.

## Viewer

`viewer/` runs the generator in a web page, with a globe, a seed box and a few
settings. `viewer/build.sh` builds it with Emscripten; see the top of that file.
It is a tool for looking at planets, not part of any game.

A planet is made once. The page keeps its atlas and people as files in the browser
(IndexedDB, `viewer/store.js`), so it opens in about a second the next time. The map
is drawn from square tiles (`render_tile` in `include/worldgen/map_image.h`,
`viewer/globe.js`), and a tile is also kept once it is made. Tiles are made by several
workers in this order:

1. what is in view, or what a zoom or a flight will end at, coarse before fine;
2. the ground around the view, and one step in and out;
3. the largest towns and magic zones, at the distance their buttons fly to;
4. the whole planet down to about 2.4 km a pixel, then its land down to 600 m.

Moving never waits for a tile: until it is there, a coarser one is shown in its place.
The finest tiles are 0.6 m a pixel. They are made only around where someone looks,
because a whole planet of them would be about a thousand million million pixels. The
four most recently used planets are kept (two on phones), and a planet made by another
build of the generator is dropped. Any other program can keep tiles the same way.

The hexagon button lays the grid over any map. Its size follows the zoom, and a tap on a hexagon
shows what is in it. The button beneath splits it.

## Settings

| Setting | Default | Effect |
|---|---|---|
| `seed` | 1 | Which planet |
| `base_resolution` | 3 | H3 resolution, 2 to 5. 3 has 41,162 cells and 4 has 288,122 |
| `origin` | none | What made the planet: see below. The `planet` numbers then follow from it, and only need to be given to overrule one |
| `planet.radius_km` | 6371 | Size, and so the number of mountain ranges that fit |
| `planet.surface_gravity_ms2` | 9.81 | Lower gravity carries higher mountains |
| `planet.axial_tilt_degrees` | 23.44 | How sunlight is shared between equator and poles |
| `planet.day_hours` | 24 | From noon to noon, 4 to 240. Sets how many belts of wind there are, and how cold the poles get |
| `planet.air_bar` | 1 | Weight of the air on the ground, 0.25 to 4. More or less nitrogen; carbon dioxide stays as on Earth |
| `planet.year_days` | 365.25 | In Earth's days. A short year leaves less time for summer and winter |
| `planet.solar_distance_au` | 1 | Sunlight, by the inverse square |
| `planet.star_luminosity_solar` | 1 | Sunlight |
| `planet.impact_rate` | 1 | How often comets and asteroids fall, next to Earth. 0 = never |
| `surface.plate_count` | 0 | 0 draws 10 to 20 from the seed |
| `surface.land_fraction` | 0.29 | Share of the surface that is not ocean |
| `life.photosynthesis_myr_ago` | 3000 | Needed for iron and manganese beds. 0 = never, here and below |
| `life.sea_life_myr_ago` | 600 | Needed for oil, gas and phosphate |
| `life.land_plants_myr_ago` | 400 | Needed for coal, peat, bauxite and everything green |
| `resources.richness` | 1 | Scales every tonnage. Never adds or moves a deposit |

A setting that no step reads is an error, never ignored.

### What made the planet

Size, gravity, air, day and year are not free of each other. Give a planet an `origin`, and
`follow()` in `include/worldgen/origin.h` works them out:

| Cause | Default | What follows |
|---|---|---|
| `origin.mass_earths` | 1 | Radius as mass to the power 1/3.7 ([Zeng and others 2016](https://arxiv.org/abs/1512.08827)), gravity from both, and air as gravity squared: gases come with the rock, and weigh more ([Kopparapu and others 2014](https://arxiv.org/abs/1404.5292)) |
| `origin.sun_mass`, `origin.second_sun_mass` | 1, 0 | Light as mass to the power 3.75, and how long a star burns. Two suns circle each other close together |
| `origin.distance_au` | 1 | Sunlight, the year by Kepler's law, and how hard the suns brake the planet |
| `origin.moons` | one, like ours | List of `mass` (the Moon = 1) and `born_at_km` (0 = as near as a moon can gather). They brake the planet, and its lost spin lifts them |
| `origin.age_gyr` | 4.5 | How long they have done so |
| `origin.birth_day_hours` | 4.8826 | The day after the last great impact. Fitted so that Earth's is 24 hours now |
| `origin.air_share` | 1 | Gases for its mass, next to Earth. Chance, as the last |

Seas do most of the braking: tides lag 1/34 behind in all on Earth
([Barnes 2017](https://arxiv.org/abs/1708.02981)) but 1/280 in its rock
([Ray and others 2001](https://ntrs.nasa.gov/citations/20000072440)). The rest goes with
the share of sea, so `surface.land_fraction` changes the day. The lag and the first day are
chosen so that the Moon and the day come out as they are now. Nothing was fitted to the time
between, and old layers of mud left by tides check it ([Daher and others
2021](https://web.stanford.edu/~fringer/publications/daher-etal-jgr-earth-2021.pdf)): days of
21.9 ± 0.4 hours 650 million years ago and 18.8 ± 1.1 hours 2,450 million years ago, against
22.4 and 18.0 here.

Some planets are refused, with the reason: too light to keep its air so near the sun
([Zahnle and Catling 2017](https://arxiv.org/abs/1702.03386)), so near that the seas boil
away, older than its sun can burn, or braked to a day too long for a map of months.

Left out: the colour of other suns, suns that grow brighter with age, tides in the moon itself,
moons that change the tilt, and seas whose shape fits the tide better at one time than at another.

## World files

`manifest.json` lists every column with its type, and the meaning of the codes.
Each column is one little-endian array in `physical/<name>.bin` or
`deposits/<name>.bin`, for deltas in `deltas/`, `delta_ground/` and `delta_channels/`, and for
winding rivers in `meanders/` and `oxbows/`. Craters are in `craters/`.
`deposit_types.csv` holds the list the world was made with. In `physical/`, entry *i* of every column describes entry *i* of `cell`, which holds H3 indexes in ascending
order. The content hash is checked on loading.

## In a game

EconLife is the first game to use this library, through
`simulation/core/world_gen/planet_region.h`. That file is also an example of an
adapter: it picks a region, reads land, climate, rivers, rock, deposits and people
from the atlas, and turns them into the game's own terms. Nothing here knows of it.

```
econlife_cli --seed 5 --new-planet                 makes a planet and starts on it
econlife_cli --planet DIR --start 48.5,-3          a saved planet, at a chosen place
```

Without either option EconLife still uses its own, older generator.

## Rules for contributors

- Nothing from `simulation/` or `ui/`. CI checks this.
- Random values are addressed by seed, stage and cell (`src/random.h`), never
  drawn from a shared sequence. Stage numbers are part of the world format.
- Constants are physical, with units and a source or a reason.
- A new column goes in `for_each_column` in `src/atlas_io.cpp`. Saving, loading,
  hashing and CSV follow from it.

## How close to Earth

The climate model was run on Earth's own map and compared, month by month, with the
ERA5 reanalysis for 1990 to 2019. The numbers in `seasons.cpp` and `rain.cpp` that have
no source of their own were fitted to that. `tests/earth_test.cpp` keeps a coarse map of
Earth and checks the result.

| | Model on Earth's map | Earth |
|---|---|---|
| Rain on land, without Antarctica | 790 mm a year | 880 |
| How well places agree on yearly land rain (correlation of logarithms) | 0.75 | 1 |
| Error of a month's warmth, root mean square | 4.0 K | |
| Share of land that drains inland | 0.21 | 0.18 to 0.20 |
| Amazon forest, Congo, Borneo | 1,900, 1,400, 2,900 mm | 2,700, 1,700, 3,100 |
| Sahara, Australia's middle | 50, 290 mm | 13, 270 |
| India, northern China | 690, 550 mm | 1,160, 550 |
| The Amazon's flow | 112,000 m3/s | 209,000 |

It is wrong in places. Arabia, Somalia and Kenya come out far too wet, and Bengal, the
Sahel and the American Midwest too dry. With ERA5's own winds and warmth the rain comes
out nearly right everywhere, so the fault lies in the winds: where one place differs from
another at the same latitude, the model catches little of it. Siberia's winters are not
cold enough (-15 C for Yakutsk in January, where Earth has -37), and Norway's are too
cold. Land at the poles without mountains can be free of ice, because today's
climate does not know of ice left from an ice age.

Six new planets with Earth's settings (seeds 1 to 6, resolution 4) get 840 to 990 mm of
rain on land. Desert and steppe cover 16 to 35% of the land, 9 to 24% drains inland, and
the largest river carries 49,000 to 121,000 m3/s. The Amazon carries about 209,000, the
Congo 41,000.

## Known limits

- Each period stands alone. Nobody migrates, and a town does not remember that it was
  large before. War, plague, religion and borders don't exist.
- Every region of a planet is in the same period.
- Only one town in a cell serves other cells. At resolution 4 that is one in about
  1,800 km2.
- Roads don't change where towns grow, and there are no sea routes, canals or tunnels.
- Roads join the largest town of each cell. Villages near the border of a cell are only
  tied to their own side.
- Industry doesn't draw people yet, except to mines. Modern cities live on food alone.

- The same spec gives the same bytes on the same platform. Across platforms the
  bytes differ: a Linux build and the browser build agree on the figures shown
  for seed 1 but not on the content hash, because `sin` and `cos` round
  differently. Don't compare hashes between platforms.
- Oceans hold about 1.6 billion km3 with Earth's settings; Earth has 1.33.
- Peaks are averages over a cell. At resolution 3 a cell is about 12,400 km2, so
  the highest value is a plateau, not a summit.
- Days longer than about three of Earth's lie outside what the laws for storms were tested
  on, and so does air thicker than Earth's: those planets are reasoned out, not checked.
  Nights cool nothing extra, and a fast planet does not bulge.
- There is no moon and there are no tides yet.
- Different resolutions of one seed are not the same planet in every detail: a
  finer grid can open or close a strait.
- The climate is held against Earth's own; see "How close to Earth". It is a model of
  the average year. There are no weather, droughts or El Niño.
- Ice ages have shaped the ground, but every period has today's climate and sea level.
- The continents have not drifted: rock laid down long ago is placed by today's
  coasts and mountains. Coal and limestone don't show where the tropics once were.
- A finer grid of one seed moves some deposits, because it moves some coasts and
  rock borders.
- A rift inside a continent can lie up to about 3 km below sea level and is marked
  `basin`. In a wet climate it holds a very deep lake.
