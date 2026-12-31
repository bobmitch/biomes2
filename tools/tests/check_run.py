"""run.py held against tests that go wrong in every way there is, a program of its own standing in for the
game: python tools/tests/check_run.py. A minute at most; the exit code is what it got wrong."""
import csv, json, os, pathlib, subprocess, sys, tempfile, time

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]

FAKE = r'''
import json, os, pathlib, subprocess, sys, time
def t(name, kind="check", said="", after="", report=None):
    print(json.dumps(dict(name=name, args="--" + name, report=name + ".txt" if report is None else report, said=said, after=after,
                          kind=kind, sections="", needs="nothing", clock="wall")))
if "--list-tests" in sys.argv:
    for n in "good fails crashes hangs silent flaky orphan same-a same-b".split(): t(n)
    t("says", said="FAIL|LEAKS")
    t("first", kind="report"); t("second", after="first")
    t("leaves", kind="report"); t("stale", after="leaves")
    t("alone-a", kind="alone"); t("alone-b", kind="alone")
    t("only-named", kind="report"); t("counts", report=""); t("cut-short", report="")
    sys.exit(0)
me = sys.argv[1][2:]
marks = pathlib.Path(__file__).parent / "marks"
def write(text, name=me): open("build/" + name + ".txt", "w").write(text)
def busy():      # who runs beside whom
    a = time.time(); time.sleep(0.5); open(marks / (me + ".span"), "a").write("%f %f\n" % (a, time.time()))
assert os.path.isfile("game/data/items.json") and not os.path.exists("build/engine.exe")
if me == "fails": write("ok  one\nFAIL  two\n"); sys.exit(1)
if me == "crashes":
    import ctypes; write("ok  one\n"); ctypes.windll.kernel32.RaiseFailFastException(None, None, 0) if os.name == "nt" else os.abort()
if me == "hangs": write("ok  one\n"); time.sleep(600)
if me == "silent": sys.exit(0)
if me == "flaky":
    again = (marks / "flaky").exists(); (marks / "flaky").touch(); write("ok\n" if again else "FAIL  the first time\n"); sys.exit(0 if again else 1)
if me == "orphan":
    p = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(600)"]); (marks / "orphan").write_text(str(p.pid)); write("ok\n"); sys.exit(0)
if me == "says": write("the room LEAKS\n"); sys.exit(0)
if me == "second": sys.exit(0 if (write("ok\n") or open("build/first.txt").read() == "ok\n") else 1)
if me.startswith("same-"):
    both = ["build/shared.txt", "game/data/items.json"]
    for b in both: open(b, "w").write(me)
    time.sleep(0.6); ok = all(open(b).read() == me for b in both); write("ok\n" if ok else "FAIL\n"); busy(); sys.exit(0 if ok else 1)
if me.startswith("alone-") or me == "good": busy()
if me == "leaves": write("ok\n", "stale")
if me == "stale": sys.exit(0)      # what a test before it left is not its report
if me == "counts": print("  ok  one\n0 failures"); sys.exit(0)
if me == "cut-short": print("  ok  one"); sys.exit(0)
write("ok\n")
'''

WANT = {'good': 'pass', 'fails': 'FAIL', 'crashes': 'CRASHED', 'hangs': 'HUNG', 'silent': 'NO REPORT', 'stale': 'NO REPORT', 'flaky': 'FLAKY',
        'orphan': 'pass', 'same-a': 'pass', 'same-b': 'pass', 'says': 'FAIL', 'first': 'pass', 'leaves': 'pass', 'second': 'pass', 'alone-a': 'pass',
        'alone-b': 'pass', 'counts': 'pass', 'cut-short': 'NO REPORT'}

wrong = 0


def check(ok, what):
    global wrong
    print(f'{"ok  " if ok else "FAIL"}  {what}')
    wrong += not ok


def alive(pid):
    if os.name == 'nt':
        return str(pid) in subprocess.run(['tasklist', '/FI', f'PID eq {pid}', '/NH'], stdout=subprocess.PIPE).stdout.decode(errors='replace')
    try:
        os.kill(pid, 0)
        return True
    except OSError:
        return False


with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)
    (tmp / 'marks').mkdir()
    (tmp / 'fake.py').write_text(FAKE)
    ours = lambda: sorted(p.name for p in ROOT.iterdir()) + [(str(p), p.stat().st_mtime_ns, p.stat().st_size) for p in sorted((ROOT / 'game').rglob('*'))]
    before = ours()
    run = lambda *a: subprocess.run([sys.executable, str(HERE / 'run.py'), '--engine', str(tmp / 'fake.py'), '--server', '', '--out', str(tmp / 'out'), *a],
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    r = run('--timeout', '6')
    said = r.stdout.decode()
    got = {h['name']: h['verdict'] for h in csv.DictReader(open(tmp / 'out' / 'history.csv', newline=''))}
    for name, verdict in WANT.items():
        check(got.get(name) == verdict, f'{name}: {got.get(name)}, wanted {verdict}')
    check('only-named' not in got, 'a report is not run unless named')
    check(r.returncode == sum(v != 'pass' for v in WANT.values()), f'the exit code counts what did not pass, flaky or not ({r.returncode})')
    check(not alive(int((tmp / 'marks' / 'orphan').read_text())), 'what a test started and left behind is ended with it')
    spans = {p.stem: [tuple(map(float, l.split())) for l in p.read_text().splitlines()] for p in (tmp / 'marks').glob('*.span')}
    beside = lambda x, y: any(a < d and c < b for a, b in spans[x] for c, d in spans[y])
    check(beside('same-a', 'same-b'), 'two that write one file, and edit one of the game\'s, ran at once, and neither saw the other')
    check(not any(beside(x, y) for x in ('alone-a', 'alone-b') for y in spans if x != y), 'those to be run alone were')
    links = [p for d in (tmp / 'out').glob('2*/*') for p in d.iterdir() if p.name in ('engine', 'game', 'worldgen', 'assets')]
    check(not links, 'no link to the sources is left, nor copy')
    (tmp / 'marks' / 'flaky').unlink()
    r = run('flaky')
    check(r.returncode == 1 and 'flaky 2 times' in r.stdout.decode(), 'flaky again: it says how often so far')
    check(run('no-such-test').returncode != 0, 'a test there is not is a failure')
    check(run('only-named').returncode == 0, 'a report named is run')
    check(before == ours(), 'the sources are as they were')
    if wrong:
        print('\n' + said)
print(f'{wrong} failures')
sys.exit(wrong)
