# NextIoT Core

[![CI](https://github.com/nextlabs-iot/nextiot-arduino-core/actions/workflows/ci.yml/badge.svg)](https://github.com/nextlabs-iot/nextiot-arduino-core/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/nextlabs-iot/nextiot-arduino-core?sort=semver)](https://github.com/nextlabs-iot/nextiot-arduino-core/releases)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

The base of the NextIoT libraries, and all a sensor needs. It connects an
ESP32 or ESP8266 to NextIoT over HTTPS and sends timestamped values; values and
logs wait on the device while the server is unreachable.

```cpp
#include <NextIoTCore.h>

NextIoTCore iot("https://iot.example.org/api/v1", "pump-001", "DEVICE-SECRET");

void setup() {
  iot.setWifi("my-wifi", "my-password");
  iot.setTimezone("UTC+4");
  iot.begin();
}

void loop() {
  iot.loop();
  static unsigned long last = 0;
  if (millis() - last >= 30000) {
    last = millis();
    iot.send("temperature", 23.5);
  }
}
```

## The NextIoT libraries

NextIoT comes as one library with everything (**NextIoT for Arduino**,
`#include <NextIoT.h>`), and as these modules for boards where space is
short, such as the ESP32-C3. A sketch includes only what it uses:

| Library | Adds | Header |
|---|---|---|
| NextIoT Core | Wi-Fi, HTTPS, time, values, offline outbox, logs, heartbeats, deep sleep | `NextIoTCore.h` |
| NextIoT Control | Switches on pins, your own commands, settings from the console, restart | `NextIoTControl.h` |
| NextIoT MQTT | Data and commands over one MQTT connection | `NextIoTMqtt.h` |
| NextIoT OTA | Signed updates over the air, CA changes from the console | `NextIoTOta.h` |
| NextIoT Setup | Set-up over Serial or from a phone, one firmware for many devices | `NextIoTSetup.h` |
| NextIoT Radio | Encrypted ESP-NOW sensors for NextIoT gateways | `NextIoTRadio.h` |

Every module attaches to the core: declare `NextIoTCore iot(...)` first, then
the modules with `iot`, e.g. `NextIoTControl control(iot);`. Only `loop()` of
the core is called; it runs the modules.

## Install

1. Arduino IDE: **Tools > Manage Libraries...**, search for **NextIoT** and
   install NextIoTCore (and the modules the sketch uses). The Library Manager offers NextIoTCore along with any
   module that needs it.
2. Or download the zips, from **NextIoT > Libraries** or from each library's
   [releases](https://github.com/nextlabs-iot/nextiot-arduino-core/releases), and add each with
   **Sketch > Include Library > Add .ZIP Library...**
3. Boards: *esp32* by Espressif 3.x, *esp8266* 3.1, *Raspberry Pi
   Pico/RP2040/RP2350* by Earle F. Philhower 6.5 or newer (Pico W, Pico 2 W), or
   *Arduino UNO R4 Boards* 1.6 or newer (UNO R4 WiFi).

No library from anyone else is needed: JSON, MQTT and the Ed25519 check are
part of the NextIoT libraries; the rest comes with the board package.

Install either the modules or the all-in-one **NextIoT** library (NextIoT for Arduino), not both:
they share file names, and Arduino would pick one of the two copies.

## What it does

| Call | |
|---|---|
| `NextIoTCore(url, deviceId, secret)` | `""` = use the value this device remembers |
| `setWifi(ssid, password = "")` | The library joins and rejoins Wi-Fi |
| `setNetworkCheck(online)` | Online through something else (ESP32 Ethernet): the library asks `online()` and never starts Wi-Fi; before `begin()` |
| `networkConnected()`, `hasNetworkCheck()` | Online now (`wifiConnected()` is the same); whether a check was given |
| `setCACert(pem)` | Verify the server |
| `setTimezone(zone)`, `setNtpServer(host)` | How times are written; NTP fallback |
| `setQueuePersistence(on)`, `setQueueSize(n)` | The outbox in flash; its size |
| `begin()`, `loop()` | Start; do everything that takes time |
| `add(key, value[, unit][, at])`, `send()`, `send(key, value[, unit])` | Values |
| `setUnit(key, unit)` | Every reading of a key in one unit |
| `heartbeat()`, `setHeartbeatInterval(s)` | Heartbeats |
| `log(message)`, `log(level, message)`, `setLogToSerial(on)` | The device's Logs tab |
| `sleep(seconds)` | Send what waits, then deep sleep |
| `lastError()`, `lastStatus()`, `queued()`, `droppedSamples()`, `timeIsSet()`, `timestamp()` | State |
| `NextIoTSettings::get/put/remove/provision` | Your own remembered values |

## Examples

| Example | Shows |
|---|---|
| SendData | Wi-Fi, time zone and values: the smallest sketch |
| OfflineBuffer | Readings with their real time, kept while offline |
| Logs | Lines on the device's Logs tab |
| VerifiedServer | When and how to use a CA certificate |
| DeepSleep | Wake, measure, send, sleep |

The full guide (every option, the wire protocol, troubleshooting) is the README of **NextIoT for Arduino**, the all-in-one library; the calls are the same there.
