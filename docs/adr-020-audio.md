# ADR-020: Audio -- miniaudio, one event table, procedural ambience

Status: phases 1-3 built (2026-12-14); phase 4 (creature voices) proposed.

The engine has no sound at all. What it has is a NOISE MODEL: `stealth.h`
gives every action a loudness in dB (a jog 60, the axe 82, a dig 78) that
creatures hear through `perception::hears`. This ADR adds what the player
hears, and makes the two the same numbers.

## Decisions

### 1. miniaudio, as a submodule

`third_party/miniaudio` (mackron/miniaudio, public domain or MIT-0, pinned to
a release tag), built inside the engine block only, like Lua and RmlUi --
worldgen and validate never see it. One translation unit,
`engine/audio/miniaudio_impl.cpp`, holds the implementation define. WASAPI is
its first backend on Windows.

What it gives us and what it does not:

- `ma_engine`: 3D voices, one listener with orientation, inverse / linear /
  exponential attenuation, min/max distance, cones, doppler.
- A node graph with built-in low-pass, high-pass, band-pass, biquad, delay and
  splitter nodes, and `ma_node_vtable` for nodes of our own.
- **No occlusion and no HRTF** -- occlusion is ours (decision 6).
- **No Ogg Vorbis decoder**: WAV, FLAC and MP3 only. Kenney's packs are OGG,
  so `stb_vorbis.c` (public domain, shipped in miniaudio's `extras/`) is
  compiled in and miniaudio picks it up. Transcoding at pack time was the
  alternative; it would need a decoder in the tool instead, and buys nothing.
- **No reverb in the core.** `extras/nodes/ma_reverb_node` (Freeverb) exists;
  if it does not suit, an 8-line FDN is a node of our own.

### 2. Content: Kenney CC0 foley, COMMITTED; ambience SYNTHESISED

`assets/audio/kenney/` holds RPG Audio (50 sounds) and Impact Sounds (130),
CC0, a few MB, committed with their licence files -- unlike the scans, sound
works on a fresh clone with nothing to run. `assets/audio/README.md` says where
each pack came from.

Kenney has foley and nothing else: no wind, rain, surf, fire, thunder, birds
or animals. The ENVIRONMENT is synthesised instead (decision 5), because it is
already a set of live numbers -- gust speed, precipitation, Hs, a campfire's
lumens, a strike's distance -- and a synthesiser driven by them follows the
weather exactly, never loops audibly, and costs no files. Creature voices are
the one gap neither covers (decision 8).

### 3. ONE EVENT TABLE: what the player hears and what creatures hear

`game/data/audio.json`: a row is an EVENT, the same shape as a particle kind
-- a row, not a C++ type.

```json
{ "id": "axe_bite_wood",
  "files": ["kenney/rpg/chop.ogg", "kenney/impact/impactWood_heavy_000.ogg"],
  "db": 82,
  "volume": 1.0, "pitch": [0.92, 1.08],
  "min_m": 1.5, "max_m": 60,
  "bus": "world", "cooldown_s": 0.05 }
```

- **`db` is the stealth spike.** `Stealth` stops carrying `axe_db`,
  `dig_db`, `jump_db`, `land_db`, `punch_db` in items.json and reads them from
  the event that sounded. A new noisy action is one row, and the two cannot
  drift apart. The continuous GAIT level (crouch 35 .. sprint 70) stays in
  stealth -- it is not an event -- and the footstep events' volume follows it.
- `files` are picked at random, never the same twice running; `pitch` is a
  range; a missing file or an unknown id REFUSES the table at load and on F12
  (the creature drops' rule), never plays silence in silence.
- C++ names EVENTS, not files (`audio.play("axe_bite_wood", pos)`), and a
  surface picks among events by data -- `footstep.<material>` where the
  terrain's materials and pieces.json's materials name their footstep set, so
  invariant 7 holds: no biome or material name in engine code.
- Lua: `engine.sound(id, x, y, z)` for scripts, `c:voice(id)` for creatures.

### 4. Architecture: `engine/audio/`, no GPU

- `audio.{h,cpp}` owns the `ma_engine` and the bus graph. miniaudio mixes on
  its own thread; the main thread sets the listener once a frame and starts
  voices directly -- miniaudio's sound setters are safe against its mixer,
  so no queue of our own was needed. Voices are pooled per event, every file
  decoded once at init (the resource manager shares the data between
  voices), capped per EVENT (`voices`), the oldest stolen.
- **Buses**: `world` (spatial foley) and `ambience` (the beds) go through the
  ENVIRONMENT chain -- low-pass, then a dry/reverb split; `ui` bypasses it.
  `master` last.
- **Headless modes open no device.** `--shot`, `--walk` and every test mode
  run as they do today; `--no-audio` takes it out of the window.
- **Options**: an "Audio" group in `register_tunables` -- master, effects,
  ambience, interface -- saved to `build/settings.lua` like Graphics. Paused,
  the world and ambience buses duck rather than stop.

### 5. Ambience beds, synthesised (custom `ma_node`s)

Each bed is a node driven by numbers the main thread already has:

| bed | source | driven by |
| --- | --- | --- |
| wind | pink noise through a swept band-pass | `wind_gust_at` at the listener (so a gust crossing the meadow is HEARD as it bends the grass), shelter (enclosure, canopy) |
| rain | filtered noise + scattered drop clicks | `precipitation()`; under crowns -> drips; under a roof -> rain on boards (the enclosure says which) |
| surf | brown noise with a swell envelope | Hs and its period, distance to the shoreline from a ring of height samples round the listener |
| fire | crackle impulses, spatial | every flickering local light within ~25 m, level from lumens (the rule sparks and flames already follow) |
| thunder | low-passed noise burst + rumble | each lightning strike, delayed distance / 343 m/s, darker with distance -- the strike schedule is already a pure function |

Birds and insects (by forest cover and the hour) are left for later: they are
recordings or careful synthesis, not filtered noise.

### 6. Environment DSP, from queries we already make

- **Occlusion**: per spatial voice, a physics ray from listener to source
  every few frames (budgeted, nearest first) -- blocked lowers the voice's
  low-pass cutoff and gain, eased. Terrain, trunks, rocks and built pieces are
  all static bodies already.
- **Reverb send** from the space round the LISTENER: the near field's distance
  to the sky (`sky_access`) for caves and tunnels -- long, dark tail; the build
  enclosure (`BuildField::camera_enclosure`) for huts -- short, bright room;
  open ground -- none.
- **Underwater**: `camera_underwater()` -- a hard low-pass on world and
  ambience, the beds swapped for a submerged rumble.

### 7. Guards: render OFFLINE and assert

`--audio-test` builds the engine with no device and pulls frames itself
(`ma_engine_read_pcm_frames`), the way `--particle-test` runs the simulation
without a window:

- the table's refusals (unknown id, missing file, bad range) on a table it
  writes itself;
- an event plays, at the attenuation its distance says;
- a source behind a wall loses high-frequency energy against the same source
  in the open (a band-energy ratio, with its mutant);
- underwater does the same to everything;
- thunder arrives `distance / 343` seconds after its flash;
- one event's `db` reaches stealth: the axe's row edited, the creature's
  hearing distance moves with it;
- **the CALLER, not the layer**: `--fell` asserts its swing, chop, fall,
  landing and pickup events and `--walk` its footsteps were POSTED through
  the window's own path (CLAUDE.md:
  "a test that stands in for the caller tests everything except the caller").

### 8. Creature voices: open

Kenney has no animals. Options: a handful of CC0 recordings (Freesound), or
synthesis (a formant bleat is feasible and sounds synthetic). The hooks are
the same either way -- `c:voice(id)` from the behaviour scripts on state
changes (alarm, charge, hurt, death) -- so this can be decided when the rest
plays.

## Phase 1 as built

- `third_party/miniaudio` at 0.11.26; `engine/audio/miniaudio_impl.c` is
  its implementation and stb_vorbis's, as C, in `biomes2_miniaudio`.
- `engine/audio/audio_table.{h,cpp}` (the table, no device) and
  `engine/audio/audio.{h,cpp}` (the mixer). `game/data/audio.json`, 22
  events over 101 files of `assets/audio/kenney/` (RPG Audio, Impact Sounds
  CC0; Interface Sounds was tried and dropped -- it read as science
  fiction -- so the menus use quiet leather and paper from RPG Audio).
- `sound(id, pos, gain)` in `main.cpp` is the only way the game makes a
  noise, and it COUNTS every post per event whether or not a device is
  open (`sound_posts`), which is what lets a headless mode assert the
  callers.
- The stealth spikes: `jump`, `land`, `axe_swing`, `punch`, `dig` must carry
  a `db` and the table is refused without; `items.json` refuses the old
  keys. The levels did not move (62, 64, 82, 60, 78).
- Measured with no device (`--audio-test`): a source 3 m to the view's
  right reads 0.096 right against 0.019 left; 2 m against 8 m is 3.6x
  (inverse, min 1 m); the pause duck leaves the world at 0.25 and the
  interface at 1.00; an axe at 90 dB is heard from 631 m by a 34 dB ear
  where 82 dB reaches 251 m.

## Recordings for the rain and the biomes (2027-01-01)

The synthesised rain (hiss, drumming, drips) read as noise in play and is
removed. Rain is two recordings, light and heavy, mixed by the precipitation;
a biome may name a recording of its own (`soundscape`), the first being
Arcadia's. Both are audio.json `loops`. Wind and surf keep their synthesis at
half its level (`synth`), and surf is heard only within 45 m of the shoreline,
from either side of it. What follows is phase 2 as it was first built.

## Phase 2 as built: the beds

- `engine/audio/synth.{h,cpp}`: plain C++ DSP (xorshift white, Kellet pink,
  leaky brown, a Chamberlin state-variable filter, decaying bursts), no
  miniaudio, so a bed renders into a buffer anywhere. `audio.cpp` wraps each
  as a miniaudio DATA SOURCE that never ends and plays it on the ambience
  bus: wind, rain and surf stereo and unplaced, thunder mono and unplaced,
  four fire voices mono and PLACED. The main thread sets atomic targets and
  the mixer eases every parameter per 512-frame block, so nothing clicks.
- **Wind**: pink noise through a band-pass whose centre rises with the speed
  (180 Hz + 38 Hz per m/s), swelling every 1.5-4 s by the weather's
  gustiness, a rumble under it past 8 m/s, and LEAVES -- bright fluttering
  noise -- scaled by the trees within 18 m.
- **Rain**: a 5 kHz hiss and sharp drops in the open; under something BUILT
  overhead a duller drumming on the boards (850 Hz, dull drops); slow fat
  drips under trees while the crowns are wet.
- **Surf**: a deep rumble that never stops and a wash per breaker that rises,
  crashes brighter and drains; breakers come at 5 + 1.6 Hs seconds, each
  varied. How loud is how near the GENERATED shoreline is (rings to 160 m
  round the ear, so a pit dug below sea level is no beach) and how big the
  sea is.
- **Fire**: crackle (mostly ticks, now and then a snap, ~20 a second at a
  campfire's 1500 lm) over a low roar, at each of the four nearest flames
  within 30 m -- `flicker > 0`, the engine's own word for a flame.
- **Thunder**: every strike, once, `distance / 343` s after the flash; a
  roll darker and longer the further it was, its level wandering as it
  rolls, and a CRACK before it inside 900 m.
- **Shelter**: everything scales by the ear's openness -- the heightfield
  GI's geometric open sky (caves, pits) times what a building leaves
  (`Renderer::ear_openness`). Under water every bed is silent until phase 3.
- **The ear is the character's head** on foot and the camera only when
  flying (`ear_position`); it faces the camera's forward, so panning stays
  the screen's. The camera was the first choice and was wrong: in third
  person it is 4.5 m behind the body, so a fire the character stood beside
  was heard from somewhere else.
- `ambience_probe()` in main.cpp builds the input, used by the window every
  frame and by `--walk`'s report, so a headless check reads what the window
  feeds the beds.
- Measured (`--audio-test` F): silent at nothing; wind 0.006 / 0.034 / 0.147
  rms at 3 / 9 / 18 m/s and gone sheltered; leaves 4x the crossings of bare
  wind; rain 30k crossings a second against wind's 2k, halved under a roof;
  surf x4.8 between breaker and trough; thunder 686 m off silent for 1.85 s
  and loud after; 300 m thunder 2.5x louder and 3x sharper than 3 km; a fire
  3 m right 5x louder on the right; everything at once **1.2% of one core**
  on the mixer's own thread.

## Phase 3 as built: the space round the ear

- **The chain**: the world and ambience buses, and two OCCLUDED routes (a
  sound group each, through a fixed 12 dB/octave low-pass at 1800 and
  650 Hz), all into one ENVIRONMENT node -- a low-pass (under water) with the
  room's reverb (Freeverb, verblib) added to what passes -- and so to the
  endpoint. The interface goes straight to the endpoint.
- **Both nodes are ours, not miniaudio's**, because their parameters change
  from the main thread every frame and miniaudio's filter and reverb nodes
  recompute their state in the caller's thread while the mixer may be inside
  them. Ours take an atomic target and ease towards it on the mixer's own
  thread.
- **A SPLITTER DOUBLED THE RATE OF EVERYTHING.** The first chain split the
  environment's output into a dry path and a reverb node; miniaudio pulled
  the splitter's input once per OUTPUT, so every source upstream advanced
  twice as fast. Nothing that measures level or brightness could see it --
  every phase 3 check passed -- and `--audio-test`'s thunder, which asserts a
  TIME (686 m is 2 s late), caught it: the roll arrived at 1.0 s. One node
  with one input and one output cannot do it. That check is the guard on
  the mixer's rate now.
- **Occlusion**, per placed world sound as it starts: the line from the ear
  to the source against the physics world's STATIC bodies (terrain chunks,
  trunks, rocks, everything built), not its last half metre, and past 30 m
  the generated height marched too. Stopped, a second line over the top (a
  metre higher at the ear, 1.6 m at the source): clear is PARTLY behind
  something (0.75, 1800 Hz), stopped is FULLY (0.45, 650 Hz). Two rays at
  most a sound. The fires, being synthesised, muffle themselves by the same
  test every frame.
- **The room**: sixteen rays from the ear, from just below level to nearly
  straight up (an open field's ground is not a room), against the static
  bodies out to 40 m. The share that come back is how enclosed the ear is,
  their mean length how big the space is: reverb level 0.55 x enclosure^2.2,
  size and damping from the length. No notion of "indoors" -- a hut, a dug
  tunnel, a cave and a dense wood are the same question. Four times a
  second.
- **Under water**: the head below the sea (the half-space: every bit of air
  below sea level is water), or the camera when flying. The environment
  low-pass falls to 450 Hz, the reverb goes, the weather beds go silent and
  an underwater bed fills the ear -- a slow low rumble and a bubble rising
  now and then.
- Measured: noise 2 m off clear / partly / fully 0.077 / 0.015 / 0.005 rms
  at 24k / 3.5k / 1.2k crossings a second; under water the world 0.9k against
  24k crossings and the interface unchanged; a 20 ms tap's tail half a
  second on 0 dry, 0.0003 in a small room, 0.004 in a big one; a fire
  behind a wall half as loud and a third as bright. In `--build-test`'s hut
  the ear gets 69% of its rays back at 1.8 m (the doorway and the open gable
  ends let the rest out) and a reverb of 0.24, against 0.01 nine metres
  outside; outdoors at the spawn (`--walk`) 12% at 25 m, reverb 0.01.

## Phases

1. Plumbing: submodule, `engine/audio/`, `audio.json`, the stealth spikes
   moved into it, the Audio options, Kenney committed, foley wired (footsteps
   on the gait phase, axe / fist, tree landing, pickups, building, UI),
   `--audio-test`.
2. Ambience beds (decision 5).
3. Environment DSP (decision 6).
4. Creature voices (decision 8).
