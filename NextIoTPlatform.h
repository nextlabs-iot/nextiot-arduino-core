#pragma once

// Internal: what differs between the boards NextIoT for Arduino runs on.
//
//   ESP32          arduino-esp32: HTTPClient, mbedTLS, NVS, OTA with rollback
//   ESP8266        ESP8266 core: HTTPClient, BearSSL, LittleFS, OTA
//   Pico W, 2 W    arduino-pico: HTTPClient, BearSSL, LittleFS (the ESP8266
//                  APIs); no updates over the air or deep sleep yet
//   UNO R4 WiFi    Arduino Renesas core: WiFiS3, its own TLS client; the
//                  library brings its HTTP client and keeps settings in
//                  EEPROM; no updates over the air, setup portal or deep sleep

#include <Arduino.h>
#include <time.h>

#if defined(ESP32)
#define NEXTIOT_ESP32 1
#elif defined(ESP8266)
#define NEXTIOT_ESP8266 1
#elif defined(ARDUINO_ARCH_RP2040) && (defined(ARDUINO_RASPBERRY_PI_PICO_W) || defined(ARDUINO_RASPBERRY_PI_PICO_2W))
#define NEXTIOT_PICO 1
#elif defined(ARDUINO_UNOR4_WIFI)
#define NEXTIOT_UNO_R4 1
#else
#error "NextIoT for Arduino supports ESP32, ESP8266, Raspberry Pi Pico W / Pico 2 W (arduino-pico) and Arduino UNO R4 WiFi."
#endif

#ifndef NEXTIOT_ESP32
#define NEXTIOT_ESP32 0
#endif
#ifndef NEXTIOT_ESP8266
#define NEXTIOT_ESP8266 0
#endif
#ifndef NEXTIOT_PICO
#define NEXTIOT_PICO 0
#endif
#ifndef NEXTIOT_UNO_R4
#define NEXTIOT_UNO_R4 0
#endif

// BearSSL TLS, settings in LittleFS: the ESP8266 and the Pico.
#define NEXTIOT_BEARSSL (NEXTIOT_ESP8266 || NEXTIOT_PICO)
// Signed updates over the air.
#define NEXTIOT_HAS_OTA (NEXTIOT_ESP32 || NEXTIOT_ESP8266)
// The phone setup page (an access point with a web server).
#define NEXTIOT_HAS_PORTAL (NEXTIOT_ESP32 || NEXTIOT_ESP8266 || NEXTIOT_PICO)
// Deep sleep that starts the sketch again on wake.
#define NEXTIOT_HAS_DEEP_SLEEP (NEXTIOT_ESP32 || NEXTIOT_ESP8266)

#if NEXTIOT_UNO_R4
#include <WiFiS3.h>
#elif NEXTIOT_ESP8266
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#endif

// The clock. The UNO R4 has no settimeofday: a software clock follows
// millis() from the last time it was set, moving its base forward as it goes
// so that millis() wrapping after 49 days does not matter.
#if NEXTIOT_UNO_R4
namespace NextIoTClock {
inline time_t& base() {
  static time_t value = 0;
  return value;
}
inline uint32_t& baseMs() {
  static uint32_t value = 0;
  return value;
}
}  // namespace NextIoTClock
inline time_t nextiotNow() {
  if (NextIoTClock::base() == 0) return 0;
  const uint32_t seconds = (millis() - NextIoTClock::baseMs()) / 1000;
  NextIoTClock::base() += static_cast<time_t>(seconds);
  NextIoTClock::baseMs() += seconds * 1000;
  return NextIoTClock::base();
}
inline void nextiotSetClock(time_t seconds) {
  NextIoTClock::base() = seconds;
  NextIoTClock::baseMs() = millis();
}
#else
#include <sys/time.h>
inline time_t nextiotNow() { return time(nullptr); }
inline void nextiotSetClock(time_t seconds) {
  struct timeval tv = {seconds, 0};
  settimeofday(&tv, nullptr);
}
#endif

// Wi-Fi as a station that this library retries itself.
inline void nextiotWifiStation() {
#if NEXTIOT_ESP32 || NEXTIOT_ESP8266
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);  // This library owns timed retries.
  WiFi.disconnect(false, false);
#elif NEXTIOT_PICO
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
#else
  WiFi.disconnect();
#endif
}

// Start joining a network. ESP32, ESP8266 and the Pico return at once; the
// UNO R4's WiFiS3 waits until it has joined or given up (some seconds).
inline void nextiotWifiBegin(const char* ssid, const char* password) {
#if NEXTIOT_ESP32 || NEXTIOT_ESP8266
  WiFi.begin(ssid, password);
#elif NEXTIOT_PICO
  if (password == nullptr || password[0] == '\0') WiFi.beginNoBlock(ssid);
  else WiFi.beginNoBlock(ssid, password);
#else
  if (password == nullptr || password[0] == '\0') WiFi.begin(ssid);
  else WiFi.begin(ssid, password);
#endif
}

// End a connection attempt that timed out, before the next one.
inline void nextiotWifiStop() {
#if NEXTIOT_ESP32 || NEXTIOT_ESP8266
  WiFi.disconnect(false, false);
#else
  WiFi.disconnect();
#endif
}

// Free heap in bytes, for a sketch's own readings.
#if NEXTIOT_UNO_R4
extern "C" char* sbrk(int increment);
#endif
inline uint32_t nextiotFreeHeap() {
#if NEXTIOT_ESP32 || NEXTIOT_ESP8266
  return ESP.getFreeHeap();
#elif NEXTIOT_PICO
  return rp2040.getFreeHeap();
#else
  char top;
  return static_cast<uint32_t>(&top - sbrk(0));
#endif
}

inline void nextiotRestart() {
#if NEXTIOT_ESP32 || NEXTIOT_ESP8266
  ESP.restart();
#elif NEXTIOT_PICO
  rp2040.reboot();
#else
  NVIC_SystemReset();
#endif
}
