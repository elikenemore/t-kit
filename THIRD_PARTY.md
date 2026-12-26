# Other people's work in T-Kit

T-Kit's own code is under the [MIT license](LICENSE). The finished firmware also contains the libraries below, each under its own license. Thank you to everyone who wrote them.

| Library | Version | Used for | License |
|---|---|---|---|
| [arduino-esp32](https://github.com/espressif/arduino-esp32) | 2.0.17 | Base of the firmware | LGPL-2.1, on ESP-IDF 4.4 (Apache-2.0) |
| [IRremoteESP8266](https://github.com/crankyoldgit/IRremoteESP8266) | 2.9.0 | Reading and sending infrared | LGPL-2.1 |
| [rc-switch](https://github.com/sui77/rc-switch) | 2.6.4 | Simple radio remotes | LGPL-2.1 or later |
| [Adafruit NeoPixel](https://github.com/adafruit/Adafruit_NeoPixel) | 1.16.0 | Light ring | LGPL-3.0 or later |
| [NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino) | 2.6.1 | Bluetooth | Apache-2.0 |
| [RadioLib](https://github.com/jgromes/RadioLib) | 7.8.1 | CC1101 radio | MIT |
| [ArduinoJson](https://github.com/bblanchon/ArduinoJson) | 7.4.3 | JSON | MIT |
| [Adafruit PN532](https://github.com/adafruit/Adafruit-PN532) | 1.3.4 | Tag reader | BSD |
| [Adafruit BusIO](https://github.com/adafruit/Adafruit_BusIO) | 1.17.4 | Needed by the tag reader | MIT |
| [TFT_eSPI](https://github.com/Bodmer/TFT_eSPI) | 2.5.43 | Screen (copy in `toolkit/lib`, examples removed) | MIT and BSD, see its `license.txt` |
| [XPowersLib](https://github.com/lewisxhe/XPowersLib) | 0.3.0 | Battery charger (copy in `toolkit/lib`, examples removed) | MIT |
| [Lua](https://www.lua.org) | 5.4 | Apps you write yourself (copy in `toolkit/lib`) | MIT |
| [QR Code generator](https://www.nayuki.io/page/qr-code-generator-library) | C version | QR codes (copy in `toolkit/lib`) | MIT |
| [ESP Audio Codec](https://components.espressif.com/components/espressif/esp_audio_codec) | 2.7.0 | Internet radio (copy in `toolkit/lib`) | Espressif Modified MIT: only for Espressif chips |
| [Anthropic SDK for TypeScript](https://github.com/anthropics/anthropic-sdk-typescript) | 1.25.0 | Claude on the phone page (built into `web/claude.js`) | Apache-2.0 |

The full texts of the longer licenses are in [LICENSES](LICENSES).

## Data from the internet

Nothing of this is part of the firmware. The T-Embed asks for it when you use the app.

| Service | Used for | Terms |
|---|---|---|
| [adsb.fi](https://adsb.fi) | Flights, in Flyover | Personal, non-commercial use only, with a link to adsb.fi |
| [adsb.lol](https://adsb.lol) | Flights, when adsb.fi does not answer | ODbL 1.0 |
| [Open-Meteo](https://open-meteo.com) | Weather, towns, height of the land | CC BY 4.0, the free service is for non-commercial use |
| [ipwho.is](https://ipwho.is) | A rough start area, only if you choose it | See their site |
| [radio-browser.info](https://www.radio-browser.info) | Radio stations | See their site |

## Swapping a library

The LGPL lets you change those libraries and use your own version in T-Kit. All the source needed for that is public: change the version in `toolkit/platformio.ini`, or put your copy in `toolkit/lib`, then run `pio run -t upload` in `toolkit`. The versions are fixed, so a release can be built again from its tag.
