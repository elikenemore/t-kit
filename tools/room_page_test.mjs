// Tests pc/room.html in a real browser, with the Room app of the firmware on the other end of a pretended cable.
//   KEEP=/tmp/k tools/screens.sh && npm i playwright-core && node tools/room_page_test.mjs /tmp/k/screens CHROME [folder for pictures]
import { spawn } from 'node:child_process'
import { createInterface } from 'node:readline'
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs'
import { pathToFileURL, fileURLToPath } from 'node:url'
import path from 'node:path'
import { createRequire } from 'node:module'
const { chromium } = createRequire(path.join(process.cwd(), 'x.js'))('playwright-core')
const [, , device, chrome, out = 'shots/page'] = process.argv
const page_ = pathToFileURL(path.join(path.dirname(fileURLToPath(import.meta.url)), '../pc/room.html')).href
mkdirSync(out, { recursive: true })
let bad = 0
const check = (ok, what) => { console.log(ok ? 'ok   ' : 'FAIL ', what); bad += !ok }

const b = await chromium.launch({ executablePath: chrome, args: ['--no-sandbox', '--disable-gpu', '--allow-file-access-from-files'] })
const errors = []
async function open(options = {}, serial = true) {
  const x = await b.newContext({ viewport: { width: 1280, height: 900 }, timezoneId: 'America/Chicago', locale: 'en-US', acceptDownloads: true, ...options }), p = await x.newPage()
  p.on('pageerror', e => errors.push(String(e)))
  p.on('console', m => { if (m.type() === 'error') errors.push(m.text()) })
  if (serial) {
    const d = spawn(device, ['talk'], { cwd: path.dirname(device) })
    p.d = d
    p.seen = []
    p.mute = false
    p.hit = () => null
    createInterface({ input: d.stdout }).on('line', l => { if (l !== '.' && !p.mute) p.evaluate(s => window.fromDevice?.(s), l + '\r\n').catch(() => {}) })
    d.stdin.on('error', () => {})
    await p.exposeFunction('toDevice', l => { p.seen.push(l.trim()); const o = p.hit(l.trim()); if (o != null) { if (o) p.evaluate(s => window.fromDevice?.(s), o); return } if (!p.mute) d.stdin.write(l) })
    p.clock_ = setInterval(() => d.stdin.write('wait 500\n'), 500)
    p.on('close', () => { clearInterval(p.clock_); d.kill() })
    await p.addInitScript(() => {
      class Port {
        async open() { if (window.busy) throw new Error('busy'); let c; this.readable = new ReadableStream({ start: k => { c = k; k.enqueue(new TextEncoder().encode('"old":1}\r\n>{"ok":true}\r\n')) }, cancel: () => { c = null } }); this.writable = new WritableStream({ write: v => window.toDevice(new TextDecoder().decode(v)) })
          // in pieces that end anywhere, like a real cable
          window.fromDevice = s => { const u = new TextEncoder().encode(s); for (let i = 0; i < u.length; i += 61) c?.enqueue(u.slice(i, i + 61)) }
          window.unplug = () => { const k = c; c = null; this.readable = null; k.error(new Error('lost')) } }
        async close() { this.readable = this.writable = null; window.portClosed = true }
      }
      Object.defineProperty(navigator, 'serial', { configurable: true, value: { requestPort: async () => new Port(), getPorts: async () => [] } })
    })
  } else await p.addInitScript(() => Object.defineProperty(navigator, 'serial', { configurable: true, value: undefined }))
  await p.goto(page_)
  return p
}
const text = (p, s) => p.locator(s).first().innerText()
const shot = (p, n, full = true) => p.screenshot({ path: path.join(out, n + '.png'), fullPage: full })

{ // connected
  const p = await open()
  await shot(p, 'start')
  await p.click('#connect2')
  await p.waitForFunction(() => document.querySelector('#state span').textContent === 'Live', null, { timeout: 20000 })
  check(p.seen.filter(l => l.startsWith('room history')).length === 12 && p.seen.filter(l => l.startsWith('room year')).length === 6, 'asks for a day, a week and a year of each value')
  await p.waitForTimeout(5500)
  check(p.seen.includes('ping'), 'stays in touch')
  const cards = await p.locator('#charts .card h3').allInnerTexts()
  check(cards.join() === 'Temperature,Humidity,Air pressure,Inside the case,Battery', 'a graph for everything that is measured: ' + cards)
  const r = await p.evaluate(() => { const l = log.points('tempC', Date.now() - DAY, Date.now()); return { n: l.length, live: log.live.length, t: now.tempC, first: l[0].v, lo: Math.min(...l.map(x => x.v)), hi: Math.max(...l.map(x => x.v)), seaming: Math.max(...l.slice(1).map((x, i) => x.t - l[i].t)) } })
  check(r.n > 300 && r.live >= 3 && r.lo > 18.5 && r.hi < 23.5 && r.seaming < 15 * 60000, 'the day is there without holes: ' + JSON.stringify(r))
  check(/^Battery\n7\d\n%\nCharging, full in/.test(await p.locator('#charts .card').last().innerText()), 'the battery too: ' + (await p.locator('#charts .card').last().innerText()).replaceAll('\n', ' '))
  check(/°F/.test(await text(p, '#charts .card .now')), 'Fahrenheit here')
  await shot(p, 'day')
  await p.hover('#charts .card svg >> nth=0', { position: { x: 300, y: 80 } })
  check((await text(p, '#tip')).split('\n').length >= 5, 'pointing shows all values at that time')
  await shot(p, 'point', false)
  await p.mouse.move(5, 5)
  await p.focus('#charts .card svg >> nth=0')
  await p.keyboard.press('ArrowLeft')
  check(await p.isVisible('#tip'), 'and so do the arrow keys')
  await p.keyboard.press('Escape')
  await p.click('[data-u=c]')
  await p.waitForTimeout(100)
  check(/°C/.test(await text(p, '#charts .card .now')), 'Celsius when asked')
  await p.click('#table')
  await p.waitForTimeout(100)
  check(await p.locator('#list tr').count() > 100, 'a table')
  const [file] = await Promise.all([p.waitForEvent('download'), p.click('#save')]), csv = readFileSync(await file.path(), 'utf8')
  writeFileSync(path.join(out, 'room.csv'), csv)
  check(/^time,tempC,humidity,hPa,caseC,battery\r\n\d{4}-\d\d-\d\d \d\d:\d\d:\d\d,\d/.test(csv) && csv.split('\r\n').length > 300, 'saves a table: ' + csv.split('\r\n').length + ' lines')
  await p.click('#table')
  await p.click('text=5 min')
  await p.waitForTimeout(300)
  await shot(p, 'live')
  await p.evaluate(() => { settle = 60 })
  await p.click('#check')
  await p.waitForFunction(() => !document.querySelector('#copy').disabled, null, { timeout: 70000 })
  const found = await p.locator('#found li').allInnerTexts()
  check(found.length >= 14 && found.filter(t => t.startsWith('look')).every(t => /clock is not set/.test(t)) && await p.isVisible('#checkup'), 'the check of the device: ' + (await text(p, '#doing')) + ' ' + found.join(' | ').replaceAll('\n', ' '))
  await shot(p, 'check')
  await p.click('#done')
  // an answer that never comes, then one that comes too late
  p.hit = l => l === 'room now' ? '' : null
  const late = await p.evaluate(() => usb.ask('room now', 300))
  p.hit = () => null
  await p.evaluate(() => fromDevice('>{"tempC":99}\r\n'))
  const next = await p.evaluate(() => usb.ask('room sensors'))
  check(late.error && next.sensors?.length === 2, 'a late answer is not taken for the next one')
  p.hit = l => l === 'room now' ? '' : null
  await p.evaluate(() => usb.ask('room now', 200))
  p.hit = () => null
  const after = await p.evaluate(async () => [(await usb.ask('room sensors', 300)).error, (await usb.ask('room sensors', 2000)).sensors?.length, usb.owed])
  check(after[1] === 2 && after[2] === 0, 'an answer that never comes costs one more, not all: ' + after)
  p.hit = l => l === 'room now' ? '!{"event":"boot"}\r\n' : null
  const boot = await p.evaluate(() => usb.ask('room now', 3000))
  p.hit = () => null
  check(/again/.test(boot.error) && (await p.evaluate(() => usb.ask('room sensors'))).sensors?.length === 2, 'it started again: goes on at once')
  await p.evaluate(() => { fromDevice('!{"event":"room","warning":"temp","tempC":30}\r\n!{broken\r\n\u0000\u0001noise\r\n') })
  await p.waitForTimeout(200)
  check(/Temperature is past/.test(await text(p, '#say')), 'a warning shows')
  await p.evaluate(() => unplug())
  await p.waitForTimeout(300)
  check(/pulled out/.test(await text(p, '#state')) && await text(p, '#connect') === 'Connect', 'pulled out: says so')
  await p.click('#connect')
  await p.waitForFunction(() => document.querySelector('#state span').textContent === 'Live', null, { timeout: 20000 })
  await p.click('#connect')
  await p.waitForTimeout(300)
  check(p.seen.includes('room stream off') && await p.evaluate(() => portClosed), 'disconnect ends the stream and frees the port')
  await p.reload()
  check(await p.locator('#charts .card').count() === 5 && await p.evaluate(() => log.coarse.tempC.size) > 90, 'it remembers after a reload')
  // someone else has the port
  await p.evaluate(() => { window.busy = true })
  await p.click('#connect')
  await p.waitForTimeout(200)
  check(/busy/.test(await text(p, '#say')), 'a busy port is explained')
  await p.context().close()
}
{ // older firmware
  const p = await open()
  p.hit = l => /^(room|battery)/.test(l) ? '>{"error":"unknown command, try help"}\r\n' : null
  await p.click('#connect2')
  await p.waitForSelector('#say:not([hidden])')
  check(/older version/.test(await text(p, '#say')), 'an older firmware is explained')
  await p.context().close()
}
{ // another browser, a saved table, a phone
  const p = await open({ viewport: { width: 390, height: 800 }, colorScheme: 'dark' }, false)
  await p.click('#connect2')
  check(/Chrome or Edge/.test(await text(p, '#say')), 'a browser without USB is explained')
  await p.setInputFiles('#file', path.join(out, 'room.csv'))
  await p.waitForSelector('#charts .card')
  await p.waitForTimeout(200)
  check(await p.locator('#charts .card').count() === 5 && /Table: room.csv/.test(await text(p, '#state')), 'opens a saved table')
  check(await p.evaluate(() => document.documentElement.scrollWidth <= innerWidth), 'nothing sticks out on a phone')
  await shot(p, 'phone_table')
  const long = ['time,tempC,humidity,hPa,co2,lux,caseC']
  for (let i = 0; i < 45000; i++) { const d = new Date(Date.UTC(2026, 9, 1) + i * 120000); long.push(d.toISOString().slice(0, 19).replace('T', ' ') + ',21.5,45,990,600,100,30') }
  await p.setInputFiles('#file', { name: 'long.csv', mimeType: 'text/csv', buffer: Buffer.from(long.join('\r\n')) })
  await p.waitForFunction(() => /long/.test(document.querySelector('#state').innerText))
  await p.waitForTimeout(300)
  check(await p.locator('#charts .card').count() === 6 && await p.evaluate(() => end > 0 && localStorage.getItem('tkit-room-past') === null), 'two months of values open, and do not mix with the own ones')
  await p.setInputFiles('#file', { name: 'x.csv', mimeType: 'text/csv', buffer: Buffer.from('a,b\n1,2') })
  await p.waitForTimeout(200)
  check(/not a table/.test(await text(p, '#say')), 'another table is refused')
  await p.context().close()
}
for (const colorScheme of ['light', 'dark']) { // a look around
  const p = await open({ colorScheme }, false)
  await p.click('#demo')
  await p.waitForTimeout(400)
  await shot(p, 'demo_' + colorScheme)
  for (const r of ['1 hour', '6 hours', '30 days', '1 year', '7 days']) { await p.click(`#ranges >> text="${r}"`); await p.waitForTimeout(150); await shot(p, 'demo_' + colorScheme + '_' + r.replace(' ', '')) }
  await p.click('text=24 hours'); await p.click('#compare'); await p.waitForTimeout(150); await shot(p, 'demo_' + colorScheme + '_compare')
  check(await p.locator('path.b').count() === 7 && /than the 24 hours before|same as the 24 hours before/.test(await p.locator('.sum').first().innerText()), 'compares with the day before: ' + (await p.locator('.sum').first().innerText()).replaceAll('\n', ' '))
  await p.click('#compare'); await p.click('text=7 days'); await p.waitForTimeout(100)
  check(await p.locator('#facts li').count() >= 4 && !/NaN|undefined|Infinity/.test(await p.locator('body').innerText()), 'what stands out: ' + (await p.locator('#facts li').allInnerTexts()).join(' | ').replaceAll('\n', ': '))
  check(await p.evaluate(() => localStorage.getItem('tkit-room-past')) === null, 'invented readings are not kept')
  await p.locator('#which >> text=Humidity').focus(); await p.waitForTimeout(2600); await p.keyboard.press('Enter'); await p.waitForTimeout(100)
  check(await p.evaluate(() => document.activeElement.textContent) === 'Humidity' && await p.evaluate(() => which) === 'humidity', 'buttons keep the focus while new values come')
  await p.click('#which >> text=CO2')
  await p.click('text=7 days')
  await p.waitForTimeout(200)
  check(/highest around \d+ [AP]M \([\d,]+ ppm\) and lowest/.test(await text(p, '#hours .sum')) && await p.locator('#grid rect').count() === 192, 'hour by hour: ' + await text(p, '#hours .sum'))
  await p.locator('#grid').scrollIntoViewIfNeeded()
  const cell_ = await p.locator('#grid rect').nth(30).boundingBox()
  await p.mouse.move(cell_.x + 5, cell_.y + 5)
  check(/ppm/.test(await text(p, '#tip')) && /6 AM/.test(await text(p, '#tip')), 'one hour of one day: ' + (await text(p, '#tip')).replaceAll('\n', ' '))
  await p.focus('#grid'); await p.keyboard.press('ArrowDown'); await p.keyboard.press('ArrowDown')
  check(await p.locator('#grid rect.on').count() === 1, 'and with the arrow keys')
  await shot(p, 'hours_' + colorScheme)
  await p.context().close()
}
{ // the reckoning
  const p = await open({}, false)
  const r = await p.evaluate(() => {
    const t0 = new Date(2026, 11, 30, 8).getTime(), l = [], at = m => t0 + m * MIN
    for (let m = 0; m <= 300; m += 2) l.push({ t: at(m), v: m < 120 ? 700 + 8 * m : 420 + (1660 - 420) * Math.exp(-3 * Math.max(0, m - 120) / 60) })
    const log1 = new Log(); log1.take('tempC', 15, [20, null, 22], at(0)); log1.take('tempC', 15, [null, 21, 23], at(0))
    const log2 = new Log(); log2.back(JSON.parse(JSON.stringify(log1.keep())))
    const bad = new Log(); for (const x of [null, 5, {}, { tempC: 3 }, { tempC: ['a', 1, 2] }, { tempC: [1.5, 2] }]) bad.back(x)
    return { a: airings(l), t: [ticks(0, 1, 4), ticks(983, 987, 4), ticks(29.3, 29.9, 4), ticks(0, 1800, 4)], keep: [...log2.coarse.tempC.values()].map(v => v[0]), none: bad.coarse.tempC.size, w: water(20, 50), n: readCsv('time,tempC\r\n2026-12-30 10:00:00,20.5\r\nrubbish\r\n2026-12-30 10:02:00,\r\n', new Log()), days: (() => { const l = new Log(); l.takeDays('tempC', { lastDay: '2026-12-30', low: [18, null, 19], high: [23, null, 24], mean: [20, null, 21] }); l.takeDays('co2', { error: 'x' }); const m = new Log(); m.backDays(JSON.parse(JSON.stringify(l.keepDays()))); m.backDays({ tempC: [[1], null, ['a', 1, 2, 3]] }); const e = +new Date(2026, 11, 30, 15); return m.points('tempC', e - 30 * DAY, e).map(p => [new Date(p.t).getDate(), p.v, p.lo, p.hi]).join('|') })(), empty: facts(new Log(), 0, DAY, null, true) }
  })
  console.log('     ', JSON.stringify(r))
  const hr = await p.evaluate(() => { const l = new Log(), to = +new Date(2027, 2, 16, 12, 0), at = (d, h, v) => l.coarse.co2.set(Math.round(+new Date(2027, 2, d, h, 15) / 900000), [v, 1, v, v]); for (const d of [13, 14, 15]) { at(d, 7, 1000 + d); at(d, 15, 500) } at(16, 7, 2000); at(16, 9, 700); const x = hourly(l, 'co2', to, 7); return [x.rows.length, x.rows[0].v[7], x.rows[1].v[7], x.usual[7], x.usual[15], x.usual[9], hourName(0), hourName(12)].join() })
  check(hr === '4,2000,1015,1260.5,500,,12 AM,12 PM', 'hours of days, also when the clocks change: ' + hr)
  check(r.a.length === 1 && Math.abs(r.a[0].perHour - 3) < 0.2, 'airing: the air is replaced three times an hour')
  check(r.keep.join() === '20,21,23' && r.none === 0 && Math.abs(r.w - 8.6) < 0.2 && r.n === 1 && !r.empty.length && r.days === '28,20,18,23|30,21,19,24', 'memory, moisture and tables')
  await p.context().close()
}
check(!errors.length, 'no errors in the page ' + errors.join(' / '))
await b.close()
console.log(bad ? bad + ' FAILED' : 'all good')
process.exit(bad ? 1 : 0)
