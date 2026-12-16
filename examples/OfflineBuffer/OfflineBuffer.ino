// NextIoT: readings keep their real time, even when sent later.
//
// Every value is stamped when it is added ("2026-10-15T14:05:00+04:00"), so a
// chart puts it where it belongs even if Wi-Fi was down for an hour. What
// cannot be sent stays queued (the oldest are dropped past setQueueSize())
// and goes out by itself when the server is reachable again.
//
// The clock is set from NextIoT's own answers as soon as Wi-Fi is up (NTP is
// only the fallback). Readings taken before that get their real time once it
// is set, from how long ago they were taken.

#include <NextIoTCore.h>

NextIoTCore iot("https://iot.example.org/api/v1", "your-device-id", "your-device-secret");

unsigned long lastReading = 0;
unsigned long lastUpload = 0;


void setup() {
  Serial.begin(115200);
  iot.setWifi("your-wifi", "your-wifi-password");
  // "UTC+4", "UTC-03:30", "+05:30", or a POSIX rule with daylight saving,
  // e.g. "CET-1CEST,M3.5.0,M10.5.0/3" for Central Europe.
  iot.setTimezone("UTC+4");
  iot.setNtpServer("pool.ntp.org");   // the fallback (default); "" = never use NTP
  iot.setQueueSize(200);              // readings kept while offline (default 50)
  if (!iot.begin()) Serial.println(iot.lastError());
}


void loop() {
  iot.loop();   // also retries what is queued every 30 s

  // Measure every 10 s...
  if (millis() - lastReading >= 10000) {
    lastReading = millis();
    // add() with a time puts a separate reading in the queue. Without one,
    // values added together form a single reading stamped now.
    iot.add("level_cm", analogRead(A0) / 40.0, time(nullptr));
  }

  // ...but upload once a minute, all at once.
  if (millis() - lastUpload >= 60000) {
    lastUpload = millis();
    Serial.println(String(iot.queued()) + " readings waiting");
    if (!iot.send()) Serial.println("Kept for later: " + iot.lastError());
  }
}
