// Proofing box thermostat: DHT11 + relay with hysteresis.
//   Relay ON  when temp <= lower limit (default 26 C)
//   Relay OFF when temp >= upper limit (default 28 C)
// Limits are set from a web page (see net.cpp) and kept in flash across reboots.
// The control loop never waits on the network: Wi-Fi and the web server are non-blocking.
// LED: solid while idle, ~2 Hz pulse while heating, short blips on sensor fault.
// Sensor fault => relay OFF (fail safe).

#include <Arduino.h>
#include <DHT.h>

#include "net.h"
#include "settings.h"

// ---- Pin map (overridable from platformio.ini build_flags) ----
#ifndef PIN_SENSOR
#define PIN_SENSOR 14       // Sonoff: GPIO14 pin on the header (DHT11 data)
#endif
#ifndef PIN_RELAY
#define PIN_RELAY 12
#endif
#ifndef PIN_LED
#define PIN_LED 13
#endif
#ifndef LED_ACTIVE_LOW
#define LED_ACTIVE_LOW 1    // Sonoff LED is wired to 3V3, low = on
#endif

// ---- Control settings ----
constexpr uint32_t SAMPLE_MS     = 2000;  // DHT11 needs >= 1 s between reads; 2 s is reliable
constexpr uint8_t  MAX_BAD_READS = 5;     // consecutive failures before fault (~10 s)
constexpr uint32_t PULSE_HALF_MS = 250;   // 250 on / 250 off = 2 Hz

// A read takes ~25 ms (18 ms of it is a yielding delay, ~4 ms with interrupts off).
DHT dht(PIN_SENSOR, DHT11);

// Shared with the web UI. sensorFault is true until the first good reading.
Status status = {NAN, NAN, false, true, DEFAULT_LIMITS};
bool& relayOn = status.relayOn;
bool& sensorFault = status.sensorFault;
uint8_t badReads = 0;

void setLed(bool on) { digitalWrite(PIN_LED, (on ^ LED_ACTIVE_LOW) ? HIGH : LOW); }

void setRelay(bool on) {
  if (on == relayOn) return;
  relayOn = on;
  digitalWrite(PIN_RELAY, on ? HIGH : LOW);
  Serial.printf("Relay %s\n", on ? "ON" : "OFF");
}

void handleReading(float t, float h) {
  // NAN = no response / checksum error. DHT11 range is 0-50 C.
  if (isnan(t) || t < 0.0f || t > 50.0f) {
    if (badReads < 255) badReads++;
    Serial.printf("Bad reading (%.2f), %d in a row\n", t, badReads);
    if (badReads >= MAX_BAD_READS && !sensorFault) {
      sensorFault = true;
      Serial.println("SENSOR FAULT - relay forced off");
    }
    if (sensorFault) setRelay(false);
    return;
  }

  if (sensorFault) Serial.println("Sensor OK");
  sensorFault = false;
  badReads = 0;
  status.temp = t;
  status.humidity = h;   // informational only, NAN if that byte was bad

  if (t <= status.limits.on) setRelay(true);
  else if (t >= status.limits.off) setRelay(false);
  // between the two: keep current state (hysteresis)

  Serial.printf("%.1f C  %.0f %%RH  relay=%s\n", t, h, relayOn ? "ON" : "OFF");
}

void updateLed(uint32_t now) {
  if (sensorFault) {
    setLed(now % 1000 < 50);                    // short blip once a second
  } else if (relayOn) {
    setLed((now / PULSE_HALF_MS) % 2 == 0);     // 2 Hz pulse
  } else {
    setLed(true);                               // solid: powered, idle
  }
}

void setup() {
  // Relay off before anything else
  pinMode(PIN_RELAY, OUTPUT);
  digitalWrite(PIN_RELAY, LOW);
  pinMode(PIN_LED, OUTPUT);
  setLed(true);

#if PIN_SENSOR == 3
  Serial.begin(115200, SERIAL_8N1, SERIAL_TX_ONLY);  // RX is used by the sensor
#else
  Serial.begin(115200);
#endif
  delay(200);
  Serial.println("\nProofing box booted");

  dht.begin();
  Serial.printf("DHT11 on GPIO%d\n", PIN_SENSOR);
  status.limits = loadLimits();
  Serial.printf("Relay ON <= %.1f C, OFF >= %.1f C\n", status.limits.on, status.limits.off);

  netBegin();
}

void loop() {
  static uint32_t lastRead = millis();   // first read after SAMPLE_MS: lets the DHT11 settle
  uint32_t now = millis();

  if (now - lastRead >= SAMPLE_MS) {
    lastRead = now;
    float t = dht.readTemperature(false, true);   // force a fresh read
    float h = dht.readHumidity();                 // same transfer, no second read
    handleReading(t, h);
  }

  updateLed(now);

  netLoop(now);
  Limits l;
  if (netTakeLimits(l)) {
    status.limits = l;   // takes effect on the next reading
    saveLimits(l);
    Serial.printf("New limits: ON <= %.1f C, OFF >= %.1f C\n", l.on, l.off);
  }
  delay(10);
}
