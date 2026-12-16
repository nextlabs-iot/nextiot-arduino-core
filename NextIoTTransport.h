#pragma once

// Internal: one HTTP(S) connection to NextIoT, shared by data, logs,
// commands and updates.
//
//   http://   plain, for a local network only (nothing is encrypted)
//   https://  encrypted. With the server's CA the server is also verified;
//             without one it is not (a device on a hostile network could be
//             talking to an impostor). OTA needs a pre-pinned signing key,
//             or verified HTTPS to establish the first trusted signing key.

#include "NextIoTPlatform.h"

#include <memory>

#if NEXTIOT_UNO_R4
// WiFiS3's TLS runs in the board's Wi-Fi chip and has no HTTP client to go
// with it, so the library brings one.
#include "NextIoTHttpClient.h"
using NextIoTSecureClient = WiFiSSLClient;
using HTTPClient = NextIoTHttpClient;
#else
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
using NextIoTSecureClient = WiFiClientSecure;
#if NEXTIOT_ESP8266
#include <ESP8266HTTPClient.h>
#else
#include <HTTPClient.h>
#endif
#endif

// BearSSL (ESP8266, Pico) needs the parsed CA to outlive the connection.
// ESP32 and the UNO R4 keep a pointer to the PEM text instead, so the
// caller's String must stay unchanged while the client is in use, and be set
// again after it changes.
#if NEXTIOT_BEARSSL
using NextIoTTrustAnchors = std::unique_ptr<BearSSL::X509List>;
#else
struct NextIoTNoAnchors {};
using NextIoTTrustAnchors = std::unique_ptr<NextIoTNoAnchors>;
#endif


// The ESP32 core waits up to 120 s for a TLS handshake, and every
// connection is made from loop(): on a weak link one attempt stopped the
// sketch for minutes. A handshake takes 1 to 3 s.
constexpr unsigned long kNextiotTlsHandshakeSeconds = 15;

// Verify against the CA when there is one. Without one, ESP32, ESP8266 and
// the Pico encrypt without verifying the server; the UNO R4's Wi-Fi chip
// cannot skip the check and verifies against its own public CAs.
inline void nextiotConfigureTls(NextIoTSecureClient& client, const char* caPem, NextIoTTrustAnchors& anchors) {
  const bool hasCa = caPem != nullptr && caPem[0] != '\0';
#if NEXTIOT_UNO_R4
  client.setCACert(hasCa ? caPem : nullptr);
  (void)anchors;
#elif NEXTIOT_ESP32
  if (hasCa) client.setCACert(caPem);
  else client.setInsecure();
  client.setHandshakeTimeout(kNextiotTlsHandshakeSeconds);
  (void)anchors;
#else
  if (hasCa) {
    anchors.reset(new BearSSL::X509List(caPem));
    client.setTrustAnchors(anchors.get());
  } else {
    client.setInsecure();
  }
#endif
}


class NextIoTTransport {
 public:
  explicit NextIoTTransport(const char* caPem) : caPem_(caPem) {}

  // False when the URL is not http(s); `error` then says why.
  bool begin(HTTPClient& http, const String& url, String* error = nullptr) {
    http.setTimeout(15000);
    if (url.startsWith("https://")) {
      nextiotConfigureTls(secure_, caPem_, anchors_);
      return http.begin(secure_, url);
    }
    if (url.startsWith("http://")) {
      return http.begin(plain_, url);
    }
    if (error) *error = "The server URL must start with https:// or http://";
    return false;
  }

 private:
  const char* caPem_;
  WiFiClient plain_;
  NextIoTSecureClient secure_;
  NextIoTTrustAnchors anchors_;
};
