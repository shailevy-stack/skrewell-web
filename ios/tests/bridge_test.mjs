// The page as the app shows it (copy-web.sh + native-bridge.js), in a browser, on the real audio code (bridge_sim.c).
// Needs clang, node and Playwright's Chromium. Arguments: a folder for a screenshot (optional).
import { createServer } from 'node:http';
import { execFileSync, spawn } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, existsSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { createRequire } from 'node:module';
import assert from 'node:assert/strict';
const { chromium, devices } = createRequire(import.meta.url)('playwright');
const ios = new URL('..', import.meta.url).pathname, tmp = mkdtempSync(tmpdir() + '/skr-');
execFileSync('clang', ['-O2', '-std=gnu11', '-ffp-contract=off', '-DPLAT_HOST', `-I${ios}../engine`, `-I${ios}../src`, `-I${ios}Skrewell/Audio`, '-o', tmp + '/sim',
  ios + 'tests/bridge_sim.c', ios + 'Skrewell/Audio/skr_host.c', ios + '../engine/skrewell.c', ios + '../engine/skr_bank1.c']);
execFileSync(ios + 'scripts/copy-web.sh', [ios + '..', tmp + '/web']);

const sim = spawn(tmp + '/sim', { stdio: ['pipe', 'pipe', 'inherit'] });
let got = Buffer.alloc(0); const waiting = [];
sim.stdout.on('data', (d) => {
  got = Buffer.concat([got, d]);
  while (got.length >= 4 && got.length >= 4 + got.readUInt32LE(0)) { const n = got.readUInt32LE(0); waiting.shift()(got.subarray(4, 4 + n)); got = got.subarray(4 + n); }
});
const tell = (l) => sim.stdin.write(l + '\n'), ask = (l) => new Promise((r) => { waiting.push(r); tell(l); });
const nowMs = () => Number(process.hrtime.bigint()) / 1e6;

const C = { run: 1, vol: 2, pf: 3, pm: 4, morph: 5, snap: 6, patch: 7, verb: 8, glue: 9 }, seen = [], ops = [];
const status = { rate: 48000, ioMs: 128 / 48, outMs: 12, running: true };
function message(m) {
  m = JSON.parse(JSON.stringify(m));
  ops.push(m.op);
  if (m.op === 'clock') return nowMs();
  if (m.op === 'start') { tell('0 0 -'); tell('commit'); return status; }
  if (m.op === 'resume') return status;
  if (m.op === 'stats') return { ...status, hwRate: 48000, ioFrames: 128, leadMs: 3, loadMax: 0.05, late: 0, gaps: 0, dropped: 0, restarts: 0, route: 'Speaker' };
  if (m.op !== 'cmd') return null;
  for (const q of m.q) {
    seen.push(q.c);
    if (q.c === 'cap') { tell('cap ' + 24000); continue; }        // (half a second is enough here)
    const v = q.c === 'run' ? [q.on ? 1 : 0] : q.c === 'pm' ? [q.m] : q.c === 'morph' ? [q.ms] : q.a || (q.x === undefined ? [] : [q.x]);
    assert(C[q.c], 'unknown message ' + q.c);
    tell(`${C[q.c]} ${q.off || 0} ${q.b64 ? Buffer.from(q.b64, 'base64').toString('hex') : '-'} ${v.join(' ')}`);
  }
  tell('commit');
  return null;
}
const server = createServer(async (rq, rs) => {
  const path = new URL(rq.url, 'http://x').pathname;
  if (path === '/__native/poll') {
    let b; const t = nowMs();
    do { b = await ask('poll'); } while (b.length === 32 && !(b.readUInt32LE(28) & 1) && nowMs() - t < 1000);
    return rs.end(b);
  }
  if (path === '/__native/capture') return rs.end(await ask('capture'));
  const f = tmp + '/web' + path;
  if (!existsSync(f)) { rs.statusCode = 404; return rs.end(); }
  rs.setHeader('Content-Type', { html: 'text/html', css: 'text/css', json: 'application/json', png: 'image/png', woff2: 'font/woff2' }[f.split('.').pop()] || '');
  rs.end(readFileSync(f));
}).listen(0);
const port = server.address().port;

const browser = await chromium.launch();
try {
  const context = await browser.newContext({ ...devices['iPhone 13'], acceptDownloads: true }), page = await context.newPage();
  const errors = [], outside = [];
  page.on('pageerror', (e) => errors.push(e.message));
  page.on('request', (r) => { if (!r.url().includes(':' + port) && !/^(blob|data):/.test(r.url())) outside.push(r.url()); });
  await page.exposeFunction('__msg', message);
  await page.addInitScript({ content: `window.webkit = Object.assign(window.webkit || {}, { messageHandlers: { skrewell: { postMessage: (m) => window.__msg(m) } } });\n`
    + readFileSync(ios + 'Skrewell/Web/native-bridge.js', 'utf8') });
  await page.goto(`http://localhost:${port}/index.html?debug`);
  await page.waitForFunction(() => document.querySelectorAll('#play').length && typeof BANK !== 'undefined' && BANK.length === 89);
  await page.evaluate(() => { window.fed = []; const f = scopeFeed; scopeFeed = (p, n) => { fed.push([n, audibleFrame(), p.length]); f(p, n); }; });
  await page.click('#play');
  await page.waitForTimeout(2500);

  // the scope: the page's idea of the frame being heard against the sim's
  const t0 = (await ask('t0')).readDoubleLE(0), err = [];
  for (let i = 0; i < 15; i++) {
    const a = nowMs(), f = await page.evaluate(() => audibleFrame()), b = nowMs();
    err.push([(f / 48 - (a - t0)), (f / 48 - (b - t0))]);
    await page.waitForTimeout(40);
  }
  const worst = Math.max(...err.map(([a, b]) => a < 0 ? -a : b > 0 ? b : 0));
  console.log(`scope clock: off by ${worst.toFixed(2)} ms at most (beyond the measurement's own span)`);
  assert(worst < 2);
  const fed = await page.evaluate(() => fed);
  assert(fed.length > 180, fed.length + ' batches');
  fed.forEach((x, i) => { assert.equal(x[2], 4096); if (i) assert.equal(x[0] - fed[i - 1][0], 512); });
  const early = fed.slice(20).map((x) => (x[0] - x[1]) / 48).sort((a, b) => a - b);
  console.log(`scope batches: ${fed.length}, none missing; they reach the page ${early[early.length >> 1].toFixed(1)} ms before they are heard (${early[0].toFixed(1)} at least)`);
  assert(await page.evaluate(() => lum.some((v) => v > 0.3)), 'the scope draws');

  // every kind of message
  await page.evaluate(() => { S.morph = 0.3; pset(0, 0.9); pset(P_KNOB0, 0.4); pset(P_MODE, 0.5); recallPreset(5); });
  await page.waitForFunction(() => S.ps !== null);
  await page.waitForFunction(() => S.ps === null);
  await page.evaluate(() => { S.morph = 0; recallPreset(7); S.vol = 0.5; post({ c: 'vol', x: S.vol }); });
  const dl = page.waitForEvent('download');
  await page.click('#title');
  await page.waitForTimeout(1200);
  if (process.argv[2]) await page.screenshot({ path: process.argv[2] + '/app-debug.png' });
  await page.click('#capture');
  const wav = readFileSync(await (await dl).path());
  assert.equal(wav.length, 44 + 24000 * 8); assert.equal(wav.readUInt32LE(24), 48000);
  let pk = 0; for (let i = 44; i < wav.length; i += 4) pk = Math.max(pk, Math.abs(wav.readFloatLE(i)));
  assert(pk > 0.001, 'the capture has sound');
  assert.match(await page.textContent('#audioinfo'), /48 kHz · latency 3 ms \+ 12 ms · running/);
  assert.match(await page.textContent('#nativeinfo'), /IO buffer 128 frames/);
  console.log((await page.textContent('#nativeinfo')));
  await page.click('#title');
  if (process.argv[2]) await page.screenshot({ path: process.argv[2] + '/app.png' });
  await page.click('#play');
  await page.waitForTimeout(400);
  const n = await page.evaluate(() => fed.length); await page.waitForTimeout(500);
  assert((await page.evaluate(() => fed.length)) - n <= 1, 'stopped');
  for (const c of [...Object.keys(C), 'cap']) assert(seen.includes(c), c + ' was sent');
  await page.click('#play'); await page.reload(); await page.waitForTimeout(500);
  assert(ops.filter((o) => o === 'hello').length === 2);
  assert.deepEqual(errors, []); assert.deepEqual(outside, []);

  // in a browser (no app behind it) the bridge stays out of the way
  const plain = await (await browser.newContext()).newPage();
  await plain.addInitScript({ path: ios + 'Skrewell/Web/native-bridge.js' });
  await plain.goto(`http://localhost:${port}/index.html`);
  assert(await plain.evaluate(() => /native code/.test(String(AudioContext)) && window.__skrewellStatus === undefined));
  console.log('ok');
} finally { await browser.close(); sim.kill(); server.close(); rmSync(tmp, { recursive: true }); }
