// Plays what the firmware's programs write to their sound device: 44.1 kHz, stereo, signed 16-bit.
export function createAudio(log) {
  const enabled = document.getElementById('audio-enable'), volume = document.getElementById('audio-volume'), status = document.getElementById('audio-status');
  let ctx = null, gain = null, next = 0, onchange = () => {};
  async function apply() {
    if (!enabled.checked) { await ctx?.suspend(); status.textContent = 'Sound off'; onchange(false); return; }
    try {
      if (!ctx) { ctx = new AudioContext({sampleRate: 44100}); gain = ctx.createGain(); gain.connect(ctx.destination); }
      gain.gain.value = Number(volume.value) / 100; await ctx.resume(); next = 0; status.textContent = 'Sound on'; onchange(true);
    } catch (e) { log('AUDIO_ERROR', e.message); status.textContent = e.message; }
  }
  enabled.onchange = apply;
  volume.oninput = () => { if (gain) gain.gain.value = Number(volume.value) / 100; };
  return {
    get on() { return enabled.checked; }, start: apply, set onchange(f) { onchange = f; },
    play(buffer) {
      if (!ctx || ctx.state !== 'running') return;
      const pcm = new Int16Array(buffer), n = pcm.length >> 1; if (!n) return;
      const audio = ctx.createBuffer(2, n, 44100);
      for (let ch = 0; ch < 2; ch++) { const out = audio.getChannelData(ch); for (let i = 0; i < n; i++) out[i] = pcm[2 * i + ch] / 32768; }
      const source = ctx.createBufferSource(); source.buffer = audio; source.connect(gain);
      if (next < ctx.currentTime + 0.01) next = ctx.currentTime + 0.06;
      source.start(next); next += audio.duration;
    },
  };
}
