// NextIoT on a battery: wake, measure, send, sleep.
//
// sleep() sends what is queued and the logs, then deep-sleeps. (With NextIoT
// OTA it also checks for an update when the project's interval is due.) The
// device starts again from setup() when it wakes, so everything happens in
// setup(). ESP8266: connect GPIO16 (D0) to RST, or it never wakes.

#include <NextIoTCore.h>

NextIoTCore iot("https://iot.example.org/api/v1", "your-device-id", "your-device-secret");

const uint32_t SLEEP_SECONDS = 10 * 60;


void setup() {
  Serial.begin(115200);
  iot.setWifi("your-wifi", "your-wifi-password");
  iot.setTimezone("UTC+4");
  if (!iot.begin()) Serial.println(iot.lastError());

  // Up to 10 s for Wi-Fi and the clock, so the reading carries its time.
  const unsigned long started = millis();
  while ((!iot.wifiConnected() || !iot.timeIsSet()) && millis() - started < 10000) {
    iot.loop();
    delay(50);
  }

  iot.add("battery_v", analogRead(A0) * 3.3 * 2 / 4095.0);   // through a 1:2 divider
  iot.add("rssi", WiFi.RSSI());
  if (!iot.sleep(SLEEP_SECONDS)) Serial.println(iot.lastError());
}


void loop() {
  // A failed send must not discard RAM readings or stop reconnecting.
  iot.loop();
  static uint32_t retriedAt = 0;
  if (millis() - retriedAt >= 5000) {
    retriedAt = millis();
    if (!iot.sleep(SLEEP_SECONDS)) Serial.println(iot.lastError());
  }
  delay(20);
}
