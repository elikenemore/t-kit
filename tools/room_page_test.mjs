// Tests pc/room.html in a real browser, with the Room app of the firmware on the other end of a pretended cable.
//   KEEP=/tmp/k tools/screens.sh && npm i playwright-core && node tools/room_page_test.mjs /tmp/k/screens CHROME [folder for pictures]
// tools/room_page_test.sh does the same in parts side by side.
import { spawn, spawnSync } from 'node:child_process'
import { createInterface } from 'node:readline'
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs'
import { pathToFileURL, fileURLToPath } from 'node:url'
import path from 'node:path'
import { createHash, randomBytes } from 'node:crypto'
import { crc32, deflateRawSync } from 'node:zlib'
import { createRequire } from 'node:module'
const { chromium } = createRequire(path.join(process.cwd(), 'x.js'))('playwright-core')
const [, , device, chrome, out = 'shots/page'] = process.argv
const part = n => !process.env.PART || process.env.PART.split(' ').includes(n)  // PART="live apps" runs only these, so several can run side by side: live apps update backup old loud table look paper math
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
    p.fast = () => d.stdin.write('wait 30000\n')  // half a minute goes by at once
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
      Object.defineProperty(navigator, 'serial', { configurable: true, value: { requestPort: async () => window.port = new Port(), getPorts: async () => window.known ? [window.port] : [] } })
    })
  } else await p.addInitScript(() => Object.defineProperty(navigator, 'serial', { configurable: true, value: undefined }))
  await p.goto(page_)
  return p
}
const text = (p, s) => p.locator(s).first().innerText()
const shot = (p, n, full = true) => p.screenshot({ path: path.join(out, n + '.png'), fullPage: full })

if (part('live')) { // connected
  const p = await open()
  await shot(p, 'start')
  await p.click('#connect2')
  await p.waitForFunction(() => document.querySelector('#state span').textContent === 'Live', null, { timeout: 20000 })
  check(p.seen.filter(l => l.startsWith('room history')).length === 14 && p.seen.filter(l => l.startsWith('room year')).length === 7, 'asks for a day, a week and a year of each value')
  await p.waitForTimeout(5500)
  check(p.seen.includes('ping'), 'stays in touch')
  const td = (await p.locator('#facts .today p').allInnerTexts()).map(t => t.replaceAll('\n', ' / '))
  check(p.seen.includes('today list') && (await p.locator('#facts li').first().innerText()).startsWith('What matters now\n') && td.some(t => /^Sun(rise|set) at \d+:\d\d [AP]M \/ Day: /.test(t)) && !td.some(t => /^(Last night|A window|Weather|Full in|Room can|No alarm|Plug)/.test(t)), 'what matters now comes first, without what is below anyway: ' + td.join(' | '))
  const lines = await p.evaluate(() => { const r = { lines: [{ id: 'night', text: 'Last night: good air, 90 of 100', level: 'fine' }, { id: 'air', text: 'It is cold in here, 58 F', more: 'Heat a little, or wear more', level: 'look' }, { id: 'unusual', text: '3.6 F colder than usual', more: 'At this time it mostly is 68 F', level: 'look' }, { id: 'warm', text: 'It gets warm while it charges', more: '43 C, 109 F. A cooler place is better', level: 'fine' }, { id: 'battery', text: 'Battery at 12%, plug it in', level: 'look' }, { id: 'battery', text: 'Full in about 2 hours', level: 'fine' }, { id: 'sensor', text: 'Plug in a small sensor', level: 'tip' }, { id: 'constructor', text: 'x', level: 'constructor' }, { text: 5 }, null] }
    return { c: todayLines(r, false, [{ name: 'Last night' }]), f: todayLines(r, true, []), old: todayLines({ error: 'unknown command, try help' }, true, []).length } })
  check(JSON.stringify(lines.c.map(x => x.text + '/' + x.more + '/' + x.level)) === JSON.stringify(['It is cold in here, 14 °C/Heat a little, or wear more/look', '2.0 °C colder than usual/At this time it mostly is 20 °C/look', 'It gets warm while it charges/43 °C. A cooler place is better/fine', 'Battery at 12%, plug it in//look', 'x//fine']) && lines.f[1].text === 'It is cold in here, 58 °F' && lines.f[2].text === '3.6 °F colder than usual' && lines.f[3].more === '109 °F. A cooler place is better' && lines.f.length === 6 && !lines.old, 'in the units of the page, nothing twice, no tips: ' + JSON.stringify(lines.c.map(x => x.text)))
  await p.evaluate(() => { window.was = todays; todays = { lines: [{ id: 'alarm', text: 'Alarm at 6:45 AM: plug it in', more: 'The battery may be empty before that', level: 'look' }, { id: 'stuffy', text: 'The air is very stuffy, 2130 ppm', more: 'Open a window now', level: 'bad' }, { id: 'sun', text: 'Sunset at 5:04 PM', more: 'Day: 31 seconds longer than yesterday', level: 'fine' }, { id: 'moon', text: 'Full moon today', more: 'It lights the whole night', level: 'fine' }, { id: 'warm', text: 'It gets warm while it charges', more: '43 C, 109 F. A cooler place is better', level: 'look' }, { id: 'timer', text: 'Timer: 4:12 left', level: 'fine' }] }; draw() })
  await p.waitForFunction(() => document.querySelectorAll('.today p').length === 5)
  await shot(p, 'today', false)
  await p.evaluate(() => { todays = window.was; draw() })
  const nt = await p.locator('#facts li:not(.today)').first().innerText()
  check(/^(Last night|Tonight so far)\n(Good|Fair|Poor) air, \d+ of 100, from \d+:\d\d [AP]M to \d+:\d\d [AP]M: \d+ to \d+ °F, \d+ to \d+%\. [A-Z]/.test(nt), 'last night: ' + nt.replace('\n', ' '))
  const cards = await p.locator('#charts .card h3').allInnerTexts()
  check(cards.join() === 'Temperature,Humidity,Air pressure,Inside the case,Battery', 'a graph for everything that is measured: ' + cards)
  const r = await p.evaluate(() => { const l = log.points('tempC', Date.now() - DAY, Date.now()); return { n: l.length, live: log.live.length, t: now.tempC, first: l[0].v, lo: Math.min(...l.map(x => x.v)), hi: Math.max(...l.map(x => x.v)), seaming: Math.max(...l.slice(1).map((x, i) => x.t - l[i].t)) } })
  check(r.n > 300 && r.live >= 3 && r.lo > 18.5 && r.hi < 23.5 && r.seaming < 15 * 60000, 'the day is there without holes: ' + JSON.stringify(r))
  check(/^Battery\n7\d\n%\nCharging, full in/.test(await p.locator('#charts .card').last().innerText()), 'the battery too: ' + (await p.locator('#charts .card').last().innerText()).replaceAll('\n', ' '))
  await p.waitForSelector('.long:not([hidden])')
  check(await p.locator('.long').evaluate(e => !e.open && e.closest('.card').querySelector('h3').textContent.startsWith('Battery')), 'the long record of the battery is there, and closed')
  await p.evaluate(() => { usb.asked = usb.ask; usb.ask = async l => l === 'battery charges' ? { charges: [{ start: 1798600000, out: 1798610000, from: 22, to: 100, minutes: 150, full: true, warmC: 35 }, { out: 1798400000, from: 40, to: 90, asleep: true }, { from: 'x' }, null], facts: ['It gets warm while it charges. Up to 43 C, 109 F the last times.', 5] } : l === 'battery days' ? { lastDay: '2026-12-30', designMah: 1300, fullMah: [1290, null, ...Array(98).fill(1270), 1250], aging: ['It lost about 3% in 3 months', 'At this pace about 11% in a year'] } : usb.asked(l) })
  await p.evaluate(async () => long.has(await usb.ask('battery days'), await usb.ask('battery charges')))
  await p.click('.long summary')
  const lng = (await text(p, '.long')).replace(/\s+/g, ' ')
  check(/gets warm while it charges\. Up to 109 °F the last/.test(lng) && /3% in 3 months\. At this pace about 11% in a year\./.test(lng) && /22 to 100% 2\.5 hours 95 °F/.test(lng) && await p.locator('.long tr').count() === 3 && await p.locator('.long svg path').count() === 1, 'what is in it: ' + lng)
  await p.locator('.long').scrollIntoViewIfNeeded(); await shot(p, 'battery_long')
  await p.click('[data-u=c]'); await p.waitForTimeout(100)
  check(await p.locator('.long').evaluate(e => e.open) && /43 °C the last.*35 °C/.test((await text(p, '.long')).replace(/\s+/g, ' ')), 'it stays open, in Celsius too')
  await p.click('[data-u=f]'); await p.click('.long summary')
  await p.evaluate(() => long.has({ error: 'unknown battery command' }, { error: 'unknown battery command' }))
  check(!await p.isVisible('.long'), 'an older version does not know it: nothing shows')
  await p.evaluate(async () => { usb.ask = usb.asked; long.has(await usb.ask('battery days'), await usb.ask('battery charges')) })
  check(await p.isVisible('.long summary'), 'and the real one: ' + JSON.stringify(await p.evaluate(() => [long.d?.lastDay, long.d?.fullMah.length, long.c?.charges.length])))
  check(/°F/.test(await text(p, '#charts .card .now')), 'Fahrenheit here')
  const clock = p.seen.find(l => l.startsWith('time ')), shown = await p.locator('#facts li', { hasText: /^Window/ }).innerText()
  const open_ = await p.evaluate(() => { const l = log.points('tempC', Date.now() - DAY, Date.now()); let at = l[0].t, most = 0; for (let i = 15; i < l.length; i++) if (l[i - 15].v - l[i].v > most) { most = l[i - 15].v - l[i].v; at = l[i].t } return new Date(at).getHours() })
  const said = /open from (\d+):\d\d(?: ([AP]M))? to \d+:\d\d ([AP]M)/.exec(shown), hour = said ? said[1] % 12 + ((said[2] || said[3]) === 'PM' ? 12 : 0) : -1
  check(/^time \d{10} CST6CDT,M3\.2\.0,M11\.1\.0$/.test(clock) && Math.abs(clock.split(' ')[1] - Date.now() / 1000) < 60, 'sets the clock and the time zone: ' + clock)
  check(Math.abs(hour - open_) <= 1 || Math.abs(hour - open_) >= 23, `the T-Embed and the graph mean the same hour: ${shown.replace('\n', ' ')} The graph falls at ${open_} o'clock`)
  await p.evaluate(() => { window.real = Storage.prototype.setItem; Storage.prototype.setItem = () => { throw new Error('full') }; unkept = true; keep(); draw() })
  const foot = s => p.waitForFunction(s => document.querySelector('#foot').textContent.includes(s), s, { timeout: 3000 }).then(() => true, () => false)  // it draws a moment later
  check(await foot('no space left'), 'says when the browser has no room for more')
  await p.evaluate(() => { Storage.prototype.setItem = window.real; keep(); draw() })
  check(await foot('keeps what it saw'), 'and when it has again')
  check(await text(p, '#say') === 'The clock of the T-Embed was wrong. It goes by this computer now.', 'says so when the clock was wrong')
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
  const wind = () => p.locator('#facts li', { hasText: 'A window' }).allInnerTexts().then(l => l.join('|').replaceAll('\n', ' '))
  const inC = await wind()
  await p.click('[data-u=f]')
  await p.waitForTimeout(100)
  const inF = await wind(), own = await p.evaluate(() => { const w = windowOf(log, Date.now()); return { ...w, words: windowWords(w, Date.now(), true), table: facts(log, Date.now() - DAY, Date.now(), null, false).find(x => x.name === 'Window')?.text, none: windowTold({ facts: [{ what: 'Mostly fresh air' }] }, true), old: windowTold({ error: 'unknown' }, true) } })
  check(/^Window A window was open from \d.* to \d+:\d\d [AP]M\. It got 5 °F colder in 40 minutes\.$/.test(inF) && /It got 2\.\d °C colder in 40 minutes/.test(inC), 'a window was open, from the T-Embed: ' + inF + ' / ' + inC)
  check(/^A window was open from .* to .*\. It got 5 °F colder in (38|40|42) minutes\.$/.test(own.words) && /°C colder/.test(own.table) && own.none === '' && own.old === undefined, 'the page finds the same one in the graph: ' + own.words + ' / ' + own.table)
  await p.click('text=1 hour'); await p.waitForTimeout(100)
  check(/A window was open/.test(await wind()), 'also said with shorter graphs')
  await p.click('#ranges >> text=24 hours')
  await p.click('[data-u=c]')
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
if (part('apps')) { // the apps that somebody made
  const p = await open()
  const told = (re, ms = 15000) => p.waitForFunction(s => new RegExp(s).test(document.querySelector('#mineSay').textContent), re, { timeout: ms }).then(() => true, async () => { console.log('      it says: ' + (await text(p, '#mineSay')) + ' / ' + (await p.innerText('#mineAdds')).replaceAll('\n', ' ')); return false })
  const has = () => p.evaluate(async () => (await usb.ask('script list')).scripts.map(a => a.id).join())
  const file = (name, s) => ({ name, mimeType: 'text/plain', buffer: Buffer.from(s) }), row = t => p.locator('#mineList li', { hasText: t }), idle = () => p.waitForFunction(() => !working)
  const saved = async sel => { const [d] = await Promise.all([p.waitForEvent('download'), typeof sel === 'string' ? p.click(sel) : sel.click()]); await idle(); return { name: d.suggestedFilename(), bytes: readFileSync(await d.path()) } }
  const live = async () => { await p.click('#connect'); await p.waitForFunction(() => document.querySelector('#state span').textContent === 'Live', null, { timeout: 20000 }); await idle() }
  check(!await p.isVisible('#mineOpen'), 'apps: no button before it is connected')
  await p.click('#connect2')
  await p.waitForFunction(() => document.querySelector('#state span').textContent === 'Live', null, { timeout: 20000 })
  await p.click('#mineOpen')
  await idle()
  check(/no apps of yours/.test(await text(p, '#mineNone')) && await p.getAttribute('#mineAll', 'aria-disabled') === 'false', 'apps: none yet')
  // examples, and one with letters of all kinds that is longer than some pieces
  const own = '-- title: Grüße\n-- about: Zählt, wie oft du sie öffnest\n-- color: #22aa88\n-- commands: count\nlocal n = store.get("n", 0) + 1\nstore.set("n", n) store.set("wörter", {"é", "日本", "🙂"})\nfunction draw() screen.clear() screen.text("Ä " .. n, 10, 40) end\nfunction command(v) if v == "count" then return n end end\n' + Array.from({ length: 160 }, (_, i) => `-- ${i} ${'žluťoučký 日本語 🙂 '.repeat(1 + i % 3)}\r\n`).join('')
  const ex = path.join(path.dirname(fileURLToPath(import.meta.url)), '../examples')
  const before = await p.evaluate(() => log.live.length), began = Date.now()
  await p.setInputFiles('#luaFile', [...['focus.lua', 'barometer.lua'].map(n => file(n, readFileSync(path.join(ex, n)))), file('gruss.lua', own)])
  check(await told('^Added ') && await has() === 'barometer,focus,gruss', 'apps: adds three: ' + await text(p, '#mineSay') + ' ' + await has())
  check(p.seen.filter(l => l.startsWith('file write')).every(l => l.length <= 4000 && l.startsWith('file write /new.lua ')) && p.seen.filter(l => /^file write \/new.lua [1-9]/.test(l)).length > 3, 'apps: in pieces that fit a line')
  check(await row('Barometer').locator('button').count() >= 3 && /old dial with a needle/.test(await row('Barometer').innerText()) && /read \| mark/.test(await row('Barometer').innerText()), 'apps: a row with title, words and commands: ' + (await row('Barometer').innerText()).replaceAll('\n', ' '))
  const one = await saved(row('gruss').getByRole('button', { name: 'Save a copy' }))
  check(one.name === 'gruss.lua' && one.bytes.equals(Buffer.from(own)), `apps: a copy is the same to the byte, ${one.bytes.length} bytes`)
  await shot(p, 'apps')
  // open it, so that it saves something
  await row('gruss').getByRole('button', { name: 'Open' }).click()
  check(await told('on the screen of the T-Embed') && (await p.evaluate(() => usb.ask('info'))).app === 'gruss', 'apps: opens one')
  await p.waitForTimeout(500)
  check((await p.evaluate(() => usb.ask('gruss count'))).result === 1, 'apps: and it runs')
  await p.evaluate(() => usb.ask('home'))
  const values = await p.evaluate(async () => new TextDecoder().decode(await get(usb, '/apps/gruss.json')))
  check(JSON.parse(values).n === 1, 'apps: it saved ' + values)
  // names that do not work, mistakes, and one that is there already
  const [chooser] = await Promise.all([p.waitForEvent('filechooser'), p.click('#mineAdd')])
  await chooser.setFiles([file('Über Tee (1).lua', '-- title: Tee\n'), file('broken.lua', 'local a = 1\nif a then\n  print("x"\nend\n'), file('focus.lua', '-- title: Focus 2\n'), file('room.lua', 'x = 1'), file('empty.lua', ' '), file('bytes.lua', [0x78, 0xff, 0xfe])])
  await p.waitForFunction(() => adds.length === 6 && !adds.some(e => e.state === 'go') && !working)
  const wait = await p.locator('#mineAdds li').allInnerTexts()
  console.log('      ' + wait.join(' | ').replaceAll('\n', ' '))
  check(wait.length === 6 && /mistake in line 4: '\)' expected \(to close '\(' at line 3\)/.test(wait[1]) && /already on the T-Embed/.test(wait[2]) && /name of something/.test(wait[3]) && /empty/.test(wait[4]) && /text file/.test(wait[5]), 'apps: says what is wrong with each')
  check(await p.locator('#mineAdds input').first().inputValue() === 'uber-tee' && await p.locator('#mineAdds input').nth(1).inputValue() === 'my-room' && await p.evaluate(() => document.activeElement.value) === 'uber-tee', 'apps: offers names that work, ready to type')
  await shot(p, 'apps_questions')
  await p.setViewportSize({ width: 390, height: 800 })
  check(await p.evaluate(() => document.documentElement.scrollWidth <= innerWidth), 'apps: nothing sticks out on a phone, with questions too')
  await shot(p, 'apps_phone')
  await p.emulateMedia({ colorScheme: 'dark' })
  await shot(p, 'apps_phone_dark')
  await p.setViewportSize({ width: 1280, height: 900 })
  await shot(p, 'apps_dark')
  await p.locator('#mineAdds input').first().fill('Nope!')
  await p.keyboard.press('Enter')
  check(/doesn't work/.test(await text(p, '#mineAdds li')) && await has() === 'barometer,focus,gruss', 'apps: checks a typed name too')
  await p.keyboard.press('ControlOrMeta+a'); await p.keyboard.type('tee'); await p.keyboard.press('Enter')
  check(await told('^Added Tee') && await has() === 'barometer,focus,gruss,tee', 'apps: added with another name: ' + await has())
  const size = () => p.evaluate(async () => (await get(usb, '/apps/focus.lua')).length)
  check(await size() > 1000, 'apps: nothing is replaced before the answer')
  await p.locator('#mineAdds').getByRole('button', { name: 'Replace focus' }).dblclick()
  check(await told('^Added Focus 2') && await size() === 18, 'apps: replaced after it, also with a double click')
  for (const n of ['Okay broken.lua', 'Skip room.lua', 'Okay empty.lua', 'Okay bytes.lua']) await p.getByRole('button', { name: n }).click()
  check(await p.locator('#mineAdds li').count() === 0 && await p.evaluate(() => document.activeElement.id) === 'mineAdd', 'apps: no questions left, the focus stays in the panel')
  // dropped on the page
  await p.evaluate(() => { const d = new DataTransfer(); d.items.add(new File(['-- title: Dropped\n'], 'dropped.lua')); document.dispatchEvent(new DragEvent('drop', { dataTransfer: d, bubbles: true, cancelable: true })) })
  check(await told('^Added Dropped'), 'apps: dropped on the page')
  // all in one file
  const all = await saved('#mineAll'), j = JSON.parse(all.bytes)
  check(/^T-Embed backup \d{4}-\d\d-\d\d\.json$/.test(all.name) && j.version === 1 && !isNaN(new Date(j.date)) && j.apps.length === 5 && j.apps.find(a => a.id === 'gruss').source === own && j.apps.find(a => a.id === 'gruss').saved === values && !('saved' in j.apps.find(a => a.id === 'tee')), 'apps: a copy of all: ' + await text(p, '#mineSay'))
  // remove asks once
  await row('gruss').getByRole('button', { name: 'Remove' }).click()
  check(/values it saved go too/.test(await row('gruss').innerText()) && await p.evaluate(() => document.activeElement.textContent) === 'Keep it', 'apps: asks before it removes')
  await shot(p, 'apps_remove_dark')
  await p.keyboard.press('Escape')
  check(await p.evaluate(() => document.activeElement.textContent) === 'Remove' && /gruss/.test(await has()), 'apps: Escape keeps it')
  for (const n of ['gruss', 'tee']) { await row(n).getByRole('button', { name: 'Remove' }).click(); await row(n).getByRole('button', { name: 'Remove it' }).dblclick(); await idle(); await p.waitForTimeout(50) }
  check(await has() === 'barometer,dropped,focus' && await p.evaluate(() => get(usb, '/apps/gruss.json')) === null && await p.evaluate(() => $('#mine').contains(document.activeElement)), 'apps: removed with its values')
  // and back
  await p.setInputFiles('#copyFile', { name: 'c.json', mimeType: 'application/json', buffer: all.bytes })
  await p.waitForSelector('#mineCopy:not([hidden])')
  const ticks = await p.locator('#mineCopy li').evaluateAll(l => l.map(x => x.innerText.replace(/\n/g, ' ') + ' ' + x.querySelector('input').checked))
  check(ticks.length === 8 && ticks.filter(t => t.endsWith('true')).length === 2 && ticks.filter(t => /Replaces/.test(t)).every(t => t.endsWith('false')) && /^Settings /.test(ticks[0]) && /^History of Room /.test(ticks[1]) && /^History of the battery /.test(ticks[2]) && await text(p, '#copyBack') === 'Bring back 2', 'apps: shows what is in the copy: ' + ticks.join(' | '))
  await shot(p, 'apps_back_dark')
  await p.emulateMedia({ colorScheme: 'light' })
  await shot(p, 'apps_back')
  await p.setViewportSize({ width: 390, height: 800 })
  check(await p.evaluate(() => document.documentElement.scrollWidth <= innerWidth), 'apps: the copy fits a phone')
  await shot(p, 'apps_back_phone')
  await p.setViewportSize({ width: 1280, height: 900 })
  const from = p.seen.length
  await p.click('#copyBack')
  check(await told('^Brought back 2 apps') && await has() === 'barometer,dropped,focus,gruss,tee' && await p.evaluate(async () => new TextDecoder().decode(await get(usb, '/apps/gruss.json'))) === values && await p.evaluate(async () => new TextDecoder().decode(await get(usb, '/apps/gruss.lua'))) === own, 'apps: back, with the values')
  await row('gruss').getByRole('button', { name: 'Open' }).click()
  await told('on the screen')
  await p.waitForTimeout(500)
  check((await p.evaluate(() => usb.ask('gruss count'))).result === 2, 'apps: and it goes on counting')
  // over itself while it is open: its own values must not win
  await p.setInputFiles('#copyFile', { name: 'c.json', mimeType: 'application/json', buffer: all.bytes })
  await p.locator('#mineCopy li', { hasText: 'gruss' }).locator('input').check()
  await p.click('#copyBack')
  check(await told('^Brought back 1 app') && await p.evaluate(async () => new TextDecoder().decode(await get(usb, '/apps/gruss.json'))) === values, 'apps: also over one that is open')
  // files that are something else
  const say = async (name, s) => { await p.setInputFiles('#copyFile', { name, mimeType: 'application/json', buffer: Buffer.from(s) }); await p.waitForTimeout(200); return text(p, '#mineSay') }
  const half = all.bytes.toString().slice(0, 900), good = { id: 'fine', source: 'x = 1' }, mix = l => JSON.stringify({ what: 'T-Embed apps', version: 1, date: 'yesterday', apps: l })
  check(/damaged/.test(await say('a.json', half)) && /not a backup/.test(await say('a.json', 'null')) && /not a backup/.test(await say('a.json', '{"apps":[]}')) && /newer/.test(await say('a.json', mix([]).replace('1', '2'))) && /nothing in that file/.test(await say('a.json', mix([{ id: '../room', source: 'x' }]))) && !await p.isVisible('#mineCopy'), 'apps: damaged and foreign files are refused')
  await say('a.json', mix([good, good, null, 5, { id: '../../tuya', source: 'x' }, { id: 'set', source: 'x' }, { id: 'a', source: 5 }, { id: 'b', source: '' }, { id: 'c', source: 'x', saved: '[1]' }, { id: 'd', source: 'x', saved: {} }, { id: 'e', source: 'x', saved: '{"a":' }, { id: 'html', source: '-- title: <img src=x onerror=alert(1)>\nx = (' }]))
  check(await p.locator('#mineCopy li').count() === 2 && /10 things in this file are damaged/.test(await text(p, '#mineCopy .note')) && await p.locator('#mineCopy img').count() === 0, 'apps: only the good ones of a doubtful file: ' + (await text(p, '#mineCopy')).replaceAll('\n', ' '))
  await p.click('#copyBack')
  check(await told('Brought back 1 app\\. 1 app didn') && /line 2/.test(await text(p, '#mineCopy li >> nth=1')), 'apps: one with a mistake does not stop the others')
  await p.click('#copyNo')
  // an answer that gets lost, then the whole cable
  let lost = 0
  p.hit = l => /^file write \/new.lua 2400 /.test(l) && !lost++ ? '' : null
  await p.evaluate(() => { const a = usb.ask; usb.ask = function (l, ms) { return a.call(this, l, l.startsWith('file write') ? 400 : ms) } })
  await p.setInputFiles('#luaFile', file('long.lua', own))
  check(await told('^Added ') && lost > 1 && await p.evaluate(async () => new TextDecoder().decode(await get(usb, '/apps/long.lua'))) === own, 'apps: a lost piece is sent again')
  p.hit = l => { if (/^file write \/new.lua 4800 /.test(l)) { p.hit = () => ''; p.evaluate(() => unplug()); return '' } return null }
  await p.setInputFiles('#luaFile', file('pulled.lua', own))
  await p.waitForFunction(() => /pulled out/.test(document.querySelector('#state').innerText))
  await idle()
  check(/isn't connected/.test(await text(p, '#mineSay')) && /isn't on the T-Embed yet/.test(await text(p, '#mineAdds')) && await p.isVisible('#mine'), 'apps: pulled out in the middle: ' + (await text(p, '#mineAdds')).replaceAll('\n', ' '))
  await shot(p, 'apps_pulled')
  p.hit = () => null
  await live()
  check(!/pulled/.test(await has()) && /long/.test(await has()), 'apps: nothing half is left')
  await p.getByRole('button', { name: 'Try pulled.lua again' }).click()
  check(await told('^Added ') && await p.evaluate(async () => new TextDecoder().decode(await get(usb, '/apps/pulled.lua'))) === own, 'apps: goes on after the cable is back')
  p.hit = l => l === 'script list' ? '>{"error":"unknown command, try help"}\r\n' : null
  await p.click('#mineDone')
  check(!await p.isVisible('#mine') && await p.evaluate(() => document.activeElement.id) === 'mineOpen', 'apps: closes')
  await p.click('#mineOpen')
  check(await told('older version'), 'apps: an older firmware is explained')
  p.hit = () => null
  const touched = [...new Set(p.seen.filter(l => /^(file|script)/.test(l)).map(l => l.split(' ')).map(l => l[0] === 'file' ? l[2] : l[3]).filter(Boolean))]
  check(touched.every(f => /^\/(new\.lua|room\.bin|year\.bin|battery\.bin|apps\/[a-z][a-z0-9_-]*\.(lua|json))$/.test(f)) && !p.seen.some(l => /^file (write|remove) \/(room|year|battery)/.test(l)), 'apps: touches only its own files: ' + touched.join(' '))
  const s = await p.evaluate(() => ({ n: log.live.length, ids: ['Tea Timer.lua', '2048.lua', 'set.lua', '日本.lua', 'A very long name for an app.lua', 'x_y-1.LUA'].map(idFrom) }))
  check(s.n - before >= (Date.now() - began) / 1000 / 2 * 0.6, `apps: new values kept coming: ${s.n - before} in ${Math.round((Date.now() - began) / 1000)} s`)
  check(s.ids.join() === 'tea-timer,my-2048,my-set,my-app,a-very-long-name-for,x_y-1', 'apps: names from files: ' + s.ids)
  await p.context().close()
}
// Something with the form of a firmware for this device
function image(version, size = 300000, more = {}) {
  const b = randomBytes(size - size % 16)
  b.fill(0, 0, 288)
  b.set([0xe9, 1, 2, 0x4f]); b[12] = 9; b[23] = 1
  b.writeUInt32LE(b.length - 32 - 32 - 16, 28)
  b.set([0x32, 0x54, 0xcd, 0xab], 32)
  b.write(more.old ? 'T-Kit\0' + 'for the T-Embed CC1101\0' : more.other ? 'Some other firmware\0' : `T-Kit ${version} for the T-Embed CC1101${more.made ? ', made ' + more.made : ''}\0`, 5000, 'latin1')
  return b
}
function zip(name, data, how = 8) {
  const part = how ? deflateRawSync(data) : data, n = Buffer.from(name), l = Buffer.alloc(30), c = Buffer.alloc(46), e = Buffer.alloc(22)
  l.writeUInt32LE(0x04034b50); l.writeUInt16LE(how, 8); l.writeUInt16LE(n.length, 26)
  c.writeUInt32LE(0x02014b50); c.writeUInt16LE(how, 10); c.writeUInt32LE(crc32(data), 16); c.writeUInt32LE(part.length, 20); c.writeUInt32LE(data.length, 24); c.writeUInt16LE(n.length, 28)
  e.writeUInt32LE(0x06054b50); e.writeUInt16LE(1, 10); e.writeUInt32LE(46 + n.length, 12); e.writeUInt32LE(30 + n.length + part.length, 16)
  return Buffer.concat([l, n, part, c, n, e])
}
if (part('update')) { // a new version
  const p = await open(), live = () => p.waitForFunction(() => document.querySelector('#state span').textContent === 'Live', null, { timeout: 20000 })
  const told = (re, ms = 30000) => p.waitForFunction(s => new RegExp(s).test(document.querySelector('#freshSay').textContent), re, { timeout: ms }).then(() => true, async () => { console.log('      it says: ' + await text(p, '#freshSay')); return false })
  const pick = (name, b) => p.setInputFiles('#freshFile', { name, mimeType: 'application/octet-stream', buffer: b }), idle = () => p.waitForFunction(() => !sending && !working)
  const sums = await p.evaluate(l => l.map(s => md5(Uint8Array.from(atob(s), c => c.charCodeAt(0)))), [0, 1, 55, 56, 57, 63, 64, 65, 1000, 77777].map(n => Buffer.alloc(n, 'aé\xff', 'latin1').toString('base64')))
  check(sums.every((s, i) => s === createHash('md5').update(Buffer.alloc([0, 1, 55, 56, 57, 63, 64, 65, 1000, 77777][i], 'aé\xff', 'latin1')).digest('hex')), 'update: the MD5 is right for files of any length')
  await p.click('#connect2')
  await live()
  await p.click('#freshOpen')
  await p.waitForFunction(() => /runs on it now/.test(document.querySelector('#freshNow').textContent))
  const about = await p.evaluate(() => usb.ask('info')), first = about.version, d_ = new Date(about.made + ' UTC'), here = o => d_.toLocaleString('en-US', { timeZone: 'America/Chicago', ...o })
  const made = { month: here({ month: 'long' }), day: here({ day: 'numeric' }), time: here({ hour: 'numeric', minute: '2-digit' }) }
  check(await text(p, '#freshNow') === `Version ${first}, made ${made.month} ${made.day} at ${made.time}, runs on it now.` && !await p.isVisible('#freshGo') && await p.evaluate(() => document.activeElement.id) === 'freshName', 'update: says which version it has')
  await shot(p, 'update')
  const good = image('2.6.0'), chip = image('2.6.0'), full = image('2.6.0'), cut = good.subarray(0, 250000)
  chip[12] = 5; full[32] = 0; full.set([0xaa, 0x50], 0x8000)
  for (const [name, b, re] of [['a.txt', Buffer.from('hello'), 'not a firmware'], ['empty.bin', Buffer.alloc(0), 'not a firmware'], ['photo.bin', randomBytes(300000).fill(7, 0, 1), 'not a firmware'], ['c3.bin', chip, 'another device'], ['tkit-full.bin', full, 'setting up a new device'], ['cut.bin', cut, 'not complete'], ['other.bin', image('', 300000, { other: true }), 'not T-Kit'], ['x.zip', zip('readme.txt', good), 'no firmware.bin in that zip'], ['cut.zip', zip('firmware.bin', good).subarray(0, 200000), 'no firmware.bin in that zip']]) {
    await pick(name, b)
    check(await told(re, 5000) && !await p.isVisible('#freshGo'), `update: refuses ${name}: ${await text(p, '#freshSay')}`)
  }
  await shot(p, 'update_wrong')
  check(!p.seen.some(l => l.startsWith('update')), 'update: none of these was sent')
  await pick('old.bin', image('', 300000, { old: true }))
  check(await told('older version than the one on it', 5000) && await text(p, '#freshGo') === 'Install it', 'update: an old one: ' + await text(p, '#freshSay'))
  await pick('old.bin', image('2.0.9'))
  check(await told('older version than the one on it', 5000) && await text(p, '#freshGo') === 'Install 2.0.9', 'update: an older one')
  await pick('old.bin', image(first))
  check(await told('the same number', 5000), 'update: the same one')
  for (const [made, re] of [[about.made, 'the one on it already'], ['Feb  3 2025 08:09:10', 'made February 3 at 2:09 AM\\. The one on it was made later'], ['Feb  3 2035 08:09:10', 'made February 3 at 2:09 AM\\. It takes']]) {
    await pick('firmware.bin', image(first, 300000, { made }))
    check(await told(re, 5000), 'update: the same number, but ' + await text(p, '#freshSay'))
  }
  for (const how of [0, 8]) { await pick('firmware.zip', zip('dist/firmware.bin', good, how)); check(await told('^firmware.zip is T-Kit 2.6.0\\. It takes', 5000) && await p.evaluate(() => fresh.sum) === createHash('md5').update(good).digest('hex'), 'update: out of a zip, ' + (how ? 'packed' : 'as it is')) }
  await pick('firmware.bin', good)
  check(await told('^firmware.bin is T-Kit 2.6.0\\. It takes about a minute\\. Don\'t pull', 5000) && await p.evaluate(() => document.activeElement.id) === 'freshGo', 'update: a good file: ' + await text(p, '#freshSay'))
  await shot(p, 'update_ready')
  await p.setViewportSize({ width: 390, height: 800 })
  check(await p.evaluate(() => document.documentElement.scrollWidth <= innerWidth), 'update: fits a phone')
  await p.emulateMedia({ colorScheme: 'dark' })
  await shot(p, 'update_phone_dark')
  await p.emulateMedia({ colorScheme: 'light' })
  await p.setViewportSize({ width: 1280, height: 900 })
  // stopped in the middle
  let n = 0
  p.hit = l => { if (/^update \d/.test(l) && ++n === 30) p.evaluate(() => { document.querySelector('#freshStop').click() }); return null }
  await p.click('#freshGo')
  check(await told('^Stopped\\. The old version stays') && p.seen.includes('update stop') && (await p.evaluate(() => usb.ask('update end'))).error === 'no update is running', 'update: stopped by hand')
  await idle()
  // pieces and answers that get lost
  await p.evaluate(() => { const a = usb.ask; usb.ask = function (l, ms) { return a.call(this, l, /^update \d/.test(l) ? 400 : ms) } })
  const miss = new Set([5, 20, 21, 60]), gone = new Set([10, 40])
  n = 0
  p.hit = l => { if (!/^update \d/.test(l)) return null; n++; if (miss.has(n)) return ''; if (gone.has(n)) { p.mute = true; p.d.stdin.write(l + '\n'); setTimeout(() => { p.mute = false }, 200); return '' } if (n === 30) return '>{"error":"that is not base64"}\r\n'; if (n === 50) { p.evaluate(() => setTimeout(() => window.shotNow = 1, 0)) } return null }
  await p.click('#freshGo')
  await p.waitForFunction(() => document.querySelector('#freshBar').value > 0.4)
  check(await p.isVisible('#freshStop') && !await p.isVisible('#freshPick') && await p.isDisabled('#check') && await p.getAttribute('#mineOpen', 'aria-disabled') !== 'true' && /Don't pull the cable out/.test(await text(p, '#freshSay')), 'update: shows how far it is: ' + await text(p, '#freshSay'))
  await shot(p, 'update_sending')
  check(await told('^Version 2.6.0 started\\. It has to run for \\d+ more seconds', 60000), 'update: sent, although some was lost: ' + await text(p, '#freshSay') + ` (${p.seen.filter(l => /^update \d/.test(l)).length} pieces)`)
  await shot(p, 'update_started')
  p.hit = () => null
  p.fast()
  check(await told('^Done\\. Version 2.6.0, made .*, runs now') && /^Version 2.6.0, made .* runs on it now\.$/.test(await text(p, '#freshNow')), 'update: done')
  await idle()
  check((await p.evaluate(() => usb.ask('info'))).slot === 'app1' && await p.isVisible('#charts .card') && await p.evaluate(() => usb.ask('room history temp 24')).then(r => r.values.filter(v => v != null).length > 600), 'update: the history is still there')
  await shot(p, 'update_done')
  // the connection goes away with the restart, and comes back a little later
  p.hit = l => l === 'update end' ? (p.d.stdin.write(l + '\n'), setTimeout(() => p.evaluate(() => unplug()), 30), setTimeout(() => p.evaluate(() => { known = true }), 2500), '') : null
  await pick('firmware.bin', image('2.7.0'))
  await told('^firmware.bin is T-Kit 2.7.0')
  await p.click('#freshGo')
  check(await told('^Version 2.7.0 started', 40000), 'update: it was away for a moment: ' + await text(p, '#freshSay'))
  p.fast()
  check(await told('^Done\\. Version 2.7.0, made .*, runs now') && await p.evaluate(() => document.querySelector('#say').hidden), 'update: connected again by itself')
  await idle()
  p.hit = () => null
  // one that does not start: the old one comes back
  await pick('firmware.bin', image('9.9.9'))
  await told('^firmware.bin is T-Kit 9.9.9')
  await p.click('#freshGo')
  check(await told('did not start well, so the T-Embed went back to', 40000), 'update: a bad one: ' + await text(p, '#freshSay'))
  await idle()
  // damaged on the way
  await pick('firmware.bin', image('3.0.0'))
  await told('3.0.0')
  await p.evaluate(() => { fresh.b = fresh.b.slice(); fresh.b[200000] ^= 1 })
  await p.click('#freshGo')
  check(await told('It arrived damaged, so the old version stays'), 'update: damaged on the way')
  await idle()
  // refused, silent, pulled out
  await pick('firmware.bin', image('3.0.0'))
  p.hit = l => l.startsWith('update begin') ? '>{"error":"the battery is too low, charge it to 20% first"}\r\n' : null
  await p.click('#freshGo')
  check(await told('^The battery is too low'), 'update: ' + await text(p, '#freshSay'))
  p.hit = l => l.startsWith('update begin') ? '>{"error":"unknown command, try help"}\r\n' : null
  await p.click('#freshGo')
  check(await told('can\'t be updated from here yet'), 'update: an old version that does not know this')
  await p.evaluate(() => { const a = usb.ask; usb.ask = function (l, ms) { return a.call(this, l, /^update/.test(l) ? 200 : ms) } })
  p.hit = l => /^update [1-9]/.test(l) ? '' : null
  await p.click('#freshGo')
  check(await told('Too much gets lost'), 'update: gives up when nothing arrives any more')
  await idle()
  n = 0
  p.hit = l => { if (/^update \d/.test(l) && ++n === 40) { p.evaluate(() => { known = false; unplug() }); return '' } return null }
  await p.click('#freshGo')
  check(await told('The cable came out before it was done, so the old version stays'), 'update: pulled out: ' + await text(p, '#freshSay'))
  await idle()
  check(await p.isVisible('#freshGo') && await p.getAttribute('#freshGo', 'aria-disabled') === 'true' && /isn't connected/.test(await text(p, '#freshNow')), 'update: and waits for the cable')
  await shot(p, 'update_pulled')
  p.hit = () => null
  await p.click('#connect')
  await live()
  await p.click('#freshGo')
  check(await told('^Version 3.0.0 started', 40000), 'update: then goes on')
  p.fast()
  check(await told('^Done\\. Version 3.0.0, made .*, runs now'), 'update: done after all')
  await idle()
  await p.evaluate(() => { beat = 20 })
  p.hit = l => l === 'update end' ? (p.evaluate(() => { known = false; unplug() }), '') : null
  await pick('firmware.bin', image('3.1.0'))
  await told('3.1.0')
  await p.click('#freshGo')
  check(await told('didn\'t come back here. Look at its screen'), 'update: it never comes back, and the page says what to do')
  await idle()
  check(await p.isVisible('#freshPick') && await p.isVisible('#freshDone'), 'update: the page is not stuck')
  await p.click('#freshDone')
  check(!await p.isVisible('#fresh') && await p.evaluate(() => document.activeElement.id) === 'connect', 'update: closes')
  await p.context().close()
}
if (part('backup')) { // a backup of everything
  const p = await open(), live = () => p.waitForFunction(() => document.querySelector('#state span').textContent === 'Live', null, { timeout: 20000 }), idle = () => p.waitForFunction(() => !working, null, { timeout: 60000 })
  const told = (re, ms = 30000) => p.waitForFunction(s => new RegExp(s).test(document.querySelector('#mineSay').textContent), re, { timeout: ms }).then(() => true, async () => { console.log('      it says: ' + await text(p, '#mineSay')); return false })
  const ask = l => p.evaluate(l => usb.ask(l), l), put64 = (path, s) => ask(`file write ${path} 0 ${Buffer.from(s).toString('base64')}`)
  await p.click('#connect2')
  await live()
  const SECRET = 'hunter2-secret', clock = '{"face":2,"h24":true,"focus":40,"alarms":[{"h":6,"m":45,"days":31,"on":true}],"town":"Köln","lat":50.9,"lon":6.9,"f":false}'
  await put64('/clock.json', clock)
  await put64('/light.json', '{"fx":3,"hue":200}')
  await put64('/game.json', '{"snake":')  // broken
  for (const n of ['wifi.json', 'smart.json', 'tuya.json', 'radio.json', 'stations.json', 'ir.json', 'ir_light.json', 'nfc.json', 'nfcme.json', 'guests.json', 'quiz.json', 'create.json', 'create_guests.json', 'far.json', 'sensors.json', 'knob.json', 'prank.json', 'lan.txt', 'room.json.tmp', 'anything.json']) await put64('/' + n, JSON.stringify({ key: SECRET }))
  await put64('/new.lua', '-- title: Tally\nstore.set("n", store.get("n", 0) + 1)\nfunction draw() end')
  await ask('script save tally /new.lua'); await ask('open tally'); await p.waitForTimeout(700); await ask('home')
  for (const s of ['set bright 7', 'set leds 33', 'set volume 2', 'settings set sleep 120', 'set dim 1', 'settings set zone Eastern', 'room units c']) await ask(s)
  await p.click('#mineOpen')
  await idle()
  const from = p.seen.length, [d] = await Promise.all([p.waitForEvent('download'), p.click('#mineAll')])
  await idle()
  const all = readFileSync(await d.path()), j = JSON.parse(all), room = Buffer.from(j.files['room.bin'], 'base64')
  check(/^Saved the settings, the history and 1 app as T-Embed backup .*Left out, as it can't be read: Records of the games/.test(await text(p, '#mineSay')), 'backup: ' + await text(p, '#mineSay'))
  check(Object.keys(j.files).join() === 'room.bin,year.bin,battery.bin,room.json,clock.json,light.json' && room.length > 15000 && Buffer.from(j.files['clock.json'], 'base64').toString() === clock && j.apps.length === 1 && JSON.parse(j.apps[0].saved).n === 1, 'backup: has ' + Object.keys(j.files))
  check(JSON.stringify(j.settings) === '{"bright":7,"leds":33,"volume":2,"sleep":120,"flip":0,"clicks":1,"dim":1,"zone":"Eastern"}', 'backup: the settings ' + JSON.stringify(j.settings))
  check(!all.includes(SECRET) && !all.includes(Buffer.from(SECRET).toString('base64').slice(2, 14)) && p.seen.slice(from).filter(l => l.startsWith('file read')).every(l => /^file read \/(room\.bin|year\.bin|battery\.bin|room\.json|clock\.json|light\.json|game\.json|apps\/tally\.(lua|json)) /.test(l)), 'backup: nothing else was even read')
  await shot(p, 'backup')
  // everything changes, then comes back
  await put64('/clock.json', '{"face":0}')
  await put64('/light.json', '{"fx":1}')
  for (const s of ['set bright 16', 'set leds 200', 'set volume 9', 'settings set sleep 5', 'set dim 0', 'settings set zone Pacific', 'room units f', 'script remove tally']) await ask(s)
  await ask('room clear yes')
  await p.evaluate(() => loadApps())
  const empty = (await ask('room history temp 24')).values.filter(v => v != null).length
  await p.setInputFiles('#copyFile', { name: 'b.json', mimeType: 'application/json', buffer: all })
  await p.waitForSelector('#mineCopy:not([hidden])')
  const rows = await p.locator('#mineCopy li').allInnerTexts()
  check(rows.length === 7 && ['Settings', 'History of Room', 'History of the battery', 'Settings of Room', 'Clock', 'Lights', 'Tally'].every((t, i) => rows[i].startsWith(t)) && await text(p, '#copyBack') === 'Bring back 1', 'backup: shows what is in it: ' + rows.join(' | ').replaceAll('\n', ' '))
  await p.click('#copyTick')
  check(await text(p, '#copyBack') === 'Bring back 7' && await text(p, '#copyTick') === 'Tick none', 'backup: ticks all')
  await shot(p, 'backup_back')
  await p.emulateMedia({ colorScheme: 'dark' }); await p.setViewportSize({ width: 390, height: 800 })
  check(await p.evaluate(() => document.documentElement.scrollWidth <= innerWidth), 'backup: fits a phone')
  await shot(p, 'backup_back_phone_dark')
  await p.emulateMedia({ colorScheme: 'light' }); await p.setViewportSize({ width: 1280, height: 900 })
  const at = p.seen.length
  await p.click('#copyBack')
  check(await told('^Brought back 7 things\\.$', 60000), 'backup: ' + await text(p, '#mineSay'))
  await idle()
  const s = await ask('settings show'), c = await ask('clock status'), al = await ask('clock alarms'), h = (await ask('room history temp 24')).values.filter(v => v != null).length
  check(s.brightness === 7 && s.volume === 2 && s.sleep === 120 && s.dim === true && s.zone === 'Eastern', 'backup: the settings are back ' + JSON.stringify(s))
  check(empty < 5 && h > 600, `backup: the history is back, ${h} values instead of ${empty}`)
  check(JSON.stringify(al).includes('6:45') || JSON.stringify(al).includes('"m":45'), 'backup: the alarm is back ' + JSON.stringify(al))
  check(await p.evaluate(async () => JSON.parse(new TextDecoder().decode(await get(usb, '/apps/tally.json'))).n) === 1 && !(await p.evaluate(async () => Object.keys((await usb.ask('files')).files))).some(f => /\.(new|back)$/.test(f)), 'backup: the app too, and nothing is left lying around')
  check(p.seen.filter(l => /^file (write|remove|restore)/.test(l) && p.seen.indexOf(l) >= at).every(l => /^file (write|remove|restore) (\/new\.lua|\/apps\/tally\.json|\/(room|year|battery)\.bin\.new|\/(room|clock|light)\.json\.new|room\.bin year\.bin battery\.bin room\.json clock\.json light\.json)/.test(l)), 'backup: never writes over a file that is in use')
  // a history that was changed by hand, and names that do not belong there
  const bend = f => { const x = structuredClone(j); f(x); return p.setInputFiles('#copyFile', { name: 'b.json', mimeType: 'application/json', buffer: Buffer.from(JSON.stringify(x)) }) }
  await bend(x => { const b = Buffer.from(room); b[5000] ^= 1; x.files = { 'room.bin': b.toString('base64'), 'wifi.json': 'e30=', '../x': 'e30=', 'clock.json': 5, 'light.json': 'W10=' }; x.settings = { bright: 99, volume: '5', zone: 'a\nset bright 1', wifi: 'x' }; x.apps = [] })
  await p.waitForSelector('#mineCopy:not([hidden])')
  check(await p.locator('#mineCopy li').count() === 1 && /2 things in this file are damaged/.test(await text(p, '#mineCopy .note')), 'backup: only what is known and makes sense: ' + (await text(p, '#mineCopy')).replaceAll('\n', ' '))
  await p.click('#copyTick')
  await p.click('#copyBack')
  check(await told('^History of Room is damaged or from another version, so nothing was changed'), 'backup: a damaged history is refused')
  await idle()
  check((await ask('room history temp 24')).values.filter(v => v != null).length > 600, 'backup: and the one on it stays')
  // a version that does not know the record of the battery yet
  await p.waitForTimeout(3000)  // two restarts in two seconds would look like one
  p.hit = l => /^file restore.* battery\.bin/.test(l) ? '>{"error":"file restore takes room.bin, year.bin, room.json, clock.json, light.json and game.json"}\r\n' : null
  await bend(x => { x.apps = []; x.settings = {}; x.files = { 'battery.bin': x.files['battery.bin'], 'light.json': x.files['light.json'] } })
  await p.waitForSelector('#mineCopy:not([hidden])')
  await p.click('#copyTick')
  await p.click('#copyBack')
  check(await told('^Brought back 1 thing\\. History of the battery is left out', 60000), 'backup: an older version takes the rest: ' + await text(p, '#mineSay'))
  await idle()
  p.hit = () => null
  // the cable comes out with the restart, and stays out
  await p.evaluate(() => { beat = 20 })
  p.hit = l => l.startsWith('file restore') ? (p.evaluate(() => unplug()), '') : null
  await bend(x => { x.apps = []; x.settings = {}; x.files = { 'clock.json': x.files['clock.json'] } })
  await p.waitForSelector('#mineCopy:not([hidden])')
  await p.click('#copyTick')
  await p.click('#copyBack')
  check(await told('isn\'t connected any more: press Connect'), 'backup: it does not come back, and the page says so')
  await idle()
  await p.context().close()
}
if (part('old')) { // older firmware
  const p = await open()
  p.hit = l => /^(room|battery)/.test(l) ? '>{"error":"unknown command, try help"}\r\n' : null
  await p.click('#connect2')
  await p.waitForSelector('#say:not([hidden])')
  check(/older version/.test(await text(p, '#say')), 'an older firmware is explained')
  await p.context().close()
}
if (part('loud')) { // the loudness, which nobody measures until it is turned on in Room
  const p = await open(), live = () => p.waitForFunction(() => document.querySelector('#state span').textContent === 'Live', null, { timeout: 20000 }), names = () => p.locator('#charts .card h3').allInnerTexts().then(l => l.join())
  // a version that does not know it, with everything else as it is
  p.hit = l => /^room (history|year) loud/.test(l) ? '>{"error":"history <temp|humidity|pressure|co2|light|inside> <hours, 1 to 168>"}\r\n' : l === 'room listen' ? '>{"error":"unknown room command"}\r\n' : l === 'today list' ? '>{"error":"unknown command, try help"}\r\n' : null
  await p.click('#connect2')
  await live()
  check(await names() === 'Temperature,Humidity,Air pressure,Inside the case,Battery' && await p.isHidden('#say') | /clock/.test(await text(p, '#say')) && !/dB/.test(await p.innerText('#facts')) && !await p.locator('.today').count(), 'loud: a version from before works as it did')
  p.hit = () => null
  await p.evaluate(() => usb.ask('room listen on'))
  for (let i = 0; i < 6; i++) p.fast()
  await p.waitForFunction(() => now.loudDb > 0, null, { timeout: 20000 })
  await p.evaluate(async () => { await history(); draw() })
  await p.waitForTimeout(200)
  const c = await p.locator('#charts .card', { hasText: 'How loud it is' }).innerText()
  check(await names() === 'Temperature,Humidity,Air pressure,Inside the case,How loud it is,Battery' && /^How loud it is\n43\ndB\n[^]*Low 43 dB, average 43 dB, high 43 dB$/.test(c), 'loud: turned on, it has a graph: ' + c.replaceAll('\n', ' '))
  const [file] = await Promise.all([p.waitForEvent('download'), p.click('#save')]), csv = readFileSync(await file.path(), 'utf8')
  check(/^time,tempC,humidity,hPa,caseC,loudDb,battery\r\n/.test(csv) && /,4[23](\.\d+)?,\d*\r\n/.test(csv), 'loud: and a column in the table: ' + csv.split('\r\n').find(l => /,4[23](\.\d+)?,\d*$/.test(l)))
  await shot(p, 'loud')
  await p.evaluate(() => { settle = 5; const a = usb.ask; usb.ask = function (l, ms) { return /demo/.test(l) ? Promise.resolve({ error: 'not now' }) : a.call(this, l, ms) } })
  await p.click('#check')
  await p.waitForFunction(() => !document.querySelector('#copy').disabled, null, { timeout: 70000 })
  check(/ok\s*The microphone listens how loud it is, \d+ times so far\. It takes [\d.]+ ms to start/.test(await p.innerText('#found')), 'loud: the check says that it listens')
  await p.setInputFiles('#file', { name: 'loud.csv', mimeType: 'text/csv', buffer: Buffer.from(csv) })
  await p.waitForFunction(() => /loud.csv/.test(document.querySelector('#state').innerText))
  await p.waitForTimeout(200)
  check(/How loud it is/.test(await names()), 'loud: the table opens again')
  await p.context().close()
}
if (part('table')) { // another browser, a saved table, a phone
  const p = await open({ viewport: { width: 390, height: 800 }, colorScheme: 'dark' }, false)
  await p.click('#connect2')
  check(/Chrome or Edge/.test(await text(p, '#say')), 'a browser without USB is explained')
  await p.setInputFiles('#file', path.join(out, 'room.csv'))
  await p.waitForSelector('#charts .card')
  await p.waitForTimeout(200)
  check(await p.locator('#charts .card').count() === 5 && /Table: room.csv/.test(await text(p, '#state')), 'opens a saved table')
  check(await p.evaluate(() => document.documentElement.scrollWidth <= innerWidth), 'nothing sticks out on a phone')
  check(/A window was open from/.test(await p.innerText('#facts')), 'a window shows in a table too')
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
if (part('look')) for (const colorScheme of ['light', 'dark']) { // a look around
  const p = await open({ colorScheme }, false)
  await p.click('#demo')
  await p.waitForTimeout(400)
  await shot(p, 'demo_' + colorScheme)
  await p.click('.long summary'); await p.locator('.long').screenshot({ path: path.join(out, 'battery_' + colorScheme + '.png') })
  check(/A full battery lasts about 3 days/.test(await text(p, '.long')), 'the invented battery has a past too'); await p.click('.long summary')
  for (const r of ['1 hour', '6 hours', '30 days', '1 year', '7 days']) { await p.click(`#ranges >> text="${r}"`); await p.waitForTimeout(150); await shot(p, 'demo_' + colorScheme + '_' + r.replace(' ', '')) }
  await p.click('text=24 hours'); await p.click('#compare'); await p.waitForTimeout(150); await shot(p, 'demo_' + colorScheme + '_compare')
  check(await p.locator('path.b').count() === 8 && /than the 24 hours before|same as the 24 hours before/.test(await p.locator('.sum').first().innerText()), 'compares with the day before: ' + (await p.locator('.sum').first().innerText()).replaceAll('\n', ' '))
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
if (part('paper')) for (const [name, colorScheme, format, span, width, more] of [['letter', 'dark', 'Letter', '24 hours', 1280], ['a4', 'light', 'A4', '7 days', 420], ['month', 'dark', 'A4', '30 days', 1500], ['compare', 'light', 'Letter', '24 hours', 900, '#compare']]) { // on paper
  const p = await open({ colorScheme, viewport: { width, height: 900 } }, false)
  await p.click('#demo')
  await p.click(`#ranges >> text="${span}"`)
  if (more) await p.click(more)
  await p.click('#table')
  await p.waitForTimeout(200)
  const look = () => p.evaluate(() => [...document.querySelectorAll('#charts svg,#grid')].map(s => s.getAttribute('viewBox')).join()), before = await look()
  const file = path.join(out, `paper_${name}.pdf`), pages = ((await p.pdf({ path: file, format })).toString('latin1').match(/\/Type\s*\/Page\b/g) || []).length
  if (!spawnSync('pdftoppm', ['-r', '90', '-png', file, file.slice(0, -4)]).error) console.log('      pictures of it: ' + file.slice(0, -4) + '-*.png')
  await p.waitForTimeout(100)
  check(pages === 2 && await look() === before, `printed on ${format}: ${pages} pages, and the screen is as before`)
  await p.emulateMedia({ media: 'print', colorScheme })
  await p.setViewportSize({ width: 725, height: 960 })
  const r = await p.evaluate(() => {
    dispatchEvent(new Event('beforeprint'))
    const seen = s => [...document.querySelectorAll(s)].filter(e => e.checkVisibility()).length, box = [...document.querySelectorAll('#charts .card')].map(e => e.getBoundingClientRect().left)
    const r = { off: seen('button,#state,#say,.now,#list,#tip'), title: document.querySelector('#title').innerText.replaceAll('\n', ' '), columns: new Set(box).size, back: getComputedStyle(document.documentElement).getPropertyValue('--surface'), w: document.querySelector('#charts svg').getAttribute('viewBox'), h3: document.querySelector('#hours h3').textContent, facts: seen('#facts li'), wide: document.documentElement.scrollWidth, foot: seen('footer') }
    dispatchEvent(new Event('afterprint'))
    return r
  })
  check(!r.off && r.columns === 2 && r.back === '#fff' && r.w === '0 0 335 125' && r.h3 === 'Hour by hour: Temperature' && r.facts >= 3 && r.wide <= 725 && r.foot === 1 && /^Room, the last .* to .*[\dM]\. Printed [A-Z][a-z]+ \d+, 20\d\d$/.test(r.title), 'light, two columns, no buttons: ' + r.title)
  await p.emulateMedia({ media: 'screen', colorScheme })
  await p.evaluate(() => { window.print = () => { window.printed = true } })
  await p.click('#print')
  check(await p.evaluate(() => window.printed) && !(await p.isVisible('#title')), 'and there is a button for it')
  await p.context().close()
}
if (part('math')) { // the reckoning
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
  const db = await p.evaluate(() => {
    const l = new Log(), to = +new Date(2026, 11, 30, 9), v = []
    for (let m = 0; m < 720; m++) v.push(m === 300 ? 81 : m > 500 && m < 510 ? 26 : 32)  // one value every two minutes: at 7 PM a shout, at 2 AM very quiet
    l.take('loudDb', 2, v, to)
    const w = facts(l, to - DAY, to, null, true), day = new Log(); day.takeDays('loudDb', { lastDay: '2026-12-30', low: [26, 30], high: [60, 62], mean: [40, 50] })
    const one = new Log(); one.add(to, { loudDb: 30 }); one.add(to + 100, { loudDb: 80 }); one.add(to, { tempC: 30 }); one.add(to + 100, { tempC: 80 })
    return { w, one: [...one.fine.loudDb.values()][0][0], temp: [...one.fine.tempC.values()][0][0], mean: mean([{ v: 30 }, { v: 80 }], 'loudDb'), days: day.points('loudDb', to - 20 * DAY, to).length, night: [nightWords({ what: 'A quiet night', from: 1798603200, to: 1798635600, advice: 'Best is under about 30 dB', loud: { low: 26.4, high: 44, mean: 29 } }, true).text, nightWords({ what: 'Good air', score: 90, from: 1798603200, to: 1798635600, advice: 'Keep it like that', temp: { low: 18, high: 20 } }, false).text] }
  })
  check(db.w.length === 1 && db.w[0].name === 'Loudness' && /^Quietest 1:4\d AM, about 26 dB, and loudest .*7:\d\d PM, about 81 dB\. From midnight to 6 AM about 32 dB on average, which is quiet\.$/.test(db.w[0].text), 'loudness in words: ' + db.w[0]?.text)
  check(Math.abs(db.one - 77) < 0.1 && db.temp === 55 && Math.abs(db.mean - 77) < 0.1 && db.days === 2, 'a mean of the power, not of the dB, and only for loudness')
  check(/^A quiet night, from .* to .*: about 26 to 44 dB\. Best is under about 30 dB\.$/.test(db.night[0]) && /^Good air, 90 of 100, from .*: 18 to 20 °C\. Keep it like that\.$/.test(db.night[1]), 'a night with only the loudness: ' + db.night[0])
  check(r.a.length === 1 && Math.abs(r.a[0].perHour - 3) < 0.2, 'airing: the air is replaced three times an hour')
  check(r.keep.join() === '20,21,23' && r.none === 0 && Math.abs(r.w - 8.6) < 0.2 && r.n === 1 && !r.empty.length && r.days === '28,20,18,23|30,21,19,24', 'memory, moisture and tables')
  await p.context().close()
}
check(!errors.length, 'no errors in the page ' + errors.join(' / '))
await b.close()
console.log(bad ? bad + ' FAILED' : 'all good')
process.exit(bad ? 1 : 0)
