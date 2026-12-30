// Does pc/room.html take the firmware that was just built, and would the T-Embed (toolkit/src/cable.cpp)? node tools/firmware_test.mjs firmware.bin [tkit-full.bin]
import { readFileSync } from 'node:fs'
import { runInNewContext } from 'node:vm'
const page = readFileSync(new URL('../pc/room.html', import.meta.url), 'utf8'), from = page.indexOf('function firmwareOf('), to = page.indexOf('\nconst madeOf', from)
if (from < 0 || to < 0) throw new Error('firmwareOf() is not in pc/room.html any more')
const look = runInNewContext(page.slice(from, to) + '\nfirmwareOf', { TextDecoder, DataView, Uint8Array })
const read = f => new Uint8Array(readFileSync(f)), b = read(process.argv[2]), w = look(b)
let bad = 0
const check = (ok, what) => { console.log((ok ? 'ok    ' : 'FAIL  ') + what); if (!ok) bad++ }
check(w.version && w.made, `the page takes firmware.bin: ${JSON.stringify(w)}`)
check(b[0] === 0xe9 && b[12] === 9 && b[13] === 0 && Buffer.from(b.subarray(32, 36)).toString('hex') === '3254cdab', `and so does the T-Embed: ${Buffer.from(b.subarray(0, 36)).toString('hex')}`)
check(!look(b.slice(0, b.length - 5000)).version, 'but not one that is cut off')
if (process.argv[3]) check(/new device/.test(look(read(process.argv[3])).error), 'and not the file for a new device')
process.exit(bad ? 1 : 0)
