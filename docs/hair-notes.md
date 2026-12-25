# Strand hair: working notes

How the system stands (2026-12-24) and how to make a style with it. The reasons and
the research are in `adr-029-strand-hair.md`; what is unfinished is in `gaps.md`.

**Decided**: no hair editor for now. A library of presets for the main character
comes later, as rows of `game/data/hair.json`. The player's default is `long_loose`.

## The styles there are

| Id | Who | What it shows |
| --- | --- | --- |
| `long_loose` | the player (male) | locks, waves that build, strays over the face |
| `medium_waves` | nobody now | a parting, collar length: the first default |
| `long_waves` | the player (female) | long, centre-parted, on the shoulders |
| `satyr_mane` | Satyr Lord | three parts: mane, beard, moustache |
| `old_grey` | the stranger | thin on top, grey strands, a long beard |
| `satyr_curls` | satyrs | tight curls round a pair of horns, a short beard |
| `satyr_pelt`, `satyr_lord_pelt` | satyrs, their lord | a PELT: fur over limbs, by bands of height |
| `goat_beard` | goats | a body with no face: `band` regions along joints |

## Making a preset

1. **References first**: two or three photographs, front and side, and what matters
   most in them (length, weight, wave, mess).
2. **Copy the nearest row** in `hair.json`, give it a new `id`.
3. **Try it on** without changing anybody's default:
   `build\engine.exe --hair-style <id>`. F12 in the window re-grows the table.
4. **Stills to judge by**, `build/hair_*.bmp`:
   `build\engine.exe --hair-test look --hair-only day --hair-style <id>`
   (`low`, `night`, `wind`, `wet`, `run` and `sea` are the other sets).
5. **Give it to someone**: `player` at the top of `hair.json`, or `"hair": "<id>"` on a
   creature's row.

Work in this order, since each hides the next: hairline and length, then comb and
fall (the silhouette), then locks and clumps, then waves, then strays and mess, then
colour and gloss. Judge from the side and behind as well as the front.

## What the numbers do

**Where** -- `region`: corners of (degrees round from the front, metres over `centre`),
the same both sides. The skull's centre is 12.5 cm over the head joint. Ears are at
65-100 degrees. `edge` frays the hairline.

**Silhouette**

| Key | Meaning | `long_loose` |
| --- | --- | --- |
| `length`, `top_length` | metres, by degrees round; at the crown | 0.28-0.36, 0.39 |
| `length_var` | uneven ends, a share | 0.13 |
| `comb` | `side`, `back`, `fwd`, `down`: which way it is pushed | 0.95, 0.85, 0, 0.05 |
| `front_back` | the brow pushed back harder | 0.8 |
| `part_x` | a parting there; leave it out for none | none |
| `lift` | how far the root stands up | 1.5 |
| `fall` | metres before gravity has it | 0.13 |
| `volume` | how far the top layer stands off, metres | 0.026 |

**Texture**

| Key | Meaning | `long_loose` |
| --- | --- | --- |
| `clumps`, `clump` | small tufts: how many, how tight | 620, 0.80 |
| `locks`, `lock` | tufts gathered into heavy locks | 70, 0.72 |
| `wave`, `wave_len` | metres sideways, metres a wave | 0.016, 0.115 |
| `wave_build` | 0 waved from the root, 1 only towards the ends | 0.65 |
| `curl` | 0 flat waves, 1 ringlets | 0.6 |
| `mess` | radians each tuft strays from the comb | 0.42 |
| `stray` | share of the front that has fallen over the face | 0.13 |
| `frizz`, `fly` | wisps: metres at the tip; share of loners | 0.0022, 0.04 |

**Look** -- `colour` is the hair AS SEEN, not a dye; `gloss` 0.5 is soft, 0.9 oiled;
`roughness` under 0.3 looks like nylon; `grey` is the share of white strands.

**Movement** -- `stiff_root` and `stiff_tip` are spring frequencies in rad/s, and the
tips sag g / stiff_tip^2: 11 is 8 cm, 14 is 5, 5 would be 40. `drag` is how much the
air moves it. `points` is 17 for short hair and 25 for long waves (strides want
points - 1 divisible by 4), 33 at most.

## Mistakes already made

- **Waves over about a sixth of their own length** look like crimping.
- **No `locks` on long hair** reads as one smooth helmet, however good the strands.
- **A colour picked from a dark photograph** comes out black in shade: go a step
  lighter, and let the self shadow do it.
- **Under 40,000 strands** on a whole head shows scalp in sun.
- **Longer than the shoulders** needs `extent` 0.34 or more (the box the body is
  measured in, half its side).

## What it lies on

- **The skull** has a field of its own, baked from its mesh when the groom is grown.
- **Everything else is the body as it is drawn.** Some 34,000 points spread over the
  skin are posed with it every frame, and make a distance field round the head from
  which are nearest. Guides and drawn strands are both kept out of it, and it shades
  the hair as the body does. Nothing to set, for any creature.
- **Clothes and armour**, when there are any: `hair::add_surface(body, body, ...)`, then
  `add_surface(body, garment, ...)` for each piece (a mesh skinned to joints of the
  same names; skin it covers is dropped), `HairSystem::add_surface`, and
  `wear(id, surface)`; -1 is bare skin again. 70 ms for a jerkin, once, at the change.
- **`--hair-test body`** measures it against the mesh posed on the CPU. Share of drawn
  points over 2 mm inside the body, with the capsules there were and now:
  standing 3.5% to 0.02, walking 5.5 to 0.02, sprinting 16.6 to 0.01, swimming 26.7
  to 0.1.
- It costs 0.21 ms a head; heads under 60 pixels take turns, one frame in four.

## In water

Every style gets it, with nothing in its row. Less gravity alone would not have done
it: hair is held to a combed shape, and a combed shape is hair HANGING.

- The style lets go: only the roots keep it, and what bends the rest is a tightest
  curve a joint can make.
- The water carries it: slow eddies the size of a head and of a hand, and the
  swimmer's own way through it. The hair drags some water along, which goes on when
  the head stops, so it drifts on past the face.
- It spreads: from where it is thick to where it is not. Wet hair clings in strings in
  AIR; under the surface it comes apart again.
- It hardly shines: water to hair is an eighth of the step from air.
- "Water's eddies" in the tuning panel's Hair group is how lively it is (0 still).

## Wet

Soaked hair is 2.6 times as heavy, so it sinks out of its style (tips 3 cm lower,
2.8 through the body of it), the wind moves it 1.3 cm where dry it moves 3.0, and it
swings late and long. It dries over about a minute and a half, sooner in a wind, and
the weight goes before the wet look does. Rain does the same, slower.

## The options, and what they buy

At 3840 x 2160, what hair adds to the frame:

| Option | In play | A head filling the view | Memory |
| --- | --- | --- | --- |
| Density 0.25x | 0.45 ms | 1.8 ms | |
| Density 1x (ships) | 0.55 ms | 4.5 ms | |
| Every strand always (`--hair-density 100`) | 1.5 ms | 4.4 ms | |
| Close-up detail Low | the same | 2.6 ms, a quarter of the resolution each way | 20 MB |
| Close-up detail Medium (ships) | the same | 4.5 ms, half | 40 MB |
| Close-up detail High | the same | 9.9 ms, every pixel | 160 MB |

- **Close-up detail is the quality option**: single hairs where there were flecks. It
  is a buffer (`HairSystem::size_vis`), and hair halves its resolution until it fits,
  so at smaller resolutions Medium is often whole already.
- **Density over 1 shows nothing** in play: the count follows the size on screen.
- Not worth an option: the physics (0.25 ms whatever is set).

## Cost at 3840 x 2160, RX 7900 XT, `long_loose`

About 0.5 ms in play, 1.5 under water from 2.5 m, 4.1 with a head filling the view.
Eight heads at most wear strands, the biggest on screen first.
