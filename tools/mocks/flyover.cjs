// A pretend T-Embed for the Flyover part of the page: the demo of flyover_core.h, spoken over the real web socket protocol.
//   node tools/mocks/flyover.cjs [port=8091] [seed=1]      then open http://localhost:8091/?code=123456
// The page is web/index.html. FLYOVER_HOOKS=<json of [find, put] pairs> puts lines in that are not there yet. /alone shows the part by itself.
// To set a scene: /mock?at=130&speed=1&mode=demo|live|off&area=1|0&hold=0|1&phone=1|0&two=0|1   (at = seconds into the sound, two = two places fit)
// more={"odd":true} goes into the answer, road=1 makes the last pass slow and close, error=<text> is a town that was not found
const http = require('http'), fs = require('fs'), os = require('os'), path = require('path'), crypto = require('crypto'), { execFileSync } = require('child_process')
const ROOT = path.join(__dirname, '..', '..'), WEB = path.join(ROOT, 'web'), PORT = +process.argv[2] || 8091, SEED = +process.argv[3] || 1
const BINS = 576, COLS = 960, ORIGIN = 1.76e9 // Dallas airport, never a real person's place

const MAKER = `#include "flyover_core.h"
#include <cstdio>
#include <vector>
int main(int n, char** a) {
  static fly::Demo d; static fly::Ear e; static fly::Tracks t; static fly::Finder f; static fly::Solver s;
  fly::Area area; area.lat = 32.9; area.lon = -97.04;
  d.begin(atoi(a[1]), area.lat, area.lon, 1.76e9); e.begin(); t.begin();
  float x[200];
  for (int i = 0; int k = d.sound(x, 200); i++) { e.push2k(x, k, 1.76e9 + (i * 200 + k) / 2000.0); if (i % 50 == 0) d.sky(t, 1.76e9 + i * 0.1); }
  f.begin(e.sound()); while (!f.step()) {}
  std::vector<uint8_t> b(400000);
  FILE* o = fopen(a[2], "wb");
  fprintf(o, "{\\"cols\\":%d,\\"t0\\":%.3f,\\"lat\\":%.7f,\\"lon\\":%.7f,\\"answers\\":[", (int)e.cols(), e.timeOf(e.made - e.cols()), d.lat, d.lon);
  for (int i = 0; i < f.found; i++) {
    s.begin(area);
    for (int k = 0; k <= i; k++) s.add(&b[0], fly::packLook(&b[0], b.size(), f.pass[k], t));
    s.start(); while (!s.step()) {}
    char w[6000]; fly::Tell::answer(w, sizeof w, f.pass, i + 1, s);
    fprintf(o, "%s%s", i ? "," : "", w);
  }
  size_t m = fly::packArea(&b[0], b.size(), area); size_t sky = fly::packSky(&b[m], b.size() - m, t, 0, 1e12);
  fprintf(o, "],\\"area\\":%d,\\"sky\\":%d}\\n", (int)m, (int)sky);
  fwrite(&b[0], 1, m + sky, o);
  for (int c = 0; c < e.cols(); c++) fwrite(e.row(e.made - e.cols() + c), 1, fly::BINS, o);
  fclose(o);
}`
function made() {
  const d = fs.mkdtempSync(path.join(os.tmpdir(), 'flyover')), uv = path.join(os.homedir(), '.local/bin/uv' + (process.platform === 'win32' ? '.exe' : ''))
  fs.writeFileSync(path.join(d, 'm.cpp'), MAKER)
  execFileSync(uv, ['tool', 'run', '--from', 'ziglang==0.17.1', 'python-zig', 'c++', '-std=c++17', '-O2', '-I', path.join(ROOT, 'toolkit/src'), 'm.cpp', '-o', 'm.exe'], { cwd: d, stdio: 'inherit', timeout: 120000 })
  execFileSync(path.join(d, 'm.exe'), [String(SEED), 'out'], { cwd: d, timeout: 60000 })
  const b = fs.readFileSync(path.join(d, 'out')), n = b.indexOf(10), h = JSON.parse(b.subarray(0, n))
  fs.rmSync(d, { recursive: true, force: true })
  return { ...h, area: b.subarray(n + 1, n + 1 + h.area), sky: b.subarray(n + 1 + h.area, n + 1 + h.area + h.sky), raw: b.subarray(n + 1 + h.area + h.sky) }
}
const D = made()
console.log(`${D.cols} columns, ${D.answers.length} planes heard: ${D.answers.map(a => a.state).join(', ')}`)

// ------------------------------------------------ the pretend device
const S = { mode: 'off', at: 0, since: 0, speed: 1, hold: false, run: 1, serial: 1, phone: true, wait: 0, area: { set: true, name: 'Dallas', lat: 32.9, lon: -97.04, km: 30, auto: false }, result: null, id: 0 }
const at = () => S.mode === 'off' ? 0 : Math.min(D.cols * .25, S.at + (S.hold ? 0 : (Date.now() - S.since) / 1000 * S.speed))
const count = () => S.mode === 'off' ? 0 : Math.min(D.cols, Math.floor(at() * 4))
const heard = () => { const now = D.t0 + at(); return D.answers.findLastIndex((a, i) => a.passes[i].tc + 42 < now) }
const jump = t => { S.at = t; S.since = Date.now() }
const socks = new Set()
const event = what => { S.serial++; for (const s of socks) say(s, '!' + JSON.stringify({ event: 'flyover', what, serial: S.serial })) }
let had = -1
setInterval(() => { const h = heard(); if (h !== had) { const more = h > had; had = h; if (more) event('pass') } }, 300).unref()
function sky(from, to) { // the same bytes with the fixes of this time only
  const out = [D.sky.subarray(0, 16)], t0 = D.sky.readDoubleLE(8)
  let n = 0
  for (let p = 16; p < D.sky.length;) {
    const tag = D.sky.readInt32LE(p + 16), k = tag & 63, l = [] // the bits above say how good the data is
    for (let i = 0; i < k; i++) { const f = D.sky.subarray(p + 20 + i * 20, p + 40 + i * 20), t = t0 + f.readFloatLE(0); if (t >= from && t <= to) l.push(f) }
    if (l.length > 1) { const h = Buffer.from(D.sky.subarray(p, p + 20)); h.writeInt32LE(tag & ~63 | l.length, 16); out.push(h, ...l); n++ }
    p += 20 + k * 20
  }
  const b = Buffer.concat(out)
  b.writeUInt32LE(b.length - 8, 4)
  return [n, b]
}
const both = a => ({ ...a, state: 'two', heard: 1, spots: [[0, .55], [.011, .41]].map(([d, weight]) => ({ ...a.spots[0], lat: D.lat + d, lon: D.lon - d * 1.4, weight, r68: 120, r95: 210, by: a.spots[0].by.slice(0, 1) })) }) // no demo does that by itself
function fly(a, rest) {
  const now = D.t0 + at() - .25, made = count(), ok = { ok: true }
  if (a[0] === 'status') {
    const h = heard(), mine = S.two && h >= 0 ? both(D.answers[h]) : h >= 0 ? D.answers[h] : null, best = S.result && S.phone ? { ...S.result, passes: mine?.passes || [], spots: S.result.spots.map(s => ({ ...s, by: s.by.map(b => ({ flight: b.split(' ')[0], type: b.split(' ')[1] || '', sure: 1, far: 0 })) })) } : mine && { ...mine, ...S.more, passes: mine.passes.map((p, i, l) => S.road && i === l.length - 1 ? { ...p, road: true, speed: 38, far: 180 } : p) }
    return { mode: S.mode, now, clock: true, made, cols: made, run: S.run, level: S.mode === 'off' ? 0 : .3 + .2 * Math.sin(now * 3), serial: S.serial, busy: '', progress: 0, why: '', area: S.area.set ? S.area : { set: false }, sky: { planes: S.mode === 'off' ? 0 : 9, age: 2, ok: true }, phone: !!(S.result && S.phone), ...best && { answer: best }, ...S.mode === 'demo' && ['two', 'good'].includes(best?.state) && { secret: { lat: D.lat, lon: D.lon } } }
  }
  if (a[0] === 'columns') {
    const from = Math.max(+a[1] || 0, 0), n = Math.max(0, Math.min(+a[2] || 48, made - from, 48))
    return { head: `columns ${from} ${n} ${(D.t0 + from * .25).toFixed(3)} ${made} ${S.run}`, bytes: D.raw.subarray(from * BINS, (from + n) * BINS) }
  }
  if (a[0] === 'sky') { const [n, b] = S.mode === 'off' ? [0, Buffer.alloc(0)] : sky(now - (+a[1] || 60), now + 5); return { head: `sky ${n} ${now.toFixed(3)}`, bytes: b } }
  if (a[0] === 'clip') {
    if (!S.area.set) return { error: 'Choose your area first' }
    if (made < 80) return { error: 'Not enough sound yet' }
    const first = made > 940 ? made - 920 : 0, t0 = D.t0 + first * .25, from = t0 + 5, to = now - 15
    return { head: `clip ${S.id = S.run * 1000 + S.serial} ${first} ${made - first} ${t0.toFixed(3)} ${from.toFixed(3)} ${to.toFixed(3)} ${S.run}`, bytes: Buffer.concat([D.area, sky(from - 120, to + 60)[1]]) }
  }
  if (a[0] === 'result') { S.result = JSON.parse(rest.slice(7)); console.log('result', rest.slice(7), rest.length); event('answer'); return ok }
  if (a[0] === 'area') {
    if (a[1] === 'off') S.area = { set: false }
    else if (a[1] !== 'auto' && isNaN(a[1])) S.area.error = 'No town with that name'
    else S.area = { set: true, lat: a[1] === 'auto' ? 32.8 : +a[1], lon: a[1] === 'auto' ? -96.8 : +a[2], km: +a[3] || 30, name: a[1] === 'auto' ? 'Dallas' : a.slice(4).join(' ') || 'Here', auto: a[1] === 'auto' || !!S.area.auto && +a[1] === S.area.lat && +a[2] === S.area.lon }
    event('state')
    return ok
  }
  if (['demo', 'listen', 'stop', 'clear'].includes(a[0])) {
    S.run++; S.result = null; had = -1
    S.mode = a[0] === 'stop' ? 'off' : a[0] === 'clear' ? S.mode : a[0] === 'demo' ? 'demo' : 'live'
    if (a[0] !== 'stop') { jump(0); S.speed = a[0] === 'demo' ? 6 : 1; S.hold = false }
    event('state')
    return ok
  }
  return { error: 'Unknown' }
}
const APPS = [['flyover', 'Flyover', 'Finds you by the sound of planes', 'tools', '#7df9ff', 'star'], ['weather', 'Weather', 'Now and the next days', 'play', '#6cb8ff', 'star'], ['radio', 'Radio', 'Stations from everywhere', 'play', '#e8825a', 'music']]
let app = 'home'
function answer(line) {
  const a = line.trim().split(/\s+/)
  if (a[0] === 'flyover') return fly(a.slice(1), line.slice(8).trim())
  if (a[0] === 'open') { app = a[1]; return { ok: true } }
  if (a[0] === 'home') { app = 'home'; return { ok: true } }
  if (a[0] === 'info' || a[0] === 'hello') return { ok: true, version: 'mock', name: 'T-Embed', app, title: APPS.find(a => a[0] === app)?.[1] || 'Home', battery: { ok: true, percent: 80 }, wifi: { connected: true, name: 'mock', ip: '127.0.0.1', signal: 80 }, volume: 50, brightness: 80, claude: {} }
  if (a[0] === 'apps') return { apps: APPS.map(([id, title, blurb, shelf, color, icon]) => ({ id, title, blurb, shelf, color, icon })) }
  return { error: 'Not in the pretend device' }
}

// ------------------------------------------------ the page
const swap = (t, from, to) => { if (!t.includes(from)) throw Error('index.html has changed, not found: ' + from.slice(0, 60)); return t.replace(from, () => to) }
function page() {
  let t = fs.readFileSync(path.join(WEB, 'index.html'), 'utf8')
  if (!t.includes('flyover.js') && process.env.FLYOVER_HOOKS) for (const [a, b] of JSON.parse(fs.readFileSync(process.env.FLYOVER_HOOKS))) t = swap(t, a, b)
  return t
}
const alone = () => `<!doctype html><html lang="en"><meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover"><title>Flyover</title>${page().match(/<style>[\s\S]*?<\/style>/)[0]}<body><div id="host" style="position:fixed;inset:0"></div><script>${''
  }const q = new URLSearchParams(location.search), hear = new Set, send = async c => { const r = await fetch('/do', { method: 'POST', body: c }); return r.headers.get('X-Head') ? { head: decodeURIComponent(r.headers.get('X-Head')), bytes: new Uint8Array(await r.arrayBuffer()) } : r.json() }
if (q.get('no')?.includes('gl')) HTMLCanvasElement.prototype.getContext = (o => function (k, a) { return k.startsWith('webgl') ? null : o.call(this, k, a) })(HTMLCanvasElement.prototype.getContext)
if (q.get('no')?.includes('worker')) window.Worker = undefined
if (q.get('no')?.includes('wasm')) window.WebAssembly = undefined
const s = document.createElement('script'); s.src = 'flyover.js'; s.onload = () => TKitFlyover.open(document.getElementById('host'), { send, data: send, on: f => (hear.add(f), () => hear.delete(f)), toast: t => console.log('toast', t), closed: () => console.log('closed') }); document.body.append(s)</script>`

const TYPES = { '.js': 'text/javascript', '.png': 'image/png', '.html': 'text/html; charset=utf-8', '.webmanifest': 'application/json' }
const server = http.createServer((q, r) => {
  const u = new URL(q.url, 'http://x')
  const give = (b, type = 'application/json', more = {}) => { r.writeHead(200, { 'Content-Type': type, 'Cache-Control': 'no-store', ...more }); r.end(b) }
  try {
    if (u.pathname === '/') return give(page(), TYPES['.html'])
    if (u.pathname === '/alone') return give(alone(), TYPES['.html'])
    if (u.pathname === '/mock') {
      const g = u.searchParams
      if (g.has('mode') && g.get('mode') !== S.mode) { S.mode = g.get('mode'); S.run++; S.result = null }
      if (g.has('speed')) { jump(at()); S.speed = +g.get('speed') }
      if (g.has('hold')) { jump(at()); S.hold = g.get('hold') === '1' }
      if (g.has('at')) { if (+g.get('at') < at()) S.run++, S.result = null; jump(+g.get('at')) }
      if (g.has('area')) S.area.set = g.get('area') === '1'
      if (g.has('phone')) S.phone = g.get('phone') === '1'
      if (g.has('two')) S.two = g.get('two') === '1'
      if (g.has('more')) S.more = JSON.parse(g.get('more'))
      if (g.has('road')) S.road = g.get('road') === '1'
      if (g.has('error')) S.area.error = g.get('error')
      had = heard()
      return give(JSON.stringify(fly(['status'])))
    }
    if (u.pathname === '/do') { let b = ''; q.on('data', d => b += d); q.on('end', () => { const a = answer(b); a.head ? give(a.bytes, 'application/octet-stream', { 'X-Head': encodeURIComponent(a.head) }) : give(JSON.stringify(a)) }); return }
    const f = path.join(WEB, path.basename(u.pathname))
    if (fs.existsSync(f) && fs.statSync(f).isFile()) return give(fs.readFileSync(f), TYPES[path.extname(f)] || 'application/octet-stream')
  } catch (e) { console.log(e); r.writeHead(500); return r.end(String(e)) }
  r.writeHead(404); r.end()
})
// Just enough of a web socket: whole frames, text in, text and bytes out
function say(s, d) {
  const b = Buffer.from(d), n = b.length, h = n < 126 ? Buffer.from([0, n]) : n < 65536 ? Buffer.from([0, 126, n >> 8, n & 255]) : Buffer.from([0, 127, 0, 0, 0, 0, n >>> 24, n >> 16 & 255, n >> 8 & 255, n & 255])
  h[0] = typeof d === 'string' ? 0x81 : 0x82
  s.write(Buffer.concat([h, b]))
}
server.on('upgrade', (q, s) => {
  s.write('HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ' + crypto.createHash('sha1').update(q.headers['sec-websocket-key'] + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').digest('base64') + '\r\n\r\n')
  let all = Buffer.alloc(0)
  socks.add(s)
  const bye = () => socks.delete(s)
  s.on('close', bye); s.on('error', bye)
  s.on('data', d => {
    all = Buffer.concat([all, d])
    for (;;) {
      if (all.length < 6) return
      let n = all[1] & 127, p = 2
      if (n === 126) n = all.readUInt16BE(2), p = 4
      else if (n === 127) n = Number(all.readBigUInt64BE(2)), p = 10
      if (all.length < p + 4 + n) return
      const mask = all.subarray(p, p + 4), b = Buffer.from(all.subarray(p + 4, p + 4 + n)), op = all[0] & 15
      for (let i = 0; i < n; i++) b[i] ^= mask[i & 3]
      all = all.subarray(p + 4 + n)
      if (op === 8) { s.end(); return }
      if (op !== 1) continue
      const a = answer(b.toString())
      say(s, a.head ? Buffer.concat([Buffer.from(a.head + '\n'), a.bytes]) : '>' + JSON.stringify(a))
    }
  })
})
server.listen(PORT, '127.0.0.1', () => console.log(`http://localhost:${PORT}/?code=123456  or  http://localhost:${PORT}/alone`))
