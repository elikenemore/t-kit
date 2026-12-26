<div align="center">

<img src="docs/shots/demo.gif" width="726" alt="A T-Embed showing T-Kit's apps one after another">

# T-Kit

**Firmware for the LilyGO T-Embed CC1101: radio, remotes, tags, Bluetooth, Wi-Fi and sound on one knob.**

[![build](https://github.com/elikenemore/t-kit/actions/workflows/build.yml/badge.svg)](https://github.com/elikenemore/t-kit/actions/workflows/build.yml)
[![release](https://img.shields.io/github/v/release/elikenemore/t-kit)](https://github.com/elikenemore/t-kit/releases/latest)
[![license](https://img.shields.io/github/license/elikenemore/t-kit)](LICENSE)

[**Install from your browser**](https://elikenemore.github.io/t-kit/) · [Apps](#apps) · [Phone](#use-it-from-your-phone) · [Guests](#a-wi-fi-for-your-guests) · [Extender](#one-wi-fi-login-for-all-your-devices) · [Flyover](#find-yourself-by-the-sound-of-planes) · [Claude](#ask-claude-for-an-app) · [Write an app](docs/SCRIPTING.md) · [Build](#build-it-yourself)

</div>

T-Kit replaces the software on the T-Embed CC1101 with 22 apps that explain what they find in plain words. It tells you what kind of remote you just pressed, which Wi-Fi channel is crowded, what is on a tag and whether a tracker is following you. You can drive all of it from a phone, open a guest Wi-Fi with party games, and ask Claude to write a new app that is on the device a minute later.

<table>
<tr>
<td width="33%"><img src="docs/shots/rf.png" alt="Find a remote"><br><b>Find a remote</b><br>Press any radio remote and see its frequency, strength and code type</td>
<td width="33%"><img src="docs/shots/fob.png" alt="Key fob check"><br><b>Key fob check</b><br>Two presses show whether a key uses a safe rolling code</td>
<td width="33%"><img src="docs/shots/sensors.png" alt="Sensors nearby"><br><b>Sensors</b><br>Weather, door and tire sensors in range, with history</td>
</tr>
<tr>
<td><img src="docs/shots/ble.png" alt="Bluetooth radar"><br><b>Bluetooth</b><br>What is around you, how close, and what it says about itself</td>
<td><img src="docs/shots/wifi.png" alt="Wi-Fi channels"><br><b>Wi-Fi</b><br>How far each network is, busy channels, speed and lag tests</td>
<td><img src="docs/shots/smart.png" alt="Roku remote over Wi-Fi"><br><b>Smart home</b><br>Roku, Hue, Sonos, WLED and more over Wi-Fi</td>
</tr>
<tr>
<td><img src="docs/shots/ir.png" alt="Infrared remote"><br><b>Infrared</b><br>TV and air conditioner remotes, or learn your own</td>
<td><img src="docs/shots/radio.png" alt="Internet radio"><br><b>Radio</b><br>Thousands of stations over Wi-Fi</td>
<td><img src="docs/shots/nfc.png" alt="A Wi-Fi card read from a tag"><br><b>NFC</b><br>Read tags, write stickers that open a page or join Wi-Fi</td>
</tr>
<tr>
<td><img src="docs/shots/create.png" alt="Bluetooth MIDI knob"><br><b>Create</b><br>Become a gamepad, MIDI knob, slide clicker or beacon</td>
<td><img src="docs/shots/claude.png" alt="Claude"><br><b>Claude</b><br>Ask for an app or a change in plain words</td>
<td><img src="docs/shots/sound.png" alt="Sound wave"><br><b>Sound</b><br>Level meter, spectrum, tuner and recorder</td>
</tr>
<tr>
<td><img src="docs/shots/guests.png" alt="A game on the guest Wi-Fi"><br><b>Guest Wi-Fi</b><br>Friends join, get internet and play games on their phones</td>
<td><img src="docs/shots/lights.png" alt="Choosing the color of a light"><br><b>Lights at home</b><br>Any color for lamps, strips and smart fireplaces</td>
<td><img src="docs/shots/prank.png" alt="A joke Bluetooth device"><br><b>Pranks</b><br>A Haunted Toaster in everyone's Bluetooth list, and hidden noises</td>
</tr>
<tr>
<td><img src="docs/shots/flyover.png" alt="The sound of a passing plane as falling lines"><br><b>Flyover</b><br>Hears a plane pass and draws how its pitch falls</td>
<td><img src="docs/shots/flyover-map.png" alt="A map with the place that was found"><br><b>Where am I?</b><br>Two or three planes later it knows where you are, without GPS</td>
<td><img src="docs/shots/extend.png" alt="The Extender with a phone and a laptop on it"><br><b>Extender</b><br>Phone and laptop share one Wi-Fi login</td>
</tr>
</table>

<sub>The pictures come from the real screen. Names and readings in them are made up.</sub>

## Install

You need a **T-Embed CC1101** (ESP32-S3, 16 MB flash). Other T-Embed models have different wiring and will not work.

**In the browser:** open [the install page](https://elikenemore.github.io/t-kit/) in Chrome or Edge on a computer, connect the T-Embed by USB and press Install. It takes about a minute. To update, do the same and leave "Erase device" off, so your networks, remotes and apps stay.

**From a file:** download `tkit-full.bin` from the [latest release](https://github.com/elikenemore/t-kit/releases/latest), then:

```sh
pip install esptool
esptool --chip esp32s3 --baud 921600 write-flash 0x0 tkit-full.bin
```

If the port does not show up, hold the knob down while you plug the cable in. To go back to LilyGO's software, write the firmware file from [their repository](https://github.com/Xinyuan-LilyGO/T-Embed-CC1101) the same way.

## Controls

| Do this | It means |
|---|---|
| Turn the knob | Move or change |
| Click the knob | Open or do it |
| Hold the knob | The second choice, shown at the bottom of the screen |
| Side button | Back |
| Hold the side button | Home |

## Apps

| App | What you can do with it |
|---|---|
| **RF Scanner** | Find a remote's frequency, check a key fob, see the spectrum, follow a signal to its source, save and send simple fixed-code remotes such as lamps and fans |
| **Sensors** | Read weather stations, door contacts, motion and rain sensors and tire pressure sensors around you, name them, set alarms |
| **Wi-Fi** | How far away each network is, busy channels, signal finder, speed test, lag test that tells Wi-Fi trouble from internet trouble, share your network as a QR code |
| **Bluetooth** | Radar of devices nearby, find one by its signal, spot trackers that travel with you, look inside a device, test a mouse, keyboard or gamepad |
| **Infrared** | Ready-made TV remotes, air conditioners, learn buttons from an old remote, timers, help with aiming and [reaching further](#infrared-that-reaches-further) |
| **NFC** | Read stickers and cards, write web links, Wi-Fi details, contacts and text to stickers |
| **Smart home** | Roku, Hue, Sonos, Google Cast, WLED, WiZ, LIFX, Govee, Kasa, Shelly and Tasmota, found by themselves on your Wi-Fi. Smart Life and Tuya lights, plugs and fireplaces [after a one-time setup](docs/SMART-LIFE.md) |
| **Create** | Make the T-Embed a phone remote, slide clicker, Windows wheel, gamepad, MIDI knob, smart button, sensor, beacon or Bluetooth name tag |
| **Guest Wi-Fi** | Friends join and get internet, a message board and party games, which stays on while you use other apps |
| **Extender** | Your phone and laptop share the T-Embed's Wi-Fi connection, for places that allow only one device |
| **PC Knob** | Volume and media dial for a computer |
| **Claude** | Ask for an app or a change |
| **Phone** | Connect a phone by Wi-Fi or Bluetooth |
| **Sound** | Level, spectrum, tuner, recorder, metronome, tones |
| **Flyover** | Draws the sound of passing planes, names them and works out [where you are](#find-yourself-by-the-sound-of-planes) from it |
| **Clock** | Alarms, timers, stopwatch, focus timer, weather |
| **Radio** | Internet radio by genre, country or place |
| **Lights** | Lamp, flashlight, mood light, dances to sound |
| **Games** | Six games made for a knob |
| **Pranks** | A joke Bluetooth device, hidden noises, a TV remote with a mind of its own |
| **Battery** | Charge, health, use over time |
| **Settings** | Screen, sound, time, storage |

## Use it from your phone

Open **Phone** on the T-Embed and scan the code on its screen. The page shows the live screen with all buttons, your saved remotes and lights, an app list and a box for Claude. Nothing has to be installed: the T-Embed serves the page itself. "Add to Home Screen" makes it look like an app.

- **Home Wi-Fi** is the normal way.
- **Without Wi-Fi** the T-Embed opens its own network.
- **Bluetooth** works from Chrome on Android and on computers. Safari on the iPhone does not let web pages use Bluetooth, so use Wi-Fi there.

Every phone needs the 6-digit code from the screen once.

## A Wi-Fi for your guests

Open **Guest Wi-Fi** and switch it on. Friends scan the code on the screen, type a name and are in. Their phones get internet through the T-Embed when it is connected to your home Wi-Fi, but they never see your home network or the devices in it. The network stays on while you use other apps, until you switch it off.

There is a message board, buzzers for quiz nights, votes, and games everyone plays on their own phone: quiz, draw and guess, who is the spy, tug of war and more. Claude can add a few quiz questions of your own: just ask. The internet is good for chatting and browsing, not for videos: everything passes through one small chip.

## One Wi-Fi login for all your devices

<img src="docs/shots/extend.png" width="420" alt="The Extender with a phone and a laptop on it">

Some Wi-Fi lets in only one device. Open **Extender**, let the T-Embed join that Wi-Fi, and connect your phone and laptop to the T-Embed instead. The outer network sees one device. There is no page to fill in and no game, just internet, and it runs in the background while you use other apps. If the Wi-Fi has a login page, it opens on the first phone that joins, and then everyone is online.

All devices together get about 7 Mbit/s, on 2.4 GHz. That is fine for browsing, chats and music. It does not work with a company or school Wi-Fi that asks for a user name before you are connected, and some places do not allow sharing, so check their rules.

## Find yourself by the sound of planes

<img src="docs/shots/flyover-phone.png" align="right" width="250" alt="Flyover on a phone: the sound as mountains in 3D, and the place on a map">

A plane sounds higher while it comes and lower once it has passed. How fast its pitch falls tells how fast it flew and how close it came. A public list says where every plane was at that second. The place where both agree is where you are, so the T-Embed finds itself with nothing but its microphone and the internet, no GPS.

1. Open **Flyover** and choose **Options > Start area**: a town near you, or a rough guess from your internet address.
2. Put the T-Embed outside in a quiet spot and leave it there.
3. Wait for planes. The first one often leaves two possible places, the next one or two decide.

**Play a demo** shows all of it in about a minute, with invented planes around a hidden place. On the phone page, **Show Flyover here** adds the sound in 3D and lets the phone do the calculating, which is faster.

Small propeller planes work best, up to about 3 miles away. Airliners are usually too high and have no clear tone. In simulated evenings, two planes were enough about half to three quarters of the time, and three planes three quarters of the time or more. The place was then mostly right to about 100 yards. **Nobody has tried it with real planes yet**, so please [tell me](https://github.com/elikenemore/t-kit/issues/new/choose) what you get.

The sound never leaves the T-Embed and its phone page. The rough start area goes to a flight list ([adsb.fi](https://adsb.fi), or [adsb.lol](https://adsb.lol)) and to [open-meteo.com](https://open-meteo.com) for the temperature and the height of the land. The guess from your internet address comes from [ipwho.is](https://ipwho.is), and only if you choose it. Without a start area, nothing is sent.

<br clear="right">

## Infrared that reaches further

The T-Embed's infrared light is small and shines in a narrow beam, so it has to point at the TV: the top edge of the T-Embed is the end that sends. **Infrared > Reach further** helps you aim. For more range you can connect an infrared light board (the kind for Arduino, with three pins) to the side socket farther from the knob: signal to 43, plus to 3V3, minus to GND. Then switch on "Extra light on the side socket" there.

A Roku, or any other TV found by **Smart home**, does not need aiming at all. If a Roku refuses, allow it on the TV under Settings > System > Advanced system settings > Control by mobile apps.

## Ask Claude for an app

> "Make a tea timer: I turn the knob to set the minutes, and the ring of lights fills up."

Claude writes a small Lua app, puts it on the device and starts it. It can also use the T-Embed for you: "make the lamp warm orange", "what is this remote?". There are three ways:

| | You need | It costs |
|---|---|---|
| **Right on the phone page** | Your own key from [platform.claude.com](https://platform.claude.com) | A few cents each time. Claude Max and Ultra [include credit for it](https://platform.claude.com/docs/en/about-claude/api-credits-for-subscribers) |
| **With the Claude app on your phone** | Nothing else. You copy a text into the app and paste the answer back | Nothing beyond your plan |
| **With a computer** | [Claude Code](https://claude.com/claude-code) and [uv](https://docs.astral.sh/uv/) on it | Nothing beyond your plan |

The key stays in your phone's browser and goes only to Claude, never to the T-Embed. The page itself comes from the T-Embed without encryption, so use a key only on a Wi-Fi you trust.

For the way with a computer, start the helper. It uses **your own** Claude Code login, and then you can also speak the request into the T-Embed:

```sh
git clone https://github.com/elikenemore/t-kit
cd t-kit
uv run --script pc/tkit.py          # on Windows you can double-click T-Kit.bat
```

The helper also opens the page on your computer. To work with the T-Embed from any Claude Code session, open the session in this folder: [`.mcp.json`](.mcp.json) gives it tools to see the screen, press buttons, run commands and install apps.

Anything that sends by radio, infrared or Bluetooth on Claude's request has to be confirmed on the T-Embed first.

## Write an app yourself

Apps are single Lua files, and they start without flashing:

```lua
-- title: Counter
-- about: Counts your clicks
-- icon: plus
-- color: #4ade80
local n = store.get("n", 0)

function loop(input)
  if input.click then n = n + 1; store.set("n", n); sound.tick() end
  if input.hold then n = 0; store.set("n", n) end
end

function draw()
  screen.clear()
  screen.header()
  screen.text(n, 160, 64, "text", 4, "center")
  screen.footer("", "Add one", "Home", "Back to 0")
end
```

The [guide](docs/SCRIPTING.md) covers the screen, lights, sound, sensors, storage and the web. [`examples/focus.lua`](examples/focus.lua) is a complete app, exactly as Claude wrote it for this request: "Make a focus timer: 25 minutes, turn to change the time, click to start and pause, with a nice ring and the lights counting down with it".

## What it does not do

- **No FM or AM.** The CC1101 receives short data signals between 300 and 928 MHz, not music. The Radio app plays stations from the internet.
- **No reading of connected Bluetooth or 2.4 GHz devices.** A wireless mouse talks to its own receiver in a way this hardware cannot follow. You can see that a Bluetooth device is there, and read everything from one that you pair with the T-Embed yourself.
- **No opening of cars, garages or doors.** Rolling codes are recognized and explained, never stored or sent. There is no jamming, no Wi-Fi disconnecting, no Bluetooth pop-up spam and no card copying in T-Kit.
- **No 5 GHz Wi-Fi.** The chip only has 2.4 GHz.

Sending by radio is regulated. In the US, FCC Part 15 applies. Only send to devices that are yours.

## What has been tested

Version 2.2 was tested on one T-Embed CC1101, a Windows PC, an iPhone and a home Wi-Fi network. What nobody has tried yet is listed too. If you try one of those, [tell me how it went](https://github.com/elikenemore/t-kit/issues/new/choose).

| | Worked on the real device | Not tried yet |
|---|---|---|
| **All apps** | Every app opens, shows all its pages and closes again without a restart | Long use on battery |
| **RF Scanner** | Tuning from 300 to 928 MHz, catching short signals from unknown senders at 903 to 915 MHz | Many brands of remotes and car keys, sending a saved remote |
| **Sensors** | Listening on all bands. The decoders passed tests with made-up signals | A real sensor of any brand |
| **Wi-Fi** | Joining, speed test, lag test, channel map | |
| **Bluetooth** | Radar, trackers, looking inside a test device on the PC | Testing a real mouse or keyboard, AirPods battery |
| **Infrared** | A Roku TV, from close by. The beam is narrow, so aim the T-Embed well. The light was measured at 38 kHz, as TVs want it | Air conditioners, other brands of TVs |
| **NFC** | Writing link stickers and opening them with an iPhone | Wi-Fi stickers with an Android phone |
| **Smart home** | Finding real Roku TVs. Controlling lights, plugs and TVs only with simulated devices on the PC | Controlling real products |
| **Flyover** | Listening for over a minute at full speed, live planes around a city on the map, and the demo, on the device alone and with the phone page in a browser on a PC. It found its hidden place both times | A real plane |
| **Radio** | MP3 and AAC stations, song titles, search, reconnecting | Hours of listening |
| **Create** | A PC found the phone remote, clicker, wheel and MIDI knob, and played notes with MIDI | Pairing with phones, Home Assistant |
| **Guest Wi-Fi** | A phone joined, gave a name, wished for a game and played a whole quiz. A PC used the internet through it at about 7 Mbit/s, also while other apps were opened. It could not reach the home network | Several guests at the same time, a whole evening on battery |
| **Extender** | A laptop used the internet through it, also after a restart and with a new name and password | Phone and laptop together, hotel networks with a login page |
| **Pranks** | A PC saw the joke device, also while another app was open | Pairing the joke device with a phone, the ghost remote on a real TV |
| **Phone page** | Over Wi-Fi in a browser. Over Bluetooth the connection itself, with a test program on the PC | The page over Bluetooth, on the T-Embed's own network, on an iPhone |
| **Claude** | A focus timer, from the question to the running app in one minute | Speaking the request into the T-Embed |

## Build it yourself

With [PlatformIO](https://platformio.org/install/cli):

```sh
cd toolkit
pio run -t upload
```

| Folder | Contents |
|---|---|
| `toolkit/src` | The firmware. `app_*.cpp` is one file per app, `core.h` holds everything apps share |
| `web` | The phone page. The build packs it into the firmware |
| `pc` | Helper for the computer: page over USB, Claude, speech recognition, MCP server |
| `docs` | Lua guide, Smart Life setup and pictures |
| `examples` | A Lua app to start from |
| `tools` | Check every app on a real device, take the pictures, build Claude for the phone page, play the guest games on a computer |

To add an app in C++, copy a small one such as `app_battery.cpp` and add it to `main.cpp`. Every app also answers text commands over USB, Wi-Fi and Bluetooth: send `help`.

<details>
<summary>Pins and radio bands</summary>

| Part | Pins |
|---|---|
| CC1101 radio | CS 12, GDO0 3, GDO2 38, antenna switch 47 and 48, shared SPI 11, 9, 10 |
| Screen ST7789, 320 x 170 | CS 41, DC 16, backlight 21, shared SPI |
| SD card | CS 13, shared SPI |
| PN532 NFC, BQ27220 gauge, BQ25896 charger | I2C 8 and 18 |
| Infrared | send 2, receive 1 |
| Microphone (PDM) | clock 39, data 42 |
| Speaker (MAX98357A) | 46, 40, 7 |
| 8 LEDs (WS2812) | 14 |
| Knob | 4, 5, press 0 |
| Side button | 6 |
| Power for radio and LEDs | 15 |

The CC1101 covers 300 to 348, 387 to 464 and 779 to 928 MHz.

</details>

## Help out

Reports from other homes are the most useful thing: a remote that is not recognized, a TV without a working code, a sensor that shows up as "unknown". Open an [issue](https://github.com/elikenemore/t-kit/issues) with what the screen says. Pull requests are welcome.

## Credits and license

T-Kit's own code is under the [MIT license](LICENSE). It stands on [arduino-esp32](https://github.com/espressif/arduino-esp32), [RadioLib](https://github.com/jgromes/RadioLib), [IRremoteESP8266](https://github.com/crankyoldgit/IRremoteESP8266), [NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino), [TFT_eSPI](https://github.com/Bodmer/TFT_eSPI), [Lua](https://www.lua.org) and others, listed with their licenses in [THIRD_PARTY.md](THIRD_PARTY.md). Station lists come from [radio-browser.info](https://www.radio-browser.info), flights from [adsb.fi](https://adsb.fi) and [adsb.lol](https://adsb.lol), weather and heights from [Open-Meteo](https://open-meteo.com). Flyover's idea comes from [a video by colsto](https://youtu.be/UytYrhYLOKI). The packet descriptions of the [rtl_433](https://github.com/merbanan/rtl_433) project made the sensor decoder possible.

T-Kit is a hobby project. It is not made or endorsed by LilyGO, Anthropic, Roku or any other company named here.
