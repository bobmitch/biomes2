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

## Recordings that loop

`audio.json`'s `loops`. Added by hand, 2027-01-01.

| file | what | from | licence |
| --- | --- | --- | --- |
| `Forest_Ambience.mp3` | Arcadia's own ambience | its tags: "Forest Ambience", Rick Hoppmann, album "Ludum Dare 29", 2014 | CC0 |
| `lightrain.mp3`, `heavyrain.mp3` | rain | no tags | CC0 |

## Water

Added by hand, 2027-01-01, in `splashes/`. `hull_water.ogg` is `hull_sound.flac` with its quiet start and its silent
end cut off (1.3 to 52.6 s), as Ogg Vorbis: `ffmpeg -ss 1.3 -to 52.6 -i hull_sound.flac -c:a libvorbis -q:a 5 hull_water.ogg`.

| file | what | from |
| --- | --- | --- |
| `smallsplash.ogg`, `smallsplash2.ogg`, `smallsplash3.ogg` | small things and bodies going in | their tags: rubberduck |
| `boatsplash.ogg`, `boatsplash2.mp3`, `boatsplash3.mp3` | a hull slamming, a vessel launched | no tags |
| `hull_water.ogg` | water along a hull, looped | no tags |

Their sources and licences are still to be written down here.

The rest of the environment -- wind, surf, fire, thunder -- is not here: it is
synthesised from the weather (ADR-020 decision 5).
