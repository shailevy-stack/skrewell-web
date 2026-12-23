// The app's audio (skr_host.c, native) against the web app's (worklet.js + the wasm in index.html): the same samples
// and the same scope batches, bit for bit. Run by host_test.sh.
import { readFileSync, writeFileSync } from 'node:fs';
import { execFileSync } from 'node:child_process';
const [exe, tmp] = process.argv.slice(2), root = new URL('../../', import.meta.url);
const html = readFileSync(new URL('index.html', root), 'utf8');
const wasm = Buffer.from(html.match(/type="application\/octet-stream">(.*?)<\/script>/s)[1], 'base64');
const { exports: W } = (await WebAssembly.instantiate(wasm, {})).instance;
const bank = (k) => new Uint8Array(W.memory.buffer, W.bank_ptr(k), 440).slice();

const C = { run: 1, vol: 2, pf: 3, pm: 4, morph: 5, snap: 6, patch: 7, verb: 8, glue: 9 };
const line = (b, m) => {
  const v = m.c === 'run' ? [m.on ? 1 : 0] : m.c === 'pm' ? [m.m] : m.c === 'morph' ? [m.ms] : m.a || (m.x === undefined ? [] : [m.x]);
  return `${b} ${C[m.c]} ${m.off || 0} ${m.bytes ? Buffer.from(m.bytes).toString('hex') : '-'} ${v.join(' ')}`;
};
async function run(rate, name, script, blocks) {
  writeFileSync(tmp + '/script.txt', `end ${blocks} ${rate}\n` + script.map(([b, m]) => line(b, m)).join('\n') + '\n');
  execFileSync(exe, [tmp + '/script.txt', tmp + '/audio.raw', tmp + '/scope.raw'], { stdio: 'inherit' });
  const audio = readFileSync(tmp + '/audio.raw'), scope = readFileSync(tmp + '/scope.raw');
  const got = new Uint32Array(audio.buffer.slice(audio.byteOffset, audio.byteOffset + audio.length));
  let Proc; const out = [];
  const g = { sampleRate: rate, currentFrame: 0, AudioWorkletProcessor: class { constructor() { this.port = { postMessage: (m) => out.push(m) }; } }, registerProcessor: (_, c) => { Proc = c; }, WebAssembly };
  new Function('g', `with (g) { ${readFileSync(new URL('worklet.js', root), 'utf8')} }`)(g);
  const p = new Proc({ processorOptions: { bytes: wasm } });
  while (!p.ready) await new Promise((r) => setTimeout(r, 5));
  let i = 0, peak = 0;
  for (let b = 0; b < blocks; b++) {
    while (i < script.length && script[i][0] === b) p.port.onmessage({ data: script[i++][1] });
    const L = new Float32Array(128), R = new Float32Array(128);
    g.currentFrame = b * 128;
    p.process([], [[L, R]]);
    const l = new Uint32Array(L.buffer), r = new Uint32Array(R.buffer);
    for (let j = 0; j < 128; j++) {
      peak = Math.max(peak, Math.abs(L[j]));
      if (got[(b * 128 + j) * 2] !== l[j] || got[(b * 128 + j) * 2 + 1] !== r[j]) throw new Error(`${name}: sample ${b * 128 + j} differs`);
    }
  }
  const SZ = 16 + 68 * 4 + 16384;
  if (scope.length !== out.length * SZ) throw new Error(`${name}: ${scope.length / SZ} scope batches, the worklet sent ${out.length}`);
  let morphs = 0;
  out.forEach((m, k) => {
    const at = k * SZ, same = (a, o) => Buffer.from(a.buffer, a.byteOffset, a.byteLength).equals(scope.subarray(o, o + a.byteLength));
    if (scope.readDoubleLE(at) !== m.f || scope.readFloatLE(at + 8) !== m.g || (scope.readUInt32LE(at + 12) !== 0) !== !!m.ps || !same(m.pts, at + 288) || (m.ps && !same(m.ps, at + 16))) throw new Error(`${name}: scope batch ${k} differs`);
    if (m.ps) morphs++;
  });
  if (!(peak > 0.001)) throw new Error(name + ': silence');
  console.log(`ok  ${name}: ${blocks} blocks, ${out.length} scope batches (${morphs} in a morph), peak ${peak.toFixed(3)}`);
}
const verb = { c: 'verb', a: [0.6, 0.45, 0.3, 0.25, 0, 0, 0] }, glue = { c: 'glue', a: [-18, 4, 200, 4, 1] };
for (const rate of [48000, 44100]) {
  await run(rate, `everything at ${rate}`, [
    [0, { c: 'patch', bytes: bank(3) }], [0, verb], [0, glue], [0, { c: 'vol', x: 0.8 }], [10, { c: 'run', on: true }],
    [300, { c: 'pf', off: 4 + 9 * 4, x: 0.7312 }], [310, { c: 'pf', off: 260, x: 0.21 }], [500, { c: 'pm', m: 2 }],
    [800, { c: 'morph', ms: 700 }], [800, { c: 'patch', bytes: bank(20) }],
    [1400, { c: 'morph', ms: 0 }], [1400, { c: 'patch', bytes: bank(41) }], [1400, { c: 'snap' }],
    [1700, { c: 'verb', a: [0.9, 0.8, 0.3, 0.5, 120, 6000, 1] }], [1800, { c: 'glue', a: [-30, 8, 90, 10, 0.7] }], [1900, { c: 'vol', x: 0.35 }],
    [2200, { c: 'run', on: false }], [2700, { c: 'run', on: true }],
  ], 3200);
}
const all = [[0, verb], [0, glue], [0, { c: 'run', on: true }]];
for (let k = 0; k < 89; k++) all.push([k * 150, { c: 'morph', ms: 0 }], [k * 150, { c: 'patch', bytes: bank(k) }], [k * 150, { c: 'snap' }]);
await run(48000, 'all 89 presets', all, 89 * 150);
// The largest reverb: above 44.1 kHz it is limited to what fits the engine's buffer (src/verb_fit.h).
for (const rate of [44100, 48000, 96000, 192000])
  await run(rate, `the largest reverb at ${rate}`, [[0, { c: 'patch', bytes: bank(3) }], [0, { c: 'verb', a: [1, 1, 0.3, 1, 0, 0, 0] }], [0, { c: 'run', on: true }]], 2000);
