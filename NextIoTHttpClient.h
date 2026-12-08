#pragma once

// Internal: the part of HTTPClient the library uses, on any Arduino Client,
// for boards whose core has no HTTPClient (Arduino UNO R4 WiFi). ESP32,
// ESP8266 and the Pico W use their core's own HTTPClient.
//
// One request per connection, HTTP/1.0 so the answer is never chunked.

#include <Arduino.h>
#include <Client.h>

class NextIoTHttpClient {
 public:
  static constexpr int kConnectionRefused = -1;
  static constexpr int kSendFailed = -3;
  static constexpr int kNoAnswer = -4;
  static constexpr int kNotConnected = -5;
  static constexpr int kReadTimeout = -11;
  static constexpr int kTooLong = -12;

  void setTimeout(uint32_t ms) { timeoutMs_ = ms; }

  bool begin(Client& client, const String& url) {
    client_ = &client;
    headers_ = "";
    response_ = "";
    collected_ = 0;
    const bool https = url.startsWith("https://");
    if (!https && !url.startsWith("http://")) return false;
    String rest = url.substring(https ? 8 : 7);
    const int slash = rest.indexOf('/');
    String hostPort = slash < 0 ? rest : rest.substring(0, slash);
    path_ = slash < 0 ? String("/") : rest.substring(slash);
    const int colon = hostPort.indexOf(':');
    host_ = colon < 0 ? hostPort : hostPort.substring(0, colon);
    port_ = colon < 0 ? (https ? 443 : 80) : static_cast<uint16_t>(hostPort.substring(colon + 1).toInt());
    return host_.length() > 0 && port_ > 0;
  }

  void addHeader(const String& name, const String& value) { headers_ += name + ": " + value + "\r\n"; }

  // Only the first `count` names are kept; the library asks for one or two.
  void collectHeaders(const char* names[], size_t count) {
    collected_ = count < kMostCollected ? count : kMostCollected;
    for (size_t i = 0; i < collected_; ++i) {
      wanted_[i] = names[i];
      values_[i] = "";
    }
  }

  String header(const char* name) const {
    for (size_t i = 0; i < collected_; ++i) {
      if (wanted_[i].equalsIgnoreCase(name)) return values_[i];
    }
    return "";
  }

  int GET() { return request("GET", nullptr, 0); }
  int POST(const String& body) { return request("POST", body.c_str(), body.length()); }
  String getString() const { return response_; }

  void end() {
    if (client_ != nullptr) client_->stop();
  }

  static String errorToString(int code) {
    switch (code) {
      case kConnectionRefused: return "connection refused";
      case kSendFailed: return "send failed";
      case kNoAnswer: return "no answer";
      case kNotConnected: return "not connected";
      case kReadTimeout: return "read timeout";
      case kTooLong: return "answer too long";
      default: return String("error ") + code;
    }
  }

 private:
  static constexpr size_t kMostCollected = 2;
  static constexpr size_t kMostBody = 8 * 1024;

  int request(const char* method, const char* body, size_t length) {
    if (client_ == nullptr) return kNotConnected;
    client_->setTimeout(timeoutMs_);
    if (!client_->connect(host_.c_str(), port_)) return kConnectionRefused;
    String head = String(method) + " " + path_ + " HTTP/1.0\r\nHost: " + host_ + "\r\nConnection: close\r\n" + headers_;
    if (body != nullptr) head += String("Content-Length: ") + length + "\r\n";
    head += "\r\n";
    if (client_->write(reinterpret_cast<const uint8_t*>(head.c_str()), head.length()) != head.length()) return kSendFailed;
    if (body != nullptr && length && client_->write(reinterpret_cast<const uint8_t*>(body), length) != length) {
      return kSendFailed;
    }
    String line;
    if (!readLine(line)) return kNoAnswer;
    // "HTTP/1.1 200 OK"
    const int space = line.indexOf(' ');
    const int status = space < 0 ? 0 : line.substring(space + 1).toInt();
    if (status <= 0) return kNoAnswer;
    long contentLength = -1;
    while (true) {
      if (!readLine(line)) return kReadTimeout;
      if (line.length() == 0) break;
      const int colon = line.indexOf(':');
      if (colon <= 0) continue;
      const String name = line.substring(0, colon);
      String value = line.substring(colon + 1);
      value.trim();
      if (name.equalsIgnoreCase("Content-Length")) contentLength = value.toInt();
      for (size_t i = 0; i < collected_; ++i) {
        if (wanted_[i].equalsIgnoreCase(name)) values_[i] = value;
      }
    }
    if (contentLength > static_cast<long>(kMostBody)) return kTooLong;
    const uint32_t started = millis();
    while (contentLength < 0 || static_cast<long>(response_.length()) < contentLength) {
      if (client_->available()) {
        const int c = client_->read();
        if (c < 0) continue;
        response_ += static_cast<char>(c);
        if (response_.length() > kMostBody) return kTooLong;
      } else if (!client_->connected()) {
        break;
      } else if (millis() - started > timeoutMs_) {
        return kReadTimeout;
      } else {
        delay(1);
      }
    }
    return status;
  }

  bool readLine(String& line) {
    line = "";
    const uint32_t started = millis();
    while (millis() - started < timeoutMs_) {
      if (!client_->available()) {
        if (!client_->connected()) return false;
        delay(1);
        continue;
      }
      const int c = client_->read();
      if (c == '\n') return true;
      if (c >= 0 && c != '\r') line += static_cast<char>(c);
      if (line.length() > 512) return false;
    }
    return false;
  }

  Client* client_ = nullptr;
  String host_;
  String path_;
  uint16_t port_ = 0;
  uint32_t timeoutMs_ = 15000;
  String headers_;
  String response_;
  String wanted_[kMostCollected];
  String values_[kMostCollected];
  size_t collected_ = 0;
};
