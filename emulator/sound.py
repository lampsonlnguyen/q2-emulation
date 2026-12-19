"""The player's sound: what its programs play comes out of this PC's speakers (an experiment).

The box's ALSA (SOUND, below, in q2emu.prepare) turns whatever a program plays into 44.1 kHz stereo and
writes it to a named pipe, /tmp/q2emu/audio.fifo. Speaker reads that pipe at the speed sound is heard and
hands it to PulseAudio, which WSL's display (WSLg) runs for Windows' speakers. The reading is also the
player's clock: a full pipe makes the program that plays wait, as a real DAC does. So the pipe is read
whatever happens: muted, or with no PulseAudio, or with one that stops answering, the sound is thrown
away at the same speed.

ponytail: one pipe, so two programs playing at once are interleaved into noise; the Q2's DAC takes one too.
"""
import ctypes, fcntl, os, queue, select, threading, time

RATE, FRAME = 44100, 4                    # S16_LE stereo
BYTES_S = RATE * FRAME
CHUNK = 2048                              # 12 ms
PIPE = 16384                              # 93 ms: how far a program can get ahead of what is heard
IDLE_S = 1.0                              # this long without sound ends a stretch of it
WSLG = '/mnt/wslg/PulseServer'
F_SETPIPE_SZ = 1031

_HW = ('{ @args [ CARD DEV SUBDEV ] @args.CARD { type string default "0" } @args.DEV { type integer default 0 } '
       '@args.SUBDEV { type integer default -1 } type plug slave.pcm "q2speaker" }')
SOUND = f'''pcm.q2speaker {{
    type plug
    slave {{
        pcm {{ type file slave.pcm {{ type null }} file "/tmp/q2emu/audio.fifo" format "raw" }}
        format S16_LE
        rate {RATE}
        channels 2
    }}
}}
pcm.!hw {_HW}
pcm.!plughw {_HW}
pcm.!default {{ type plug slave.pcm "q2speaker" }}
'''


class _Spec(ctypes.Structure):
    _fields_ = [('format', ctypes.c_int), ('rate', ctypes.c_uint32), ('channels', ctypes.c_uint8)]


class _Buffer(ctypes.Structure):
    _fields_ = [(n, ctypes.c_uint32) for n in ('maxlength', 'tlength', 'prebuf', 'minreq', 'fragsize')]


class Pulse:
    """A PulseAudio playback stream, through libpulse-simple (ffmpeg brings it). OSError when there is none."""

    def __init__(self):
        self.lib = lib = ctypes.CDLL('libpulse-simple.so.0')
        lib.pa_simple_new.restype = ctypes.c_void_p
        lib.pa_simple_new.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_char_p,
                                      ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
        lib.pa_simple_write.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p]
        lib.pa_simple_drain.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
        lib.pa_simple_free.argtypes = [ctypes.c_void_p]
        lib.pa_simple_free.restype = None
        server = None if os.environ.get('PULSE_SERVER') or not os.path.exists(WSLG) else f'unix:{WSLG}'.encode()
        error = ctypes.c_int(0)
        spec = _Spec(3, RATE, 2)                                    # PA_SAMPLE_S16LE
        room = _Buffer(0xffffffff, BYTES_S // 10 // FRAME * FRAME, CHUNK, 0xffffffff, 0xffffffff)
        self.stream = lib.pa_simple_new(server, b'Q2 Emulator', 1, None, b'Player', ctypes.byref(spec), None,  # 1: playback
                                        ctypes.byref(room), ctypes.byref(error))
        if not self.stream: raise OSError(f'PulseAudio error {error.value}')

    def write(self, data):
        error = ctypes.c_int(0)
        if self.lib.pa_simple_write(self.stream, data, len(data), ctypes.byref(error)) < 0:
            raise OSError(f'PulseAudio error {error.value}')

    def close(self):
        self.lib.pa_simple_drain(self.stream, None)
        self.lib.pa_simple_free(self.stream)
        self.stream = None


class _Output:
    """One stretch of sound on its way to the speakers, on a thread of its own: PulseAudio may block for good."""

    def __init__(self, make):
        self.make, self.error, self.todo = make, None, queue.Queue(2)
        threading.Thread(target=self._run, daemon=True).start()

    def _run(self):
        try:
            out = self.make()
            while (data := self.todo.get()) is not None: out.write(data)
            out.close()
        except Exception as e: self.error = str(e) or type(e).__name__

    def put(self, data):
        """Hand over a chunk, waiting while the speakers catch up. False: this output is no use any more."""
        if self.error: return False
        try: self.todo.put(data, timeout=1)
        except queue.Full:
            self.error = self.error or 'PulseAudio stopped answering'
            return False
        return True

    def end(self):
        try: self.todo.put(None, timeout=1)
        except queue.Full: pass


class Speaker:
    def __init__(self, fifo, muted=False, log=None, make=Pulse):
        """Makes the pipe at `fifo` and reads it until stop(). log: a text file to say what was played in."""
        self.muted, self.log, self.make = muted, log, make
        self.playing, self.played, self.error = False, 0, None      # now; bytes in all; why nothing is heard
        fifo.unlink(missing_ok=True)
        os.mkfifo(fifo)
        # both ends: a program's open never waits for a reader, and its close is not an end of file
        self.fd = os.open(fifo, os.O_RDWR | os.O_NONBLOCK)
        try: fcntl.fcntl(self.fd, F_SETPIPE_SZ, PIPE)
        except OSError: pass
        self._ended = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def _say(self, text):
        if not self.log: return
        try: print(time.strftime('%H:%M:%S'), text, file=self.log, flush=True)
        except (OSError, ValueError): pass

    def _run(self):
        while not self._ended.is_set():
            if select.select([self.fd], [], [], 0.2)[0]: self._stretch()

    def _stretch(self):
        """Sound from its first byte until none has come for IDLE_S."""
        self.playing, self.error = True, None
        self._say('sound started')
        out, rest, total, peak = _Output(self.make), b'', 0, 0
        due = time.monotonic()                                      # without an output, when the next read is
        while not self._ended.is_set() and select.select([self.fd], [], [], IDLE_S)[0]:
            try: data = rest + os.read(self.fd, CHUNK)
            except BlockingIOError: continue
            whole = len(data) // FRAME * FRAME
            data, rest = data[:whole], data[whole:]                 # (dropped at the end: a killed program's half frame)
            if not data: continue
            total += whole
            self.played += whole
            peak = max(peak, max(map(abs, memoryview(data).cast('h'))))
            if out and not out.put(bytes(whole) if self.muted else data):
                self.error, out = out.error, None
                self._say(f'not heard: {self.error}')
                due = time.monotonic()
            if not out:
                due = max(due + whole / BYTES_S, time.monotonic() - 0.1)
                self._ended.wait(max(0, due - time.monotonic()))
        if out: out.end()
        self.playing = False
        self._say(f'sound ended: {total / BYTES_S:.1f} s, peak {peak * 100 // 32768}%'
                  + (' (silence)' if not peak else '') + (' (muted)' if self.muted else ''))

    def stop(self):
        self._ended.set()
        self._thread.join(3)
        if not self._thread.is_alive(): os.close(self.fd)
