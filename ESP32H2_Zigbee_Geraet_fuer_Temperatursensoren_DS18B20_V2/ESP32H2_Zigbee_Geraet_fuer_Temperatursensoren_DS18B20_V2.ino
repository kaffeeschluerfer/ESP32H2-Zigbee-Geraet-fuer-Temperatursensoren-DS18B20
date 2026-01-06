// ============================================================
// ESP32-H2 Zigbee Temperatursensor (DS18B20)
// ------------------------------------------------------------
// * Unterstützt bis zu 6 DS18B20 an einem OneWire-Bus
// * Jeder Sensor = eigener Zigbee-Endpunkt
// * Zwei Build-Modi:
//     - DEBUG_NO_SLEEP   : dauerhaft wach, periodisches Reporting
//     - Produktionsmodus: Wake → Join → Messen → Senden → Deep Sleep
// ============================================================

#ifndef ZIGBEE_MODE_ED
#error "Zigbee end device mode is not selected in Tools->Zigbee mode"
#endif

// ======================= Includes ============================
#include <Zigbee.h>
#include <OneWireNg_CurrentPlatform.h>
#include <OneWireNg.h>
#include <DallasTemperature.h>
#include <Adafruit_NeoPixel.h>
#include <Preferences.h>
#include "esp_sleep.h"
#include <math.h>

// ======================= Build-Mode ==========================
// DEBUG_NO_SLEEP einkommentieren für Debug-Betrieb
//#define DEBUG_NO_SLEEP

// ======================= Pin-Definitionen ====================
#define ONE_WIRE_BUS 4
#define LED_PIN      8
#define LED_COUNT    1
#define BUTTON_PIN   BOOT_PIN

// ======================= System-Konstanten ===================
#define MAX_SENSORS 6
#define FIRST_ENDPOINT 10

constexpr uint32_t Tiefschlafdauer   = 120; // Sekunden
constexpr uint32_t Ausleseintervall  = 30;  // Sekunden (nur Debug)

constexpr uint64_t SLEEP_TIME_US = (uint64_t)Tiefschlafdauer * 1000000ULL;
constexpr unsigned long REPORT_INTERVAL_MS = Ausleseintervall * 1000UL;

// ======================= Hardware-Objekte ====================
OneWire oneWire(ONE_WIRE_BUS);
DallasTemperature dallas(&oneWire);
Adafruit_NeoPixel led(LED_COUNT, LED_PIN, NEO_GRB + NEO_KHZ800);
Preferences prefs;

// ======================= Zigbee-Endpunkte ====================
ZigbeeTempSensor zbTemp[MAX_SENSORS] = {
  ZigbeeTempSensor(10), ZigbeeTempSensor(11), ZigbeeTempSensor(12),
  ZigbeeTempSensor(13), ZigbeeTempSensor(14), ZigbeeTempSensor(15)
};

// ======================= Sensor-Slot-Struktur =================
struct SensorSlot {
  bool used;
  DeviceAddress addr;
};

SensorSlot slots[MAX_SENSORS];
uint8_t activeSensorCount = 0;

// ============================================================
// LED-HILFSFUNKTIONEN
// ============================================================

// Blau: erfolgreicher Zigbee-Join
void ledBlueJoin() {
  led.setPixelColor(0, led.Color(0, 0, 255));
  led.setBrightness(30);
  led.show();
  delay(5000);
  led.clear();
  led.show();
}

// Grün: Anzahl erkannter / aktiver Sensoren anzeigen (immer aktiv)
void ledGreen(uint8_t count) {
  for (uint8_t i = 0; i < count; i++) {
    led.setPixelColor(0, led.Color(0, 255, 0));
    led.setBrightness(30);
    led.show();
    delay(500);
    led.clear();
    led.show();
    delay(300);
  }
}

// Rot blinkend: Zigbee-Join (noch) nicht erfolgreich
void ledRedBlinkFast() {
  led.setPixelColor(0, led.Color(255, 0, 0));
  led.setBrightness(30);
  led.show();
  delay(200);
  led.clear();
  led.show();
  delay(200);
}

// Gelb blinkend: KEIN Sensor erkannt (Warnung)
void ledNoSensor() {
  for (uint8_t i = 0; i < 3; i++) {
    led.setPixelColor(0, led.Color(255, 255, 0));
    led.setBrightness(30);
    led.show();
    delay(300);
    led.clear();
    led.show();
    delay(300);
  }
}

// ============================================================
// FACTORY RESET (BOOT > 3s)
// ============================================================
void checkFactoryReset() {
  if (digitalRead(BUTTON_PIN) == LOW) {
    delay(100);
    unsigned long startTime = millis();
    while (digitalRead(BUTTON_PIN) == LOW) {
      delay(50);
      if (millis() - startTime > 3000) {
        prefs.begin("ds18b20", false);
        prefs.clear();
        prefs.end();
        Zigbee.factoryReset();
        ESP.restart();
      }
    }
  }
}

// ============================================================
// SLOT-PERSISTENZ (NVS)
// ============================================================
void loadSlots() {
  prefs.begin("ds18b20", true);
  for (int i = 0; i < MAX_SENSORS; i++) {
    slots[i].used = prefs.getBool((String("u") + i).c_str(), false);
    if (slots[i].used) {
      prefs.getBytes((String("a") + i).c_str(), slots[i].addr, 8);
      activeSensorCount++;
    }
  }
  prefs.end();
}

// ============================================================
// SETUP – läuft bei jedem Wakeup
// * Erkennt neu angeschlossene DS18B20 automatisch
// * Fügt unbekannte Sensoren beim Booten hinzu

// ============================================================
void setup() {
  Serial.begin(115200);
  pinMode(BUTTON_PIN, INPUT_PULLUP);

  led.begin();
  led.clear();
  led.show();

  dallas.begin();
  dallas.setResolution(9);

  loadSlots();

  // ---- OneWire-Bus scannen und neue Sensoren automatisch anlernen ----
  int found = dallas.getDeviceCount();
  DeviceAddress addr;

  for (int i = 0; i < found && i < MAX_SENSORS; i++) {
    if (!dallas.getAddress(addr, i)) continue;

    bool known = false;
    for (int s = 0; s < MAX_SENSORS; s++) {
      if (slots[s].used && memcmp(slots[s].addr, addr, 8) == 0) {
        known = true;
        break;
      }
    }

    if (!known) {
      for (int s = 0; s < MAX_SENSORS; s++) {
        if (!slots[s].used) {
          memcpy(slots[s].addr, addr, 8);
          slots[s].used = true;
          activeSensorCount++;
          prefs.begin("ds18b20", false);
          prefs.putBool((String("u") + s).c_str(), true);
          prefs.putBytes((String("a") + s).c_str(), addr, 8);
          prefs.end();
          break;
        }
      }
    }
  }


  // ---- Zigbee-Endpunkte registrieren ----
  for (int i = 0; i < MAX_SENSORS; i++) {
    zbTemp[i].setManufacturerAndModel("Custom", "ESP32-H2-DS18B20");
    zbTemp[i].setMinMaxValue(-40, 85);
    zbTemp[i].setTolerance(1);
    Zigbee.addEndpoint(&zbTemp[i]);
  }

  // ---- Zigbee Join mit Timeout ----
  Zigbee.begin();
  unsigned long joinStart = millis();
  const unsigned long JOIN_TIMEOUT_MS = 30000;

  while (!Zigbee.connected() && millis() - joinStart < JOIN_TIMEOUT_MS) {
    ledRedBlinkFast();
    delay(10);
  }

  if (!Zigbee.connected()) {
#ifndef DEBUG_NO_SLEEP
    esp_sleep_enable_timer_wakeup(SLEEP_TIME_US);
    esp_deep_sleep_start();
#endif
    return;
  }

  ledBlueJoin();
  checkFactoryReset();

  // ---- Messung + Reporting ----
  dallas.requestTemperatures();
  delay(100);

  for (int i = 0; i < MAX_SENSORS; i++) {
    if (!slots[i].used) continue;
    float t = dallas.getTempC(slots[i].addr);
    if (t == DEVICE_DISCONNECTED_C || isnan(t)) continue;
    int temp = lroundf(t);
    zbTemp[i].setTemperature(temp);
    zbTemp[i].reportTemperature();
  }

  // ---- Immer: visuelles Feedback ----
  if (activeSensorCount == 0) {
    ledNoSensor();
  } else {
    ledGreen(activeSensorCount);
  }

#ifndef DEBUG_NO_SLEEP
  esp_sleep_enable_timer_wakeup(SLEEP_TIME_US);
  esp_deep_sleep_start();
#endif
}

// ============================================================
// LOOP – nur relevant im DEBUG_NO_SLEEP-Modus
// ============================================================
void loop() {
#ifdef DEBUG_NO_SLEEP
  static unsigned long lastReport = 0;
  if (millis() - lastReport >= REPORT_INTERVAL_MS) {
    lastReport = millis();

    dallas.requestTemperatures();
    delay(100);

    for (int i = 0; i < MAX_SENSORS; i++) {
      if (!slots[i].used) continue;
      float t = dallas.getTempC(slots[i].addr);
      if (t == DEVICE_DISCONNECTED_C || isnan(t)) continue;
      int temp = lroundf(t);
      Serial.printf("[DEBUG] Sensor%d: %d C\n", i + 1, temp);
      zbTemp[i].setTemperature(temp);
      zbTemp[i].reportTemperature();
    }

    if (activeSensorCount == 0) {
    ledNoSensor();
  } else {
    ledGreen(activeSensorCount);
  }
  }
#else
  delay(100);
#endif
}