# Dependencies

All versions are pinned in `platformio.ini`.

| Dependency | Version | Source / license |
|---|---|---|
| PlatformIO Espressif32 | 6.12.0 | https://github.com/platformio/platform-espressif32 |
| Arduino ESP32 framework | 2.0.17 (PlatformIO package 3.20017.241212) | https://github.com/espressif/arduino-esp32/tree/2.0.17 |
| ESP-IDF (network source build) | 4.4.7 (PlatformIO 3.40407.240606) | https://github.com/espressif/esp-idf/tree/v4.4.7 — Apache-2.0; bundled components retain their licenses |
| M5Cardputer | 1.1.1 | https://github.com/m5stack/M5Cardputer |
| M5Unified | 0.2.26 | https://github.com/m5stack/M5Unified — MIT |
| M5GFX | 0.2.33 | https://github.com/m5stack/M5GFX — MIT |
| IRremote | 4.7.1 | https://github.com/Arduino-IRremote/Arduino-IRremote — MIT |
| ESP8266Audio | 1.9.9 | https://github.com/earlephilhower/ESP8266Audio/tree/1.9.9 — GPL-3.0-or-later for wrapper code, bundled components have their own notices |
| libmad (via ESP8266Audio) | bundled | https://github.com/earlephilhower/ESP8266Audio/tree/1.9.9/src/libmad — GPL |
| Natural Earth land | bundled snapshot | Public domain; see assets/SOURCE.md |

The root MIT license applies to newly authored Pixel Roamer code, not to all linked
dependencies. A binary containing GPL dependencies must be distributed under the
applicable combined-work terms, including corresponding source obligations.
Do not strip dependency copyright/license notices when redistributing.

ESP8266Audio 1.9.9 is deliberately pinned for Arduino ESP32 2.x / IDF 4.4 compatibility.
Newer ESP8266Audio I2S adapters require newer ESP-IDF headers even when those
adapters are not the selected output. Pixel Roamer uses its own direct I2S PCM adapter.

The bundled `test-tone.mp3` is a newly synthesized two-tone test signal, not a radio
recording or third-party song. Its generation script is supplied; build-time
encoding uses `lameenc`, which is not a runtime firmware dependency.

ArduinoJson 6.21.5: MIT, https://github.com/bblanchon/ArduinoJson/tree/v6.21.5 .

Station metadata: Radio Browser community directory, https://www.radio-browser.info/ ; API https://docs.radio-browser.info/ . Cached metadata is time-dependent. Audio remains on the original broadcasters’ servers; no radio recording is bundled.

ES8311 register initialization follows M5Unified Cardputer ADV initialization; its full MIT notice is retained in `licenses/M5Unified.txt`. Architecture research links and differences are recorded in AUDIO.md.

Helix AAC is bundled in ESP8266Audio 1.9.9 under its retained RPSL/RCSL notices; see the upstream `src/libhelix-aac` source headers and readme. `tools/patch_audio.py` reproducibly disables SBR in the pinned headers to fit this device's memory budget. All original copyright/license notices remain intact. Redistributing the firmware requires the applicable dependency sources and licenses, including these modifications; this project's source archive alone is not a complete dependency-source distribution.
