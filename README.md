<div align="center">

<img src="docs/shots/demo.gif" width="726" alt="A T-Embed showing T-Kit's apps one after another">

# T-Kit

**Firmware for the LilyGO T-Embed CC1101: radio, remotes, tags, Bluetooth, Wi-Fi and sound on one knob.**

[![build](https://github.com/elikenemore/t-kit/actions/workflows/build.yml/badge.svg)](https://github.com/elikenemore/t-kit/actions/workflows/build.yml)
[![release](https://img.shields.io/github/v/release/elikenemore/t-kit)](https://github.com/elikenemore/t-kit/releases/latest)
[![license](https://img.shields.io/github/license/elikenemore/t-kit)](LICENSE)

[**Install from your browser**](https://elikenemore.github.io/t-kit/) · [Apps](#apps) · [Phone](#use-it-from-your-phone) · [Claude](#ask-claude-for-an-app) · [Write an app](docs/SCRIPTING.md) · [Build](#build-it-yourself)

</div>

T-Kit replaces the software on the T-Embed CC1101 with 18 apps that explain what they find in plain words. It tells you what kind of remote you just pressed, which Wi-Fi channel is crowded, what is on a tag and whether a tracker is following you. You can drive all of it from a phone, and you can ask Claude to write a new app and have it on the device a minute later.

<table>
<tr>
<td width="33%"><img src="docs/shots/rf.png" alt="Find a remote"><br><b>Find a remote</b><br>Press any radio remote and see its frequency, strength and code type</td>
<td width="33%"><img src="docs/shots/fob.png" alt="Key fob check"><br><b>Key fob check</b><br>Two presses show whether a key uses a safe rolling code</td>
<td width="33%"><img src="docs/shots/sensors.png" alt="Sensors nearby"><br><b>Sensors</b><br>Weather, door and tire sensors in range, with history</td>
</tr>
<tr>
<td><img src="docs/shots/ble.png" alt="Bluetooth radar"><br><b>Bluetooth</b><br>What is around you, how close, and what it says about itself</td>
<td><img src="docs/shots/wifi.png" alt="Wi-Fi channels"><br><b>Wi-Fi</b><br>Channels, signal finder, speed and lag tests</td>
<td><img src="docs/shots/smart.png" alt="Roku remote over Wi-Fi"><br><b>Smart home</b><br>Roku, Hue, Sonos, WLED and more over Wi-Fi</td>
</tr>
<tr>
<td><img src="docs/shots/ir.png" alt="Infrared remote"><br><b>Infrared</b><br>TV and air conditioner remotes, or learn your own</td>
<td><img src="docs/shots/radio.png" alt="Internet radio"><br><b>Radio</b><br>Thousands of stations over Wi-Fi</td>
<td><img src="docs/shots/nfc.png" alt="A Wi-Fi card read from a tag"><br><b>NFC</b><br>Read tags, write stickers that open a page or join Wi-Fi</td>
</tr>
<tr>
<td><img src="docs/shots/create.png" alt="Bluetooth MIDI knob"><br><b>Create</b><br>Become a gamepad, MIDI knob, slide clicker, beacon or guest Wi-Fi</td>
<td><img src="docs/shots/claude.png" alt="Claude"><br><b>Claude</b><br>Ask for an app or a change in plain words</td>
<td><img src="docs/shots/sound.png" alt="Sound wave"><br><b>Sound</b><br>Level meter, spectrum, tuner and recorder</td>
</tr>
</table>

<sub>The pictures come from the real screen. Names and readings in them are made up.</sub>

## Install

You need a **T-Embed CC1101** (ESP32-S3, 16 MB flash). Other T-Embed models have different wiring and will not work.

**In the browser:** open [the install page](https://elikenemore.github.io/t-kit/) in Chrome or Edge on a computer, connect the T-Embed by USB and press Install. It takes about a minute.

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
| **Wi-Fi** | Networks nearby, busy channels, signal finder, speed test, lag test that tells Wi-Fi trouble from internet trouble, share your network as a QR code |
| **Bluetooth** | Radar of devices nearby, find one by its signal, spot trackers that travel with you, look inside a device, test a mouse, keyboard or gamepad |
| **Infrared** | Ready-made TV remotes, air conditioners, learn buttons from an old remote, timers |
| **NFC** | Read stickers and cards, write web links, Wi-Fi details, contacts and text to stickers |
| **Smart home** | Roku, Hue, Sonos, Google Cast, WLED, WiZ, LIFX, Govee, Kasa, Shelly and Tasmota, found by themselves on your Wi-Fi |
| **Create** | Make the T-Embed a phone remote, slide clicker, Windows wheel, gamepad, MIDI knob, smart button, sensor or beacon, or open a guest Wi-Fi with a message board |
| **PC Knob** | Volume and media dial for a computer |
| **Claude** | Ask for an app or a change |
| **Phone** | Connect a phone by Wi-Fi or Bluetooth |
| **Sound** | Level, spectrum, tuner, recorder, metronome, tones |
| **Clock** | Alarms, timers, stopwatch, focus timer, weather |
| **Radio** | Internet radio by genre, country or place |
| **Lights** | Lamp, flashlight, mood light, dances to sound |
| **Games** | Six games made for a knob |
| **Battery** | Charge, health, use over time |
| **Settings** | Screen, sound, time, storage |

## Use it from your phone

Open **Phone** on the T-Embed and scan the code on its screen. The page shows the live screen with all buttons, your saved remotes and lights, an app list and a box for Claude. Nothing has to be installed: the T-Embed serves the page itself. "Add to Home Screen" makes it look like an app.

- **Home Wi-Fi** is the normal way.
- **Without Wi-Fi** the T-Embed opens its own network.
- **Bluetooth** works from Chrome on Android and on computers. Safari on the iPhone does not let web pages use Bluetooth, so use Wi-Fi there.

Every phone needs the 6-digit code from the screen once.

## Ask Claude for an app

> "Make a tea timer: I turn the knob to set the minutes, and the ring of lights fills up."

Claude writes a small Lua app, puts it on the device and starts it. You can type the request on the phone page or say it into the T-Embed.

This runs through a small helper on your computer and uses **your own** [Claude Code](https://claude.com/claude-code) login. Install Claude Code and [uv](https://docs.astral.sh/uv/), then:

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
- **No opening of cars, garages or doors.** Rolling codes are recognized and explained, never stored or sent. There is no jamming, no Wi-Fi disconnecting and no card copying in T-Kit.
- **No 5 GHz Wi-Fi.** The chip only has 2.4 GHz.

Sending by radio is regulated. In the US, FCC Part 15 applies. Only send to devices that are yours.

## What has been tested

Version 2.0 was tested on one T-Embed CC1101, a Windows PC and a test Wi-Fi network. What nobody has tried yet is listed too. If you try one of those, [tell me how it went](https://github.com/elikenemore/t-kit/issues/new/choose).

| | Worked on the real device | Not tried yet |
|---|---|---|
| **All apps** | Every app opens, shows all its pages and closes again without a restart | Long use on battery |
| **RF Scanner** | Tuning from 300 to 928 MHz, catching short signals from unknown senders at 903 to 915 MHz | Many brands of remotes and car keys, sending a saved remote |
| **Sensors** | Listening on all bands. The decoders passed tests with made-up signals | A real sensor of any brand |
| **Wi-Fi** | Joining, speed test, lag test, channel map | |
| **Bluetooth** | Radar, trackers, looking inside a test device on the PC | Testing a real mouse or keyboard, AirPods battery |
| **Infrared** | Screens and saved remotes | TVs and air conditioners with version 2.0 |
| **NFC** | The reader answers, and the tag formats pass their self-test | Reading and writing real tags with version 2.0 |
| **Smart home** | Everything, but only with simulated devices on the PC | Real products |
| **Radio** | MP3 and AAC stations, song titles, search, reconnecting | Hours of listening |
| **Create** | A PC found the phone remote, clicker, wheel and MIDI knob, and played notes with MIDI | Pairing with phones, Home Assistant, guests on the guest Wi-Fi |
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
| `docs` | Lua guide and pictures |
| `examples` | A Lua app to start from |
| `tools` | Check every app on a real device, take the pictures |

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

T-Kit's own code is under the [MIT license](LICENSE). It stands on [arduino-esp32](https://github.com/espressif/arduino-esp32), [RadioLib](https://github.com/jgromes/RadioLib), [IRremoteESP8266](https://github.com/crankyoldgit/IRremoteESP8266), [NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino), [TFT_eSPI](https://github.com/Bodmer/TFT_eSPI), [Lua](https://www.lua.org) and others, listed with their licenses in [THIRD_PARTY.md](THIRD_PARTY.md). Station lists come from [radio-browser.info](https://www.radio-browser.info). The packet descriptions of the [rtl_433](https://github.com/merbanan/rtl_433) project made the sensor decoder possible.

T-Kit is a hobby project. It is not made or endorsed by LilyGO, Anthropic, Roku or any other company named here.
