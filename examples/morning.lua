-- title: Good morning
-- about: The night, the sun and the battery
-- icon: star
-- color: #fbbf24
-- commands: report

-- All of it comes from the other apps with cmd(): Room, Clock and Battery. What they do not know is nil, so each line has something
-- to say without it too. For the air plug in a sensor (docs/ROOM.md), for the noise turn on Room > Adjust > Listen how loud it is.
local ASK = {night = "room night", sun = "clock sun", clock = "clock status", battery = "battery status", charges = "battery charges"}
local NAMES = {"night", "sun", "clock", "battery", "charges"}
local know = {}
local turn, readAt = 1, nil                    -- which one it asks next

-- One question for each loop(), so that the screen never waits
local function read()
  local k = NAMES[turn]
  know[k] = cmd(ASK[k])                        -- nil and the reason, when there is no answer
  turn = turn + 1
  if turn > #NAMES then turn, readAt = 1, sys.millis() end
end

local function at(t)                           -- 7:50 AM or 07:50, as in the Clock app
  if know.clock and know.clock.hours == 24 then return sys.date("%H:%M", t) end
  return (sys.date("%I:%M %p", t):gsub("^0", ""))
end
local function day(t) return (sys.date("%b %d", t):gsub(" 0", " ")) end
local function round(x) return string.format("%.0f", x) end
local function span(minutes)
  if minutes < 90 then return minutes .. " minutes" end
  return round(minutes / 60) .. " hours"
end

local function air()
  local n = know.night
  if n and n.score then return n.what .. ", " .. n.score .. " of 100", n.advice, n.score >= 85 and "good" or n.score >= 60 and "warn" or "bad" end
  return "Nothing about the air", sys.time() and "Plug in a sensor, the app Room shows how" or "The clock is not set yet", "dim"
end
local function noise()
  local l = know.night and know.night.loud
  if not l then return "Nothing about the noise", "Room, hold the knob: Listen how loud it is", "dim" end
  return l.what .. ", about " .. round(l.mean) .. " dB", "From " .. round(l.low) .. " to " .. round(l.high) .. " dB. A few dB off is normal", l.mean <= 35 and "good" or l.mean <= 45 and "warn" or "bad"
end
local function sun()
  local s = know.sun
  if not s then return "Nothing about the sun", "The clock is not set yet", "dim" end
  local moon = "Moon: " .. s.moon .. ", full on " .. day(s.nextFull)
  if s.polar then return s.polar == "day" and "The sun does not set" or "The sun does not rise", moon, "warn" end
  if not (s.rise and s.set) then return moon, "For the sun choose a town: Clock > Weather", "text" end
  return "Sun " .. at(s.rise) .. " to " .. at(s.set), moon, "warn"
end
local function battery()
  local b, c = know.battery, know.charges and know.charges.charges[1]
  if not b then return "Nothing about the battery", "Its chip does not answer", "dim" end
  local more = "No charge written down yet"
  local t = c and (c.out or c.start)
  if t then more = "Charged to " .. c.to .. "% on " .. day(t) end
  local left = b.minutesLeft and ", " .. span(b.minutesLeft) .. " left" or b.minutesToFull and ", full in " .. span(b.minutesToFull) or ""
  return b.percent .. "%" .. left, more, b.percent > 30 and "good" or b.percent > 12 and "warn" or "bad"
end
local LINES = {{"heart", air}, {"sound", noise}, {"star", sun}, {"battery", battery}}

local function hello()
  local h = sys.time() and tonumber(sys.date("%H")) or 8
  return h < 12 and "Good morning" or h < 18 and "Good afternoon" or "Good evening"
end

function loop(input)
  if input.click then readAt = nil; sound.tick() end
  if turn > 1 or not readAt or sys.millis() - readAt > 120000 then read() end
end

function draw()
  screen.clear()
  screen.header(hello())
  if not readAt and turn <= #NAMES and not know.battery then
    screen.message("One moment", "Asking the other apps", "accent")
  else
    for i, l in ipairs(LINES) do
      local y = 27 + (i - 1) * 31
      local text, more, color = l[2]()
      screen.icon(l[1], 22, y + 13, 24, color)
      screen.text(text, 44, y, color == "dim" and "dim" or "text")
      screen.text(more, 44, y + 17, "dim", 0)
    end
  end
  screen.footer("", "Look again")
end

function command(verb)
  if verb ~= "report" then return end
  for _, k in ipairs(NAMES) do know[k] = cmd(ASK[k]) end
  local all = {}
  for i, l in ipairs(LINES) do
    local text, more = l[2]()
    all[i] = text .. ". " .. more
  end
  return all
end
