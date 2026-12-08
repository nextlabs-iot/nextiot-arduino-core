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
