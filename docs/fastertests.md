# Faster tests (temporary plan)

Agreed 2026-12-31. Testing is the biggest holdup when prototyping. Work through the steps in order, tick them
off here with the time measured after each, and delete this file when done (anything lasting goes to CLAUDE.md).

**The aim**: under 2 minutes for the affected tests while working, without checking less before a PR.

## Where the time goes (measured 2026-12-31, or from recent sessions' logs)

| What | Time |
| --- | --- |
| `--join-test`, a run | ~11 min (mean of 9) |
| `server --self-test`, each part in turn | 550 s: logs 89, changes 58, dedicated 53, bandwidth 45, sockets 41, vessels 35, moving 34, the rest 5-24 each |
| `--server-test`, a run | ~4 min (mean of 20) |
| `--fell` | 83 s |
| `--throw-test` | 48 s |
| commit, combat, players, boss tests | 17-23 s each |
| Build | ~28 s, of which `main.cpp` 27 |
| CI | 18-26 min; one run: Windows gate 26, the other jobs 12-14 |

- Failed on `main` as it was, before step 3: `--smoke-test`, `--map-test`, `--progress-test` and `--shot
  --ambient-test`. Looked into after step 4: "What failed", there.
- Seen once in 7 runs of `--join-test 0` during step 3, never in 6 of the build before it, and not explained: a guest who
  came back got nothing from a stone, a branch and a sapling far from the host (6 checks, all in `forages`).
- About 9 s of a short engine test is startup: 4.9 s building the world, ~4.2 s streaming it in.
- Most engine tests already step a fixed clock faster than real time. The join and server tests are real programs
  on the wall clock.
- `engine/main.cpp` is 53,376 lines: `WinMain` 21,707 (many test modes written inside it), separate test functions
  ~17,400. 327 of the 485 non-merge commits since 2026-11-20 touched it.

## Steps

### [x] 1. Sections, and no waiting for the display (2026-12-31)
**Done.** The list is `engine/test_list.h`: name, sections, needs a device or not, and its clock (fixed or the
wall's). The function joins it in step 3, when the tests are functions. `--only` takes one section or several.

| `--join-test 0 --only` | s | | s |
| --- | --- | --- | --- |
| company | 68 | door | 94 |
| fights | 73 | logs | 103 |
| sails | 85 | forages | 110 |
| plays | 92 | story | 111 |
| | | returns | 158 |

`returns` misses the two minutes: it starts four programs after the host, one after another.

| Not waiting for the display | Before | After |
| --- | --- | --- |
| `--fell` | 83 | 32 |
| `--fell-chain` | 43 | 29 |
| `--dig-settle` | 21 | 16 |
| `--dig-water` | 23 | 17 |
| `--build-test` | 98 | 48 |

The same verdicts, and the same numbers but for a few frames. `--fell` and `--dig-settle` had read the wall clock,
and step by 1/60 s now. Left as they were: `--build-stress`, which times how long the cache takes to settle at
60 Hz, and `--dig`, `--dig-save`, `--overhang` and `--swim`, which are so many seconds of play long. The other
engine tests mostly work rather than wait: at most ~41 s, startup included.

The plan as it was:
- Settle the TEST LIST's format first: name, function, sections, whether it needs a device. `--only` uses it from
  the start, and step 3 puts every test in it.
- `--join-test [0|150] --only <section>`: plays, fights, company, sails, logs, story, forages, returns (left and
  come back, host gone). `BIOMES_JOIN_SHIP` and `BIOMES_JOIN_STORY` already do part of this; `--only` replaces them.
  Each section gets a starting point of its own. An unknown name is a failure, never an empty pass.
- Vsync off in the test modes that turn it on or leave it on (`--fell`, `--fell-chain`, `--build-test`,
  `--build-stress`, `--dig-settle`, the dig modes; check the rest). Keep it where a mode MEASURES vsynced frames.
  What this saves has not been measured.
- **Target**: one join section in 1-2 min. `--fell` and `--build-test` timed before and after, same verdicts.

### [x] 2. CI (2026-12-31)
**Done**, not yet seen to run on GitHub. The 200-seed gate is a workflow of its own, `world.yml`: for `worldgen/`,
`tools/validate/`, `tools/shared/` and `CMakeLists.txt` (all that `validate` is built from), and every night. The
eight golden seeds are checked in every build, on Linux by the server's job and on Windows by the engine's. An
engine-only PR should take ~14 min, the server's job (its self-test is 8 of them; step 5 helps that), where it took 26.
The run on main after a merge does repeat the PR's when main has not moved since. Left alone: nobody waits on it, and
it is what catches two PRs that only fail together.

The plan as it was:
- The 200-seed gate runs for what can move the world (`worldgen/`, `tools/validate/`, `CMakeLists.txt`, the
  workflow), not for every engine change. The eight-seed golden gate stays in every build.
- The full gate still runs nightly, on both systems.
- See whether the run on main after a merge repeats what the PR just passed.
- **Target**: under 15 min for an engine-only PR.

### [x] 3. The tests out of `main.cpp` (2026-12-31)
**Done.** `main.cpp` is 15,652 lines (was 53,367) and `WinMain` 2,276 (was 21,697). What is left of `WinMain` is the
command line, startup and the window's loop. The tests are in `.inl` files beside their features (49 new, 58 in all),
included by `main.cpp`; what several share is `engine/test_helpers.inl`. The build is 27 s, was
36. What was in `WinMain` is compiled UNOPTIMISED (a pragma in `main.cpp`), as it always had been: the compiler gave up
on a function that size, and optimising the pieces made the build 47 s. The other tests are still optimised, and are most
of what code generation is left (`wildlife-test` 5 s of a thread, `combat-test` and `survival-test` 3 each): the same
pragma over them is worth trying, their timings compared.

`engine/test_list.h` has a row for each of the 71, with its function, and is the only way one is found. `needs` says how
much of the game is up when it runs (nothing, a window, the device, the window shown, the world loaded).

**Not `Fixed`, and could be.** These step a fixed 1/60 or 1/30 s, read the wall clock at most to time something or to
wait on a worker, and still wait for the display. Found by searching: read each one before changing its row:
`satyr-test`, `combat-test`, `wildlife-test`, `move-test`, `mob-test`, `smoke-test`, `bow-test`, `block-test`,
`players-test`, `poise-test`, `poise-stills`, `dodge-test`, `commit-test`, `request-test`, `guide-test`, `smith-test`,
`boss-test`, `map-test`, `bush-test`, `survival-test`, `progress-test`, `move-sheet`, `pose-sheet`. (`session-test`
waits real seconds in one part.) These turn the display's wait off themselves, so their row would only say what they
do: `hair-test`, `copy-test`, `throw-test`, `raft-test`, `ship-test`, `dive-test`, `float-test`, `wake-test`,
`crater-test`, `tab-test`, `dig-stress`, `lights-report`.

For step 4: `--shot`'s own checks (`--ambient-test`, `--translucent-test`, `--particle-burst`, `--emitter-cycle`,
`--mushroom-test`, `--adapt-test`) are flags of that one row, so a runner has to be told them. `--dig-verify`,
`--fell-verify`, `--progress-carry` and `--session-carry` need what another run left.

The plan as it was:
- Move them UNCHANGED, each to a file beside its feature, as `bow_test.inl` and `join_test.inl` are.
- Two passes: the separate `run_*` functions first; then the modes inside `WinMain`, a few at a time, since they
  use its local variables.
- The `find("--x-test")` chain becomes the one test list. Names match whole, which ends the trap of `--fell`
  inside `--fell-chain`.
- No behaviour changes in these commits. Each test's results compared before and after.
- Do it when no live branch is changing `main.cpp`.

### [x] 4. Output folders, then the runner (2026-12-31)
**Done.** `python tools/tests/run.py` runs every check, `--list` says what there is, names after it pick some.

| | Time |
| --- | --- |
| The self-test, four at a time | 165 s, then ~155 with the longest first (the parts sum to ~600 s) |
| The engine's 60 checks, three at a time | ~16 min, and 2 more for trying the failures again |
| `--server-test`, `--join-test 0` and `150`, `--hair-test cost`, alone | 21 min (2.2, 9.4, 8.9, 0.5) |
| **Everything** | **42 min** |

Five engine tests at once took 13 min where three take 16, each test 1.4 times as long, and one test more of the
shaky ones failed: three is the default (`--gpu`).

- **An output folder is a folder to run IN**, not a path handed about: nothing in the program changed. Some 900 places
  write to `build/...`, relative to where the program runs, and so do its children. So a run gets a folder with links
  to `engine`, `worldgen`, `assets` and the shader cache, and a `build/` of its own. `game/` is COPIED:
  `--reload-test` edits `items.json` and `pieces.json` where they lie, and `--guide-test` beside it once read a broken
  one. By hand, from the root, all is as it was (that edit too).
- **No settings and no saves of the player's** in there, so sliders do not decide a test.
- The list says how each is run (`test_runs` in `test_list.h`) and what sort it is: check, alone, report or child.
  `--leak-test`, `--swim`, `--overhang` and `--dig-verify` write a verdict and return 0 whatever it was; their rows have
  the words that mean failure. New to be run by anything: `--shot --emitter-cycle`, by a wall at night.
- `logs` and `changes` ran beside two or three other parts of the self-test without failing; no engine test runs then.
- Two join tests at once are not supported (fixed ports, 7650 and 7651, and the clock): the runner runs them alone,
  and a second runner on the machine waits for the first.
- `tools/tests/check_run.py` holds the runner against tests that fail, crash, hang, write nothing, leave a child
  behind or fail once. CI runs it on Linux.

**What failed, and why** (looked into and put right 2026-12-31). One was the game: **a fire's smoke stopped dead in the
air ~32 m downwind**, where the air is no longer labelled open or sheltered and was taken as sheltered (two checks of
`smoke-test`). What stands over all the ground there is in the wind now (`smoke_env`, main.cpp), so a plume in a strong
wind runs to ~70 m. The rest were the tests:
- `map-test`, `progress-test`: both kept a pointer into the list of sites across `init_progression()`, which makes
  the list again, and then read freed memory.
- `shot-ambient`: the seed's own weather opens in rain, when there is no pollen. The sky is held clear now, and the
  grass and trees are left out: they moved as many pixels as the motes did.
- `dig-verify`: its holes were at (0, 0), which is sea now, so the player floated. They are on dry land by the start.
- `smoke-test`'s other two: smoke blown past the next fire was counted as that one's, and the tunnel's ramp ended
  inside a hillside.

`--overhang` (~265 s) and `--wake-test` (~285 s) are the longest engine checks and worth a look: they set the pace.

The plan as it was:
- Each run writes to a folder of its own. Today they share `build/startup.txt`, `engine_error.txt`, `host.txt` and
  others, so two at once overwrite each other.
- The runner reads the test list from the program (`--list-tests`) and keeps no copy.
- It caps how many run at once, keeps GPU tests and timing-sensitive ones (`logs`, `changes`, join, server) apart,
  and records every run's time.
- A failure is retried once, alone. If it then passes it is reported as FLAKY, with a running count: never as a pass.
- **Target**: the self-test in ~2.5 min at four at a time (the sum of the parts allows 2.3).

### [ ] 5. The world built once
- Within a program: worlds of one seed and parameters share one build. The self-test opens one in at least 37
  places, an estimated 3 of its 9 minutes.
- Then perhaps on disk, ~5 s off every engine start, the game's included. Its key covers the generator's sources
  and `archetypes.json`, not the version number alone.
- `validate`, the golden gate and the tests that check generation always build afresh.

### [ ] 6. Test files compiled on their own
- `.cpp` in place of `.inl`, so editing a test does not recompile the game. Needs a header for the game's globals.

### [ ] 7. Tests chosen from the diff
- A small table of paths to tests, with three levels: **working** (the affected parts, under 2 min), **PR**
  (everything the table names), **full** (everything, at every delay: nightly or before a release).
- `main.cpp` itself cannot be mapped well: a small smoke set, plus tests named by hand. A path the table does not
  know runs the smoke set and says so. Docs run nothing.

### [ ] 8. Join checks moved into the self-test
- The self-test runs host and guests in one process on a simulated clock, so rules belong there. The join test keeps
  what needs real programs: sockets, menus, saves, a lost line, and what is drawn.
- A section at a time. A check leaves the join test only once its replacement has been seen to fail on a broken build.

### [ ] 9. Skip what has passed (only if still worth it)
- Results kept against a hash of the program and all it reads (data, scripts, UI, shaders, `archetypes.json`,
  packed assets). Any engine edit changes the program, so this mostly helps reruns and merges.
- A flaky pass is never kept.

## Alongside
Split the game's own code out of `main.cpp` by feature (combat, building, sailing), only as each is worked on. Shared
globals make this the risky part: no single rewrite. The diff table gets more precise as it goes.

## Not doing
Faking the clock for two joined programs. They share a real network clock, and step 8 gets the gain more safely.
