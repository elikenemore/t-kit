# Writing apps for T-Kit

An app is one Lua 5.4 file, `/apps/<id>.lua` on the device. It starts within a second of being saved. Nothing is compiled, and an error only stops the app: the screen shows what happened and in which line.

Put it there with Claude (`save_app`), with the phone page (Apps > New app), or over USB (`tools/tk.py`). Without any tool, open [`pc/room.html`](../pc/room.html) in Chrome or Edge, press Connect and then **Apps and backup**, and drop the .lua file there. A longer example is [`examples/focus.lua`](../examples/focus.lua).

```lua
-- title: Tea timer
-- about: Three minutes, then a song
-- icon: clock
-- color: #fbbf24
-- commands: start | left

local LENGTHS = {2, 3, 4, 5, 8}
local pick = store.get("pick", 2)
local ends, over

local function go() ends = sys.millis() + LENGTHS[pick] * 60000; over = false; sound.ok() end
local function left() return ends and math.max(0, ends - sys.millis()) or LENGTHS[pick] * 60000 end

function loop(input)
  if ends then
    if input.click then ends, over = nil, false; led.off(); return end
    if left() == 0 and not over then over = true; sound.play("c5 e5 g5 c6:500") end
    local lit = left() / (LENGTHS[pick] * 60000) * 8
    for i = 1, 8 do led.set(i, over and (sys.millis() // 300 % 2 == 0 and "warn" or "black") or i <= lit and "orange" or "black") end
  else
    if input.turn ~= 0 then
      pick = math.max(1, math.min(#LENGTHS, pick + input.turn))
      store.set("pick", pick); sound.tick()
    end
    if input.click then go() end
  end
end

function draw()
  screen.clear()
  screen.header()
  local ms = left()
  local s = math.ceil(ms / 1000)
  screen.gauge(90, 88, 58, ms / (LENGTHS[pick] * 60000), "accent", string.format("%d:%02d", s // 60, s % 60), "")
  screen.text(over and "Ready!" or ends and "Steeping" or "How long?", 175, 48, "text", 2)
  if not ends then
    for i, m in ipairs(LENGTHS) do
      local x = 175 + (i - 1) * 27
      screen.rect(x, 80, 24, 26, i == pick and "accent" or "panel", 6)
      screen.text(m, x + 12, 85, i == pick and "black" or "dim", 1, "center")
    end
  end
  screen.footer(ends and "" or "Minutes", ends and "Stop" or "Start")
end

function command(verb)
  if verb == "start" then go(); return true end
  if verb == "left" then return left() // 1000 end
end
```

## The file

**Header.** Comment lines at the very top: `title` (up to about 14 letters), `about` (one line for the menu), `icon`, `color` (the accent color), `commands` (what `command()` knows, for people and for Claude).

Icons: radio nfc ir wifi ble knob sound light clock battery game gear phone spark code plus home music sensor key star heart dice chart chat tv flame headphones mouse keyboard watch tag laptop car speaker door.

**Functions you write.** All are optional except `draw`.

| Function | When it runs |
|---|---|
| `start()` | once, after the file was read |
| `loop(input)` | about 30 times a second. `input.turn` is the number of knob steps (minus = left), `input.click`, `input.hold`, `input.back` are true once per press. The back button closes the app unless `loop` returns true |
| `draw()` | about 30 times a second, after `loop`. Paints the whole screen each time, starting with `screen.clear()` |
| `command(verb, args)` | when someone sends `<id> <verb> <args>`. What it returns is the answer (numbers, text, true, false, tables) |
| `event(e)` | when the device noticed something: a table such as `{event="ir", ...}`. See Events |
| `stop()` | when the app closes |

**Rules.** Never wait in a loop: remember `sys.millis()` and compare on the next `loop`. `loop` and `draw` are stopped after 0.5 s, `start` after 3 s. An app has 1 MB of memory. There is no `os`, `io` or `require`; `string`, `table`, `math`, `utf8` and `coroutine` are there. Whole numbers go up to 2,147,483,647 and then start over at the bottom, and other numbers have about seven digits.

## Screen

320 wide, 170 high, x to the right, y down, (0, 0) is the top left corner. The header covers y 0 to 23 and the footer 152 to 169, so with both the content goes from `screen.top` (26) to `screen.bottom` (150). A game can leave them out and use everything. These functions work only inside `draw()`.

A color is a number `0xRRGGBB`, a text `"#rrggbb"`, a name, or `screen.hsv(hue 0-360, saturation 0-1, value 0-1)`. Names: text dim bg black white panel line accent good green warn yellow bad red blue cyan purple pink orange. `accent` is the app's own color, `panel` a dark box, `line` a thin border, `dim` quiet text.

| Function | |
|---|---|
| `screen.clear(color)` | fills everything, `bg` if left out |
| `screen.header(title, color)` `screen.footer(turn, click, back, hold)` | the bars at the top and bottom. The footer says what the controls do: `screen.footer("Choose", "Start")` |
| `screen.text(s, x, y, color, size, align)` | y is the top edge. Returns the width |
| `screen.wrap(s, x, y, width, color, lines, skip)` | text over several lines, 16 px each. Returns how many lines it needs |
| `screen.width(s, size)` | width in pixels |
| `screen.rect(x, y, w, h, color, radius)` `screen.frame(x, y, w, h, color, radius)` | filled, outline |
| `screen.circle(x, y, r, color)` `screen.ring(x, y, r, color, thick)` | filled, outline |
| `screen.arc(x, y, r, thick, from, to, color)` | part of a ring in degrees, 0 = up, clockwise |
| `screen.line(x1, y1, x2, y2, color, thick)` `screen.tri(x1, y1, x2, y2, x3, y3, color)` `screen.pixel(x, y, color)` | |
| `screen.sprite(rows, colors, x, y, scale)` | pixel art: `screen.sprite({".rr.", "rrrr"}, {r="red"}, 10, 40, 4)`. Letters without a color stay clear |
| `screen.bar(x, y, w, h, part, color)` | progress, part 0-1 |
| `screen.gauge(x, y, r, part, color, big, unit)` | a dial around (x, y) with a value and its unit in the middle, r 12-85 |
| `screen.graph(values, x, y, w, h, lo, hi, color)` | a line through the last 150 values of a list. A value that is not a number leaves a gap |
| `screen.icon(name, x, y, size, color, bg)` | centered on (x, y), size 8-120. `bg` is the color behind it |
| `screen.qr(text, x, y, size)` | |
| `screen.message(title, text, color)` | a centered notice for an empty page |
| `screen.toast(text, color, ms)` | a short note over everything. Works everywhere, not only in `draw` |

Text sizes: 0 tiny (8 px high), 1 normal (16 px, about 40 letters across), 2 title (18 px, bold), 3 large (24 px, bold), 4 huge digits (48 px, only `0-9 : . -`). Letters outside plain ASCII are replaced.

`screen.w`, `screen.h`, `screen.top`, `screen.bottom` hold the measures.

## Lights and sound

`led.set(i, color)` (1 to 8, around the knob), `led.all(color)`, `led.off()`.

`sound.play("c4 e4 g4:400 - c5", ms)` plays notes one after another: letter, `#` or `b`, octave, `:` its own length; `-` is a rest. `sound.tone(hz, ms, volume 0-1)`, `sound.tick()`, `sound.ok()`, `sound.err()`, `sound.stop()`, `sound.busy()`. Notes line up in a queue, so nothing waits.

## Remembering

`store.set(name, value)` keeps numbers, text and tables across restarts; `store.get(name, default)` reads them.

## Internet

```lua
http.get("https://api.open-meteo.com/v1/forecast?latitude=52.5&longitude=13.4&current=temperature_2m", function(status, body)
  if status ~= 200 then problem = status == 0 and body or "Error " .. status return end
  local data = json.decode(body)
  temperature = data and data.current.temperature_2m
end)
```

`http.get(url, fn, headers)` and `http.post(url, body, fn, type, headers)` answer later; `status` 0 means that it did not get through and `body` says why. Headers are one text, `"Name: value\nOther: value"`. `http.ready()` tells whether Wi-Fi is connected. Ask once in `start()` or every few minutes, never on every `loop`. Ask for short answers: memory is small. `json.decode(text)` and `json.encode(value)`.

Good sources without a key: open-meteo.com (weather), ip-api.com/json (rough place, http only), wttr.in/?format=j1.

## The device

`sys.millis()`, `sys.time()` (seconds since 1970, nil until the clock is set), `sys.date("%H:%M")`, `sys.battery()` (percent, charging, millivolts, milliamps), `sys.log(text)` (also `print`; shows up in Claude's `events`), `sys.exit()`, `sys.memory()`.

`cmd("...")` runs a device command and returns its answer as a table, or nil and the reason. Every app has commands; `apps` lists them. Examples: `cmd("wifi list")`, `cmd("ble list")`, `cmd("info")`.

### What the other apps know

This works while the other app is closed. The answer is nil when there is none, with the reason as the second value. A value that nobody knows is missing from it, so check for nil. Times are seconds since 1970, for `sys.date`. Ask in `start()` and then every few minutes, not on every `loop`.

```lua
local night = cmd("room night")
if night and night.score then print(night.what, night.score) end                        -- Good air  92
if night and night.loud then print(night.loud.what, "about", night.loud.mean, "dB") end  -- Quiet  about  31.4  dB
local sky = cmd("clock sun")
if sky and sky.rise then print("The sun rises at", sys.date("%H:%M", sky.rise)) end
if sky then print(sky.moon, sky.litPercent .. "% lit") end
local charge = (cmd("battery charges") or {charges = {}}).charges[1]                     -- the newest
if charge then print("Charged from", charge.from, "to", charge.to .. "%") end
local answer, why = cmd("room history nothing")
if not answer then print("No answer:", why) end
```

| Command | What is in the answer |
|---|---|
| `room now` | What the plugged-in sensors measure: `tempC`, `humidity`, `hPa`, `co2`, `lux`. `caseC`, the warmth inside the device, is always there. `loudDb` is how loud it is, in dB, and is there when the owner turned that on in Room |
| `room night` | Last night, or this one with `soFar`: `what` and `advice` in words, `from`, `to`. `score` up to 100 is about the air and needs a sensor. `temp`, `humidity`, `co2` and `loud` have `low`, `high`, `mean` and `what`, a word for it |
| `room history <what> <hours>` | `values`, one for every `everyMinutes`, the last one is now. `what` is temp, humidity, pressure, co2, light, inside or loud |
| `room facts day` | `facts`: what stood out, in words (`what`, `more`) |
| `clock sun` | `rise`, `set`, `dawn`, `dusk`, `noon`, `dayMinutes`, `longerBySeconds` than yesterday. `moon` in words, `litPercent`, `nextFull`, `nextNew`. `place` is the town that was chosen in Clock, or one guessed from the time zone. Far in the north or south a day can have no `rise` and `set`, and `polar` says `"day"` or `"night"` |
| `battery status` | `percent`, `minutesLeft` or `minutesToFull`, `healthPercent`, `fullMah`, `tempC` |
| `battery charges` | `charges`, the newest first: `start` and `out` (when the cable went in and came out), `from` and `to` in percent, `minutes`, `full`, `warmC`. `facts` has what follows from them, in words |
| `battery days` | One value for every day up to `lastDay`, oldest first, for a year at most: `fullMah`, `low`, `high`, `warmC`, `cableMinutes`, `fullMinutes`, `usedMah`. `aging` says in words how the battery ages. It is a long answer, so ask for it once |

In a list a value that nobody knows is nil, so go through it by number, not with `ipairs`, and put `0 / 0` in the gaps for `screen.graph`: `for i = 1, 300 // h.everyMinutes do past[i] = h.values[i] or 0 / 0 end` after `cmd("room history temp 5")`.

An app cannot make Room listen: `cmd("room listen on")` gives nil and the reason. The owner does that in **Room > Adjust > Listen how loud it is**, or from the computer over USB. When it is on, an app can read the numbers.

[`examples/morning.lua`](../examples/morning.lua) shows how the night was, the sun and the battery on one page. [`examples/air.lua`](../examples/air.lua) has a gauge and a graph for the air, [`examples/barometer.lua`](../examples/barometer.lua) a dial with a needle, and [ROOM.md](ROOM.md) has the rest of what Room knows.

## Events

With a function `event(e)` the app hears what the rest of the device notices, for example `e.event == "nfc"` with `e.uid`. Wi-Fi scans report `networks`. Which events come depends on what is listening; to react to infrared or radio, start listening first with the command of that app.

## Making it look good

- One thing big in the middle: a gauge, a large number, a picture. Details small and `dim`.
- Fill the width. Two columns work well: the picture on the left, words from x = 170.
- Move things. Ease towards the target instead of jumping: `shown = shown + (target - shown) * 0.2`.
- Use the lights and a sound for what matters.
- Always say in the footer what turning and clicking do, and show something useful when there is no data yet.
- Leave 4 px to the edge, and check long texts with `screen.width`.
