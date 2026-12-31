#pragma once

// NextIoT Core: connect an ESP32 / ESP8266 to NextIoT and send data.
//
//   #include <NextIoTCore.h>
//
//   NextIoTCore iot("https://iot.example.org/api/v1", "pump-001", "DEVICE_SECRET");
//
//   void setup() {
//     iot.setWifi("my-wifi", "my-password");
//     iot.begin();
//   }
//
//   void loop() {
//     iot.loop();
//     iot.send("temperature", 23.5);
//   }
//
// The core is everything a sensor needs: Wi-Fi (or Ethernet), HTTPS, the clock, values
// with their time and unit, an outbox that survives outages, heartbeats,
// logs and deep sleep. The other NextIoT libraries attach to it:
//
//   NextIoT Control  dashboard switches, commands, settings from the console
//   NextIoT MQTT     data and commands over one MQTT connection
//   NextIoT OTA      signed updates over the air, CA changes from the console
//   NextIoT Setup    set a device up over Serial or from a phone
//
// None of them needs a library from anyone else: only the ESP32 / ESP8266
// core. The server, the device's credentials and (optionally) the CA come
// from the sketch or from what the device remembers, so one firmware can
// serve many devices.

#include <Arduino.h>
#include <functional>
#include <memory>
#include <vector>

#include "NextIoTPlatform.h"

#include "NextIoTJson.h"
#include "NextIoTOutbox.h"
#include "NextIoTSettings.h"
#include "NextIoTTransport.h"

class NextIoTCore;


// A command from NextIoT: a dashboard control, the device page, or the
// console's "check for update now". Read it in a handler; the value points
// into the message and is valid only while the handler runs.
class NextIoTCommand {
 public:
  using Answer = std::function<void(const NextIoTCommand& command, bool ok)>;

  NextIoTCommand(const String& id, const String& name, NextIoTJson value, Answer answer = nullptr)
      : id_(id), name_(name), value_(value), answer_(answer) {}

  const String& id() const { return id_; }
  const String& name() const { return name_; }
  NextIoTJson value() const { return value_; }

  // The value read the usual ways. A switch sends true/false; "on", "off",
  // 1 and 0 are understood too.
  bool asBool() const;
  float asFloat() const;
  long asInt() const;
  String asString() const;

  // Say why it did not work; the console shows it next to the command.
  void fail(const String& reason) { failure_ = reason; }
  const String& failure() const { return failure_; }

  // Answer before something that does not return (an update, a restart).
  // The result is then not sent again.
  void answerNow(bool ok);
  bool answered() const { return answered_; }

 private:
  String id_;
  String name_;
  NextIoTJson value_;
  String failure_;
  Answer answer_;
  bool answered_ = false;
};


// What the other NextIoT libraries plug into the core with. Each one is made
// with the core (NextIoTControl control(iot);) and attaches itself.
class NextIoTModule {
 public:
  virtual ~NextIoTModule() = default;
  // At the end of begin(), set up or not (see NextIoTCore::ready()). False
  // stops the device: lastError() says why.
  virtual bool begin() { return true; }
  // Every loop(), online or not.
  virtual void always() {}
  // Every loop() while set up and on Wi-Fi.
  virtual void online() {}
  // A command the others did not take: true when this module handled it.
  virtual bool command(NextIoTCommand& command, bool& ok) { (void)command; (void)ok; return false; }
  // The commands it understands, as objects of the console's catalog.
  virtual void describe(NextIoTJsonWriter& commands) { (void)commands; }
  // Which CAs it verifies with, as members of the catalog's "trust".
  virtual void trust(NextIoTJsonWriter& members) { (void)members; }
  // A command that arrived as JSON (over MQTT): true when taken.
  virtual bool deliver(const String& json) { (void)json; return false; }
  // The server's CA changed; `pem` stays valid until the next change.
  virtual void caChanged(const char* pem) { (void)pem; }
  // Before deep sleep; `online` when set up and on Wi-Fi.
  virtual void sleeping(bool online) { (void)online; }

  NextIoTModule* nextModule() const { return next_; }

 private:
  friend class NextIoTCore;
  NextIoTModule* next_ = nullptr;
};


// A second way to NextIoT for data and commands (NextIoT MQTT).
class NextIoTUplink {
 public:
  virtual ~NextIoTUplink() = default;
  // Connect when it is time to try, and handle what arrived.
  virtual void keep() = 0;
  // Only handle what arrived (waiting for a receipt).
  virtual void poll() = 0;
  virtual bool connected() = 0;
  // HTTP(S) may carry data and commands while this is not connected.
  virtual bool fallback() const = 0;
  // How long it has been out of reach (0 while connected): HTTP(S) takes
  // over only after a while (nextiotUseHttpFallback).
  virtual uint32_t downForMs() const = 0;
  // The largest message that can go to `topic` (".../<device>/<topic>").
  virtual size_t room(const char* topic) = 0;
  virtual bool publish(const char* topic, const String& payload) = 0;
  virtual void close() = 0;
  virtual const String& error() const = 0;
  virtual const char* name() const = 0;
  // Encrypted (and so has a CA that can be changed).
  virtual bool encrypted() const = 0;
  // Reconnect with `pem` as the CA; keep it only when that works.
  virtual bool tryCa(const String& pem) = 0;
};


class NextIoTCore {
 public:
  enum LogLevel { Debug = 0, Info = 1, Warn = 2, Error = 3 };

  // Any value given as "" is taken from what this device remembers.
  NextIoTCore(const char* serverUrl, const char* deviceId, const char* deviceSecret);
  virtual ~NextIoTCore();

  // ---- Connection --------------------------------------------------------
  // Let the library connect to Wi-Fi and reconnect when it drops. Without it
  // the sketch connects Wi-Fi itself. No password (or "") joins an open
  // network; an empty ssid uses the network this device has saved.
  void setWifi(const char* ssid, const char* password = "");
  // A device online some other way than Wi-Fi (ESP32 Ethernet, a modem):
  // `online` says whether its network is up. Call before begin(). From then
  // on the library asks it, never WiFi.status(), and leaves Wi-Fi alone: no
  // setWifi() network, setup portal or set_wifi, so the radio stays off (an
  // ESP32 that makes the Ethernet clock itself cannot run Wi-Fi beside it).
  //
  //   iot.setNetworkCheck([] { return ETH.connected() && ETH.hasIP(); });
  void setNetworkCheck(std::function<bool()> online);
  bool hasNetworkCheck() const { return static_cast<bool>(networkCheck_); }
  // The CA that signed the server's certificate (PEM). Optional: without it
  // https:// is encrypted but the server is not verified.
  void setCACert(const char* pem);
  // Opt-in flash outbox (writes flash on changes). Call before begin().
  void setQueuePersistence(bool enabled) { persistQueue_ = enabled; }
  uint32_t droppedSamples() const { return droppedSamples_; }
  // Explicit recovery for a permanently rejected batch; counts all discarded samples.
  void discardQueued();
  const String& lastTransport() const { return lastTransport_; }
  const String& queueError() const { return queueError_; }

  // ---- Time ----------------------------------------------------------------
  // The time zone values are stamped in: "UTC+4", "UTC-03:30", "+04:00", or a
  // POSIX TZ string such as "<+04>-4" or "CET-1CEST,M3.5.0,M10.5.0/3" (for
  // daylight saving). Default UTC.
  //
  // The clock is set from NextIoT's own answers (their Date header), so no
  // outside time service is needed. Only if NextIoT gives no time within
  // 20 s online is NTP asked: `server` (default pool.ntp.org); "" = never.
  void setTimezone(const char* zone);
  void setNtpServer(const char* server);
  bool timeIsSet() const;
  // Now, as "2026-10-15T14:05:00+04:00" (empty while the clock is not set).
  String timestamp(time_t at = 0) const;

  // ---- Start ---------------------------------------------------------------
  // Once in setup(), after the setters. False when the setup cannot work
  // (see lastError()); the device keeps running.
  bool begin();
  // Often in loop(): Wi-Fi, sending, heartbeat, logs and the other modules.
  void loop();

  // ---- Data ----------------------------------------------------------------
  // Queue a value (stamped now); send() sends everything queued. A value is
  // a number, true/false or a text.
  template <typename T>
  void add(const char* key, T value) { addValue(key, nextiotFinite(value), nextiotJsonValue(value), nullptr); }
  // The same with the unit it is in ("K", "°F", "hPa"). Optional: without
  // one the metric's unit on NextIoT is meant. A different unit of the same
  // quantity is converted there (15 K is stored as -258.15 °C).
  template <typename T>
  void add(const char* key, T value, const char* unit) { addValue(key, nextiotFinite(value), nextiotJsonValue(value), unit); }
  // Queue a value measured at `at` (seconds since 1970, UTC): readings taken
  // while offline keep their real time.
  template <typename T>
  void add(const char* key, T value, time_t at) { addSample(key, nextiotFinite(value), nextiotJsonValue(value), nullptr, at); }
  template <typename T>
  void add(const char* key, T value, const char* unit, time_t at) { addSample(key, nextiotFinite(value), nextiotJsonValue(value), unit, at); }
  // The unit every reading of `key` is in, said once in setup() (optional).
  void setUnit(const char* key, const char* unit);
  // Send the queued values: true when NextIoT confirmed storing them all.
  // What did not get through stays queued (up to setQueueSize() readings)
  // and goes out with the next send().
  bool send();
  template <typename T>
  bool send(const char* key, T value) { add(key, value); return send(); }
  template <typename T>
  bool send(const char* key, T value, const char* unit) { add(key, value, unit); return send(); }
  // How many readings the outbox keeps while they cannot be sent (default
  // 50; the oldest goes first). Readings are kept compact (about 140 bytes
  // for ten values), and whatever this says, the oldest also goes when free
  // memory runs low (48 KB on ESP32 and the Pico), so an outbox never starves
  // TLS or the sketch.
  void setQueueSize(uint16_t readings) { queueLimit_ = readings ? readings : 1; trimQueue(); saveQueue(); }
  size_t queued() const;
  // About how much RAM the readings waiting to be sent take.
  size_t outboxBytes() const { return outbox_.bytes(); }
  // True while add() has values that send() has not stamped yet.
  bool hasValues() const { return !current_.empty(); }

  // Show the device online without data; setHeartbeatInterval(s) sends one
  // every s seconds from loop() (0 = off).
  bool heartbeat();
  void setHeartbeatInterval(uint32_t seconds) { heartbeatMs_ = seconds * 1000UL; }

  // ---- Logs ----------------------------------------------------------------
  // Lines shown on the device's Logs tab. Sent in small batches; an error is
  // sent at once. setLogToSerial(true) also prints them.
  void log(const String& message) { log(Info, message); }
  void log(LogLevel level, const String& message);
  void setLogToSerial(bool on) { logToSerial_ = on; }
  bool logsToSerial() const { return logToSerial_; }

  // ---- Battery devices -------------------------------------------------------
  // Send what is queued, let the modules finish (an update check when due),
  // and deep-sleep for `seconds`. The device restarts from setup() when it
  // wakes. (ESP8266: connect GPIO16 to RST.) Returns false instead of
  // sleeping with unconfirmed data in a RAM outbox.
  bool sleep(uint32_t seconds);

  // ---- State -------------------------------------------------------------------
  int lastStatus() const { return lastStatus_; }
  const String& lastError() const { return lastError_; }
  const String& deviceId() const { return deviceId_; }
  const String& serverUrl() const { return serverUrl_; }
  const String& deviceSecret() const { return deviceSecret_; }
  const String& caPem() const { return caPem_; }
  // True when the server's certificate is checked against a CA.
  bool serverVerified() const { return caPem_.length() > 0; }
  // Server, device and secret known, and the URL is http(s).
  bool ready() const { return ready_; }
  bool configured() const;
  bool begun() const { return begun_; }
  // Online: Wi-Fi joined, or the sketch's network check says so.
  bool networkConnected() const;
  // The same as networkConnected() (its name from before other networks).
  bool wifiConnected() const { return networkConnected(); }
  bool wifiManaged() const { return wifiManaged_; }
  const String& wifiSsid() const { return wifiSsid_; }
  // Signal strength in dBm (0 while not connected, and with a network check).
  int wifiRssi() const;
  // Join another network: saved, then the device restarts. If it cannot join
  // it within 90 s it goes back to the network it had (and logs a warning).
  // False when the name or password cannot be a Wi-Fi network's.
  bool switchWifi(const String& ssid, const String& password);
  // How long the network has been down (0 while it is up).
  uint32_t wifiDownMs() const { return wifiDownSince_ ? millis() - wifiDownSince_ : 0; }
  bool wokeFromSleep() const { return wokeFromSleep_; }

  // ---- For the modules -------------------------------------------------------
  void attach(NextIoTModule& module);
  NextIoTModule* modules() const { return modules_; }
  void setUplink(NextIoTUplink* uplink) { uplink_ = uplink; }
  NextIoTUplink* uplink() const { return uplink_; }
  // The library joins Wi-Fi (setup over Serial or a phone saves a network).
  // Not with a network check: Wi-Fi stays off then.
  void manageWifi() { if (!networkCheck_) wifiManaged_ = true; }
  // Retry Wi-Fi less often (the setup portal is open on the same radio).
  void setSlowWifiRetry(bool slow) { slowWifiRetry_ = slow; }
  // A request to NextIoT with the device's credentials. `body` "" = GET.
  int post(const String& path, const String& body, String* response = nullptr);
  void setError(const String& error) { lastError_ = error; }
  // Use `pem` for the server from now on (a CA change from the console).
  void useCa(const String& pem);
  // A telemetry receipt that arrived over the uplink.
  void receipt(const char* json, size_t length);
  // The uplink (re)connected: a batch waiting for its receipt goes again.
  void uplinkConnected() { pendingSentAt_ = 0; }
  // A command that arrived over the uplink, for the module that runs them.
  void deliver(const String& json);
  void flushLogs(bool force);

 private:
  struct Value { String key; String json; };
  struct LogLine { uint8_t level; time_t at; String message; };

  // configuration
  String serverUrl_, deviceId_, deviceSecret_, caPem_;
  String wifiSsid_, wifiPassword_;
  String timezone_ = "UTC0";
  String ntpServer_ = "pool.ntp.org";
  std::function<bool()> networkCheck_;
  bool wifiManaged_ = false;
  bool ready_ = false;
  bool begun_ = false;
  bool persistQueue_ = false;
  bool logToSerial_ = false;
  bool slowWifiRetry_ = false;
  bool wifiTrial_ = false;
  uint32_t wifiTrialStartedAt_ = 0;  // 0: tried since boot (a restart during the trial)

  // state
  int lastStatus_ = 0;
  String lastError_, queueError_, lastTransport_;
  std::vector<Value> current_, currentUnits_;
  time_t currentAt_ = 0;
  uint32_t currentMs_ = 0;
  NextIoTOutbox outbox_;
  std::vector<Value> units_;
  String pendingPayload_, pendingBatchId_;
  uint16_t pendingCount_ = 0;
  uint16_t queueLimit_ = 50;
  uint32_t batchSequence_ = 0, pendingSentAt_ = 0, droppedSamples_ = 0;
  uint32_t heartbeatMs_ = 0, lastHeartbeat_ = 0;
  bool heartbeatSent_ = false;
  uint32_t lastWifiAttempt_ = 0, wifiDownSince_ = 0;
  bool wifiRestartPending_ = false;
  uint32_t lastQueueRetry_ = 0;
  bool retryQueue_ = false;
  bool wokeFromSleep_ = false;
  bool ntpStarted_ = false;
  uint32_t onlineSince_ = 0, lastTimeSync_ = 0;
  uint32_t lastLogFlush_ = 0;
  std::vector<LogLine> logs_;
  NextIoTModule* modules_ = nullptr;
  NextIoTUplink* uplink_ = nullptr;

  NextIoTCore(const NextIoTCore&) = delete;
  NextIoTCore& operator=(const NextIoTCore&) = delete;

  void addValue(const char* key, bool finite, const String& json, const char* unit);
  void addSample(const char* key, bool finite, const String& json, const char* unit, time_t at);
  String unitFor(const char* key) const;
  void keepWifi();
  void chooseWifi();
  void keepWifiTrial();
  void joinWifi(const String& ssid, const String& password);
  void trimQueue();
  bool saveQueue();
  void restoreQueue();
  void acceptPending(const char* transport);
  void refusePending();
  void stampCurrent();
  void keep(time_t at, uint32_t takenMs, const std::vector<NextIoTOutbox::Reading>& values);
  bool flushQueue();
  void applyTimezone();
  void startNtp();
  void takeServerTime(const String& dateHeader);
  void keepClock();
};


// Commands and settings handlers (NextIoT Control).
using NextIoTCommandHandler = std::function<bool(NextIoTCommand& command)>;
using NextIoTConfigHandler = std::function<void(const String& key, const String& value)>;
using NextIoTStateReporter = std::function<void()>;
