#include "NextIoTSettings.h"
#include "NextIoTProtocol.h"

#include "NextIoTSha256.h"

// ESP32 and UNO R4: Preferences (NVS, the R4's data flash). ESP8266 and Pico:
// LittleFS (on the Pico, pick a Flash Size with a file system).
#define NEXTIOT_PREFERENCES (NEXTIOT_ESP32 || NEXTIOT_UNO_R4)
#if NEXTIOT_PREFERENCES
#include <Preferences.h>
#else
#include <LittleFS.h>
#endif


namespace NextIoTSettings {

#if NEXTIOT_PREFERENCES
String get(const char* key, const String& fallback) {
  Preferences store;
  if (!store.begin("nextiot", true)) return fallback;
  const String value = store.isKey(key) ? store.getString(key, fallback) : fallback;
  store.end();
  return value;
}

bool put(const char* key, const String& value) {
  Preferences store;
  if (!store.begin("nextiot", false)) return false;
  const bool saved = store.putString(key, value) == value.length();
  store.end();
  return saved;
}

bool remove(const char* key) {
  Preferences store;
  if (!store.begin("nextiot", false)) return false;
  const bool removed = !store.isKey(key) || store.remove(key);
  store.end();
  return removed;
}
#else
namespace {
String path(const char* key) { return String("/nextiot_") + key; }
}  // namespace

String get(const char* key, const String& fallback) {
  if (!LittleFS.begin()) return fallback;
  File file = LittleFS.open(path(key), "r");
  if (!file) return fallback;
  const String value = file.readString();
  file.close();
  return value;
}

bool put(const char* key, const String& value) {
  if (!LittleFS.begin()) return false;
  File file = LittleFS.open(path(key), "w");
  if (!file) return false;
  const bool saved = file.print(value) == value.length();
  file.close();
  return saved;
}

bool remove(const char* key) {
  if (!LittleFS.begin()) return false;
  return !LittleFS.exists(path(key)) || LittleFS.remove(path(key));
}
#endif

String provision(const char* key, const String& buildValue) {
  if (buildValue.length() == 0) return get(key);
  if (get(key) != buildValue) put(key, buildValue);
  return buildValue;
}

}  // namespace NextIoTSettings


bool nextiotBase64Decode(const String& input, std::vector<uint8_t>& output) {
  return nextiotDecodeBase64(input.c_str(), input.length(), output);
}


String nextiotSha256Hex(const String& text) {
  uint8_t digest[32];
  NextIoTSha256 sha;
  sha.update(reinterpret_cast<const uint8_t*>(text.c_str()), text.length());
  sha.finish(digest);
  static const char* const kHexDigits = "0123456789abcdef";
  String hex;
  hex.reserve(64);
  for (uint8_t byte : digest) {
    hex += kHexDigits[byte >> 4];
    hex += kHexDigits[byte & 0x0F];
  }
  return hex;
}


String nextiotNormalizePem(const String& pem) {
  String out;
  out.reserve(pem.length());
  int start = 0;
  while (start <= static_cast<int>(pem.length())) {
    int end = pem.indexOf('\n', start);
    if (end < 0) end = pem.length();
    String line = pem.substring(start, end);
    line.trim();
    if (line.length()) {
      if (out.length()) out += '\n';
      out += line;
    }
    start = end + 1;
  }
  return out;
}


String nextiotTrustValue(const String& caPem) {
  if (caPem.length()) return nextiotSha256Hex(nextiotNormalizePem(caPem));
#if NEXTIOT_UNO_R4
  return "bundle";
#else
  return String();
#endif
}
