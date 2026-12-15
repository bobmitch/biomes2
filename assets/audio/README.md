# Sound files

Committed, unlike the surface scans: they are CC0 and a few MB, so sound
works on a fresh clone with nothing to fetch (docs/adr-020-audio.md,
decision 2). `game/data/audio.json` names them by path under this folder;
the engine never names a file.

| folder | pack | files | licence |
| --- | --- | --- | --- |
| `kenney/rpg/` | [RPG Audio](https://kenney.nl/assets/rpg-audio), Kenney, 2014 | 51 | CC0 (`License.txt`) |
| `kenney/impact/` | [Impact Sounds](https://kenney.nl/assets/impact-sounds), Kenney, 2019 | 130 | CC0 (`License.txt`) |

Each folder is the pack's `Audio/` folder as shipped (Ogg Vorbis), plus its
licence; the previews and shortcuts are left out. Downloaded 2026-12-14.
Kenney's Interface Sounds were tried for the menus and taken out the same day:
they read as science fiction in this world, so the interface uses quiet
leather and paper from RPG Audio instead.

Kenney's site refuses scripted downloads, so a pack is added by hand: download
it from the page, unzip, copy `Audio/*.ogg` and `License.txt` into a folder
here, and name its files in `audio.json`. A name that does not exist makes the
table refuse to load and says which.

The environment -- wind, rain, surf, fire, thunder -- is not here and will not
be: it is synthesised from the weather (ADR-020 decision 5).
