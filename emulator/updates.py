"""Is there a newer Q2 Emulator? Asks GitHub for the newest release, and compares it with this one.

Only a question: nothing is downloaded or replaced here. The window (emulator_gui.py) offers the download,
and Windows' own browser fetches it."""
import base64
import json
import os
import pathlib
import re
import shutil
import subprocess
import urllib.error
import urllib.request

REPO = 'lampsonlnguyen/q2-emulation'
API = f'https://api.github.com/repos/{REPO}/releases/latest'
DOWNLOADS = f'https://github.com/{REPO}/releases/download/'
PROGRAM = 'Q2Emulator.exe'
HERE = pathlib.Path(__file__).resolve().parent
POWERSHELL = '/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe'


def current():
    """This emulator's version, '1.4.0', or None. The download has it in version.txt (packaging writes it);
    a checkout has it in packaging/desktop-release.json, where a release is given its number."""
    try:
        return (HERE / 'version.txt').read_text(encoding='ascii').strip() or None
    except (OSError, ValueError):
        pass
    try:
        return json.loads((HERE.parent / 'packaging/desktop-release.json').read_text(encoding='utf-8'))['version']
    except (OSError, ValueError, KeyError):
        return None


def parts(version):
    """'1.10.2' or 'v1.10.2' as (1, 10, 2), to compare; None for anything else."""
    found = re.fullmatch(r'v?(\d+)\.(\d+)(?:\.(\d+))?', version or '', re.ASCII)
    return tuple(int(n or 0) for n in found.groups()) if found else None


def newer(release, have):
    """What to offer from GitHub's answer: {'version', 'url'}, or None when it is not newer than have or
    has no Windows program. The link is taken only if it is one of this project's own release files."""
    tag = release.get('tag_name')
    if not isinstance(tag, str) or release.get('draft') or release.get('prerelease'): return None
    new, old = parts(tag), parts(have)
    if not new or not old or new <= old: return None
    for asset in release.get('assets') or ():
        url = asset.get('browser_download_url')
        if asset.get('name') == PROGRAM and url == f'{DOWNLOADS}{tag}/{PROGRAM}':
            return {'version': tag.lstrip('v'), 'url': url}
    return None


def check(have=None):
    """The newer release (see newer), or None. Raises OSError or ValueError when GitHub cannot be asked."""
    request = urllib.request.Request(API, headers={'Accept': 'application/vnd.github+json', 'User-Agent': 'Q2Emulator'})
    with urllib.request.urlopen(request, timeout=10) as answer:
        release = json.loads(answer.read(4 << 20))
    if not isinstance(release, dict): raise ValueError('not a release')
    return newer(release, have or current())


def open_link(url):
    """Open a release file's link in the PC's own browser; True if it was asked to. On Windows through
    PowerShell, as the file dialogs are."""
    if not re.fullmatch(re.escape(DOWNLOADS) + r'[\w./-]+', url, re.ASCII): return False
    if os.path.exists(POWERSHELL):
        script = base64.b64encode(f"$ErrorActionPreference='Stop'; Start-Process '{url}'".encode('utf-16-le')).decode()
        command, folder = [POWERSHELL, '-NoProfile', '-EncodedCommand', script], '/mnt/c'
    elif shutil.which('xdg-open'):
        command, folder = ['xdg-open', url], '/'
    else:
        return False
    try:
        return subprocess.run(command, capture_output=True, cwd=folder, timeout=30).returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False
