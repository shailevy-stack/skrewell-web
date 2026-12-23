/* SKREWELL in the iOS app: the page's audio, played by the app instead of an AudioWorklet.
 * Injected before index.html runs, and only in the app, so the page itself is the same file as on the web. It stands in
 * for the few Web Audio pieces the page uses (AudioContext, AudioWorkletNode and its port) and carries the same messages:
 *   page -> engine   run, vol, pf, pm, morph, snap, patch, verb, glue, cap     (AudioHost.swift, then skr_host.c)
 *                    lines (the automation lines, while the page is hidden: skr_lines.c)
 *   engine -> page   scope (pts, f, g, ps), cap (L, R, sr)
 * Scope batches come with the time their last frame leaves the speaker; getOutputTimestamp hands that to the page, which
 * draws each batch when it is heard. */
(() => {
  'use strict';
  const native = window.webkit && webkit.messageHandlers && webkit.messageHandlers.skrewell;
  if (!native) return;
  const call = (m) => native.postMessage(m);      /* a promise of the app's answer */
  const HEAD = 32, BATCH = 16 + 68 * 4 + 4 * 64 * 16 * 4;   /* skr_host.h */
  let ctx = null, node = null;

  /* ---------- the app's clock against performance.now() ----------
     The audio times are in the app's clock. A few round trips, the quickest one counts: good to about 1 ms. */
  let clockOff = null, clockBusy = false;         /* app clock - performance.now(), ms */
  async function clockSync() {
    if (clockBusy) return;
    clockBusy = true;
    try {
      let best = Infinity, off = 0;
      for (let i = 0; i < 10; i++) {
        const a = performance.now(), t = await call({ op: 'clock' }), b = performance.now();
        if (b - a < best) { best = b - a; off = t - (a + b) / 2; }
      }
      if (clockOff === null || best < 6) clockOff = off;
    } catch (e) {}
    clockBusy = false;
  }
  setInterval(() => { if (ctx && !document.hidden) clockSync(); }, 10000);
  document.addEventListener('visibilitychange', () => { if (ctx && !document.hidden) clockSync(); });

  /* ---------- scope batches: one request always waiting, answered as soon as a batch is made ---------- */
  let anchor = null, margin = Infinity;           /* anchor: { t: contextTime, ms: app clock } */
  async function poll(mine) {
    while (ctx === mine) {
      try {
        const buf = await (await fetch('/__native/poll')).arrayBuffer();
        if (ctx !== mine) return;
        const h = new DataView(buf), n = h.getUint32(24, true), rate = h.getFloat64(16, true);
        if (rate > 0) mine.sampleRate = rate;
        if (n) {
          anchor = { t: h.getFloat64(0, true) / rate, ms: h.getFloat64(8, true) };
          if (clockOff !== null) margin = Math.min(margin, anchor.ms - clockOff - performance.now());
        }
        for (let i = 0; i < n; i++) {
          const o = HEAD + i * BATCH;
          emit({ c: 'scope', f: h.getFloat64(o, true), g: h.getFloat32(o + 8, true),
            ps: h.getUint32(o + 12, true) ? new Float32Array(buf, o + 16, 68) : null, pts: new Float32Array(buf, o + 288, 4 * 64 * 16) });
        }
        if (h.getUint32(28, true) & 1) await capture();
      } catch (e) { await new Promise((r) => setTimeout(r, 100)); }
    }
  }
  async function capture() {
    const buf = await (await fetch('/__native/capture')).arrayBuffer();
    if (buf.byteLength < 16) return;
    const h = new DataView(buf), n = h.getUint32(8, true);
    emit({ c: 'cap', L: new Float32Array(buf, 16, n), R: new Float32Array(buf, 16 + n * 4, n), sr: h.getFloat64(0, true) });
  }
  function emit(data) { if (node && node.port.onmessage) node.port.onmessage({ data }); }

  /* ---------- commands: what the page posts in one go reaches the engine in one go ---------- */
  let queue = [];
  function send(m) {
    if (m.c === 'lines' && m.on) {                /* the page's line times are its own clock: the app plays on its own */
      if (clockOff === null) return;
      m = { c: 'lines', on: 1, a: m.a.slice() }; m.a[3] += clockOff; m.a[4] += clockOff;
    }
    if (!queue.length) queueMicrotask(() => { const q = queue; queue = []; call({ op: 'cmd', q }).catch(() => {}); });
    queue.push(m.bytes ? { c: m.c, b64: btoa(String.fromCharCode(...m.bytes)) } : m);
  }

  /* ---------- what the page sees ---------- */
  function status(s) {                            /* the app: at the start and after every change of output */
    if (!ctx || !s) return;
    ctx.sampleRate = s.rate; ctx.baseLatency = s.ioMs / 1000; ctx.outputLatency = s.outMs / 1000; ctx.state = s.running ? 'running' : 'suspended';
  }
  class NativeContext {
    constructor() {
      this.sampleRate = 48000; this.baseLatency = 0; this.outputLatency = 0; this.state = 'suspended'; this.destination = {};
      this.audioWorklet = { addModule: () => this.start() };
    }
    async start() {
      const s = await call({ op: 'start' });      /* (fails: the page says the audio is not available) */
      ctx = this; anchor = null;
      status(s);
      await clockSync();
      poll(this);
    }
    async resume() { status(await call({ op: 'resume' })); }
    getOutputTimestamp() {
      if (!anchor || clockOff === null) return { contextTime: 0, performanceTime: 0 };
      return { contextTime: anchor.t, performanceTime: anchor.ms - clockOff };
    }
  }
  class NativeNode {
    constructor() { this.port = { postMessage: send, onmessage: null }; node = this; }
    connect() {}
    disconnect() {}
  }
  window.AudioContext = window.webkitAudioContext = NativeContext;
  window.__skrewellNative = true;                 /* (the page hands its lines to the app when it is hidden) */
  window.AudioWorkletNode = NativeNode;
  window.__skrewellStatus = status;
  call({ op: 'hello' }).catch(() => {});          /* a new page: whatever still plays from the last one stops */

  /* ---------- ?debug: the app's own readout, under the page's ---------- */
  if (!new URLSearchParams(location.search).has('debug')) return;
  addEventListener('DOMContentLoaded', () => {
    const at = document.getElementById('audioinfo');
    if (!at) return;
    const el = document.createElement('p');
    el.className = 'hint debug'; el.id = 'nativeinfo';
    at.after(el);
    let frames = 0, fps = 0, fpsT = performance.now();      /* the page's frame rate, as it draws */
    const count = () => { frames++; const t = performance.now(); if (t - fpsT >= 1000) { fps = frames * 1000 / (t - fpsT); frames = 0; fpsT = t; } requestAnimationFrame(count); };
    requestAnimationFrame(count);
    setInterval(async () => {
      if (!ctx || document.hidden) return;
      try {
        const s = await call({ op: 'stats' }), f = (x) => x.toFixed(1);
        status(s);
        el.textContent = `App: ${s.route} · output ${s.hwRate} Hz, engine ${s.rate} Hz · IO buffer ${s.ioFrames} frames (${f(s.ioMs)} ms) + output ${f(s.outMs)} ms`
          + ` · drawing ${Math.round(fps)} fps` + ` · rendered ${f(s.leadMs)} ms ahead · load max ${f(s.loadMax * 100)} % · late ${s.late} · gaps ${s.gaps} · restarts ${s.restarts}`
          + ` · scope batches ${margin === Infinity ? '–' : f(margin) + ' ms before they are heard (least)'}, dropped ${s.dropped}`;
        call({ op: 'log', margin: margin === Infinity ? 0 : margin }).catch(() => {});
        margin = Infinity;
      } catch (e) {}
    }, 1000);
  });
})();
