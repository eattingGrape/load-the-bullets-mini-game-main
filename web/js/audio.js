/* 西部牛仔音效：优先播放 /audio 下的本地音频样本，缺失或未加载时回退到 WebAudio 合成；
   仅播放与己方相关的回合音效；阵亡独占，其余并发按优先级混音。 */
(function () {
  'use strict';

  const MASTER_GAIN = 0.42;
  const OVERLAP_EPSILON = 0.02;
  const DUCK_BY_PRIORITY_DIFF = Object.freeze({ 0: 1, 1: 0.58, 2: 0.42, 3: 0.32 });
  const CUE_DEFS = Object.freeze({
    emptyShield: { priority: 1, gain: 0.22, duration: 0.8, src: '/audio/empty-shield.mp3?v=2' },
    reload: { priority: 2, gain: 1.25, duration: 1.85, src: '/audio/reload.mp3?v=2' },
    gun: { priority: 4, gain: 1.0, duration: 0.65, src: '/audio/gun.wav?v=3' },
    blockGun: { priority: 4, gain: 0.55, duration: 0.9, src: '/audio/block-gun.mp3?v=2' },
    blockBomb: { priority: 4, gain: 0.85, duration: 0.45, src: '/audio/block-bomb.wav?v=2' },
    bomb: { priority: 4, gain: 0.72, duration: 2.3, src: '/audio/bomb.mp3?v=2' },
    death: { priority: 5, gain: 1.05, duration: 0.65, src: '/audio/death.wav?v=3' }
  });

  let audioCtx = null;
  let master = null;
  let noiseBuffer = null;
  let enabled = true;
  let lastPlan = [];
  let samplesRequested = false;
  const sampleBuffers = new Map();
  const samplePromises = new Map();

  function normalizeCues(cues) {
    const seen = new Set();
    const list = [];
    (Array.isArray(cues) ? cues : []).forEach((cue) => {
      if (!cue || !CUE_DEFS[cue.name] || seen.has(cue.name)) return;
      seen.add(cue.name);
      const def = CUE_DEFS[cue.name];
      const at = Number.isFinite(Number(cue.at)) ? Math.max(0, Number(cue.at)) : 0;
      list.push({
        name: cue.name,
        at,
        priority: def.priority,
        baseGain: def.gain,
        duration: def.duration
      });
    });
    return list;
  }

  function mixCues(cues) {
    const list = normalizeCues(cues);
    const death = list.find((cue) => cue.name === 'death');
    if (death) {
      return [{
        name: death.name,
        at: death.at,
        priority: death.priority,
        duration: death.duration,
        baseGain: death.baseGain,
        gain: death.baseGain,
        ducked: false
      }];
    }
    return list.map((cue, index) => {
      let scale = 1;
      for (let cursor = 0; cursor < list.length; cursor += 1) {
        if (cursor === index) continue;
        const other = list[cursor];
        const overlaps = cue.at < other.at + other.duration - OVERLAP_EPSILON &&
          other.at < cue.at + cue.duration - OVERLAP_EPSILON;
        if (!overlaps || other.priority <= cue.priority) continue;
        const diff = Math.min(3, other.priority - cue.priority);
        scale = Math.min(scale, DUCK_BY_PRIORITY_DIFF[diff]);
      }
      return {
        name: cue.name,
        at: cue.at,
        priority: cue.priority,
        duration: cue.duration,
        baseGain: cue.baseGain,
        gain: cue.baseGain * scale,
        ducked: scale < 1
      };
    });
  }

  function ensureContext() {
    if (audioCtx) return audioCtx;
    const AudioCtor = window.AudioContext || window.webkitAudioContext;
    if (!AudioCtor) return null;
    try {
      audioCtx = new AudioCtor();
      master = audioCtx.createGain();
      master.gain.value = MASTER_GAIN;
      const compressor = audioCtx.createDynamicsCompressor();
      compressor.threshold.value = -18;
      compressor.knee.value = 18;
      compressor.ratio.value = 5;
      compressor.attack.value = 0.003;
      compressor.release.value = 0.18;
      master.connect(compressor);
      compressor.connect(audioCtx.destination);
      loadSamples();
    } catch (_) {
      audioCtx = null;
      master = null;
      return null;
    }
    return audioCtx;
  }

  function loadSamples() {
    if (samplesRequested || !audioCtx) return;
    samplesRequested = true;
    Object.entries(CUE_DEFS).forEach(([name, def]) => {
      if (!def.src || samplePromises.has(name)) return;
      const promise = fetch(def.src)
        .then((response) => {
          if (!response.ok) throw new Error('HTTP ' + response.status);
          return response.arrayBuffer();
        })
        .then((data) => audioCtx.decodeAudioData(data))
        .then((buffer) => {
          sampleBuffers.set(name, buffer);
          return true;
        })
        .catch(() => {
          sampleBuffers.set(name, null);
          return false;
        });
      samplePromises.set(name, promise);
    });
  }

  function unlock() {
    const audio = ensureContext();
    if (!audio) return 'unsupported';
    if (audio.state === 'suspended') {
      try {
        const resumed = audio.resume();
        if (resumed && typeof resumed.catch === 'function') resumed.catch(() => {});
      } catch (_) { /* 忽略浏览器策略拒绝 */ }
    }
    return audio.state;
  }

  function getNoise(audio) {
    if (noiseBuffer) return noiseBuffer;
    const length = Math.floor(audio.sampleRate * 1.2);
    const buffer = audio.createBuffer(1, length, audio.sampleRate);
    const data = buffer.getChannelData(0);
    for (let index = 0; index < length; index += 1) {
      data[index] = Math.random() * 2 - 1;
    }
    noiseBuffer = buffer;
    return noiseBuffer;
  }

  function tone(audio, when, options) {
    const osc = audio.createOscillator();
    const gain = audio.createGain();
    const duration = options.duration;
    const attack = Math.min(options.attack === undefined ? 0.005 : options.attack, duration * 0.4);
    osc.type = options.type || 'sine';
    osc.frequency.setValueAtTime(Math.max(1, options.from), when);
    if (options.to !== undefined && options.to !== options.from) {
      osc.frequency.exponentialRampToValueAtTime(Math.max(1, options.to), when + duration);
    }
    gain.gain.setValueAtTime(0.0001, when);
    gain.gain.linearRampToValueAtTime(Math.max(0.0001, options.gain), when + attack);
    gain.gain.exponentialRampToValueAtTime(0.0001, when + duration);
    osc.connect(gain).connect(master);
    osc.start(when);
    osc.stop(when + duration + 0.02);
  }

  function noise(audio, when, options) {
    const source = audio.createBufferSource();
    source.buffer = getNoise(audio);
    const filter = audio.createBiquadFilter();
    const gain = audio.createGain();
    const duration = options.duration;
    const attack = Math.min(options.attack === undefined ? 0.003 : options.attack, duration * 0.3);
    filter.type = options.type || 'bandpass';
    filter.Q.value = options.q === undefined ? 0.8 : options.q;
    filter.frequency.setValueAtTime(Math.max(20, options.from), when);
    if (options.to !== undefined && options.to !== options.from) {
      filter.frequency.exponentialRampToValueAtTime(Math.max(20, options.to), when + duration);
    }
    gain.gain.setValueAtTime(0.0001, when);
    gain.gain.linearRampToValueAtTime(Math.max(0.0001, options.gain), when + attack);
    gain.gain.exponentialRampToValueAtTime(0.0001, when + duration);
    source.connect(filter).connect(gain).connect(master);
    source.start(when);
    source.stop(when + duration + 0.02);
  }

  function synthesize(audio, name, when, gain) {
    switch (name) {
      case 'reload':
        noise(audio, when, { duration: 0.05, gain: gain * 0.55, type: 'highpass', from: 1900, q: 0.7 });
        noise(audio, when + 0.12, { duration: 0.06, gain: gain * 0.5, type: 'bandpass', from: 2600, q: 1.4 });
        tone(audio, when + 0.12, { type: 'triangle', from: 240, to: 130, duration: 0.08, gain: gain * 0.35 });
        break;
      case 'emptyShield':
        noise(audio, when, { duration: 0.2, gain: gain * 0.55, type: 'bandpass', from: 380, to: 760, q: 0.8, attack: 0.05 });
        tone(audio, when, { type: 'sine', from: 190, to: 150, duration: 0.16, gain: gain * 0.18, attack: 0.03 });
        break;
      case 'gun':
        // 枪口爆裂：高频爆音 + 中频枪身 + 低频冲击 + 荒野短回声
        noise(audio, when, { duration: 0.09, gain: gain * 1.6, type: 'highpass', from: 1600, q: 0.7, attack: 0.001 });
        noise(audio, when, { duration: 0.22, gain: gain * 1.35, type: 'bandpass', from: 2000, to: 520, q: 0.7, attack: 0.001 });
        noise(audio, when, { duration: 0.34, gain: gain * 0.8, type: 'lowpass', from: 900, to: 160, q: 0.6, attack: 0.001 });
        tone(audio, when, { type: 'sine', from: 185, to: 42, duration: 0.24, gain: gain * 1.5 });
        tone(audio, when, { type: 'square', from: 120, to: 55, duration: 0.07, gain: gain * 0.35 });
        noise(audio, when + 0.11, { duration: 0.28, gain: gain * 0.22, type: 'bandpass', from: 900, to: 320, q: 0.8, attack: 0.04 });
        noise(audio, when + 0.22, { duration: 0.3, gain: gain * 0.12, type: 'lowpass', from: 500, to: 180, q: 0.7, attack: 0.06 });
        break;
      case 'death':
        noise(audio, when, { duration: 0.18, gain: gain * 0.75, type: 'lowpass', from: 900, to: 160, q: 0.8 });
        tone(audio, when, { type: 'sine', from: 110, to: 38, duration: 0.34, gain: gain * 0.95 });
        tone(audio, when + 0.04, { type: 'triangle', from: 320, to: 72, duration: 0.42, gain: gain * 0.4 });
        noise(audio, when + 0.22, { duration: 0.2, gain: gain * 0.25, type: 'lowpass', from: 320, to: 90, q: 0.7 });
        break;
      case 'blockGun':
        tone(audio, when, { type: 'triangle', from: 2300, to: 1700, duration: 0.12, gain: gain * 0.5 });
        tone(audio, when, { type: 'square', from: 3100, to: 2500, duration: 0.08, gain: gain * 0.16 });
        noise(audio, when, { duration: 0.16, gain: gain * 0.45, type: 'bandpass', from: 2200, to: 900, q: 1.6 });
        break;
      case 'blockBomb':
        tone(audio, when, { type: 'sine', from: 85, to: 36, duration: 0.5, gain: gain * 0.85 });
        noise(audio, when, { duration: 0.42, gain: gain * 0.42, type: 'lowpass', from: 520, to: 110, q: 0.7 });
        tone(audio, when + 0.02, { type: 'triangle', from: 540, to: 880, duration: 0.3, gain: gain * 0.22 });
        noise(audio, when + 0.05, { duration: 0.26, gain: gain * 0.18, type: 'bandpass', from: 1400, to: 1900, q: 0.9 });
        break;
      case 'bomb':
        noise(audio, when, { duration: 0.58, gain: gain * 0.95, type: 'lowpass', from: 1200, to: 100, q: 0.7, attack: 0.008 });
        tone(audio, when, { type: 'sine', from: 92, to: 28, duration: 0.52, gain: gain * 0.95 });
        noise(audio, when, { duration: 0.09, gain: gain * 0.45, type: 'highpass', from: 1800, q: 0.5 });
        break;
      default:
        break;
    }
  }

  function playSample(audio, buffer, when, gain, duration) {
    const source = audio.createBufferSource();
    source.buffer = buffer;
    const gainNode = audio.createGain();
    const playable = Math.min(buffer.duration, duration);
    const fade = Math.min(0.18, Math.max(0.04, playable * 0.18));
    gainNode.gain.setValueAtTime(0.0001, when);
    gainNode.gain.linearRampToValueAtTime(Math.max(0.0001, gain), when + 0.012);
    gainNode.gain.setValueAtTime(Math.max(0.0001, gain), when + Math.max(0.02, playable - fade));
    gainNode.gain.exponentialRampToValueAtTime(0.0001, when + playable);
    source.connect(gainNode).connect(master);
    source.start(when);
    source.stop(when + playable + 0.02);
  }

  function playRound(cues) {
    const plan = mixCues(cues);
    lastPlan = plan;
    if (!enabled || !plan.length) return plan;
    const audio = ensureContext();
    if (!audio) return plan;
    if (audio.state === 'suspended') {
      try {
        const resumed = audio.resume();
        if (resumed && typeof resumed.catch === 'function') resumed.catch(() => {});
      } catch (_) { /* 忽略 */ }
    }
    const start = audio.currentTime + 0.02;
    plan.forEach((item) => {
      try {
        const def = CUE_DEFS[item.name];
        const buffer = def && def.src ? sampleBuffers.get(item.name) : null;
        if (buffer) playSample(audio, buffer, start + item.at, item.gain, item.duration);
        else synthesize(audio, item.name, start + item.at, item.gain);
      } catch (_) { /* 单个音效失败不影响对局 */ }
    });
    return plan;
  }

  ['pointerdown', 'touchstart', 'keydown'].forEach((type) => {
    document.addEventListener(type, unlock, { passive: true });
  });

  window.CowboyAudio = Object.freeze({
    playRound,
    unlock,
    plan: mixCues,
    setEnabled(value) { enabled = Boolean(value); },
    isEnabled() { return enabled; },
    getLastPlan() { return lastPlan.map((item) => Object.assign({}, item)); },
    getContextState() { return audioCtx ? audioCtx.state : 'idle'; },
    getCueNames() { return Object.keys(CUE_DEFS); },
    getSampleInfo() {
      const info = {};
      Object.entries(CUE_DEFS).forEach(([name, def]) => {
        const buffer = sampleBuffers.get(name);
        info[name] = {
          source: def.src || 'synth',
          loaded: def.src ? Boolean(buffer) : false,
          failed: def.src ? sampleBuffers.get(name) === null : false,
          duration: buffer ? Number(buffer.duration.toFixed(3)) : def.duration
        };
      });
      return info;
    }
  });
})();
