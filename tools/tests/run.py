"""Run the tests: each in a folder of its own, several at once, every one's time kept.

  python tools/tests/run.py                       every check: the server's parts, then the engine's, then those run alone
  python tools/tests/run.py server/*              the server's self-test
  python tools/tests/run.py fell build-test       these (reports too, if named: walk, flight, shot)
  python tools/tests/run.py join-test-0 -- --only plays     one, with more on its command line
  python tools/tests/run.py --list

The programs say what there is (--list-tests: engine/test_list.h, tools/server/server.cpp); nothing here
knows a test by name. The exit code is the number that did not pass, the flaky ones among them.

A PROGRAM'S OUTPUT GOES UNDER build/ OF THE FOLDER IT RUNS IN, so a test is run in a folder that has
links to the game's own (engine, worldgen, assets), a copy of game/, which one test edits, and a build/ of its
own, with a link to the one shader cache. What it starts runs there too. It has none of the player's settings and saves. The links
and the copy go when it ends; what it wrote stays in build/tests/<when>/<name>/build.

A run has passed if the program ended by itself with 0, wrote the report the list names during this run,
and has no word there that the list calls a failure. One that has not is tried once more with nothing else
running: if it passes then it is FLAKY, which is not a pass, and build/tests/history.csv counts how often.
"""
import argparse, collections, csv, ctypes, datetime, fnmatch, json, os, pathlib, re, shutil, signal, subprocess, sys, threading, time

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / 'build' / 'tests'
LINKS = ['engine', 'worldgen', 'assets', 'build/shader_cache']
COPIES = ['game']           # --reload-test edits its tables, and puts them back: under whoever else reads them
KEEP = 5                    # runs of this script whose folders are kept
WINDOWS = os.name == 'nt'
EXE = '.exe' if WINDOWS else ''

Result = collections.namedtuple('Result', 'verdict why seconds')


# --- a program and all it starts ----------------------------------------------------------------

if WINDOWS:
    import _winapi, msvcrt
    K = ctypes.WinDLL('kernel32', use_last_error=True)
    K.CreateJobObjectW.restype = ctypes.c_void_p
    K.SetErrorMode(0x8003)            # a crash ends the program: no box waiting to be clicked


class Tree:
    """A program and whatever it starts, ended together: when it is over, too late, or this script dies."""

    def __init__(self, args, **kw):
        self.job = None
        if not WINDOWS:
            self.p = subprocess.Popen(args, start_new_session=True, **kw)
            return
        self.job = ctypes.c_void_p(K.CreateJobObjectW(None, None))
        limits = (ctypes.c_byte * 144)()                        # JOBOBJECT_EXTENDED_LIMIT_INFORMATION
        ctypes.c_uint32.from_buffer(limits, 16).value = 0x2000  # KILL_ON_JOB_CLOSE
        if not K.SetInformationJobObject(self.job, 9, limits, 144):
            raise ctypes.WinError(ctypes.get_last_error())
        self.p = subprocess.Popen(args, **kw)
        if not K.AssignProcessToJobObject(self.job, ctypes.c_void_p(int(self.p._handle))) and self.p.poll() is None:
            self.p.kill()
            raise ctypes.WinError(ctypes.get_last_error())

    def end(self):
        if WINDOWS:
            K.TerminateJobObject(self.job, 77)
            K.CloseHandle(self.job)
        else:
            try:
                os.killpg(self.p.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        self.p.wait()


# --- the folder a run has to itself -------------------------------------------------------------

def link(at, to):
    if WINDOWS:
        _winapi.CreateJunction(str(to), str(at))
    else:
        os.symlink(to, at)


def clear(folder):
    """The links themselves, never what they lead to, and the copies. Done before anything here deletes a folder."""
    for l in LINKS:
        at = folder / l
        if os.path.lexists(at):
            (os.rmdir if WINDOWS else os.unlink)(at)      # rmdir on a junction takes the junction
    for c in COPIES:
        if (folder / c).is_dir():
            try:
                os.rmdir(folder / c)          # were it a link, that is all there is to take
            except OSError:
                shutil.rmtree(folder / c, ignore_errors=True)


def folder_for(folder):
    (folder / 'build').mkdir(parents=True, exist_ok=True)
    for l in LINKS:
        if (ROOT / l).is_dir() and not os.path.lexists(folder / l):
            link(folder / l, ROOT / l)
    for c in COPIES:
        if not (folder / c).is_dir():
            shutil.copytree(ROOT / c, folder / c)


def tidy():
    """What earlier runs of this left: links a killed one had no time to take away, and old folders."""
    whens = sorted(d for d in OUT.glob('2*-*') if d.is_dir())
    for w in whens:
        for d in w.iterdir():
            if d.is_dir():
                clear(d)
    for w in whens[:-KEEP]:
        shutil.rmtree(w, ignore_errors=True)


# --- one test -----------------------------------------------------------------------------------

def stamp(path):
    try:
        s = path.stat()
        return s.st_mtime_ns, s.st_size
    except OSError:
        return None


def judge(t, code, log, report, before):
    if t['report']:
        if not report.is_file() or stamp(report) == before or not report.stat().st_size:
            err = report.parent / 'engine_error.txt'
            why = err.read_text(errors='replace').strip().splitlines()[-1:] if err.is_file() else []
            return 'NO REPORT', ' '.join([f'exit {code}, build/{t["report"]} not written'] + why)
        text = report.read_text(errors='replace')
    else:
        # The server's parts say it on the way, and how many failed at the very end.
        text = log.read_text(errors='replace')
        if not re.search(r'^\d+ failures\s*\Z', text, re.M):
            return ('CRASHED' if code else 'NO REPORT'), f'exit {code}, and it never said how many failed'
    bad = [l.strip() for l in text.splitlines() if re.search(r'\bFAIL', l)]
    if code:
        # A test's exit code is its failures; an exception's is nothing like a count.
        crashed = code < 0 or code > 9999
        return ('CRASHED' if crashed else 'FAIL'), (f'exit 0x{code & 0xffffffff:08x}' if crashed else f'exit {code}') + (': ' + bad[0] if bad else '')
    if t['said']:
        said = [l.strip() for l in text.splitlines() if any(w in l for w in t['said'].split('|'))]
        if said:
            return 'FAIL', 'exit 0, but it says: ' + said[0]
    return 'pass', ''


def run_one(t, folder, extra, limit):
    folder_for(folder)
    log, report = folder / 'output.txt', folder / 'build' / t['report']
    before = stamp(report) if t['report'] else None
    t0 = time.time()
    with open(log, 'wb') as f:
        tree = Tree(t['program'] + t['args'].split() + extra, cwd=folder, stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT)
        try:
            code = tree.p.wait(limit)
        except subprocess.TimeoutExpired:
            code = None
        finally:
            tree.end()
    took = time.time() - t0
    if code is None:
        return Result('HUNG', f'stopped after {limit:.0f} s', took)
    return Result(*judge(t, code, log, report, before), took)


# --- all of them --------------------------------------------------------------------------------

def listed(program, prefix):
    if not os.path.exists(program[-1]):
        sys.exit(f'{program[-1]} is not built')
    r = subprocess.run(program + ['--list-tests'], cwd=ROOT, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, timeout=60)
    tests = [json.loads(l) for l in r.stdout.decode().splitlines()]
    if r.returncode or not tests:
        sys.exit(f'{program[-1]} --list-tests: exit {r.returncode}, {len(tests)} tests')
    for t in tests:
        t['name'], t['program'] = prefix + t['name'], program
        t['after'] = prefix + t['after'] if t['after'] else ''
    return tests


def history():
    if not (OUT / 'history.csv').is_file():
        return []
    with open(OUT / 'history.csv', newline='') as f:
        return list(csv.DictReader(f))


class Run:
    def __init__(self, a, tests, extra):
        self.a, self.extra = a, extra
        self.when = datetime.datetime.now().strftime('%Y%m%d-%H%M%S')
        self.dir = OUT / self.when
        self.lock = threading.Lock()
        self.results = {}                     # name: Result
        past = history()
        self.took = {h['name']: float(h['seconds']) for h in past if h['verdict'] == 'pass'}
        self.flaky = collections.Counter(h['name'] for h in past if h['verdict'] == 'FLAKY')
        # A run that reads what another left goes after it, in its folder: a chain is run as one.
        by = {t['name']: t for t in tests}
        self.chains = []
        for t in tests:
            if not any(o['after'] == t['name'] for o in tests):
                chain = [t]
                while chain[0]['after']:
                    chain.insert(0, by[chain[0]['after']])
                self.chains.append(chain)
        self.chains.sort(key=lambda c: -sum(self.took.get(t['name'], 60) for t in c))    # the longest first

    def note(self, t, r):
        if r.verdict == 'FLAKY':
            self.flaky[t['name']] += 1
        with self.lock:
            self.results[t['name']] = r
            times = f'  (flaky {self.flaky[t["name"]]} times so far)' if self.flaky[t['name']] else ''
            print(f'{r.verdict:<10}{r.seconds:7.1f} s  {t["name"]:<24}{r.why[:180]}{times}', flush=True)
            new = not (OUT / 'history.csv').is_file()
            with open(OUT / 'history.csv', 'a', newline='') as f:
                w = csv.writer(f)
                if new:
                    w.writerow(['when', 'name', 'verdict', 'seconds', 'why'])
                w.writerow([self.when, t['name'] + ''.join(' ' + e for e in self.extra), r.verdict, f'{r.seconds:.1f}', r.why])

    def chain(self, c, suffix=''):
        folder = self.dir / (c[-1]['name'].replace('/', '-') + suffix)
        got = []
        try:
            for t in c:
                got.append(run_one(t, folder, self.extra, self.a.timeout or (2400 if t['kind'] == 'alone' else 600)))
        finally:
            clear(folder)
        return got

    def group(self, chains, at_once):
        """`at_once` of them at a time, then whatever did not pass again, one by one."""
        todo, again = list(chains), []

        def worker():
            while True:
                with self.lock:
                    if not todo:
                        return
                    c = todo.pop(0)
                got = self.chain(c)
                if all(r.verdict == 'pass' for r in got):
                    for t, r in zip(c, got):
                        self.note(t, r)
                else:
                    with self.lock:
                        again.append((c, got))
                        for t, r in zip(c, got):
                            if r.verdict != 'pass':
                                print(f'{r.verdict:<10}{r.seconds:7.1f} s  {t["name"]:<24}{r.why[:180]}  -- once more, alone, at the end', flush=True)

        workers = [threading.Thread(target=worker, daemon=True) for _ in range(min(at_once, len(todo)))]
        for w in workers:
            w.start()
        for w in workers:
            while w.is_alive():       # in pieces, so that Ctrl+C is heard; what is running ends with this script
                w.join(0.5)
        for c, first in again:
            second = self.chain(c, '-again')
            for t, a, b in zip(c, first, second):
                if a.verdict == 'pass' and b.verdict == 'pass':
                    self.note(t, a)
                elif b.verdict == 'pass':
                    self.note(t, Result('FLAKY', f'first {a.verdict}: {a.why}', b.seconds))
                elif a.verdict == 'pass':
                    self.note(t, Result('FLAKY', f'then {b.verdict}: {b.why}', b.seconds))
                else:
                    self.note(t, Result(b.verdict, b.why + ('' if a.verdict == b.verdict else f' (first {a.verdict})'), b.seconds))


def main():
    global OUT
    argv = sys.argv[1:]
    cut = argv.index('--') if '--' in argv else len(argv)
    extra = argv[cut + 1:]
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('names', nargs='*', help='tests, * and ? allowed; none is every check')
    ap.add_argument('--list', action='store_true', help='say what there is')
    ap.add_argument('--gpu', type=int, default=3, help="the engine's tests at a time (3)")
    ap.add_argument('--cpu', type=int, default=4, help="the server's parts at a time (4)")
    ap.add_argument('--timeout', type=float, help='seconds before a run is stopped as hung (600; 2400 for one run alone)')
    ap.add_argument('--engine', default=str(ROOT / 'build' / 'engine.exe') if WINDOWS else '', help='the program to test, or a .py that stands in for it')
    ap.add_argument('--server', default=str(ROOT / 'build' / ('server' + EXE)))
    ap.add_argument('--out', default=str(OUT), help='where the folders and the history go (build/tests)')
    a = ap.parse_args(argv[:cut])
    OUT = pathlib.Path(a.out).resolve()

    def program(p):
        p = os.path.abspath(p)
        return [sys.executable, p] if p.endswith('.py') else [p]
    tests = (listed(program(a.server), 'server/') if a.server else []) + (listed(program(a.engine), '') if a.engine else [])
    if a.list:
        for t in tests:
            print(f'{t["name"]:<26}{t["kind"]:<8}{t["needs"]:<9}{t["clock"]:<7}{t["sections"]}')
        return 0
    if a.names:
        for n in a.names:
            if not any(fnmatch.fnmatchcase(t['name'], n) for t in tests):
                sys.exit(f'no test called {n} (--list)')
        picked = [t for t in tests if t['kind'] != 'child' and any(fnmatch.fnmatchcase(t['name'], n) for n in a.names)]
        # What one of them reads must be written first.
        need = {t['after'] for t in picked}
        picked += [t for t in tests if t['name'] in need and t not in picked]
    else:
        picked = [t for t in tests if t['kind'] in ('check', 'alone')]
        need = {t['after'] for t in picked}
        picked += [t for t in tests if t['name'] in need and t not in picked]

    OUT.mkdir(parents=True, exist_ok=True)
    # One of these at a time on a machine: what goes by the clock is not to be run beside another's.
    lock = open(OUT / 'lock', 'a+')
    said = False
    while True:
        try:
            if WINDOWS:
                lock.seek(0)
                msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            break
        except OSError:
            if not said:
                print('another run of the tests is going: waiting for it', flush=True)
            said = True
            time.sleep(1)
    tidy()
    (ROOT / 'build' / 'shader_cache').mkdir(exist_ok=True)

    run = Run(a, picked, extra)
    t0 = time.time()
    # What has been written where it should not: a program that has found its way out of its folder.
    tops = lambda: {p: stamp(p) for p in (ROOT / 'build').iterdir() if p.name not in ('tests', 'shader_cache')}
    was = tops()
    alone = [c for c in run.chains if any(t['kind'] == 'alone' for t in c)]
    rest = [c for c in run.chains if c not in alone]
    run.group([c for c in rest if c[0]['name'].startswith('server/')], a.cpu)
    run.group([c for c in rest if not c[0]['name'].startswith('server/')], a.gpu)
    run.group(alone, 1)
    now = tops()
    strayed = sorted(p.name for p in now if now[p] != was.get(p))

    count = collections.Counter(r.verdict for r in run.results.values())
    print(f'\n{len(run.results)} run in {time.time() - t0:.0f} s: ' + ', '.join(f'{n} {v}' for v, n in count.most_common()) + f'.  {run.dir}')
    for name, r in sorted(run.results.items()):
        if r.verdict != 'pass':
            print(f'  {r.verdict:<10}{name:<24}{r.why[:300]}')
    if strayed:
        print('  written in build/ itself while they ran, by them or by somebody else: ' + ', '.join(strayed[:12]))
    return min(255, sum(n for v, n in count.items() if v != 'pass'))


if __name__ == '__main__':
    sys.exit(main())
