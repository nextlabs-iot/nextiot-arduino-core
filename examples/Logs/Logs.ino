// NextIoT: device logs on the device's Logs tab.
//
// log() lines are collected and sent every 10 s in one request; an error is
// sent at once. Each carries its level and the time it happened. Lines that
// cannot be sent wait (the newest 30 are kept). Logs are for what happened
// (a sensor failed, a limit was hit); values to chart go through send().

#include <NextIoTCore.h>

NextIoTCore iot("https://iot.example.org/api/v1", "your-device-id", "your-device-secret");

unsigned long lastCheck = 0;


void setup() {
  Serial.begin(115200);
  iot.setWifi("your-wifi", "your-wifi-password");
  iot.setTimezone("UTC+4");
  iot.setLogToSerial(true);   // also print them, handy while developing
  if (!iot.begin()) Serial.println(iot.lastError());
  iot.log("Started");         // Info
}


void loop() {
  iot.loop();

  if (millis() - lastCheck >= 15000) {
    lastCheck = millis();
    const int raw = analogRead(A0);
    iot.log(NextIoTCore::Debug, String("raw=") + raw);
    if (raw == 0) {
      iot.log(NextIoTCore::Error, "Sensor reads 0: check the wiring");
    } else if (raw > 3500) {
      iot.log(NextIoTCore::Warn, String("Level high: ") + raw);
    }
    if (nextiotFreeHeap() < 20000) iot.log(NextIoTCore::Warn, "Memory low");
  }
}
