#pragma once

// Values that must survive an update (Wi-Fi, the device secret, the pinned
// update key) live in flash the update never writes: NVS on ESP32, LittleFS
// on ESP8266 and the Pico, Preferences (data flash) on the UNO R4. An update
// only replaces the application partition.

#include <Arduino.h>
#include <vector>

namespace NextIoTSettings {
String get(const char* key, const String& fallback = "");
bool put(const char* key, const String& value);
bool remove(const char* key);
// A build that carries a value (the first USB flash) saves it; a build that
// leaves it empty (every update image) uses what was saved earlier. Keys are
// at most 15 characters.
String provision(const char* key, const String& buildValue);
}  // namespace NextIoTSettings


// Where each value is kept. Shared by the modules, so they stay compatible
// with what earlier versions saved.
namespace NextIoTKeys {
constexpr const char* kServer = "server_url";
constexpr const char* kDeviceId = "device_id";
constexpr const char* kSecret = "device_secret";
constexpr const char* kCa = "ca_pem";
constexpr const char* kCaRemote = "ca_remote";         // "1": the CA came from NextIoT (set_ca)
constexpr const char* kMqttCa = "mqtt_ca";
constexpr const char* kMqttCaRemote = "mqtt_ca_remote";
constexpr const char* kWifiSsid = "wifi_ssid";
constexpr const char* kWifiPassword = "wifi_password";
constexpr const char* kWifiSetup = "wifi_setup";        // "1": set on the device (Serial, phone page, set_wifi)
constexpr const char* kWifiSketch = "wifi_sketch";      // fingerprint of the sketch's network when it last won
constexpr const char* kWifiTrial = "wifi_trial";        // "1": set_wifi is being tried; "failed:<ssid>" after
constexpr const char* kWifiPrevSsid = "wifi_prev_ssid";  // the network to go back to
constexpr const char* kWifiPrevPass = "wifi_prev_pass";
constexpr const char* kConfig = "config";
constexpr const char* kOtaKeyId = "ota_key_id";        // the pinned update signing key
constexpr const char* kOtaPublicKey = "ota_pub_key";
constexpr const char* kOtaLastCheck = "ota_last";
constexpr const char* kOtaInterval = "ota_interval";
constexpr const char* kOtaPending = "ota_pending";
}  // namespace NextIoTKeys


bool nextiotBase64Decode(const String& input, std::vector<uint8_t>& output);

// SHA-256 of a text, as 64 lowercase hex digits (see NextIoTSha256.h).
String nextiotSha256Hex(const String& text);

// A CA in the form devices keep and NextIoT hashes: trimmed lines, no blank
// ones. Its SHA-256 is how the console knows which CA a device trusts.
String nextiotNormalizePem(const String& pem);

// What the device tells the console it verifies a server with: the CA's
// fingerprint, "bundle" for the UNO R4's built-in public CAs, or "" when it
// does not verify.
String nextiotTrustValue(const String& caPem);
