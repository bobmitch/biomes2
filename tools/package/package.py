"""Makes the two halves of a matching pair from this checkout (docs/server.md):

    python -I tools/package/package.py game      build/package/biomes2-<commit>-windows.zip
    python -I tools/package/package.py server    build/package/biomes2-<commit>-server.tar.gz

`game` is what a tester unpacks and runs: engine.exe, what it reads, and nothing to install. Run it
where the game was built and its textures and models were fetched. `server` is the dedicated server
with the files it reads: run it where the server was built (Linux, for a Linux server).

Those who join must have the same game files as the server, so both are to be made from the same
commit. A checkout with changes in it is refused, as nobody could make its other half: --dirty makes
it all the same, and says so in its name.

The packed game is run once from its own folder, for a still: that shows it lacks nothing, and its
compiled shaders go in the zip, or a tester's first start would take minutes. It takes that long
here, and needs this machine's graphics card. --cold leaves it out.

Nothing is published: the archive is left in build/package.
"""
import argparse
import datetime
import glob
import os
import re
import shutil
import subprocess
import sys
import tarfile
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'build', 'package')


def git(*args):
    return subprocess.run(['git', '-C', ROOT, *args], check=True, capture_output=True, text=True).stdout


def tracked(*paths):
    """Files git has, or would have: new ones in a checkout with changes too."""
    names = git('ls-files', '-z', '--cached', '--others', '--exclude-standard', '--', *paths).split('\0')
    return sorted({n for n in names if n and os.path.isfile(os.path.join(ROOT, n))})


def number(path, pattern):
    with open(os.path.join(ROOT, path), encoding='utf-8') as f:
        m = re.search(pattern, f.read())
    if not m:
        sys.exit(f'{path}: no {pattern}')
    return m.group(1)


def put(stage, name, source=None):
    source = source or os.path.join(ROOT, name)
    if not os.path.isfile(source):
        sys.exit(f'not there: {source}')
    to = os.path.join(stage, name)
    os.makedirs(os.path.dirname(to), exist_ok=True)
    shutil.copy2(source, to)


# (name in licences/, file). What is linked into the programs or goes with them.
LICENCES_SERVER = [
    ('JoltPhysics.txt', 'third_party/JoltPhysics/LICENSE'),
    ('recastnavigation.txt', 'third_party/recastnavigation/License.txt'),
    ('GameNetworkingSockets.txt', 'third_party/GameNetworkingSockets/LICENSE'),
    ('protobuf.txt', 'third_party/protobuf/LICENSE'),
]
LICENCES_GAME = LICENCES_SERVER + [
    ('RmlUi.txt', 'third_party/RmlUi/LICENSE.txt'),
    ('freetype.txt', 'third_party/freetype/LICENSE.TXT'),
    ('miniaudio.txt', 'third_party/miniaudio/LICENSE'),
    ('AMD-FidelityFX.md', 'third_party/ffx/license.md'),
    ('Kenney-impact-sounds.txt', 'assets/audio/kenney/impact/License.txt'),
    ('Kenney-rpg-audio.txt', 'assets/audio/kenney/rpg/License.txt'),
    ('GFS-Neohellenic-OFL.txt', 'game/ui/fonts/OFL-gfsneohellenic.txt'),
    ('Marcellus-SC-OFL.txt', 'game/ui/fonts/OFL-marcellussc.txt'),
]
LUA = '''Lua 5.4. Copyright (C) 1994-2025 Lua.org, PUC-Rio.

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
associated documentation files (the "Software"), to deal in the Software without restriction,
including without limitation the rights to use, copy, modify, merge, publish, distribute,
sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or
substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT
NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT
OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
'''
CC0 = '''Made from works given to the public domain (CC0 1.0), which ask for no notice and have ours:

  surface and leaf scans   ambientCG.com, and "Birch Tree Bark" from TextureCan.com
  the characters           Quaternius, Universal Base Characters
  their animations         Quaternius, Universal Animation Library
  sounds                   Kenney.nl, RPG Audio and Impact Sounds

Microsoft's dxcompiler.dll, dxil.dll and the Visual C++ runtime are redistributed as the Windows
SDK's and Visual Studio's licences allow.
'''


def licences(stage, which):
    folder = os.path.join(stage, 'licences')
    os.makedirs(folder, exist_ok=True)
    for name, path in which:
        put(stage, 'licences/' + name, os.path.join(ROOT, path))
    with open(os.path.join(folder, 'Lua.txt'), 'w', encoding='utf-8') as f:
        f.write(LUA)


GAME_README = '''Biomes, for testing.

1. Unpack all of this somewhere of your own (not Program Files): it keeps its saves beside itself.
2. Run engine.exe -- the first start is slower than the rest. Windows may warn that it does not know
   the program: "More info", then "Run anyway".
3. On the main menu: Join a friend. Make a character, type the address and the password you were
   given, and Join.

Windows 10 or 11, 64 bit, and a graphics card with DirectX 12.

A new version is unpacked beside the old one: copy build/saves from the old folder to the new to
keep your characters. The server has to be of the same version, and says so if it is not.

If something goes wrong, build/engine_error.txt, build/startup.txt and build/join.txt say what.
'''


def game(stage, args):
    build = os.path.join(ROOT, 'build')
    put(stage, 'engine.exe', os.path.join(build, 'engine.exe'))
    for dll in ('dxcompiler.dll', 'dxil.dll'):
        put(stage, dll, os.path.join(build, dll))
    for dll in glob.glob(os.path.join(build, 'amd_fidelityfx_*.dll')):
        put(stage, os.path.basename(dll), dll)
    # The C++ runtime beside the program: nothing for a tester to install.
    crt = sorted(glob.glob('C:/Program Files*/Microsoft Visual Studio/2022/*/VC/Redist/MSVC/*/x64/Microsoft.VC143.CRT'))
    if not crt:
        sys.exit('no Visual C++ runtime to go with it (VC/Redist/MSVC)')
    for dll in glob.glob(os.path.join(crt[-1], '*.dll')):
        put(stage, os.path.basename(dll), dll)
    names = tracked('game', 'worldgen/data', 'assets/audio', 'assets/textures', 'assets/models')
    # Shaders are compiled as it starts, from the sources they are; headers are shared with C++.
    names += [n for n in tracked('engine', 'worldgen/shaders') if n.endswith(('.hlsl', '.hlsli', '.h'))]
    for n in names:
        put(stage, n)
    packs = 0
    for folder in ('assets/textures/packed', 'assets/models/packed'):
        for p in glob.glob(os.path.join(ROOT, folder, '*')):
            put(stage, folder + '/' + os.path.basename(p))
            packs += 1
    if packs < 30:
        sys.exit(f'only {packs} packed textures and models: fetch and pack them first (CLAUDE.md, Build)')
    licences(stage, LICENCES_GAME)
    with open(os.path.join(stage, 'licences', 'CC0 and the rest.txt'), 'w', encoding='utf-8') as f:
        f.write(CC0)
    with open(os.path.join(stage, 'README.txt'), 'w', encoding='utf-8', newline='\r\n') as f:
        f.write(GAME_README)
    if not args.cold:
        still = os.path.join(stage, 'build', 'warm.bmp')
        subprocess.run([os.path.join(stage, 'engine.exe'), '--shot', still, '--ui', 'menu.open()'], cwd=stage, timeout=600)
        if not os.path.isfile(still):
            sys.exit('the packed game made no still: it does not run as it is')
        for p in glob.glob(os.path.join(stage, 'build', '*')):
            if os.path.isfile(p):
                os.remove(p)
            elif os.path.basename(p) != 'shader_cache':
                shutil.rmtree(p)
        n = len(glob.glob(os.path.join(stage, 'build', 'shader_cache', '*')))
        print(f'it runs from its own folder; {n} compiled shaders go with it')


def server(stage, args):
    exe = 'server.exe' if os.name == 'nt' else 'server'
    put(stage, exe, os.path.join(ROOT, 'build', exe))
    for n in tracked('game/data', 'game/scripts', 'worldgen/data', 'tools/package/biomes2.service', 'docs/server.md'):
        put(stage, n)
    licences(stage, LICENCES_SERVER)


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument('what', choices=('game', 'server'))
    a.add_argument('--dirty', action='store_true')
    a.add_argument('--cold', action='store_true')
    args = a.parse_args()
    changed = git('status', '--porcelain').strip()
    if changed and not args.dirty:
        sys.exit('this checkout has changes in it, so its other half could not be made: commit them, or say --dirty')
    commit = git('rev-parse', '--short=10', 'HEAD').strip() + ('-changed' if changed else '')
    name = f'biomes2-{commit}-' + ('windows' if args.what == 'game' else 'server')
    stage = os.path.join(OUT, name)
    if os.path.isdir(stage):
        shutil.rmtree(stage)            # this script's own, of the last time
    os.makedirs(stage)
    with open(os.path.join(stage, 'version.txt'), 'w', encoding='utf-8') as f:
        protocol = number('engine/server/messages.h', r'kProtocol = (\d+)')
        generator = number('worldgen/generator_version.h', r'kGeneratorVersion = (\d+)')
        f.write(f'commit {commit}\nprotocol {protocol}\ngenerator {generator}\n'
                f'made {datetime.datetime.now(datetime.timezone.utc):%Y-%m-%d %H:%M} UTC\n')
    (game if args.what == 'game' else server)(stage, args)
    size = 0
    files = []
    for folder, _, fs in os.walk(stage):
        for f in fs:
            p = os.path.join(folder, f)
            files.append(p)
            size += os.path.getsize(p)
    files.sort()
    if args.what == 'game':
        archive = stage + '.zip'
        with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            for p in files:
                z.write(p, os.path.relpath(p, OUT))
    else:
        archive = stage + '.tar.gz'
        with tarfile.open(archive, 'w:gz') as t:
            t.add(stage, name)
    print(f'{archive}: {os.path.getsize(archive) / 1e6:.0f} MB, {len(files)} files, {size / 1e6:.0f} MB unpacked')


if __name__ == '__main__':
    main()
