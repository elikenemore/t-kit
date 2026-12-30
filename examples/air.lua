-- title: Air
-- about: One look: is the air good?
-- icon: heart
-- color: #34d399
-- commands: score | next

-- Uses the sensors of the Room app (docs/ROOM.md). Turn to see another value, click to read again.
local KINDS = {
  {key = "co2", what = "co2", name = "CO2", unit = "ppm", lo = 400, hi = 2000, good = {400, 900}, okay = {400, 1400}},
  {key = "humidity", what = "humidity", name = "Humidity", unit = "%", lo = 0, hi = 100, good = {35, 60}, okay = {28, 70}},
  {key = "tempC", what = "temp", name = "Warmth", unit = "C", lo = 10, hi = 35, good = {19, 25}, okay = {16, 28}},
}
local now, readAt, pick, shown = {}, nil, store.get("pick", 1), 0
local past, pastOf, pastAt = {}, nil, 0

local function read()
  readAt = sys.millis()
  now = cmd("room now") or {}
end

local function have()
  local list = {}
  for _, k in ipairs(KINDS) do if now[k.key] then list[#list + 1] = k end end
  return list
end

local function mood(k, v)
  if v >= k.good[1] and v <= k.good[2] then return "good" end
  if v >= k.okay[1] and v <= k.okay[2] then return "warn" end
  return "bad"
end

-- 100 = everything is good, below 60 something is not. The worst value decides
local function score()
  local worst
  for _, k in ipairs(have()) do
    local v = now[k.key]
    local off = math.max((k.good[1] - v) / math.max(k.good[1] - k.okay[1], 1), (v - k.good[2]) / (k.okay[2] - k.good[2]), 0)
    worst = math.min(worst or 100, math.max(0, 100 - off * 40))
  end
  return worst and math.floor(worst + 0.5)
end

local function current()
  local list = have()
  if #list == 0 then return nil, 0 end
  pick = (pick - 1) % #list + 1
  return list[pick], #list
end

local function history(k)
  if pastOf == k and sys.millis() - pastAt < 120000 then return end
  pastOf, pastAt, past = k, sys.millis(), {}
  local h = cmd("room history " .. k.what .. " 5")
  -- What was not measured is nil, so count the places instead of using ipairs. 0 / 0 leaves a gap in the graph
  for i = 1, h and 300 // h.everyMinutes or 0 do past[i] = h.values[i] or 0 / 0 end
end

function start() read() end

function loop(input)
  if input.turn ~= 0 then pick = pick + input.turn; store.set("pick", pick); sound.tick() end
  if input.click then read(); pastOf = nil; sound.tick() end
  if sys.millis() - readAt > 3000 then read() end
  local k = current()
  if k then history(k) end
  local s = score()
  if s then led.all(screen.hsv(s * 1.3, 1, 0.35)) else led.off() end
end

function draw()
  screen.clear()
  screen.header()
  local k, count = current()
  if not k then
    screen.message(now.searching and "Looking for sensors" or "No sensor plugged in", "Room > Sensors shows how", "warn")
    screen.footer("", "Look again")
    return
  end
  local v, s = now[k.key], score()
  local part = math.max(0, math.min(1, (v - k.lo) / (k.hi - k.lo)))
  shown = shown + (part - shown) * 0.2
  local color = mood(k, v)
  screen.gauge(74, 90, 56, shown, color, string.format(k.key == "tempC" and "%.1f" or "%.0f", v), k.unit)
  screen.text(k.name, 150, 30, "text", 2)
  screen.text(color == "good" and "Good" or color == "warn" and "Could be better" or "Not good", 150, 50, color)
  screen.graph(past, 150, 74, 160, 44, k.lo, k.hi, color)
  screen.text("the last 5 hours, " .. k.lo .. " to " .. k.hi, 310, 122, "dim", 0, "right")
  screen.text("Air score " .. s .. " of 100", 150, 134, "dim")
  screen.footer(count > 1 and "Next value" or "", "Read again")
end

function command(verb)
  if verb == "score" then read(); return score() or "no sensor is plugged in" end
  if verb == "next" then pick = pick + 1; return true end
end

function stop() led.off() end
