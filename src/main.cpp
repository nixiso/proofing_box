// Proofing box thermostat: DS18B20 + relay with hysteresis.
//   Relay ON  when temp <= TEMP_ON  (26 C)
//   Relay OFF when temp >= TEMP_OFF (28 C)
// LED: solid while idle, ~2 Hz pulse while heating, short blips on sensor fault.
// Sensor fault => relay OFF (fail safe).

#include <Arduino.h>
#include <OneWire.h>
#include <DallasTemperature.h>

// ---- Pin map (overridable from platformio.ini build_flags) ----
#ifndef PIN_SENSOR
#define PIN_SENSOR 14       // Sonoff: GPIO14 pin on the header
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
constexpr float TEMP_ON  = 26.0f;
constexpr float TEMP_OFF = 28.0f;
constexpr uint32_t SAMPLE_MS     = 1000;  // start a conversion every second
constexpr uint32_t CONVERT_MS    = 800;   // 12-bit conversion takes up to 750 ms
constexpr uint8_t  MAX_BAD_READS = 5;     // consecutive failures before fault
constexpr uint32_t PULSE_HALF_MS = 250;   // 250 on / 250 off = 2 Hz

OneWire bus(PIN_SENSOR);
DallasTemperature sensors(&bus);

bool relayOn = false;
bool sensorFault = true;   // until the first good reading
uint8_t badReads = 0;
float lastTemp = NAN;

void setLed(bool on) { digitalWrite(PIN_LED, (on ^ LED_ACTIVE_LOW) ? HIGH : LOW); }

void setRelay(bool on) {
  if (on == relayOn) return;
  relayOn = on;
  digitalWrite(PIN_RELAY, on ? HIGH : LOW);
  Serial.printf("Relay %s\n", on ? "ON" : "OFF");
}

void handleReading(float t) {
  // -127 = no sensor/CRC error, 85 = power-on value (not a real conversion)
  if (t == DEVICE_DISCONNECTED_C || t == 85.0f || t < -55.0f || t > 125.0f) {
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
  lastTemp = t;

  if (t <= TEMP_ON) setRelay(true);
  else if (t >= TEMP_OFF) setRelay(false);
  // between the two: keep current state (hysteresis)

  Serial.printf("%.2f C  relay=%s\n", t, relayOn ? "ON" : "OFF");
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

  sensors.begin();
  sensors.setWaitForConversion(false);   // non-blocking, keeps LED timing smooth
  Serial.printf("Found %d sensor(s) on GPIO%d\n", sensors.getDeviceCount(), PIN_SENSOR);
  Serial.printf("Relay ON <= %.1f C, OFF >= %.1f C\n", TEMP_ON, TEMP_OFF);

  sensors.requestTemperatures();
}

void loop() {
  static uint32_t lastRequest = millis();
  static bool pending = true;
  uint32_t now = millis();

  if (pending && now - lastRequest >= CONVERT_MS) {
    handleReading(sensors.getTempCByIndex(0));
    pending = false;
  }
  if (!pending && now - lastRequest >= SAMPLE_MS) {
    sensors.requestTemperatures();
    lastRequest = now;
    pending = true;
  }

  updateLed(now);
  delay(10);
}
