#include "NextIoTCore.h"
#include "NextIoTProtocol.h"

#include <time.h>

#if NEXTIOT_ESP32
#include <esp_sleep.h>
#endif


namespace {

const uint32_t kWifiRetryMs = 30000;
const uint32_t kWifiSlowRetryMs = 60000;  // while the setup portal is open
const uint32_t kLogFlushMs = 10000;
const uint32_t kTimeSyncRetryMs = 30000;
const uint32_t kNtpFallbackMs = 20000;    // online this long without server time: ask NTP
const time_t kClockDriftSeconds = 2;      // the Date header has whole seconds
const uint32_t kQueueRetryMs = 30000;
const uint32_t kReceiptWaitMs = 1500;
const size_t kSamplesPerRequest = 20;
const size_t kSamplesPerMessage = 10;     // over the uplink (MQTT)
// The outbox never takes the last of the heap: below this much free memory
// the oldest unsent reading goes, so TLS (about 40 KB on ESP32 for a
// handshake) and the sketch keep working however long the device is offline.
#if NEXTIOT_ESP32 || NEXTIOT_PICO
const uint32_t kOutboxHeapReserve = 48 * 1024;
#elif NEXTIOT_ESP8266
const uint32_t kOutboxHeapReserve = 16 * 1024;
#else
const uint32_t kOutboxHeapReserve = 4 * 1024;
#endif
const size_t kLogLines = 30;
const char* const kLevelNames[] = {"debug", "info", "warn", "error"};

String remembered(const char* key, const String& given) {
  return NextIoTSettings::provision(key, given);
}

// The outbox is stored in chunks. An NVS string has to fit in one 4 KB flash
// page, so smaller chunks fit into the gaps a nearly full page leaves.
const size_t kQueueChunkBytes = 1000;
const char* const kQueueSaveError = "Could not save the outbox to flash";

// Writes the outbox into one bank and makes it the stored one.
bool writeQueueBank(int bank, const String& json) {
  const String prefix = String("q") + bank + "_";
  const size_t count = (json.length() + kQueueChunkBytes - 1) / kQueueChunkBytes;
  for (size_t i = 0; i < count; ++i) {
    const String key = prefix + String(i);
    if (!NextIoTSettings::put(key.c_str(), json.substring(i * kQueueChunkBytes, (i + 1) * kQueueChunkBytes))) {
      return false;
    }
  }
  return NextIoTSettings::put((prefix + "count").c_str(), String(count)) &&
         NextIoTSettings::put((prefix + "sha").c_str(), nextiotSha256Hex(json)) &&
         NextIoTSettings::put("q_bank", String(bank));
}

// Removes one outbox bank: its chunks, count and checksum. Chunks past the
// recorded count go too: an earlier, longer outbox left them there, and 0.5
// never removed them. A chunk is never empty, so the first missing one ends
// the bank.
void clearQueueBank(int bank) {
  const String prefix = String("q") + bank + "_";
  for (int i = 0; i < 1024; ++i) {
    const String key = prefix + String(i);
    if (!NextIoTSettings::get(key.c_str()).length()) break;
    NextIoTSettings::remove(key.c_str());
  }
  NextIoTSettings::remove((prefix + "count").c_str());
  NextIoTSettings::remove((prefix + "sha").c_str());
}

// Days since 1970-01-01 for a civil date (proleptic Gregorian); timegm()
// is not on every core.
long daysFromCivil(int year, unsigned month, unsigned day) {
  year -= month <= 2;
  const long era = (year >= 0 ? year : year - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(year - era * 400);
  const unsigned doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<long>(doe) - 719468;
}

// An HTTP Date header ("Sat, 17 Oct 2026 10:04:05 GMT", RFC 9110) as seconds
// since 1970, or 0 when it is not one.
time_t parseHttpDate(const String& value) {
  char monthName[4] = {0};
  int day, year, hour, minute, second;
  if (sscanf(value.c_str(), "%*3s, %d %3s %d %d:%d:%d GMT", &day, monthName, &year, &hour, &minute, &second) != 6) {
    return 0;
  }
  static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  for (unsigned month = 1; month <= 12; ++month) {
    if (strcmp(monthName, kMonths[month - 1]) != 0) continue;
    if (year < 2020 || day < 1 || day > 31 || hour < 0 || hour > 23 || minute < 0 || minute > 59 ||
        second < 0 || second > 60) return 0;
    return static_cast<time_t>(daysFromCivil(year, month, day)) * 86400 + hour * 3600 + minute * 60 + second;
  }
  return 0;
}

String trimmedUrl(String url) {
  url.trim();
  while (url.endsWith("/")) url.remove(url.length() - 1);
  return url;
}

// "UTC+4", "GMT-03:30", "+04:00" -> POSIX "<+04>-4", "<-0330>3:30". POSIX
// counts the other way round (hours to add to local time to get UTC). Any
// other text is taken to be a POSIX TZ string already.
String posixZone(String zone) {
  zone.trim();
  if (zone.length() == 0) return "UTC0";
  String offset = zone;
  String upper = zone;
  upper.toUpperCase();
  if (upper.startsWith("UTC") || upper.startsWith("GMT")) offset = zone.substring(3);
  offset.trim();
  if (offset.length() == 0) return "UTC0";
  const char sign = offset[0];
  if (sign != '+' && sign != '-') return zone;
  String rest = offset.substring(1);
  rest.replace(":", "");
  for (size_t i = 0; i < rest.length(); ++i) {
    if (!isDigit(rest[i])) return zone;
  }
  if (rest.length() == 0 || rest.length() > 4) return zone;
  int hours, minutes = 0;
  if (rest.length() <= 2) {
    hours = rest.toInt();
  } else {
    hours = rest.substring(0, rest.length() - 2).toInt();
    minutes = rest.substring(rest.length() - 2).toInt();
  }
  if (hours < 0 || hours > 14 || minutes < 0 || minutes > 59) return zone;
  char name[32];
  if (minutes) {
    snprintf(name, sizeof(name), "<%c%02d%02d>", sign, hours, minutes);
  } else {
    snprintf(name, sizeof(name), "<%c%02d>", sign, hours);
  }
  String posix = String(name) + (sign == '+' ? "-" : "") + String(hours);
  if (minutes) posix += ":" + String(minutes < 10 ? "0" : "") + String(minutes);
  return posix;
}

}  // namespace


// ---------------------------------------------------------------------------
// NextIoTCommand
// ---------------------------------------------------------------------------

bool NextIoTCommand::asBool() const {
  if (value_.isBool()) return value_.boolean();
  if (value_.isNumber()) return value_.number() != 0;
  String text = asString();
  text.toLowerCase();
  return text == "on" || text == "true" || text == "1" || text == "yes";
}

float NextIoTCommand::asFloat() const {
  if (value_.isNumber()) return static_cast<float>(value_.number());
  return asString().toFloat();
}

long NextIoTCommand::asInt() const {
  if (value_.isNumber()) return static_cast<long>(value_.number());
  return asString().toInt();
}

String NextIoTCommand::asString() const {
  return value_.text();
}

void NextIoTCommand::answerNow(bool ok) {
  if (answered_) return;
  answered_ = true;
  if (answer_) answer_(*this, ok);
}


// ---------------------------------------------------------------------------
// Set-up
// ---------------------------------------------------------------------------

NextIoTCore::NextIoTCore(const char* serverUrl, const char* deviceId, const char* deviceSecret)
    : serverUrl_(serverUrl ? serverUrl : ""),
      deviceId_(deviceId ? deviceId : ""),
      deviceSecret_(deviceSecret ? deviceSecret : "") {}


NextIoTCore::~NextIoTCore() = default;


void NextIoTCore::attach(NextIoTModule& module) {
  NextIoTModule** at = &modules_;
  while (*at) {
    if (*at == &module) return;
    at = &(*at)->next_;
  }
  *at = &module;
  module.next_ = nullptr;
  // Attached after begin(): start it now.
  if (begun_ && !module.begin()) ready_ = false;
}


void NextIoTCore::setWifi(const char* ssid, const char* password) {
  wifiSsid_ = ssid ? ssid : "";
  wifiPassword_ = password ? password : "";
  // Empty values still mean "this library manages Wi-Fi": the saved network
  // is used.
  wifiManaged_ = true;
}


void NextIoTCore::setNetworkCheck(std::function<bool()> online) {
  if (begun_) {
    lastError_ = "setNetworkCheck() must be called before begin()";
    return;
  }
  networkCheck_ = std::move(online);
}


void NextIoTCore::setCACert(const char* pem) {
  useCa(pem ? String(pem) : String());
}


void NextIoTCore::useCa(const String& pem) {
  caPem_ = pem;
  for (NextIoTModule* m = modules_; m; m = m->next_) m->caChanged(caPem_.length() ? caPem_.c_str() : nullptr);
}


void NextIoTCore::setTimezone(const char* zone) {
  timezone_ = posixZone(zone ? String(zone) : String());
  if (begun_) applyTimezone();
}


void NextIoTCore::setNtpServer(const char* server) {
  ntpServer_ = server ? server : "";
}


void NextIoTCore::applyTimezone() {
  // Only how times are written; the clock itself stays UTC.
  setenv("TZ", timezone_.c_str(), 1);
  tzset();
}


void NextIoTCore::startNtp() {
  // The fallback: NextIoT's own answers set the clock first (see post()).
  ntpStarted_ = true;
  if (ntpServer_.length() == 0) return;
#if NEXTIOT_ESP32
  configTzTime(timezone_.c_str(), ntpServer_.c_str());
#elif NEXTIOT_ESP8266
  configTime(timezone_.c_str(), ntpServer_.c_str());
#elif NEXTIOT_PICO
  NTP.begin(ntpServer_.c_str());
#endif
  // The UNO R4 has no NTP client of its own here: NextIoT's answers set it.
}


void NextIoTCore::takeServerTime(const String& dateHeader) {
  const time_t server = parseHttpDate(dateHeader);
  if (server == 0) return;
  const time_t now = nextiotNow();
  const time_t drift = now > server ? now - server : server - now;
  if (timeIsSet() && drift < kClockDriftSeconds) return;
  nextiotSetClock(server);
}


bool NextIoTCore::timeIsSet() const {
  return nextiotNow() > 1600000000;
}


String NextIoTCore::timestamp(time_t at) const {
  if (at == 0) at = nextiotNow();
  if (at < 1600000000) return String();
  struct tm local;
  localtime_r(&at, &local);
  char text[32];
  strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%S%z", &local);
  // RFC 3339 wants "+04:00", strftime gives "+0400".
  String stamp(text);
  if (stamp.length() >= 5) stamp = stamp.substring(0, stamp.length() - 2) + ":" + stamp.substring(stamp.length() - 2);
  return stamp;
}


bool NextIoTCore::configured() const {
  return serverUrl_.length() && deviceId_.length() && deviceSecret_.length();
}


bool NextIoTCore::begin() {
  if (begun_) { lastError_ = "begin() must be called once, after configuration"; return false; }
  // Read and save here, not in the constructor: flash storage is not ready
  // while global objects are being built.
  serverUrl_ = trimmedUrl(remembered(NextIoTKeys::kServer, serverUrl_));
  deviceId_ = remembered(NextIoTKeys::kDeviceId, deviceId_);
  deviceSecret_ = remembered(NextIoTKeys::kSecret, deviceSecret_);
  // A CA set from the console wins over the one built in.
  caPem_ = NextIoTSettings::get(NextIoTKeys::kCaRemote) == "1" ? NextIoTSettings::get(NextIoTKeys::kCa)
                                                                : remembered(NextIoTKeys::kCa, caPem_);
  if (networkCheck_) {
    // Wi-Fi beside the sketch's own network could break it: never started,
    // whatever asked for it (setWifi(), the Serial or phone setup).
    if (wifiManaged_ && wifiSsid_.length()) {
      log(Warn, String("The Wi-Fi \"") + wifiSsid_ + "\" is not joined: this device is online through the sketch's network check");
    }
    wifiManaged_ = false;
  }
  if (wifiManaged_) chooseWifi();
  begun_ = true;
  restoreQueue();
#if NEXTIOT_ESP32
  wokeFromSleep_ = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER;
#elif NEXTIOT_ESP8266
  wokeFromSleep_ = ESP.getResetInfoPtr()->reason == REASON_DEEP_SLEEP_AWAKE;
#endif

  applyTimezone();

  if (wifiManaged_ && wifiSsid_.length()) {
    nextiotWifiStation();
    wifiRestartPending_ = true;  // loop() starts the first attempt after disconnect settles.
    lastWifiAttempt_ = millis();
  }

  ready_ = false;
  if (!configured()) {
    lastError_ = "Not set up: give the server URL, device ID and secret (or use the Serial / phone setup)";
  } else if (!serverUrl_.startsWith("https://") && !serverUrl_.startsWith("http://")) {
    lastError_ = "The server URL must start with https:// or http://";
  } else {
    ready_ = true;
    lastError_ = "";
  }

  // Every module starts, set up or not: the setup portal opens exactly when
  // the device is not set up.
  bool started = true;
  for (NextIoTModule* m = modules_; m; m = m->next_) {
    if (!m->begin()) started = false;
  }
  if (!started) ready_ = false;
  for (NextIoTModule* m = modules_; m; m = m->next_) m->caChanged(caPem_.length() ? caPem_.c_str() : nullptr);
  return ready_;
}


// ---------------------------------------------------------------------------
// The loop
// ---------------------------------------------------------------------------

bool NextIoTCore::networkConnected() const {
  if (networkCheck_) return networkCheck_();
  return WiFi.status() == WL_CONNECTED;
}


int NextIoTCore::wifiRssi() const {
  if (networkCheck_) return 0;
  return networkConnected() ? static_cast<int>(WiFi.RSSI()) : 0;
}


void NextIoTCore::chooseWifi() {
  const String savedSsid = NextIoTSettings::get(NextIoTKeys::kWifiSsid);
  const String savedPassword = NextIoTSettings::get(NextIoTKeys::kWifiPassword);
  const String sketchPrint = wifiSsid_.length() ? nextiotSha256Hex(wifiSsid_ + "\n" + wifiPassword_) : String();
  const String rememberedPrint = NextIoTSettings::get(NextIoTKeys::kWifiSketch);
  if (savedSsid.length() &&
      nextiotDeviceWifiWins(NextIoTSettings::get(NextIoTKeys::kWifiSetup) == "1", sketchPrint.c_str(),
                            rememberedPrint.c_str())) {
    // Set on the device, and the sketch's network is the one it had before.
    wifiSsid_ = savedSsid;
    wifiPassword_ = savedPassword;
  } else {
    // Not remembered() per value: a network named here brings its own
    // password, and "" is an open network, not "use the saved password".
    const NextIoTWifiChoice wifi = nextiotChooseWifi(wifiSsid_.c_str(), wifiPassword_.c_str(),
                                                     savedSsid.c_str(), savedPassword.c_str(), false);
    const String ssid = wifi.ssid, password = wifi.password;
    if (ssid != savedSsid) NextIoTSettings::put(NextIoTKeys::kWifiSsid, ssid);
    if (password != savedPassword) {
      if (password.length()) NextIoTSettings::put(NextIoTKeys::kWifiPassword, password);
      else NextIoTSettings::remove(NextIoTKeys::kWifiPassword);
    }
    if (wifiSsid_.length()) {
      // The sketch's network won: one set on the device later wins over it.
      NextIoTSettings::remove(NextIoTKeys::kWifiSetup);
      if (sketchPrint != rememberedPrint) NextIoTSettings::put(NextIoTKeys::kWifiSketch, sketchPrint);
    }
    wifiSsid_ = ssid;
    wifiPassword_ = password;
  }
  const String trial = NextIoTSettings::get(NextIoTKeys::kWifiTrial);
  wifiTrial_ = trial == "1";
  if (trial.startsWith("failed:")) {
    log(Warn, String("Could not join the Wi-Fi \"") + trial.substring(7) + "\" within " +
                  String(kNextiotWifiTrialMs / 1000) + " s; back on \"" + wifiSsid_ + "\"");
    NextIoTSettings::remove(NextIoTKeys::kWifiTrial);
  }
}


bool NextIoTCore::switchWifi(const String& ssid, const String& password) {
  if (networkCheck_) {
    lastError_ = "This device is not on Wi-Fi: it is online through the sketch's network check";
    return false;
  }
  if (!nextiotValidWifi(ssid.c_str(), password.c_str())) {
    lastError_ = "A Wi-Fi name is 1 to 32 bytes; a password is empty (open network) or 8 to 63 characters";
    return false;
  }
  // Remember the network to go back to, unless one is already being tried.
  if (NextIoTSettings::get(NextIoTKeys::kWifiTrial) != "1") {
    NextIoTSettings::put(NextIoTKeys::kWifiPrevSsid, wifiSsid_);
    if (wifiPassword_.length()) NextIoTSettings::put(NextIoTKeys::kWifiPrevPass, wifiPassword_);
    else NextIoTSettings::remove(NextIoTKeys::kWifiPrevPass);
  }
  NextIoTSettings::put(NextIoTKeys::kWifiSsid, ssid);
  if (password.length()) NextIoTSettings::put(NextIoTKeys::kWifiPassword, password);
  else NextIoTSettings::remove(NextIoTKeys::kWifiPassword);
  NextIoTSettings::put(NextIoTKeys::kWifiSetup, "1");
  NextIoTSettings::put(NextIoTKeys::kWifiTrial, "1");
  log(Info, String("Switching to the Wi-Fi \"") + ssid + "\"; back to \"" + wifiSsid_ + "\" if it cannot join in " +
                String(kNextiotWifiTrialMs / 1000) + " s");
  flushLogs(true);
  // Switched in place, without a restart: readings waiting in RAM stay.
  wifiTrial_ = true;
  wifiTrialStartedAt_ = millis();
  joinWifi(ssid, password);
  return true;
}


void NextIoTCore::joinWifi(const String& ssid, const String& password) {
  wifiSsid_ = ssid;
  wifiPassword_ = password;
  if (!wifiManaged_) return;
  // keepWifi() starts the new network after the radio has let go of the old.
  nextiotWifiStop();
  wifiRestartPending_ = true;
  lastWifiAttempt_ = millis();
}


void NextIoTCore::keepWifiTrial() {
  switch (nextiotWifiTrial(wifiTrial_, networkConnected(), millis() - wifiTrialStartedAt_)) {
    case NextIoTWifiTrial::Joined:
      wifiTrial_ = false;
      NextIoTSettings::remove(NextIoTKeys::kWifiTrial);
      NextIoTSettings::remove(NextIoTKeys::kWifiPrevSsid);
      NextIoTSettings::remove(NextIoTKeys::kWifiPrevPass);
      log(Info, String("Joined the Wi-Fi \"") + wifiSsid_ + "\"");
      break;
    case NextIoTWifiTrial::GiveUp: {
      wifiTrial_ = false;
      const String previousSsid = NextIoTSettings::get(NextIoTKeys::kWifiPrevSsid);
      const String previousPassword = NextIoTSettings::get(NextIoTKeys::kWifiPrevPass);
      const String triedSsid = wifiSsid_;
      if (previousSsid.length()) {
        NextIoTSettings::put(NextIoTKeys::kWifiSsid, previousSsid);
        if (previousPassword.length()) NextIoTSettings::put(NextIoTKeys::kWifiPassword, previousPassword);
        else NextIoTSettings::remove(NextIoTKeys::kWifiPassword);
      }
      NextIoTSettings::remove(NextIoTKeys::kWifiPrevSsid);
      NextIoTSettings::remove(NextIoTKeys::kWifiPrevPass);
      NextIoTSettings::remove(NextIoTKeys::kWifiTrial);
      if (previousSsid.length()) joinWifi(previousSsid, previousPassword);
      log(Warn, String("Could not join the Wi-Fi \"") + triedSsid + "\" within " +
                    String(kNextiotWifiTrialMs / 1000) + " s; back on \"" + wifiSsid_ + "\"");
      break;
    }
    default:
      break;
  }
}


void NextIoTCore::keepWifi() {
  if (wifiTrial_) keepWifiTrial();
  if (networkConnected()) {
    wifiDownSince_ = 0;
    wifiRestartPending_ = false;
    return;
  }
  if (wifiDownSince_ == 0) wifiDownSince_ = nextiotStamp(millis());
  onlineSince_ = 0;
  // While the setup portal is open a retry makes the radio leave the portal's
  // channel and drops the phone, so the saved network is tried less often.
  const uint32_t retryMs = slowWifiRetry_ ? kWifiSlowRetryMs : kWifiRetryMs;
  if (wifiManaged_ && wifiSsid_.length() && wifiRestartPending_ && millis() - lastWifiAttempt_ >= 250) {
    wifiRestartPending_ = false;
    lastWifiAttempt_ = millis();
    nextiotWifiBegin(wifiSsid_.c_str(), wifiPassword_.c_str());
  } else if (wifiManaged_ && wifiSsid_.length() && !wifiRestartPending_ && millis() - lastWifiAttempt_ >= retryMs) {
    // End a timed-out attempt before setting configuration again. Never race
    // WiFi.begin() against the driver's still-running connection attempt.
    nextiotWifiStop();
    wifiRestartPending_ = true;
    lastWifiAttempt_ = millis();
  }
}


void NextIoTCore::loop() {
  keepWifi();
  for (NextIoTModule* m = modules_; m; m = m->next_) m->always();
  if (!ready_ || !networkConnected()) return;
  if (onlineSince_ == 0) onlineSince_ = nextiotStamp(millis());

  keepClock();
  for (NextIoTModule* m = modules_; m; m = m->next_) m->online();

  if (heartbeatMs_ && (!heartbeatSent_ || millis() - lastHeartbeat_ >= heartbeatMs_)) {
    // Stamped before sending, so an unreachable server is retried at the
    // next interval rather than on every pass of loop().
    lastHeartbeat_ = millis();
    heartbeatSent_ = true;
    heartbeat();
  }
  if (retryQueue_ && millis() - lastQueueRetry_ >= kQueueRetryMs) {
    lastQueueRetry_ = millis();
    flushQueue();
  }
  flushLogs(false);
}


void NextIoTCore::keepClock() {
  if (timeIsSet()) return;
  // Ask NextIoT for the time when nothing else has been sent yet (an MQTT
  // device may never make another HTTP request before it measures).
  if (lastTimeSync_ == 0 || millis() - lastTimeSync_ >= kTimeSyncRetryMs) {
    lastTimeSync_ = nextiotStamp(millis());
    post("/device-time", "");
  }
  if (!timeIsSet() && !ntpStarted_ && onlineSince_ && millis() - onlineSince_ >= kNtpFallbackMs) startNtp();
}


// ---------------------------------------------------------------------------
// Data
// ---------------------------------------------------------------------------

namespace {

String stampFor(time_t at, void* core) {
  return static_cast<const NextIoTCore*>(core)->timestamp(at);
}

}  // namespace


size_t NextIoTCore::queued() const {
  return outbox_.size() + pendingCount_ + (current_.empty() ? 0 : 1);
}


void NextIoTCore::addValue(const char* key, bool finite, const String& json, const char* unit) {
  if (!key || !key[0]) return;
  if (!finite) { lastError_ = "Non-finite sensor value refused"; return; }
  if (current_.empty()) {
    currentAt_ = nextiotNow();
    currentMs_ = nextiotStamp(millis());
  }
  bool found = false;
  for (Value& value : current_) {
    if (value.key == key) { value.json = json; found = true; break; }
  }
  if (!found) current_.push_back(Value{String(key), json});
  if (unit && unit[0]) {
    for (Value& given : currentUnits_) {
      if (given.key == key) { given.json = unit; return; }
    }
    currentUnits_.push_back(Value{String(key), String(unit)});
  }
}


void NextIoTCore::addSample(const char* key, bool finite, const String& json, const char* unit, time_t at) {
  if (!key || !key[0]) return;
  if (!finite) { lastError_ = "Non-finite sensor value refused"; return; }
  const String named = unit && unit[0] ? String(unit) : unitFor(key);
  // A time given by the sketch is used as it is: without one (at too small)
  // the reading goes without a time, as before.
  keep(at > 1600000000 ? at : 0, 0, {NextIoTOutbox::Reading{String(key), json, named}});
}


void NextIoTCore::stampCurrent() {
  if (current_.empty()) return;
  // A unit given with the value wins over the one set for the key.
  std::vector<NextIoTOutbox::Reading> values;
  values.reserve(current_.size());
  for (const Value& value : current_) {
    String unit = unitFor(value.key.c_str());
    for (const Value& given : currentUnits_) {
      if (given.key == value.key) unit = given.json;
    }
    values.push_back(NextIoTOutbox::Reading{value.key, value.json, unit});
  }
  // Measured before the clock was set: millis() dates it once it is.
  keep(currentAt_ > 1600000000 ? currentAt_ : 0, currentMs_, values);
  current_.clear();
  currentUnits_.clear();
  currentAt_ = 0;
  currentMs_ = 0;
}


void NextIoTCore::keep(time_t at, uint32_t takenMs, const std::vector<NextIoTOutbox::Reading>& values) {
  if (!outbox_.push(at, takenMs, values)) {
    ++droppedSamples_;
    queueError_ = "Outbox: too many different metric names and units at once; reading dropped";
    lastError_ = queueError_;
    return;
  }
  trimQueue();
  saveQueue();
}


void NextIoTCore::setUnit(const char* key, const char* unit) {
  if (!key) return;
  for (Value& entry : units_) {
    if (entry.key == key) {
      entry.json = unit ? unit : "";
      return;
    }
  }
  units_.push_back(Value{String(key), String(unit ? unit : "")});
}


String NextIoTCore::unitFor(const char* key) const {
  for (const Value& entry : units_) {
    if (entry.key == key) return entry.json;
  }
  return String();
}


void NextIoTCore::trimQueue() {
  while (!outbox_.empty() && outbox_.size() + pendingCount_ > queueLimit_) {
    outbox_.dropFront(1);  // Never discard a batch waiting for server confirmation.
    ++droppedSamples_;
    queueError_ = "Outbox full: oldest unsent sample dropped (see droppedSamples())";
    lastError_ = queueError_;
  }
  // However many readings setQueueSize() allows, memory comes first.
  while (outbox_.size() > 1 && nextiotFreeHeap() < kOutboxHeapReserve) {
    outbox_.dropFront(1);
    ++droppedSamples_;
    queueError_ = "Outbox: memory is low, oldest unsent sample dropped (see droppedSamples())";
    lastError_ = queueError_;
  }
}


bool NextIoTCore::saveQueue() {
  if (!persistQueue_ || !begun_) return true;
  String json;
  NextIoTJsonWriter saved(json);
  saved.beginObject().field("device", deviceId_).key("queue").beginArray();
  const time_t now = nextiotNow();
  const uint32_t nowMs = millis();
  for (size_t i = 0; i < outbox_.size(); ++i) saved.raw(outbox_.sampleJson(i, now, nowMs, stampFor, this));
  saved.endArray()
      .field("pending", pendingPayload_)
      .field("count", pendingCount_)
      .field("batch", pendingBatchId_)
      .field("dropped", droppedSamples_)
      .endObject();
  // NVS strings have a per-entry size limit. Chunk into an inactive bank and
  // commit its pointer last, so a reset cannot expose a half-written outbox.
  const int bank = NextIoTSettings::get("q_bank", "0").toInt() == 0 ? 1 : 0;
  // Empty the bank first: flash rewrites a value before it frees the old one,
  // so an old copy left here would need room for a third copy of the outbox.
  clearQueueBank(bank);
  if (!writeQueueBank(bank, json)) {
    // No room for two copies (the default 20 KB NVS also holds Wi-Fi and
    // radio calibration data): free the stored one and write the only copy.
    // A reset in between loses what was stored; RAM still has it all.
    clearQueueBank(bank);
    clearQueueBank(1 - bank);
    NextIoTSettings::remove("q_bank");
    if (!writeQueueBank(bank, json)) {
      clearQueueBank(bank);
      queueError_ = kQueueSaveError;
      lastError_ = queueError_;
      return false;
    }
  }
  // The outbox now lives in this bank; the other copy only takes flash.
  clearQueueBank(1 - bank);
  if (queueError_ == kQueueSaveError) queueError_ = "";
  return true;
}


void NextIoTCore::discardQueued() {
  droppedSamples_ += queued();
  current_.clear();
  currentUnits_.clear();
  outbox_.clear();
  pendingPayload_ = "";
  pendingBatchId_ = "";
  pendingCount_ = 0;
  pendingSentAt_ = 0;
  retryQueue_ = false;
  saveQueue();
}


void NextIoTCore::restoreQueue() {
  if (!persistQueue_) return;
  const String bank = NextIoTSettings::get("q_bank");
  if (!bank.length()) return;
  const String prefix = String("q") + bank + "_";
  const long count = NextIoTSettings::get((prefix + "count").c_str()).toInt();
  if ((bank != "0" && bank != "1") || count < 1 || count > 1024) {
    queueError_ = "Stored outbox metadata is unreadable"; return;
  }
  String json;
  for (long i = 0; i < count; ++i) json += NextIoTSettings::get((prefix + String(i)).c_str());
  if (nextiotSha256Hex(json) != NextIoTSettings::get((prefix + "sha").c_str())) {
    queueError_ = "Stored outbox checksum failed"; return;
  }
  if (!json.length()) return;
  const NextIoTJson saved = NextIoTJson::parse(json);
  if (!saved.isObject()) { queueError_ = "Stored outbox is unreadable"; return; }
  if (!saved["device"].equals(deviceId_.c_str())) { queueError_ = "Outbox belongs to another device identity"; return; }
  outbox_.clear();
  NextIoTJson::Cursor cursor;
  NextIoTJson sample;
  const NextIoTJson samples = saved["queue"];
  while (samples.nextItem(cursor, sample)) {
    if (sample.isObject()) outbox_.pushJson(sample.json());
  }
  pendingPayload_ = saved["pending"].str();
  pendingBatchId_ = saved["batch"].str();
  pendingCount_ = static_cast<uint16_t>(saved["count"].uint());
  if (pendingCount_) {
    const NextIoTJson pending = NextIoTJson::parse(pendingPayload_);
    if (!pending.isObject() || !pending["batch_id"].equals(pendingBatchId_.c_str()) ||
        pending["samples"].size() != pendingCount_) {
      pendingCount_ = 0;
      pendingPayload_ = "";
      pendingBatchId_ = "";
      queueError_ = "Stored pending batch is unreadable";
      return;
    }
  } else {
    pendingPayload_ = "";
    pendingBatchId_ = "";
  }
  droppedSamples_ = saved["dropped"].uint();
  retryQueue_ = queued() > 0;
  trimQueue();
}


void NextIoTCore::acceptPending(const char* transport) {
  lastTransport_ = transport;
  pendingPayload_ = "";
  pendingBatchId_ = "";
  pendingCount_ = 0;
  pendingSentAt_ = 0;
  retryQueue_ = !outbox_.empty();
  queueError_ = "";
  lastError_ = "";
  saveQueue();
}


void NextIoTCore::refusePending() {
  // NextIoT keeps the batch under Telemetry > Problems; sending it again
  // would only bring the same answer and hold back everything after it.
  droppedSamples_ += pendingCount_;
  queueError_ = String("NextIoT refused batch ") + pendingBatchId_ + " (see Telemetry > Problems); its readings are dropped";
  lastError_ = queueError_;
  pendingPayload_ = "";
  pendingBatchId_ = "";
  pendingCount_ = 0;
  pendingSentAt_ = 0;
  retryQueue_ = !outbox_.empty();
  saveQueue();
}


void NextIoTCore::receipt(const char* json, size_t length) {
  if (!pendingCount_) return;
  switch (nextiotReceipt(NextIoTJson::parse(json, length), pendingBatchId_.c_str())) {
    case NextIoTReceipt::Delivered: acceptPending(uplink_ ? uplink_->name() : "mqtt"); break;
    case NextIoTReceipt::Refused: refusePending(); break;
    case NextIoTReceipt::None: break;
  }
}


bool NextIoTCore::send() {
  stampCurrent();
  if (queued() == 0) {
    lastError_ = "Nothing to send: add() a value first";
    return false;
  }
  return flushQueue();
}


bool NextIoTCore::heartbeat() {
  add("heartbeat", true);
  return send();
}


int NextIoTCore::post(const String& path, const String& body, String* response) {
  NextIoTTransport transport(caPem_.c_str());
  HTTPClient http;
  if (!transport.begin(http, serverUrl_ + path, &lastError_)) return -1;
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-NextIoT-Device-Id", deviceId_);
  http.addHeader("X-NextIoT-Device-Secret", deviceSecret_);
  const char* collect[] = {"Date"};
  http.collectHeaders(collect, 1);
  const int status = body.length() ? http.POST(body) : http.GET();
  if (status > 0) takeServerTime(http.header("Date"));
  if (response && status > 0) *response = http.getString();
  http.end();
  lastStatus_ = status;
  if (status >= 200 && status < 300) {
    lastError_ = "";
  } else if (status == 401) {
    lastError_ = "NextIoT refused the device ID or secret";
  } else if (status == 429) {
    lastError_ = "Sending too often: NextIoT asked to slow down";
  } else if (status < 0) {
    lastError_ = String("Could not reach the server (") + HTTPClient::errorToString(status) + ")";
  } else if (status >= 300) {
    lastError_ = String("NextIoT answered ") + status;
  }
  return status;
}


bool NextIoTCore::flushQueue() {
  if (!ready_) {
    if (lastError_.length() == 0) lastError_ = "Call begin() first";
    return false;
  }
  if (!networkConnected()) {
    lastError_ = networkCheck_ ? "Network is not connected: readings wait on the device until it is back"
                               : "Wi-Fi is not connected: readings wait on the device until it is back";
    retryQueue_ = queued() > 0;
    return false;
  }
  bool overUplink = uplink_ && uplink_->connected();
  size_t room = overUplink ? uplink_->room("telemetry") : 0;
  // Finish an HTTP-sized in-flight batch over its allowed fallback, rather
  // than wedging it in the smaller MQTT buffer when the broker recovers.
  if (overUplink && pendingCount_ && pendingPayload_.length() > room && uplink_->fallback()) overUplink = false;
  if (uplink_ && !overUplink && !uplink_->fallback()) {
    lastError_ = uplink_->error().length() ? uplink_->error() : String("MQTT disconnected: readings wait on the device for MQTT");
    retryQueue_ = true;
    return false;
  }
  if (uplink_ && !overUplink && !uplink_->connected() &&
      !nextiotUseHttpFallback(true, false, uplink_->downForMs())) {
    // Usually MQTT is back within seconds; HTTPS takes over after 30 s.
    lastError_ = uplink_->error().length() ? uplink_->error()
                                            : String("MQTT reconnecting: readings wait on the device (HTTPS after 30 s)");
    retryQueue_ = true;
    lastQueueRetry_ = millis();
    return false;
  }
  const size_t perMessage = overUplink ? kSamplesPerMessage : kSamplesPerRequest;
  while (pendingCount_ || !outbox_.empty()) {
    if (!pendingCount_) {
      // Kept unchanged across retries and fallback, so a lost response cannot
      // store the same batch twice. Flash persistence keeps this ID too.
      pendingBatchId_ = deviceId_ + "-" + String(micros(), HEX) + "-" +
                        String(static_cast<uint32_t>(random(0x7FFFFFFF)), HEX) + "-" + String(++batchSequence_);
      String head;
      NextIoTJsonWriter(head).beginObject().field("batch_id", pendingBatchId_).key("samples");
      pendingPayload_ = head;
      pendingPayload_ += '[';
      const size_t most = outbox_.size() < perMessage ? outbox_.size() : perMessage;
      const time_t now = nextiotNow();
      const uint32_t nowMs = millis();
      size_t count = 0;
      while (count < most) {
        const String sample = outbox_.sampleJson(count, now, nowMs, stampFor, this);
        const size_t grow = sample.length() + (count ? 1 : 0);
        if (overUplink && pendingPayload_.length() + grow + 2 > room) break;  // + "]}"
        if (count) pendingPayload_ += ',';
        pendingPayload_ += sample;
        ++count;
      }
      if (!count) {
        outbox_.dropFront(1);
        ++droppedSamples_;
        pendingBatchId_ = "";
        pendingPayload_ = "";
        queueError_ = "Sample exceeds MQTT packet capacity; dropped (see droppedSamples())";
        lastError_ = queueError_;
        retryQueue_ = !outbox_.empty();
        saveQueue();
        return false;
      }
      pendingPayload_ += "]}";
      pendingCount_ = static_cast<uint16_t>(count);
      outbox_.dropFront(count);
      if (!saveQueue()) return false;
    }
    if (overUplink) {
      if (pendingSentAt_ && millis() - pendingSentAt_ < kQueueRetryMs) {
        // A flash problem stays visible: waiting is the normal state.
        lastError_ = queueError_.length() ? queueError_ : String("Waiting for NextIoT MQTT ingestion acknowledgement");
        return false;
      }
      if (!uplink_->publish("telemetry", pendingPayload_)) {
        lastError_ = uplink_->error().length() ? uplink_->error() : String("MQTT publish failed; unconfirmed batch kept");
      } else {
        pendingSentAt_ = nextiotStamp(millis());
        // A flash problem stays visible: waiting is the normal state.
        lastError_ = queueError_.length() ? queueError_ : String("Waiting for NextIoT MQTT ingestion acknowledgement");
        const uint32_t waitingSince = millis();
        while (pendingCount_ && uplink_->connected() && millis() - waitingSince < kReceiptWaitMs) {
          uplink_->poll();
          delay(1);
        }
        if (!pendingCount_) continue;
      }
      // The receipt clears only the matching batch after the backend commit.
      retryQueue_ = true;
      lastQueueRetry_ = millis();
      return false;
    }
    String response;
    const int status = post("/telemetry/ingest/http", pendingPayload_, &response);
    const NextIoTReceipt verdict = status >= 200 && status < 300
                                       ? nextiotReceipt(NextIoTJson::parse(response), pendingBatchId_.c_str())
                                       : NextIoTReceipt::None;
    if (verdict == NextIoTReceipt::Refused) {
      refusePending();
      continue;  // the readings after it go now
    }
    if (verdict != NextIoTReceipt::Delivered) {
      queueError_ = status >= 200 && status < 300 ? String("NextIoT did not confirm the batch; it is kept") : lastError_;
      lastError_ = queueError_;
      retryQueue_ = true;
      lastQueueRetry_ = millis();
      return false;
    }
    acceptPending(serverUrl_.startsWith("https://") ? "https" : "http");
  }
  retryQueue_ = false;
  lastError_ = "";
  return true;
}


void NextIoTCore::deliver(const String& json) {
  for (NextIoTModule* m = modules_; m; m = m->next_) {
    if (m->deliver(json)) return;
  }
}


// ---------------------------------------------------------------------------
// Logs
// ---------------------------------------------------------------------------

void NextIoTCore::log(LogLevel level, const String& message) {
  const uint8_t index = level < Debug || level > Error ? static_cast<uint8_t>(Info) : static_cast<uint8_t>(level);
  if (logToSerial_) {
    Serial.print("[");
    Serial.print(kLevelNames[index]);
    Serial.print("] ");
    Serial.println(message);
  }
  // NextIoT refuses an empty line; a long one is cut where NextIoT cuts it.
  if (!message.length()) return;
  logs_.push_back(LogLine{index, nextiotNow(), message.substring(0, nextiotLogLength(message.c_str(), message.length()))});
  if (logs_.size() > kLogLines) logs_.erase(logs_.begin());
  if (level == Error) flushLogs(true);
}


void NextIoTCore::flushLogs(bool force) {
  if (logs_.empty() || !ready_ || !networkConnected()) return;
  if (!force && millis() - lastLogFlush_ < kLogFlushMs) return;
  lastLogFlush_ = millis();
  String body;
  NextIoTJsonWriter json(body);
  json.beginObject().key("entries").beginArray();
  for (const LogLine& line : logs_) {
    json.beginObject().field("level", kLevelNames[line.level]).field("message", line.message);
    const String stamp = timestamp(line.at);
    if (stamp.length()) json.field("at", stamp);
    json.endObject();
  }
  json.endArray().endObject();
  const size_t sent = logs_.size();
  const int status = post("/device-logs", body);
  // Only what was sent: a line logged while sending stays for the next batch.
  // A batch refused for good goes too, or it would hold back every log after.
  if ((status >= 200 && status < 300) || nextiotRefusedForGood(status)) {
    logs_.erase(logs_.begin(), logs_.begin() + sent);
  }
}


// ---------------------------------------------------------------------------
// Battery devices
// ---------------------------------------------------------------------------

bool NextIoTCore::sleep(uint32_t seconds) {
#if !NEXTIOT_HAS_DEEP_SLEEP
  (void)seconds;
  lastError_ = "Deep sleep is not available on this board";
  return false;
#else
  stampCurrent();
  // Give Wi-Fi a moment, then send what is waiting.
  const uint32_t started = millis();
  while (!networkConnected() && millis() - started < 10000) {
    keepWifi();
    delay(100);
  }
  const bool online = ready_ && networkConnected();
  if (online) {
    keepClock();
    if (uplink_) uplink_->keep();
    if (queued()) flushQueue();
    const uint32_t ackStarted = millis();
    while (pendingCount_ && uplink_ && uplink_->connected() && millis() - ackStarted < 3000) {
      uplink_->poll();
      delay(10);
    }
    flushLogs(true);
    if (uplink_) uplink_->close();
  }
  for (NextIoTModule* m = modules_; m; m = m->next_) m->sleeping(online);
  if (queued() && !persistQueue_) {
    lastError_ = "Sleep refused: unconfirmed RAM outbox; retry or enable queue persistence";
    return false;
  }
  if (!saveQueue()) return false;
#if NEXTIOT_ESP32
  esp_sleep_enable_timer_wakeup(static_cast<uint64_t>(seconds) * 1000000ULL);
  esp_deep_sleep_start();
#else
  ESP.deepSleep(static_cast<uint64_t>(seconds) * 1000000ULL);
#endif
  return true;
#endif
}
