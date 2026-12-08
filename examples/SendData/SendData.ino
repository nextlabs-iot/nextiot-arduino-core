// NextIoT Core: the smallest sketch that sends data. Needs only this library.
//
// 1. NextIoT > Devices > New device. Open it > Credentials > New secret.
// 2. Fill in your Wi-Fi, the server and the device's ID and secret below.
// 3. Upload. The device shows online and "temperature" appears on its page.
//
// Values go over HTTPS (or HTTP for a local server, "http://..."). The time
// each value was measured is sent with it, in the zone set below.

#include <NextIoTCore.h>

NextIoTCore iot("https://iot.example.org/api/v1", "your-device-id", "your-device-secret");

unsigned long lastSent = 0;

#if !defined(ESP32)
// Only the ESP32 has this chip temperature sensor.
float temperatureRead() { return 20.0 + (millis() / 1000 % 50) / 10.0; }
#endif


void setup() {
  Serial.begin(115200);
  iot.setWifi("your-wifi", "your-wifi-password");   // the library connects and reconnects
  iot.setTimezone("UTC+4");                          // how times are written; UTC if left out
  iot.setUnit("temperature", "°C");                 // optional: the unit of every temperature
  iot.setUnit("uptime_s", "s");
  if (!iot.begin()) Serial.println(iot.lastError());
}


void loop() {
  iot.loop();

  if (millis() - lastSent >= 30000) {
    lastSent = millis();
    const float temperature = temperatureRead();   // ESP32's chip sensor; put your sensor here

    // Several values measured together go in one message.
    iot.add("temperature", temperature);
    iot.add("uptime_s", millis() / 1000);
    if (iot.send()) {
      Serial.println("Sent at " + iot.timestamp());
    } else {
      // Not lost: kept and sent with the next send() once the server is back.
      Serial.println("Not sent yet: " + iot.lastError());
    }
  }
}
