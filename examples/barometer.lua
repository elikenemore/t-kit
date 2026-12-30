-- title: Barometer
-- about: The old dial with a needle
-- icon: watch
-- color: #e0b15a
-- commands: read | mark

-- Needs a sensor for air pressure, see docs/ROOM.md. The bright needle is now. The thin one stays where you left it:
-- click before you go to bed, and in the morning you see which way the weather went, like people did for 300 years.
-- With the height of your place set in Room > Adjust it reads like the weather report.
local X, Y, R = 82, 88, 58
local LO, HI = 960, 1060                       -- hPa at the two ends of the dial
local WORDS = {{970, "storm"}, {990, "rain"}, {1010, "change"}, {1030, "fair"}, {1050, "dry"}}
local us = store.get("us", true)
local mark = store.get("mark")                 -- {here = hPa at your place, sea = as in the weather report, if it is known}
local now, readAt = {}, nil
local shown                                    -- the needle swings, it does not jump
local facts, factsAt, fact = {}, nil, 1

local function value() return now.seaHpa or now.hPa end
-- The needle you left, in the same kind of pressure as the other one
local function left() return type(mark) == "table" and (now.seaHpa and mark.sea or not now.seaHpa and mark.here) or nil end
local function leave() mark = {here = now.hPa, sea = now.seaHpa}; store.set("mark", mark) end
local function angle(p) return -135 + 270 * math.max(0, math.min(1, (p - LO) / (HI - LO))) end
local function spot(p, r)
  local a = math.rad(angle(p))
  return X + r * math.sin(a), Y - r * math.cos(a)
end
local function say(p) return us and string.format("%.2f", p / 33.8639) or string.format("%.1f", p) end

local function read()
  readAt = sys.millis()
  now = cmd("room now") or {}
end

-- What stood out in the last 24 hours, in words, from the Room app
local function learn()
  factsAt, facts, fact = sys.millis(), {}, 1
  local f = cmd("room facts day")
  for _, x in ipairs(f and f.facts or {}) do facts[#facts + 1] = x end
end

function start() read() end

function loop(input)
  if input.turn ~= 0 then us = not us; store.set("us", us); sound.tick() end
  if input.click and value() then leave(); sound.ok(); screen.toast("The thin needle is set") end
  if sys.millis() - readAt > 2000 then read() end
  if value() and (not factsAt or sys.millis() - factsAt > 300000) then learn() end
  if #facts > 1 then fact = (sys.millis() - factsAt) // 6000 % #facts + 1 end
  local p = value()
  if p then
    shown = shown and shown + (p - shown) * 0.08 or LO
    local lit = math.floor((shown - LO) / (HI - LO) * 8 + 0.5)
    for i = 1, 8 do led.set(i, i == math.max(1, math.min(8, lit)) and "accent" or "black") end
  else
    led.off()
  end
end

local function dial()
  screen.circle(X, Y, R + 4, "accent")
  screen.circle(X, Y, R + 1, 0x14110a)
  for p = LO, HI, 5 do
    local long = p % 20 == 0
    local x1, y1 = spot(p, R - 1)
    local x2, y2 = spot(p, R - (long and 9 or 5))
    screen.line(x1, y1, x2, y2, long and "text" or "dim")
  end
  for _, w in ipairs(WORDS) do
    local x, y = spot(w[1], R - 21)
    screen.text(w[2], x, y - 4, "accent", 0, "center")
  end
end

local function needle(p, length, tail, color, thick)
  local x1, y1 = spot(p, length)
  local x2, y2 = spot(p, -tail)
  screen.line(x1, y1, x2, y2, color, thick)
end

function draw()
  screen.clear()
  screen.header()
  local p = value()
  if not p then
    screen.message(now.searching and "Looking for sensors" or "No sensor for air pressure", "Room > Sensors shows how to plug one in", "warn")
    screen.footer("", "")
    return
  end
  dial()
  local was = left()
  if was then needle(was, R - 8, 10, 0x8a7a52, 1) end
  needle(shown or p, R - 6, 14, "text", 3)
  screen.circle(X, Y, 5, "accent")

  local x = 160
  local w = screen.text(say(p), x, 32, "text", 3)
  screen.text(us and "inHg" or "hPa", x + w + 7, 38, "dim")
  local d = was and p - was or 0
  local moved = us and math.abs(d) / 33.8639 or math.abs(d)
  if not was then screen.text("Press to set the needle", x, 62, "dim")
  elseif math.abs(d) < 0.3 then screen.text("Same as when you set it", x, 62, "dim")
  else screen.text((d > 0 and "Up " or "Down ") .. string.format(us and "%.2f" or "%.1f", moved) .. " since you set it", x, 62, d > 0 and "good" or "warn") end
  screen.text(now.outlook or "It needs three hours", x, 82, "accent")
  local f = facts[fact]
  if f then screen.wrap(f.what, x, 104, 152, "dim", 2) end
  screen.footer(us and "hPa" or "inHg", "Set needle")
end

function command(verb)
  if verb == "read" then read(); return value() or "no sensor for air pressure is plugged in" end
  if verb == "mark" then read(); if not value() then return false end leave(); return true end
end

function stop() led.off() end
