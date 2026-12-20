"""Download AMD's FSR SDK runtime (the FFX API loader and upscaler DLLs) and its headers.

    python -I tools/fsr/fetch_fsr.py            # fetch what is missing or does not match
    python -I tools/fsr/fetch_fsr.py --check    # verify what is there, download nothing

Run from the repository root. Standard library only.

Everything lands in third_party/ffx/ (never committed: .gitignore), laid out as

    third_party/ffx/api/include/ffx_api.h, ffx_api_types.h, ffx_api_loader.h
    third_party/ffx/api/include/dx12/ffx_api_dx12.h
    third_party/ffx/upscalers/include/ffx_upscale.h

-- the SDK's own layout below Kits/FidelityFX, because ffx_upscale.h includes
"../../api/include/ffx_api.h".
    third_party/ffx/bin/amd_fidelityfx_loader_dx12.dll, .lib, amd_fidelityfx_upscaler_dx12.dll
    third_party/ffx/license.md

The build copies the two DLLs next to engine.exe. Without them the engine runs with its own TAA.

Every file is pinned to the GIT BLOB HASH it has at the SDK's tag (sha1 of "blob <size>\\0" +
bytes), which is what GitHub's tree for that tag records -- so a file is checked against the
release itself, not against a hash someone typed. A file that does not match is refused and
deleted. The DLLs are also Authenticode-signed by AMD; --check reports that on Windows.

Licence: AMD's (docs/license.md in the SDK, copied beside the binaries): redistribution in
binary form, no reverse engineering, and the notice must ship with the game.
"""
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import urllib.request

TAG = 'v2.4.0'
REPO = 'GPUOpen-LibrariesAndSDKs/FidelityFX-SDK'
ROOT = os.getcwd()
OUT = os.path.join(ROOT, 'third_party', 'ffx')

# (path in the SDK at TAG, where it goes under third_party/ffx, git blob sha1, size)
FILES = [
    ('Kits/FidelityFX/api/include/ffx_api.h', 'api/include/ffx_api.h',
     'd351c168edad86d0f7851bfd8ff5eb77be3667f0', 10848),
    ('Kits/FidelityFX/api/include/ffx_api_types.h', 'api/include/ffx_api_types.h',
     '380c4c0a1bcc7eb9bb4097f1046de886f9f4c587', 13637),
    ('Kits/FidelityFX/api/include/ffx_api_loader.h', 'api/include/ffx_api_loader.h',
     'ac05ec4bbd5d338643825d81c0ffccd5fbbd1c3e', 2977),
    ('Kits/FidelityFX/api/include/dx12/ffx_api_dx12.h', 'api/include/dx12/ffx_api_dx12.h',
     '1b711807c597630f4a8d2dfa2572a845c069829a', 11323),
    ('Kits/FidelityFX/upscalers/include/ffx_upscale.h', 'upscalers/include/ffx_upscale.h',
     '9d4a3e5f6c60cf601c42bfb9953c6e1a1a481891', 19576),
    ('Kits/FidelityFX/signedbin/amd_fidelityfx_loader_dx12.dll', 'bin/amd_fidelityfx_loader_dx12.dll',
     'f1afee09dd3bcded005c722b1e94befb3ee3f9e6', 39184),
    ('Kits/FidelityFX/signedbin/amd_fidelityfx_loader_dx12.lib', 'bin/amd_fidelityfx_loader_dx12.lib',
     '560578d2bcad46bd8070e47482b2513093952cbd', 2880),
    ('Kits/FidelityFX/signedbin/amd_fidelityfx_upscaler_dx12.dll', 'bin/amd_fidelityfx_upscaler_dx12.dll',
     '6d01d9f52c412fc336350f04e948eb1bee196a38', 57664272),
    ('docs/license.md', 'license.md',
     'abfeaf46c5aaea767cef4379d2890735dcc66207', 65681),
]


def git_blob_sha1(data):
    h = hashlib.sha1()
    h.update(b'blob %d\0' % len(data))
    h.update(data)
    return h.hexdigest()


def matches(path, sha, size):
    if not os.path.isfile(path) or os.path.getsize(path) != size:
        return False
    with open(path, 'rb') as f:
        return git_blob_sha1(f.read()) == sha


def signature(path):
    """AMD's Authenticode signature on a DLL, as PowerShell reports it (Windows only)."""
    if os.name != 'nt':
        return 'not checked (not Windows)'
    # The path goes in through the environment, never into the command text.
    cmd = ['powershell', '-NoProfile', '-Command',
           "$s = Get-AuthenticodeSignature -LiteralPath $env:FFX_SIG_PATH; "
           "$s.Status.ToString() + ' ' + $s.SignerCertificate.Subject"]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=60,
                           env=dict(os.environ, FFX_SIG_PATH=path))
        return r.stdout.strip() or r.stderr.strip()
    except Exception as e:  # noqa: BLE001 -- a report, never a failure
        return 'not checked (%s)' % e


def main():
    check_only = '--check' in sys.argv
    bad = 0
    # Downloads go to a fresh staging folder of their own and are only moved into place once
    # their hash matches; nothing in that folder is ever run.
    stage = tempfile.mkdtemp(prefix='ffx_fetch_')
    try:
        for src, dst, sha, size in FILES:
            out = os.path.join(OUT, dst.replace('/', os.sep))
            if matches(out, sha, size):
                print('ok        %s' % dst)
                continue
            if check_only:
                print('MISSING   %s' % dst)
                bad += 1
                continue
            url = 'https://raw.githubusercontent.com/%s/%s/%s' % (REPO, TAG, src)
            print('fetch     %s (%.1f MB)' % (dst, size / 1048576.0))
            tmp = os.path.join(stage, os.path.basename(dst))
            with urllib.request.urlopen(url, timeout=120) as r, open(tmp, 'wb') as f:
                shutil.copyfileobj(r, f)
            if not matches(tmp, sha, size):
                print('REFUSED   %s: does not match %s at %s' % (dst, src, TAG))
                os.remove(tmp)
                bad += 1
                continue
            os.makedirs(os.path.dirname(out), exist_ok=True)
            shutil.move(tmp, out)
    finally:
        shutil.rmtree(stage, ignore_errors=True)
    for _, dst, _, _ in FILES:
        if dst.endswith('.dll'):
            p = os.path.join(OUT, dst.replace('/', os.sep))
            if os.path.isfile(p):
                print('signature %s: %s' % (os.path.basename(p), signature(p)))
    print('%s -- %d file(s) %s' % ('FAILED' if bad else 'done', bad,
                                   'missing or refused' if bad else 'wrong'))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
