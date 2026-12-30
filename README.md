<div align="center">

<img src="docs/shots/demo.gif" width="726" alt="A T-Embed showing T-Kit's apps one after another">

# T-Kit

**Firmware for the LilyGO T-Embed CC1101: radio, remotes, tags, Bluetooth, Wi-Fi and sound on one knob.**

[![build](https://github.com/elikenemore/t-kit/actions/workflows/build.yml/badge.svg)](https://github.com/elikenemore/t-kit/actions/workflows/build.yml)
[![release](https://img.shields.io/github/v/release/elikenemore/t-kit)](https://github.com/elikenemore/t-kit/releases/latest)
[![license](https://img.shields.io/github/license/elikenemore/t-kit)](LICENSE)

[**Install from your browser**](https://elikenemore.github.io/t-kit/) · [Apps](#apps) · [Phone](#use-it-from-your-phone) · [Guests](#a-wi-fi-for-your-guests) · [Extender](#one-wi-fi-login-for-all-your-devices) · [Claude](#ask-claude-for-an-app) · [Write an app](docs/SCRIPTING.md) · [Build](#build-it-yourself)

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
<td><img src="docs/shots/wifi.png" alt="Wi-Fi channels"><br><b>Wi-Fi</b><br>Radar for networks and devices, busy channels, speed and lag tests</td>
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
<td><img src="docs/shots/extend.png" alt="The Extender with a phone and a laptop on it"><br><b>Extender</b><br>Phone and laptop share one Wi-Fi login</td>
<td><img src="docs/shots/clock.png" alt="The focus timer"><br><b>Clock</b><br>Alarms, timers, a focus timer and the weather</td>
<td><img src="docs/shots/game.png" alt="A game on the T-Embed"><br><b>Games</b><br>Small games for the knob, with high scores</td>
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
| **RF Scanner** | Find a remote's frequency, check a key fob, see the spectrum, follow a signal to its source, record and replay any remote it reads, such as lamps, fans and gates |
| **Sensors** | Read weather stations, door contacts, motion and rain sensors and tire pressure sensors around you, name them, set alarms |
| **Wi-Fi** | How far away each network and each device on yours is, busy channels, signal finder, speed test, lag test that tells Wi-Fi trouble from internet trouble, who is on it, share your network as a QR code |
| **Bluetooth** | Radar of devices nearby, find one by its signal, spot trackers that travel with you, look inside a device, test a mouse, keyboard or gamepad |
| **Infrared** | Ready-made TV remotes, air conditioners, learn buttons from an old remote, timers, help with aiming and [reaching further](#infrared-that-reaches-further) |
| **NFC** | Read stickers and cards, write web links, Wi-Fi details, contacts and text to stickers |
| **Smart home** | Roku, Hue, Sonos, Google Cast, WLED, WiZ, LIFX, Govee, Kasa, Shelly and Tasmota, found by themselves on your Wi-Fi. Smart Life and Tuya lights, plugs and fireplaces [after a one-time setup](docs/SMART-LIFE.md). It also [lists everything else on your Wi-Fi](#who-is-on-my-wi-fi), helps you find it, and rings [when the washer is done](#is-the-washer-done) |
| **Create** | Make the T-Embed a phone remote, slide clicker, Windows wheel, gamepad, MIDI knob, smart button, sensor, beacon or Bluetooth name tag |
| **Guest Wi-Fi** | Friends join and get internet, a message board and party games, which stays on while you use other apps |
| **Extender** | Your phone and laptop share the T-Embed's Wi-Fi connection, for places that allow only one device |
| **PC Knob** | Volume and media dial for a computer |
| **Claude** | Ask for an app or a change |
| **Phone** | Connect a phone by Wi-Fi or Bluetooth |
| **Sound** | Level, spectrum, tuner, recorder, metronome, tones |
| **Clock** | Alarms, timers, stopwatch, focus timer, weather, and a page with the sun and the moon that needs no internet |
| **Radio** | Internet radio by genre, country or place |
| **Lights** | Lamp, flashlight, mood light, dances to sound |
| **Games** | Six games made for a knob |
| **Pranks** | A joke Bluetooth device, hidden noises, a TV remote with a mind of its own |
| **Today** | One look at what matters now: the next alarm and whether the battery lasts until then, last night, stuffy or damp air, an open window, the weather outlook, sunrise and the moon. It puts together what Room, Battery and Clock know. [How it chooses](docs/ROOM.md#today) |
| **Room** | Temperature, humidity, air pressure, CO2 and light from a small sensor you plug in, with graphs for a week, comfort, warnings, a weather outlook and how many floors you climbed. If you turn it on, also how loud it is, without any sensor and without recording. Live graphs on a computer too. [How it works](docs/ROOM.md), and [how to try a new version](docs/TRY.md) |
| **Battery** | Charge, health, use over time, which app takes how much, how it ages over the months, and the last charges |
| **Settings** | Screen, also darker at night by itself, sound, time, storage |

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

Some Wi-Fi lets in only one device. Open **Extender**, let the T-Embed join that Wi-Fi, and connect your phone and laptop to the T-Embed instead. The outer network sees one device. There is no page to fill in and no game, just internet, and it runs in the background while you use other apps. If the Wi-Fi has a login page, the T-Embed says so. Join the Extender with your phone and log in there, once for all your devices. If no page opens, open neverssl.com on the phone.

All devices together get about 7 Mbit/s, on 2.4 GHz. That is fine for browsing, chats and music. Up to 8 devices can share it. If the network counts devices, disconnect your phone and laptop from it first, so the T-Embed gets the place.

It can also join Wi-Fi that asks for a user name and a password, as many schools and companies have. Pick the network in **Wi-Fi**, type both once, and the T-Embed remembers them. It can't check whether such a network is the real one, so only do this where you trust the place. Networks that want a certificate do not work. Some places do not allow sharing, so check their rules.

## Infrared that reaches further

The T-Embed's infrared light is small and shines in a narrow beam, so it has to point at the TV: the top edge of the T-Embed is the end that sends. **Infrared > Reach further** helps you aim. For more range you can connect an infrared light board (the kind for Arduino, with three pins) to the side socket farther from the knob: signal to 43, plus to 3V3, minus to GND. Then switch on "Extra light on the side socket" there.

A Roku, or any other TV found by **Smart home**, does not need aiming at all. If a Roku refuses, allow it on the TV under Settings > System > Advanced system settings > Control by mobile apps.

## Who is on my Wi-Fi

<img src="docs/shots/who.png" width="420" alt="Everything on the Wi-Fi, with names">

**Smart home > On my Wi-Fi** lists every device on the Wi-Fi the T-Embed is connected to: phones, computers, TVs and smart gadgets, with name, maker and address. The first look takes about ten seconds. After that the list stays live and tells you who joins and who goes quiet. **Wi-Fi > Who is on it** opens the same list, and so does the phone page under Remotes.

Some gadgets don't say what they are. Hold the knob for **Which is it?**, pull the plug of the one you are looking for, and T-Kit tells you which one went quiet. Then give it your own name.

### Find a device by its Wi-Fi

<img src="docs/shots/radar.png" width="420" alt="Radar of the devices on the Wi-Fi">

**Wi-Fi > Device radar** shows roughly how near each device is. Click one and walk around: the T-Embed shows and beeps whether you get warmer or colder. It only does this for devices on your own Wi-Fi, and it only measures how strong they are, never what they send.

- It knows the distance, not the direction. Walls make things look farther away.
- Devices on 5 GHz Wi-Fi or on a cable can't be heard. Sleeping ones show up when they wake.

Click a device in the list, click again for **What now?** and choose **What it can do** to see what T-Kit can do with it. A computer that is in the list but asleep can be woken from there, if Wake on LAN is allowed in its settings.

### Is the washer done?

Washers and dryers only tell their maker's app. A plug that measures power gives it away, though: put the machine on a Shelly plug, open the plug in **Smart home** and hold the knob for **Tell when done**. T-Kit rings when the machine has finished, and the phone page shows it too if it is open. Keep the page of the plug open on the T-Embed until then. Check that the plug is made for the power your machine draws.

### Good to know

- The list shows that a device is there, not what it does or sends.
- Sleeping phones may be missing for a while. Phones and tablets often hide their maker on purpose.
- Guest and hotel networks usually keep devices apart. Then only the router shows up.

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
- **No defeating rolling-code security.** T-Kit records and replays any signal it hears, but a captured rolling code (car keys, modern garage doors) is single-use: replaying it does nothing, because the real remote already moved the receiver past that code. The only way around that is to jam the receiver, and T-Kit has no jamming, no Wi-Fi disconnecting, no Bluetooth pop-up spam and no card copying.
- **No 5 GHz Wi-Fi.** The chip only has 2.4 GHz.

Sending by radio is regulated. In the US, FCC Part 15 applies. Only send to devices that are yours.

## What has been tested

Version 2.5 was tested on one T-Embed CC1101, a Windows PC, an iPhone and a home Wi-Fi network. What nobody has tried yet is listed too. If you try one of those, [tell me how it went](https://github.com/elikenemore/t-kit/issues/new/choose).

| | Worked on the real device | Not tried yet |
|---|---|---|
| **All apps** | Every app opens, shows all its pages and closes again without a restart | Long use on battery |
| **RF Scanner** | Tuning from 300 to 928 MHz, catching short signals from unknown senders at 903 to 915 MHz, saving a captured signal (fixed, rolling or raw) | Sending a saved remote on real hardware, many brands of remotes and car keys |
| **Sensors** | Listening on all bands. The decoders passed tests with made-up signals | A real sensor of any brand |
| **Wi-Fi** | Joining, speed test, lag test, channel map. The list of devices found the same ones as a search from a PC. "Which is it?" only in a simulation and by making the T-Embed ignore one device. The device radar heard 5 of 21 devices, the others were asleep, on a cable or on 5 GHz | Pulling a real plug |
| **Bluetooth** | Radar, trackers, looking inside a test device on the PC | Testing a real mouse or keyboard, AirPods battery |
| **Infrared** | A Roku TV, from close by. The beam is narrow, so aim the T-Embed well. The light was measured at 38 kHz, as TVs want it | Air conditioners, other brands of TVs |
| **NFC** | Writing link stickers and opening them with an iPhone | Wi-Fi stickers with an Android phone |
| **Smart home** | Finding real Roku TVs and a Sonos speaker. Controlling lights, plugs and TVs only with simulated devices on the PC. "Tell when done" only with made-up washer readings | Controlling real products, a real washer on a plug |
| **Radio** | MP3 and AAC stations, song titles, search, reconnecting | Hours of listening |
| **Create** | A PC found the phone remote, clicker, wheel and MIDI knob, and played notes with MIDI | Pairing with phones, Home Assistant |
| **Guest Wi-Fi** | A phone joined, gave a name, wished for a game and played a whole quiz. A PC used the internet through it at about 7 Mbit/s, also while other apps were opened. It could not reach the home network | Several guests at the same time, a whole evening on battery |
| **Extender** | A laptop used the internet through it, also after a restart and with a new name and password | Phone and laptop together, hotel networks with a login page, networks with a user name and password |
| **Room** | Not on a real device yet. The sensor math, the history, the screens and the page for the computer passed tests on a PC with made-up sensors | Everything on the device: each sensor board, the side socket, saving through sleep, the page over a real cable |
| **Today** | Not on a real device yet. What it says, and that each line opens its page, passed tests on a PC | Everything on the device |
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
| `examples` | Lua apps to start from |
| `tools` | Check every app on a real device, draw the Today, Room, Battery, Clock, Lights and Settings screens on a computer (`tools/screens.sh`), test the sensor math (`tools/room_test.cpp`), the sun and the moon (`tools/sky_test.cpp`), what Today says (`tools/today_test.cpp`) and the commands over USB, broken ones too (`tools/cmd_test.sh`), let months of sleep, power cuts and wrong clocks pass in seconds and compare what it kept with what was (`tools/soak.sh`), take the pictures, build Claude for the phone page, play the guest games on a computer |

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

T-Kit's own code is under the [MIT license](LICENSE). It stands on [arduino-esp32](https://github.com/espressif/arduino-esp32), [RadioLib](https://github.com/jgromes/RadioLib), [IRremoteESP8266](https://github.com/crankyoldgit/IRremoteESP8266), [NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino), [TFT_eSPI](https://github.com/Bodmer/TFT_eSPI), [Lua](https://www.lua.org) and others, listed with their licenses in [THIRD_PARTY.md](THIRD_PARTY.md). Station lists come from [radio-browser.info](https://www.radio-browser.info), the weather from [Open-Meteo](https://open-meteo.com). The packet descriptions of the [rtl_433](https://github.com/merbanan/rtl_433) project made the sensor decoder possible.

T-Kit is a hobby project. It is not made or endorsed by LilyGO, Anthropic, Roku or any other company named here.
