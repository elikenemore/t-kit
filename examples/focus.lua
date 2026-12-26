-- title: Focus
-- about: A focus timer with a ring
-- icon: clock
-- color: #a78bfa
-- commands: start | pause | reset | left | set <minutes>

local mins = store.get("mins", 25)
local state = "ready" -- ready, run, pause, done
local ends, remain
local shown = 1

local function total() return mins * 60000 end
local function left()
  if state == "run" then return math.max(0, ends - sys.millis()) end
  if state == "pause" then return remain end
  if state == "done" then return 0 end
  return total()
end

local function start()
  if state == "run" then return end
  local ms = state == "done" and total() or left()
  ends = sys.millis() + ms
  state = "run"; sound.play("c5 g5", 90)
end
local function pause()
  if state ~= "run" then return end
  remain = left(); state = "pause"; sound.play("g5 c5", 90)
end
local function reset() state = "ready"; led.off() end

local function setmins(m)
  mins = math.max(1, math.min(120, m))
  store.set("mins", mins)
end

local function endsAt()
  local h, m = (sys.time() and sys.date("%H:%M") or ""):match("(%d+):(%d+)")
  if not h then return nil end
  local t = (h * 60 + m + math.ceil(left() / 60000)) % 1440
  return string.format("%d:%02d", (t // 60 + 11) % 12 + 1, t % 60)
end

local function lights()
  if state == "done" then
    led.all(sys.millis() // 400 % 2 == 0 and "green" or "black")
    return
  end
  local lit = left() / total() * 8
  local breathe = 0.6 + 0.4 * math.sin(sys.millis() / 400)
  for i = 1, 8 do
    local v = math.max(0, math.min(1, lit - (i - 1)))
    if state == "pause" then v = v * breathe * 0.7 end
    led.set(i, screen.hsv(state == "pause" and 40 or 258, 0.7, v))
  end
end

function loop(input)
  if state == "run" and left() == 0 then
    state = "done"; sound.play("c5 e5 g5 c6:500 - g5 c6:600")
    screen.toast("Time for a break!", "green", 3000)
  end
  if input.turn ~= 0 and (state == "ready" or state == "done") then
    state = "ready"; setmins(mins + input.turn); sound.tick()
  end
  if input.click then
    if state == "run" then pause()
    elseif state == "done" then reset()
    else start() end
  end
  if input.hold and state ~= "ready" then reset(); sound.ok() end
  lights()
end

function draw()
  screen.clear()
  screen.header()
  local part = left() / total()
  if state == "done" then part = 1 end
  shown = shown + (part - shown) * 0.25
  local col = state == "pause" and "yellow" or state == "done" and "green" or "accent"
  local cx, cy = 90, 88
  screen.ring(cx, cy, 59, "panel", 11)
  if shown > 0.002 then
    screen.arc(cx, cy, 59, 11, 0, math.min(360, shown * 360), col)
    local a = math.rad(shown * 360)
    local px, py = cx + math.floor(53.5 * math.sin(a) + 0.5), cy - math.floor(53.5 * math.cos(a) + 0.5)
    screen.circle(px, py, 8, col)
    screen.circle(px, py, 3, "white")
  end
  local s = math.ceil(left() / 1000)
  screen.text(string.format("%d:%02d", s // 60, s % 60), cx, cy - (s >= 6000 and 12 or 9), "text", 3, "center")

  local x = 172
  local word = state == "run" and "Focus" or state == "pause" and "Paused" or state == "done" and "Done!" or "Ready?"
  screen.text(word, x, 46, col, 3)
  screen.text(mins .. " minute session", x, 80, "dim", 1)
  if state == "run" then
    local e = endsAt()
    if e then screen.text("Ends at " .. e, x, 102, "text", 1) end
    -- little dots that walk while you work
    local k = sys.millis() // 300 % 5
    for i = 0, 4 do screen.circle(x + 6 + i * 16, 132, i == k and 5 or 3, i == k and "accent" or "line") end
  elseif state == "pause" then
    screen.text("Hold to reset", x, 102, "text", 1)
  elseif state == "done" then
    screen.text("Take a break", x, 102, "text", 1)
  else
    screen.icon("clock", x + 16, 120, 32, "accent")
  end

  if state == "ready" then screen.footer("Minutes", "Start")
  elseif state == "run" then screen.footer("", "Pause", nil, "Reset")
  elseif state == "pause" then screen.footer("", "Resume", nil, "Reset")
  else screen.footer("Minutes", "OK") end
end

function command(verb, args)
  if verb == "start" then start(); return true end
  if verb == "pause" then pause(); return true end
  if verb == "reset" then reset(); return true end
  if verb == "left" then return left() // 1000 end
  if verb == "set" then
    local m = tonumber(type(args) == "table" and args[1] or args)
    if m then reset(); setmins(math.floor(m)); return mins end
  end
end

function stop() led.off() end
