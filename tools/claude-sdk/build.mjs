// Makes web/claude.js from main.js, the official SDK, the guide for apps and the safety lists of the computer's tools.
//   cd tools/claude-sdk && npm install && npm run build
import { build } from 'esbuild'
import { readFileSync } from 'node:fs'
import { fileURLToPath } from 'node:url'
import { gzipSync } from 'node:zlib'

const root = new URL('../../', import.meta.url), text = p => readFileSync(new URL(p, root), 'utf8').replace(/\r\n/g, '\n')
const need = (what, m) => { if (!m) throw Error(`pc/tkit_mcp.py: ${what} is not where it was. Teach build.mjs the new place`); return m }

// What Claude may do without asking has one home, pc/tkit_mcp.py. Here it is read, never copied by hand.
const py = text('pc/tkit_mcp.py')
const pattern = name => [...need(name, py.match(new RegExp(`^${name} = re\\.compile\\(((?:\\s*r"[^"\\n]*")+)\\)`, 'm')))[1].matchAll(/r"([^"\n]*)"/g)].map(m => m[1]).join('')
const words = name => [...need(name, py.match(new RegExp(`^${name} = \\{([^}]*)\\}`, 'm')))[1].matchAll(/"([^"]+)"/g)].map(m => m[1])
const free = words('FREE')
const LISTS = { quiet: pattern('QUIET'), never: pattern('NEVER'), hides: pattern('HIDES'), call: pattern('CALL'), free: Object.fromEntries(free.flatMap((k, i) => i % 2 ? [] : [[k, free[i + 1].split(' ')]])), clickAsks: words('CLICK_ASKS'), turnAsks: words('TURN_ASKS') }
for (const p of [LISTS.quiet, LISTS.never, LISTS.hides, LISTS.call]) new RegExp(p)
if (free.length % 2 || !LISTS.free.ble || !LISTS.clickAsks.includes('rf')) need('FREE', null)

const out = fileURLToPath(new URL('web/claude.js', root)), sdk = JSON.parse(readFileSync(new URL('package.json', import.meta.url))).devDependencies['@anthropic-ai/sdk']
await build({
  entryPoints: [fileURLToPath(new URL('main.js', import.meta.url))], outfile: out, bundle: true, minify: true, format: 'iife', globalName: 'TKitClaude', target: ['es2022', 'safari16'], charset: 'utf8', legalComments: 'none',
  define: { GUIDE: JSON.stringify(text('docs/SCRIPTING.md')), LISTS: JSON.stringify(LISTS) },
  banner: { js: `/* T-Kit: Claude on the phone. Built from tools/claude-sdk, do not edit here.
   Contains the Anthropic SDK for TypeScript ${sdk} (github.com/anthropics/anthropic-sdk-typescript).
   Copyright 2023 Anthropic, PBC. Licensed under the Apache License, Version 2.0 (apache.org/licenses/LICENSE-2.0),
   distributed on an "AS IS" basis, without warranties or conditions of any kind. */` },
})
const made = readFileSync(out)
console.log(`web/claude.js: ${(made.length / 1000).toFixed(1)} KB, ${(gzipSync(made, { level: 9 }).length / 1000).toFixed(1)} KB packed`)
