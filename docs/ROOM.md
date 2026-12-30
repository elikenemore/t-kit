# Room: sensors you plug in

**Tools > Room** shows what the air around you is like. The T-Embed has no thermometer for the room and no barometer inside, so plug in a small sensor board. Without one, Room still shows and records how warm it is inside the case, and it can [listen how loud it is](#how-loud-it-is) with the microphone that is built in.

<img src="room/now.png" width="420" alt="Temperature, humidity, CO2, pressure and light on one page"> <img src="room/history.png" width="420" alt="Temperature over 24 hours">
<img src="room/days.png" width="420" alt="The lowest and highest of each day"> <img src="room/facts.png" width="420" alt="What stood out in the last 24 hours">
<img src="room/year.png" width="420" alt="Every day of a year"> <img src="room/height.png" width="420" alt="Floors climbed">
<img src="room/usual.png" width="420" alt="A usual day as a band, with today over it"> <img src="room/night.png" width="420" alt="How the air was last night">
<img src="room/comfort.png" width="420" alt="The comfort map"> <img src="room/outlook.png" width="420" alt="Weather outlook from the air pressure">

<sub>These pictures were drawn on a PC by the firmware's own drawing code (`tools/screens.sh`). The readings are invented.</sub>

## Which sensor

Any of these, with a Qwiic or STEMMA QT socket. Room finds them by itself and you can combine several.

| Board | Measures |
|---|---|
| BME280 | Temperature, humidity, air pressure. The best one to start with |
| BME680, BME688 | The same. Their gas sensor is not used, as it warms the thermometer beside it |
| SHT40, SHT41, SHT45, SHT30, SHT31, SHTC3 | Temperature and humidity, more exact |
| HTU21D, Si7021, SHT20, SHT21, AHT20, AHT21, AHT10 | Temperature and humidity, cheap |
| TMP117 | Temperature only, to a tenth of a degree |
| BMP581, BMP580, BMP585, BMP390, BMP388, DPS310 | Air pressure, fine enough for single steps of a stair |
| BMP280, LPS22, BMP180 | Air pressure |
| SCD40, SCD41, SCD30 | CO2, temperature, humidity |
| BH1750, VEML7700 | Light |

The formulas were checked on a PC against the makers' data sheets or drivers, and the talking with made-up sensors. None of these has been on a real T-Embed yet.

When two sensors measure the same thing, the more exact one is shown.

**Where to plug it in.** The side socket nearer to the knob should carry the I2C wires (data 8, clock 18, 3.3 V). The one farther from the knob has pins 43 and 44 instead. Nobody has checked this on the device for this app yet, so if nothing shows up after a few seconds, try the other socket.

## Pages

| Page | What it shows |
|---|---|
| **Now** | Everything at once, with the last three hours in small |
| **History** | One hour to seven days. Hold the knob for the next value. A dotted line means that it was asleep or off |
| **Day by day** | The lowest and highest of each of the last seven days. The white dot is now |
| **A usual day** | From midnight to midnight: the band is what the last six days had at that time, the line in it is their mean, and the white line is today. It needs the clock to be set |
| **30 days, 90 days, a year** | One column for every day, from its lowest to its highest, with the mean as a line. It needs the clock to be set |
| **The last 24 hours** | What stood out, in words: how long it was stuffy, damp or dry, when somebody aired, whether it is warmer than usual at this time, how long it was dark. Click for the last 7 days |
| **Last night** | How the air was while it was dark, or from 10 PM to 7 AM without a light sensor: temperature, humidity and CO2, a score out of 100, and what would make it better. It is about the air, not about your sleep |
| **Comfort** | Where you are between too cold, too hot, too dry and too damp, and where you came from in the last six hours |
| **Weather outlook** | What the air pressure of the last three hours usually means. A hint, not a forecast |
| **Height** | Press where you start, then climb: feet or metres, and floors |
| **Sensors plugged in** | What it found and whether it answers |

Hold the knob for **Adjust**: units, corrections, and the height of your place. With that height the pressure reads like in the weather report. If you carry the T-Embed up a stair, the outlook leaves that jump out and only counts the weather.

**Warnings.** Under Adjust you can set a temperature that is too warm or too cold, and a humidity that is too damp. Then it beeps, blinks and says so, and again every five minutes. For that it has to stay awake, so keep it on USB. CO2 has its own reminder to open a window, which is on from the start.

**Is a window open?** With a temperature sensor, Room asks once when the room gets colder much faster than it does by itself, like "5 F colder in 13 min. Is a window open?" Then it stays quiet for two hours. In the heat it asks the same when it gets warmer.

- It asks after about 13 minutes, so airing for five or ten minutes is never a question. It needs a change of 2 F (1.2 C) at least, still going on, to below 72 F (22 C) and clearly under what the room had in the hour and a half before.
- CO2 or the water in the air has to fall too, if there is a sensor for it. A thermometer alone needs 4 F (2 C) and 16 minutes, and never asks in the heat, as that could be the sun.
- After you plug in a sensor, correct a reading or wake it up, it first watches the room for half an hour. It has to be awake to notice anything.
- **The last 24 hours** also says from when to when a window was open, if the CO2 or humidity sensor agrees.
- Turn it off with **Adjust > Ask when a window stays open**. The rules were tried on a PC with made-up rooms, not with real windows yet.

## How loud it is

This needs no sensor. Turn it on with **Adjust > Listen how loud it is**. It is off until you do.

- Every 15 seconds the microphone is on for about one second. The T-Embed works out one number from it, about how loud it was in dB, and forgets the sound at once. It never records or keeps sound, and never sends it anywhere. Only the number goes into the history.
- While it is on, a small microphone beside the title shows it on every page of Room. It is brighter in the second when it listens.
- Everything else goes first. It does not listen while the T-Embed plays something, while another app uses the microphone, while you turn the knob, and in apps that need the T-Embed for themselves. It listens with the home screen, Room, Clock, Battery, Settings or Lights open. When an app wants the microphone, it gets it at once.
- It does not listen while the T-Embed sleeps, also not with **Measure while it sleeps**. For a whole night keep it on USB: then only the screen goes dark.

<img src="room/loud.png" width="420" alt="How loud it was in the last 24 hours"> <img src="room/loudnight.png" width="420" alt="How quiet the night was, without any sensor">

It shows up like every other value: in the history, day by day, a usual day, the year, what stood out and last night. Good to know about the numbers:

- They are rough. The microphone was never compared with a real sound level meter, so it can be off by some dB, and it hisses a little itself, so a very quiet room may read too high. What you can trust is whether it got quieter or louder. The scale is the one of the Sound app, but low tones count less, as they do for our ears (A-weighting).
- Each value stands for 2 or 15 minutes. It is the mean of the sound's power, as in a sound level meter, not of the dB. So a short loud noise shows and does not get lost between quiet ones. The lowest value of a day is when it was quiet for a while.
- It hears less than half a second of every 15. A single bang in between is missed.
- **Last night** says how quiet it was. The WHO suggests less than about 30 dB in a bedroom, and single noises below 45. As the microphone is rough, the T-Embed calls it quiet up to 35, some noise up to 45, and loud above. The score is about the air only.

## Today

**Tools > Today** shows up to eight short lines about what matters now, the most useful first. It measures nothing itself: it asks Room, Battery, Clock and Settings what they know, and uses no radio and no internet.

<img src="room/today.png" width="420" alt="A morning: last night, the weather outlook, sunrise and the next alarm"> <img src="room/todo.png" width="420" alt="An evening with things to do: plug it in, close the window">

- Turn the knob to choose a line, and press it to open the page where it comes from. The side button goes back.
- Yellow is worth a look, red is worth more. A line only shows when there is something to say: good air, for example, is not a line.
- **In the morning** last night and the weather outlook come first, **in the evening** the next alarm and the battery. A snoozed alarm, a running timer, an open window and stuffy air come first at any time.
- **Does the battery last until the alarm?** It says yes or no from how long a full battery lasts the way you use it, which takes a few charges to know. Before that it only says yes, and only when the battery would even last while awake. Else it says nothing about it.
- When one thing explains another, only the first is said. With a window open it does not also say that it is colder than usual.
- It also says when the clock is not set, when the volume is 0 and an alarm is on, when the storage is nearly full, and once after a new version was installed.
- With hardly anything to say, it shows what you could add: a sensor, listening how loud it is, an alarm.

## On the other screens

With a sensor plugged in, the home screen shows temperature and humidity at the top, and the clock shows the temperature under the time.

**Guess the room** (only without a sensor) learns once how much warmer the case is than the room. It is rough, and it pauses while charging.

## Good to know

- The history has a value every 2 minutes for a day and every 15 minutes for a week. Of every day it keeps the lowest, highest and mean for a year. It is written to the flash every 20 minutes while the home screen or a calm app like Clock or Settings is open, when you leave Room, and before sleep or a restart.
- While the T-Embed sleeps, nothing is measured, unless you turn on **Adjust > Measure while it sleeps**. Then it wakes every 15 minutes for one or two seconds with a dark screen, reads the sensors and sleeps again. CO2 is left out, as that takes too long. It stops at 5 % battery. This is new and has only run on a PC so far. If it ever goes wrong, the T-Embed starts normally and turns it off by itself.
- Room uses no radio. It pauses while the NFC app is open, because the tag reader is on the same wires.
- A CO2 sensor uses a lot of power. Room stops it when the T-Embed goes to sleep. High up in the mountains it reads too little unless it knows the air pressure, so add a pressure sensor or set the height of your place.

## The battery over the months

The **Battery** app writes down one line for every day, for a year: how much the battery holds, the lowest and highest charge, the warmest moment in the case, how long the cable was in, and what was used. It also keeps the last 20 charges.

- **Over the months** draws how much the battery holds, with the value of a new one as a dashed line. After about 30 days it says how fast the battery ages, but only when the loss is bigger than the ups and downs that the battery chip always has. Before that it says from which day on it can tell.
- **Last charges** shows when, from how many percent to how many, how long it took and how warm it got. A charge counts when the battery got at least 3% fuller, or 8% when the T-Embed slept through all of it. Then it does not know how long it took.
- **Good to know** comes after a few charges: how long a full battery lasts the way you use it, how long filling it takes, and whether it is often warm or often full on the cable. Both age a battery faster. It says two things at most, and only what it really saw.
- It needs the right time for the days. Settings gets it from Wi-Fi, and the page below sets it too.
- It writes to the flash about once a day and when a charge is over. If the battery runs all the way down, up to a day can be missing.

## Live graphs on a computer

Download [`pc/room.html`](../pc/room.html) (the arrow at the top right of that page), open it in Chrome or Edge, plug the T-Embed in and press **Connect**. Close other programs that use it first, like the T-Kit window on the computer.

<img src="room/computer.png" width="640" alt="Temperature, humidity, air pressure, CO2, light and warmth in the case as graphs in a browser">

<sub>Invented readings, from the button "Look around with invented readings".</sub>

- Five minutes to seven days, and new values every two seconds. 30 days and one year show up when there is enough: the T-Embed knows the lowest and highest of every day, and the browser keeps what it saw for a year.
- The charge of the battery is there too, with how long until it is full, what the T-Embed takes, and how much the battery still holds. **Over the months, and the last charges** opens below it.
- **What matters now** has the lines of the app [Today](#today), without those that the page shows anyway. An older T-Kit does not have them.
- It says what stands out: when it was coldest and warmest, how long it was damp or stuffy, whether somebody aired the room and how fast the air was replaced, from when to when a window was open, how much water is in the air, and how long it was dark.
- **Compare** draws the day, week or hours before in gray behind each graph.
- **Hour by hour** shows each day as a row of 24 squares, darker where it was more, and says at which hour it is usually highest and lowest. With 30 days there are up to 30 rows, from what this browser has seen.
- Point at a graph, or use the arrow keys, to see all values at that time. **Save as CSV** makes a table for a spreadsheet, and **Open CSV** shows one again, also on a computer without the T-Embed.
- **Print**, or Ctrl+P, gives one or two pages on Letter or A4: what stands out, all graphs of the chosen time and the hours, in light colors also when the screen is dark.
- **Check the T-Embed** opens its calm apps one after the other for about two minutes and says what works: sensors, battery, storage, memory and how smoothly each screen moves. Good right after installing. **Copy the result** puts it on the clipboard, without the name of your Wi-Fi.
- **Apps and backup** lists the small [Lua apps](SCRIPTING.md) on the T-Embed: open one, save a copy of it, remove it, or add one from a .lua file, also by dropping it on the page.
- **Save a backup**, in the same place, makes one file. **Bring back** reads it and puts back what you tick. For the histories, Room, Clock, Lights and the games the T-Embed restarts once, by itself.

  | In the backup | Left out |
  |---|---|
  | The history of Room: seven days and the year. One from the version before this fits too. Up to 20 minutes can be missing, as it is written that often. The history of the battery, up to the last day or charge that was over | Everything that can hold a password, a code or a key: Wi-Fi, the phone link, guests, Bluetooth, radio, infrared, NFC, smart home |
  | The settings of Room, the alarms and the town of the clock, the lamp, the records of the games | Timers that are running |
  | Brightness, lights, volume, sleep, screen direction, clicks, time zone | |
  | Your Lua apps and what they saved. If you typed a password into one of them, it is in the file | |

- **New version** installs a new T-Kit over the cable, without Wi-Fi. Choose `firmware.bin`, or the zip with it inside, and press **Install**. It takes about a minute, and the T-Embed shows how far it is.
  - The page looks at the file first, and says no to one that is cut off, for another device, or not T-Kit.
  - The T-Embed takes the new version only when all of it arrived right. If the cable comes out before that, nothing has changed.
  - The new version has to run for 20 seconds. If it does not manage that, the old one comes back by itself.
  - It needs a T-Kit that knows this already. The first time, install it the way you did before.
- When it connects, it sets the clock and the time zone of the T-Embed to those of the computer, as the phone page does. So the hours are right without Wi-Fi too.
- Nothing leaves the computer. The page loads nothing from the internet and works without it.

## As a table on a computer

```sh
uv run tools/room_log.py                 # the last 24 hours, to room.csv
uv run tools/room_log.py --hours 168     # seven days
uv run tools/room_log.py --live 5        # a new row every 5 seconds
```

The file opens in any spreadsheet. For a picture of a graph, let the T-Embed draw it:

```sh
uv run --with pyserial,pillow python tools/tk.py "open room" "room page 2" "wait 1" "shot graph.png"
```

## When something goes wrong

- A plug that sits loosely loses a word now and then. Everything is read twice or has a check byte, so wrong numbers hardly ever get through.
- If a pulled plug leaves the wires blocked, T-Kit frees them again within a few seconds.
- If the storage is full, Room says so once and keeps the last saved history. If the power goes while it is saving, the history saved before that stays.

## For programs

[`examples/air.lua`](../examples/air.lua) is a small app on top of Room: one gauge and a score for the air. [`examples/morning.lua`](../examples/morning.lua) says how the night was. An app can read how loud it is, but it cannot turn the listening on.

The commands work over USB and the phone page, like those of every app. Answers are always in C, %, hPa, ppm, lux and dB, and what nobody measures is left out.

```
room now
>{"time":1798680600,"tempC":21.54,"humidity":47.8,"hPa":981.20,"seaHpa":1012.4,"co2":692,"lux":214,"caseC":32.8,"dewC":10.1,"feelsC":21.3,"comfort":"Comfortable","air":"Fresh","hPaIn3h":-1.8,"outlook":"Rain may come","climbedM":0.0,"sensors":3}

room history pressure 24
>{"what":"pressure","everyMinutes":2,"until":1798680600,"values":[986.71,986.70,null, ...]}

room stream 5
!{"event":"room","time":1798680605,"tempC":21.54, ...}
```

- `history <temp|humidity|pressure|co2|light|inside|loud> <hours>`: oldest first, the last one is now. Above 24 hours there is one value every 15 minutes.
- `days <what>` has the lowest, highest and mean of each of the last seven days, today first.
- `year <what>` has the lowest, highest and mean of every day, oldest first, up to `lastDay`.
- `facts <day|week>` has what stood out, in words.
- `asleep <on|off>`: measure every 15 minutes while it sleeps.
- `listen <on|off>`: every 15 seconds, how loud it is. `now` then has `loudDb` and `"listening":true`. Without a word it says whether it is on, how often it listened since the start, and how long the microphone takes to start.
- `stream <seconds>` sends an event that often until `room stream off`.
- `warn <warm|cold|damp> <C, or %, or off>` sets a warning. It arrives as `!{"event":"room","warning":"temp", ...}`.
- Over USB only: `file restore room.bin` takes over a file that was put beside the real one as `/room.bin.new`, and restarts. `update` takes a new version in pieces. [`cable.cpp`](../toolkit/src/cable.cpp) has the rules for both.
- `sensors` lists the boards with their addresses and uncorrected readings.
- `today list`, a command of its own, has the lines of the app Today, the most useful first. `level` is `fine`, `look`, `bad` or `tip` (nothing happened, but this could be added). `app` and `page` say where the line comes from. Temperatures are in the unit chosen in Room.

  ```
  today list
  >{"time":1798722720,"lines":[{"id":"night","text":"Last night: good air, 86 of 100","more":"67 to 70 F, 45 to 51%","app":"room","page":"night","level":"fine"}, ...]}
  ```
- `hPa` is what the sensor measures. `seaHpa` only comes when the height of the place is set.
