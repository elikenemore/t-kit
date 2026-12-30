// Tests pc/room.html in a real browser, with the Room app of the firmware on the other end of a pretended cable.
//   KEEP=/tmp/k tools/screens.sh && npm i playwright-core && node tools/room_page_test.mjs /tmp/k/screens CHROME [folder for pictures]
import { spawn, spawnSync } from 'node:child_process'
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
  const nt = await p.locator('#facts li').first().innerText()
  check(/^(Last night|Tonight so far)\n(Good|Fair|Poor) air, \d+ of 100, from \d+:\d\d [AP]M to \d+:\d\d [AP]M: \d+ to \d+ °F, \d+ to \d+%\. [A-Z]/.test(nt), 'last night: ' + nt.replace('\n', ' '))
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
{ // the apps that somebody made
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
  check(/no apps of yours/.test(await text(p, '#mineNone')) && await p.getAttribute('#mineAll', 'aria-disabled') === 'true', 'apps: none yet')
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
  check(/^T-Embed apps \d{4}-\d\d-\d\d\.json$/.test(all.name) && j.version === 1 && !isNaN(new Date(j.date)) && j.apps.length === 5 && j.apps.find(a => a.id === 'gruss').source === own && j.apps.find(a => a.id === 'gruss').saved === values && !('saved' in j.apps.find(a => a.id === 'tee')), 'apps: a copy of all: ' + await text(p, '#mineSay'))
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
  check(ticks.length === 5 && ticks.filter(t => t.endsWith('true')).length === 2 && ticks.filter(t => /Replaces the one/.test(t)).every(t => t.endsWith('false')) && await text(p, '#copyBack') === 'Bring back 2 apps', 'apps: shows what is in the copy: ' + ticks.join(' | '))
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
  check(/damaged/.test(await say('a.json', half)) && /not a copy/.test(await say('a.json', 'null')) && /not a copy/.test(await say('a.json', '{"apps":[]}')) && /newer/.test(await say('a.json', mix([]).replace('1', '2'))) && /no app/.test(await say('a.json', mix([{ id: '../room', source: 'x' }]))) && !await p.isVisible('#mineCopy'), 'apps: damaged and foreign files are refused')
  await say('a.json', mix([good, good, null, 5, { id: '../../tuya', source: 'x' }, { id: 'set', source: 'x' }, { id: 'a', source: 5 }, { id: 'b', source: '' }, { id: 'c', source: 'x', saved: '[1]' }, { id: 'd', source: 'x', saved: {} }, { id: 'e', source: 'x', saved: '{"a":' }, { id: 'html', source: '-- title: <img src=x onerror=alert(1)>\nx = (' }]))
  check(await p.locator('#mineCopy li').count() === 2 && /10 apps in this file are damaged/.test(await text(p, '#mineCopy .note')) && await p.locator('#mineCopy img').count() === 0, 'apps: only the good ones of a doubtful file: ' + (await text(p, '#mineCopy')).replaceAll('\n', ' '))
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
  check(touched.every(f => /^\/(new\.lua|apps\/[a-z][a-z0-9_-]*\.(lua|json))$/.test(f)), 'apps: touches only its own files: ' + touched.join(' '))
  const s = await p.evaluate(() => ({ n: log.live.length, ids: ['Tea Timer.lua', '2048.lua', 'set.lua', '日本.lua', 'A very long name for an app.lua', 'x_y-1.LUA'].map(idFrom) }))
  check(s.n - before >= (Date.now() - began) / 1000 / 2 * 0.6, `apps: new values kept coming: ${s.n - before} in ${Math.round((Date.now() - began) / 1000)} s`)
  check(s.ids.join() === 'tea-timer,my-2048,my-set,my-app,a-very-long-name-for,x_y-1', 'apps: names from files: ' + s.ids)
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
for (const [name, colorScheme, format, span, width, more] of [['letter', 'dark', 'Letter', '24 hours', 1280], ['a4', 'light', 'A4', '7 days', 420], ['month', 'dark', 'A4', '30 days', 1500], ['compare', 'light', 'Letter', '24 hours', 900, '#compare']]) { // on paper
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
