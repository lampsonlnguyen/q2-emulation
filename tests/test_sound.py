"""The player's sound (sound.py): what is written to the pipe is heard, at the speed of sound, and nothing
that happens to the speakers ever holds up the program that plays."""
import io, os, pathlib, struct, sys, tempfile, time
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'emulator'))
import sound
def ok(good, text): print('PASS' if good else 'FAIL', text)
t = pathlib.Path(tempfile.mkdtemp())
TONE = b''.join(struct.pack('<hh', (i % 100) * 100 + 1, -(i % 100) * 100 - 1) for i in range(sound.RATE))  # a second
heard = []

class Good:
    def __init__(s): s.got = bytearray(); s.closed = False; heard.append(s)
    def write(s, d): s.got += d; time.sleep(len(d) / sound.BYTES_S)
    def close(s): s.closed = True
class Absent:
    def __init__(s): raise OSError('no PulseAudio')
class Hung(Good):
    def write(s, d): time.sleep(1000)
class Breaks(Good):
    def write(s, d):
        if len(s.got) > 20000: raise OSError('gone')
        Good.write(s, d)

def play(speaker, data):
    """As the ALSA file plugin does: open, blocking writes, close. How long it took."""
    start = time.time()
    with open(t/'audio.fifo', 'wb', buffering=0) as f:
        while data: data = data[f.write(data[:8192]):]
    return time.time() - start
def settle(speaker):
    time.sleep(0.3)  # a short sound is in the pipe before the speaker has seen it
    for _ in range(100):
        if not speaker.playing: return
        time.sleep(0.05)

log = io.StringIO()
s = sound.Speaker(t/'audio.fifo', log=log, make=Good)
took = play(s, TONE); settle(s); time.sleep(0.1)
ok(bytes(heard[0].got) == TONE and heard[0].closed, 'every sample arrives, in order, and the stream is closed after')
ok(0.8 < took < 1.3, f'a second of sound takes a second to play: {took:.2f}')
ok('sound started' in log.getvalue() and 'sound ended: 1.0 s, peak 30%' in log.getvalue(), f'the log says so: {log.getvalue().split(chr(10))}')
play(s, TONE[:4003]); settle(s)
play(s, TONE[:8000]); settle(s); time.sleep(0.1)
ok(bytes(heard[2].got) == TONE[:8000], 'half a frame left by a killed program does not shift the next sound')
s.muted = True
took = play(s, TONE); settle(s); time.sleep(0.1)
ok(not any(heard[3].got) and len(heard[3].got) == len(TONE) and took > 0.8, f'muted: silence, at the same speed ({took:.2f} s)')
s.stop()
for make, most in (Absent, 1.3), (Hung, 2.5), (Breaks, 1.4):
    s = sound.Speaker(t/'audio.fifo', make=make)
    took = play(s, TONE)
    ok(0.8 < took < most and s.error, f'{make.__name__.lower()} speakers do not hold the player up: {took:.2f} s, {s.error}')
    start = time.time(); s.stop()
    ok(time.time() - start < 2, 'and it stops')
s = sound.Speaker(t/'audio.fifo', make=Good); s.stop()
ok(not s._thread.is_alive(), 'a player that never played anything stops too')

# The devices go in alsa.conf itself: libasound's scan of alsa.conf.d fails on ext4, where the player lives.
import q2emu
root = t/'rootfs'; conf = root/'usr/share/alsa/alsa.conf'; old = conf.parent/'alsa.conf.d/99-q2emu.conf'
old.parent.mkdir(parents=True); old.write_text('old'); conf.write_text('pcm.hw { type hw }\n')
q2emu.alsa_devices(root, q2emu.ASOUND); q2emu.alsa_devices(root, sound.SOUND); q2emu.alsa_devices(root, sound.SOUND)
text = conf.read_text()
ok(text.startswith('pcm.hw { type hw }\n') and text.endswith(sound.SOUND) and text.count('pcm.!hw') == 1 and not old.exists(),
   'the sound devices are at the end of alsa.conf, once, whatever the last start left there')
