#pragma once

// Transport-independent checks shared by the modules and the native
// regression tests (clients/tests): no Wi-Fi, no flash, no other library.
#include "NextIoTJson.h"

#include <cstring>
#include <vector>
#include <stdint.h>

inline bool nextiotDecodeBase64(const char* text, size_t length, std::vector<uint8_t>& output) {
  output.clear();
  if (!text || !length || length % 4) return false;
  uint32_t buffer = 0;
  int bits = 0;
  size_t padding = 0;
  for (size_t i = 0; i < length; ++i) {
    const char c = text[i];
    if (c == '=') { ++padding; if (padding > 2 || i < length - 2) return false; continue; }
    if (padding) return false;
    int value;
    if (c >= 'A' && c <= 'Z') value = c - 'A';
    else if (c >= 'a' && c <= 'z') value = c - 'a' + 26;
    else if (c >= '0' && c <= '9') value = c - '0' + 52;
    else if (c == '+') value = 62;
    else if (c == '/') value = 63;
    else return false;
    buffer = (buffer << 6) | static_cast<uint32_t>(value);
    bits += 6;
    if (bits >= 8) { bits -= 8; output.push_back(static_cast<uint8_t>((buffer >> bits) & 0xFF)); }
  }
  return bits == static_cast<int>(padding * 2) && (!bits || !(buffer & ((1U << bits) - 1)));
}

// A key offered beside a signature may be pinned only over verified HTTPS.
inline bool nextiotMayPinOfferedKey(const char* url, const char* ca) {
  return url && std::strncmp(url, "https://", 8) == 0 && ca && ca[0];
}

// What NextIoT's answer says about the batch `batchId`.
//   Delivered: stored ("accepted", or "accepted_with_warnings" when some
//              values were refused). A batch of a heartbeat alone, or one
//              sent again, is stored with no new value: still delivered.
//   Refused:   NextIoT keeps it as a problem ("quarantined") and will give the
//              same answer to the same batch forever, so it must leave the
//              outbox, or every reading after it waits behind it.
//   None:      no receipt for this batch; send it again.
enum class NextIoTReceipt { None, Delivered, Refused };

inline NextIoTReceipt nextiotReceipt(const NextIoTJson& response, const char* batchId) {
  if (!response.isObject() || !batchId || !batchId[0] || !response["external_batch_id"].equals(batchId)) {
    return NextIoTReceipt::None;
  }
  const NextIoTJson status = response["ingestion_status"];
  if (!status.isString() || status.str().length() == 0) return NextIoTReceipt::None;
  if (status.equals("accepted") || status.equals("accepted_with_warnings")) return NextIoTReceipt::Delivered;
  return NextIoTReceipt::Refused;
}

// A millis() time stamp where 0 means "not yet". 0 itself becomes the last
// millisecond before it, so the stamp is never ahead of the clock: in the
// same millisecond, millis() - stamp is 0 or 1. (millis() | 1 was a
// millisecond ahead on every even reading, and millis() - stamp then came
// to 49 days.)
inline uint32_t nextiotStamp(uint32_t now) {
  return now ? now : 0xFFFFFFFFu;
}

// NextIoT refused the request itself (gone, invalid, too large): sending it
// again gets the same answer, so it is dropped instead of holding back what
// comes after it. 401 (the secret), 408 and 429 (try later) may change.
inline bool nextiotRefusedForGood(int status) {
  return status >= 400 && status < 500 && status != 401 && status != 408 && status != 429;
}

// How much of a log line NextIoT takes: at most 1000 bytes (it keeps 1000
// characters), cut on a UTF-8 character boundary so the line stays valid.
inline size_t nextiotLogLength(const char* text, size_t length) {
  const size_t kMaxLogBytes = 1000;
  if (length <= kMaxLogBytes) return length;
  size_t cut = kMaxLogBytes;
  while (cut > 0 && (static_cast<uint8_t>(text[cut]) & 0xC0) == 0x80) --cut;
  return cut;
}

// Which Wi-Fi a device starts with. A network set on the device itself (over
// Serial, on the phone page or with the console's set_wifi command) wins over
// the one in the sketch, so Wi-Fi changes without new firmware. Firmware that
// names another network wins again: the newest change counts. The sketch's
// network is remembered by a fingerprint, not by its password.
inline bool nextiotDeviceWifiWins(bool setOnDevice, const char* sketchFingerprint, const char* rememberedFingerprint) {
  sketchFingerprint = sketchFingerprint ? sketchFingerprint : "";
  rememberedFingerprint = rememberedFingerprint ? rememberedFingerprint : "";
  return setOnDevice && std::strcmp(sketchFingerprint, rememberedFingerprint) == 0;
}

// A network sent with set_wifi is tried for kNextiotWifiTrialMs from the
// switch (made without a restart, so waiting readings stay); if the device
// cannot join it by then it goes back to the network it had, so a mistyped
// password never strands a device out of reach.
const uint32_t kNextiotWifiTrialMs = 90000;
enum class NextIoTWifiTrial { None, Waiting, Joined, GiveUp };

inline NextIoTWifiTrial nextiotWifiTrial(bool trying, bool connected, uint32_t sinceStartMs) {
  if (!trying) return NextIoTWifiTrial::None;
  if (connected) return NextIoTWifiTrial::Joined;
  return sinceStartMs >= kNextiotWifiTrialMs ? NextIoTWifiTrial::GiveUp : NextIoTWifiTrial::Waiting;
}

// A network name and password Wi-Fi accepts: 1 to 32 bytes of name; no
// password (an open network) or 8 to 63 characters.
inline bool nextiotValidWifi(const char* ssid, const char* password) {
  const size_t name = ssid ? std::strlen(ssid) : 0;
  const size_t secret = password ? std::strlen(password) : 0;
  return name >= 1 && name <= 32 && (secret == 0 || (secret >= 8 && secret <= 63));
}

// When to connect to the MQTT broker again.
//
// The broker ends a session when another client connects with the same
// client ID, and a NextIoT device's client ID is its device ID: two devices
// given the same ID knock each other off every few seconds, for good. A
// connection that ends within kShortMs counts as short. After three short
// ones in a row takenOver() says so, and each further one doubles the wait
// before reconnecting, as does each failed attempt (5 s up to 60 s), so a
// device does not hammer the broker or its twin. A connection that lasts
// resets both.
struct NextIoTReconnect {
  static const uint32_t kBaseMs = 5000;
  static const uint32_t kMostMs = 60000;
  static const uint32_t kShortMs = 30000;

  uint32_t lastAttempt = 0;  // millis() stamps; 0 = not yet
  uint32_t connectedAt = 0;  // 0 while not connected
  uint32_t downSince = 0;    // 0 while connected, or before the first attempt
  uint8_t shortInARow = 0;
  uint8_t failedInARow = 0;

  static uint32_t stamp(uint32_t now) { return now ? now : 0xFFFFFFFFu; }

  bool due(uint32_t now) const { return !lastAttempt || now - lastAttempt >= waitMs(); }
  uint32_t waitMs() const {
    const uint8_t doublings = (shortInARow > 3 ? shortInARow - 3 : 0) + failedInARow;
    uint32_t wait = kBaseMs;
    for (uint8_t i = 0; i < doublings && wait < kMostMs; ++i) wait *= 2;
    return wait < kMostMs ? wait : kMostMs;
  }
  void attempted(uint32_t now) {
    lastAttempt = stamp(now);
    if (!connectedAt && !downSince) downSince = stamp(now);
  }
  void opened(uint32_t now) {
    connectedAt = stamp(now);
    downSince = 0;
    failedInARow = 0;
  }
  void failed(uint32_t) {
    if (failedInARow < 16) ++failedInARow;
  }
  // The connection that was open has ended.
  void ended(uint32_t now) {
    if (!connectedAt) return;
    if (now - connectedAt < kShortMs) {
      if (shortInARow < 16) ++shortInARow;
    } else {
      shortInARow = 0;
    }
    connectedAt = 0;
    downSince = stamp(now);
  }
  bool takenOver() const { return shortInARow >= 3; }
  // How long the broker has been out of reach (0 while connected).
  uint32_t downFor(uint32_t now) const { return connectedAt || !downSince ? 0 : now - downSince; }
};

// HTTPS carries data and commands (when the sketch allows the fallback) only
// once MQTT has been out of reach this long. Otherwise a broker restart, or a
// twin taking the connection over, traded a reconnect for an HTTPS request,
// 2 to 4 s of TLS handshake each, every few seconds.
const uint32_t kNextiotHttpFallbackAfterMs = 30000;

inline bool nextiotUseHttpFallback(bool allowed, bool connected, uint32_t downForMs) {
  return allowed && !connected && downForMs >= kNextiotHttpFallbackAfterMs;
}

// The Wi-Fi to join. A password belongs to its network, so a saved one never
// goes to another: a network named in the sketch or over Serial uses exactly
// the password given, and "" means an open network. An empty name uses the
// saved pair. The setup page's "leave empty to keep" passes keepSavedPassword,
// which reuses the saved password for the saved network only.
struct NextIoTWifiChoice {
  const char* ssid;
  const char* password;
};

inline NextIoTWifiChoice nextiotChooseWifi(const char* ssid, const char* password,
    const char* savedSsid, const char* savedPassword, bool keepSavedPassword) {
  ssid = ssid ? ssid : "";
  password = password ? password : "";
  savedSsid = savedSsid ? savedSsid : "";
  savedPassword = savedPassword ? savedPassword : "";
  if (!ssid[0]) return {savedSsid, savedPassword};
  if (password[0]) return {ssid, password};
  if (keepSavedPassword && std::strcmp(ssid, savedSsid) == 0) return {ssid, savedPassword};
  return {ssid, ""};
}

// Does a QoS 0 MQTT PUBLISH of this topic and payload fit `bufferBytes`?
// (fixed header up to 5 bytes, topic length 2 bytes, topic, payload)
inline bool nextiotMqttFits(size_t payloadBytes, size_t topicBytes, size_t bufferBytes) {
  return bufferBytes >= 7 && topicBytes <= bufferBytes - 7 &&
         payloadBytes <= bufferBytes - 7 - topicBytes;
}

// `payload` MUST have passed signature verification before this function is
// called. The unsigned sibling `manifest` is deliberately not an argument.
// The decoded manifest is kept in `manifest`; `selected` points into it, so
// it stays valid as long as `manifest` is unchanged.
inline bool nextiotReadSignedArtifact(const char* payload, uint32_t releaseId,
    uint32_t buildNumber, uint32_t artifactId, const char* projectKey,
    std::vector<uint8_t>& manifest, NextIoTJson& selected) {
  selected = NextIoTJson();
  if (!payload || !nextiotDecodeBase64(payload, std::strlen(payload), manifest)) return false;
  const NextIoTJson doc = NextIoTJson::parse(reinterpret_cast<const char*>(manifest.data()), manifest.size());
  if (!doc.isObject() || doc["schema_version"].uint() != 1 || !releaseId || !buildNumber || !artifactId ||
      doc["release"]["id"].uint() != releaseId ||
      doc["release"]["build_number"].uint() != buildNumber ||
      (projectKey && projectKey[0] && !doc["project"]["key"].equals(projectKey))) return false;
  NextIoTJson::Cursor cursor;
  NextIoTJson artifact;
  const NextIoTJson artifacts = doc["artifacts"];
  while (artifacts.nextItem(cursor, artifact)) {
    if (artifact["id"].uint() != artifactId) continue;
    const NextIoTJson hash = artifact["sha256"];
    if (!artifact["type"].equals("application") || !artifact["size_bytes"].uint() ||
        !hash.isString() || hash.length() != 66) return false;  // 64 digits and the quotes
    for (size_t i = 1; i < 65; ++i) {
      const char c = hash.data()[i];
      if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    selected = artifact;
    return true;
  }
  return false;
}
