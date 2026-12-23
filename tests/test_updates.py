"""The update check: which release is offered, that only this project's own file is ever opened, and what the
window does with it. --no-window: without the window's part (no display, or Windows)."""
import json, pathlib, sys, tempfile, time
ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'emulator'))
import updates as u
failed = []
def ok(c, what):
    print(('PASS ' if c else 'FAIL ') + what)
    if not c: failed.append(what)

def release(tag, name=u.PROGRAM, url=None, **more):
    return {'tag_name': tag, 'assets': [{'name': 'SHA256SUMS.txt', 'browser_download_url': 'x'},
                                        {'name': name, 'browser_download_url': url or f'{u.DOWNLOADS}{tag}/{u.PROGRAM}'}], **more}
want = lambda v, tag=None: {'version': v, 'url': f'{u.DOWNLOADS}{tag or v}/{u.PROGRAM}'}
ok(u.current() == json.loads((ROOT / 'packaging/desktop-release.json').read_text(encoding='utf-8'))['version'], 'a checkout knows its version')
ok(u.newer(release('1.4.0'), '1.3.0') == want('1.4.0') and u.newer(release('v1.4.0'), '1.3.0') == want('1.4.0', 'v1.4.0'), 'a newer release is offered')
ok(u.newer(release('1.10.0'), '1.9.0') == want('1.10.0'), '1.10 is newer than 1.9')
ok(not any(u.newer(release(t), '1.3.0') for t in ('1.3.0', '1.2.9', '1.3', 'nightly', '', '1.4.0-beta')), 'the same, an older or an odd version is not')
ok(not u.newer(release('1.4.0', prerelease=True), '1.3.0') and not u.newer(release('1.4.0', draft=True), '1.3.0'), 'nor a pre-release or a draft')
ok(not u.newer(release('1.4.0', name='other.exe'), '1.3.0') and not u.newer({'tag_name': '1.4.0'}, '1.3.0'), 'nor a release without the program')
ok(not u.newer(release('1.4.0', url='https://example.com/Q2Emulator.exe'), '1.3.0'), "nor a link that is not this project's")
ran, real = [], u.subprocess.run
class Done: returncode = 0
u.subprocess.run = lambda command, **k: (ran.append(command), Done)[1]
bad = ["https://example.com/a.exe", u.DOWNLOADS + "1/x.exe'; calc; '", 'file:///c:/x.exe', u.DOWNLOADS + '1/a b']
ok(not any(u.open_link(b) for b in bad) and not ran, 'no other link is ever opened')
u.subprocess.run = real
if '--no-window' not in sys.argv:
    import emulator_gui as g
    from PIL import ImageGrab
    def window(answer):
        u.check = lambda have=None: answer() if callable(answer) else answer
        gui = g.EmulatorGUI(work=work); return gui
    def spin(gui, seconds=1.0):
        end = time.time() + seconds
        while time.time() < end: gui.window.update(); time.sleep(.01)
    def texts(gui):
        found = []
        def walk(w):
            try: found.append(str(w.cget('text')))
            except Exception: pass
            for c in w.winfo_children(): walk(c)
        if gui.overlay.frame: walk(gui.overlay.frame)
        return ' '.join(found)
    def end(gui): gui.runner.close(); gui.window.after_cancel(gui._after); gui.window.destroy()
    def shot(gui, name):
        if len(sys.argv) > 1: ImageGrab.grab(xdisplay='').save(f'{sys.argv[1]}/{name}.png')
    press = lambda gui, i: gui.overlay._keep[-1][i]  # the buttons, from right to left
    opened = []; u.open_link = lambda url: (opened.append(url), True)[1]
    work = pathlib.Path(tempfile.mkdtemp()); new = want('9.0.0')
    gui = window(new); spin(gui); t = texts(gui); shot(gui, 'offer')
    ok('Update Available' in t and '9.0.0' in t and u.current() in t, 'the window offers a newer version at its start')
    press(gui, 0).command(); spin(gui, .6)
    ok(opened == [new['url']] and 'downloading' in gui.status.cget('text'), 'Download opens its link'); end(gui)
    gui = window(new); spin(gui); ok(gui.overlay.kind == 'ask', 'not yet installed: offered again next time')
    press(gui, 1).command(); spin(gui, .3); ok(len(opened) == 1 and not gui.overlay.is_open, 'No opens nothing'); end(gui)
    gui = window(new); spin(gui); ok(not gui.overlay.is_open, 'a version declined is not offered at each start')
    gui._check_updates(); spin(gui); ok(gui.overlay.kind == 'ask', '...but Check for Updates offers it')
    gui.overlay.close(); u.check = lambda have=None: None; gui._check_updates(); spin(gui, .6)
    ok('newest version' in gui.status.cget('text'), 'nothing newer: it says so')
    def fail(have=None): raise OSError('no network')
    u.check = fail; gui._check_updates(); spin(gui, .6); ok("Couldn't check" in gui.status.cget('text'), 'no connection: it says so')
    gui._more_popup(); spin(gui, .6); shot(gui, 'menu')
    f = gui.overlay.frame; ok(f.winfo_y() >= 0, f'the menu fits the window ({f.winfo_height()} high)')
    for name in list(g.SHELL_FINISHES)[-3:]:
        gui.overlay.close(); gui._pick_shell(name); spin(gui, .4); shot(gui, name.replace(' ', ''))
    gui.window.geometry('340x470'); spin(gui, .6); gui._more_popup(); spin(gui, .5); shot(gui, 'small'); end(gui)
    gui = window(lambda: fail()); spin(gui); ok(not gui.overlay.is_open and "Couldn't" not in gui.status.cget('text'), 'at the start, no connection is not mentioned'); end(gui)
sys.exit(1 if failed else 0)
