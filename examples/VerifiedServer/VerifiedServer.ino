// NextIoT with a verified server (the CA certificate).
//
// When is a CA needed?
//   http://           never (local network; nothing is encrypted)
//   https://, no CA   encrypted, but the device does not check WHO answers.
//                     OTA then requires a pre-pinned signing public key.
//   https:// + CA     encrypted and the server is verified: use it when the
//                     device sends over the internet or a network you do not
//                     control.
//
// Where to get it: the root certificate of the server's HTTPS certificate.
// Open the NextIoT address in a browser > padlock > certificate > the top
// (root) certificate > export as PEM / Base64. For a Let's Encrypt server it
// is "ISRG Root X1". (The MQTT broker's CA is a different one: the device
// page > Connect > MQTT > Download CA certificate.) Paste it below, or save it
// on the device instead with the Serial command "nextiot ca".

#include <NextIoTCore.h>

NextIoTCore iot("https://iot.example.org/api/v1", "your-device-id", "your-device-secret");

const char SERVER_CA[] = R"PEM(
-----BEGIN CERTIFICATE-----
...
-----END CERTIFICATE-----
)PEM";


void setup() {
  Serial.begin(115200);
  iot.setWifi("your-wifi", "your-wifi-password");
  iot.setCACert(SERVER_CA);   // saved on the device; "" later keeps the saved one
  if (!iot.begin()) Serial.println(iot.lastError());
  Serial.println(iot.serverVerified() ? "Server is verified" : "Server is NOT verified");
}


void loop() {
  iot.loop();
  static unsigned long lastSent = 0;
  if (millis() - lastSent >= 30000) {
    lastSent = millis();
    if (!iot.send("uptime_s", millis() / 1000)) {
      // A wrong or expired CA shows as "Could not reach the server (...)".
      Serial.println(iot.lastError());
    }
  }
}
