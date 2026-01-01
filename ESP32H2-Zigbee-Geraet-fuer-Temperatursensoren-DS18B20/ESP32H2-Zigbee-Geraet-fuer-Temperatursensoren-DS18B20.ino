// ============================================
// ESP32H2-Zigbee-Geraet-fuer-Temperatursensoren-DS18B20
// Max. 6× DS18B20, austauschbar
// ============================================

// ------------------------------------------------------------
// Sicherheitsprüfung: Bitte sicherstellen, dass der ESP32 im
// "Zigbee-End-Device-Modus" kompiliert wird!
// ------------------------------------------------------------
#ifndef ZIGBEE_MODE_ED
#error "Zigbee end device mode is not selected in Tools->Zigbee mode"
#endif

// ------------------------------------------------------------
// Einbindung aller benötigten Bibliotheken.
// Hinweis: "OneWire.h" funktioniert auf dem ESP32-H2 nicht!
// ------------------------------------------------------------
#include <Zigbee.h>
#include <OneWireNg_CurrentPlatform.h>
#include <OneWireNg.h>
#include <DallasTemperature.h>
#include <Adafruit_NeoPixel.h>
#include <Preferences.h>
#include "esp_sleep.h"

/* ================== Build mode ==================
 * DEBUG_NO_SLEEP:
 *  - aktiviert Debug-Betrieb
 *  - kein Deep Sleep
 *  - periodisches Reporting alle 30s
 *  Folgende Zeile für Produktivbetrieb auskommentieren,
 *  damit wird der Deep Sleep aktiviert
 * ================================================= */
#define DEBUG_NO_SLEEP

/* ================== Pin-Definitionen ==================
 * ONE_WIRE_BUS : Datenpin für alle DS18B20-Temperatursensoren
 * LED_PIN      : WS2812 Status-LED (Onboard ESP32-H2)
 * BUTTON_PIN   : Boot-Taster für Factory-Reset (>3s halten)
 * ===================================================== */
#define ONE_WIRE_BUS 4
#define LED_PIN      8
#define LED_COUNT    1
#define BUTTON_PIN   BOOT_PIN

/* ================== System-Limits ==================
 * MAX_SENSORS    : Maximal anschließbare DS18B20
 * FIRST_ENDPOINT : Start-Endpunkt für Zigbee-Sensoren
 * =================================================== */
#define MAX_SENSORS 6
#define FIRST_ENDPOINT 10

/* ================== Hardware-Objekte ==================
 * OneWire            : Low-Level OneWire-Bus
 * DallasTemperature  : DS18B20 High-Level API
 * NeoPixel LED       : Statusanzeige
 * Preferences (NVS)  : Persistente Slot-Speicherung
 * ===================================================== */
OneWire oneWire(ONE_WIRE_BUS);
DallasTemperature dallas(&oneWire);
Adafruit_NeoPixel led(LED_COUNT, LED_PIN, NEO_GRB + NEO_KHZ800);
Preferences prefs;

/* ================== Zigbee-Endpunkte ==================
 * Jeder Endpunkt entspricht genau einem Temperatursensor
 * Endpunkte 10–15 werden bewusst statt 1–6 verwendet
 * ===================================================== */
ZigbeeTempSensor zbTemp[MAX_SENSORS] = {
  ZigbeeTempSensor(10),
  ZigbeeTempSensor(11),
  ZigbeeTempSensor(12),
  ZigbeeTempSensor(13),
  ZigbeeTempSensor(14),
  ZigbeeTempSensor(15)
};

/* ================== Sensor-Slot-Verwaltung ==================
 * Jeder Slot repräsentiert einen logischen Sensor (Sensor1–6)
 * und speichert die feste DS18B20-ROM-Adresse persistent
 * ========================================================== */
struct SensorSlot {
  bool used;           // Slot belegt oder frei
  DeviceAddress addr; // 64-Bit-ROM-Adresse
};

SensorSlot slots[MAX_SENSORS];
uint8_t activeSensorCount = 0;

/* ================== Zeitkonstanten ==================
 * Werte werden bewusst in Sekunden definiert
 * ==================================================== */
constexpr uint32_t Tiefschlafdauer = 120; // Sekunden
constexpr uint32_t Ausleseintervall = 30; // Sekunden

// Zentrale Umrechnung
constexpr uint64_t SLEEP_TIME_US = (uint64_t)Tiefschlafdauer * 1000000ULL;
constexpr unsigned long REPORT_INTERVAL_MS = Ausleseintervall * 1000UL;

/* ================== LED-Hilfsfunktionen ==================
 * Rot   : Warten auf Zigbee-Join
 * Blau  : Zigbee-Join erfolgreich (5s)
 * Grün  : Zigbee-Reporting (Anzahl Sensoren)
 * ======================================================== */

void ledBlueJoin() {
  led.setPixelColor(0, led.Color(0, 0, 255));
  led.setBrightness(80);
  led.show();
  delay(5000);
  led.clear();
  led.show();
}

void ledGreen(uint8_t count) {
  if (count == 0) return;
  for (uint8_t i = 0; i < count; i++) {
    led.setPixelColor(0, led.Color(0, 255, 0));
    led.setBrightness(50);
    led.show();
    delay(500);
    led.clear();
    led.show();
    delay(300);
  }
}

void ledRedBlinkFast() {
  led.setPixelColor(0, led.Color(255, 0, 0));
  led.setBrightness(128);
  led.show();
  delay(200);
  led.clear();
  led.show();
  delay(200);
}

/* ================== Factory Reset ==================
 * BOOT >3s: Zigbee + Sensor-Slots löschen
 * =================================================== */
void checkFactoryReset() {
  if (digitalRead(BUTTON_PIN) == LOW) {
    delay(100);
    unsigned long startTime = millis();
    while (digitalRead(BUTTON_PIN) == LOW) {
      delay(50);
      if ((millis() - startTime) > 3000) {
        prefs.begin("ds18b20", false);
        prefs.clear();
        prefs.end();
        Zigbee.factoryReset();
        ESP.restart();
      }
    }
  }
}

/* ================== Slot-Persistenz ================== */
void loadSlots() {
  prefs.begin("ds18b20", true);
  for (int i = 0; i < MAX_SENSORS; i++) {
    slots[i].used = prefs.getBool((String("u") + i).c_str(), false);
    if (slots[i].used) prefs.getBytes((String("a") + i).c_str(), slots[i].addr, 8);
  }
  prefs.end();
}

void saveSlot(int i) {
  prefs.begin("ds18b20", false);
  prefs.putBool((String("u") + i).c_str(), true);
  prefs.putBytes((String("a") + i).c_str(), slots[i].addr, 8);
  prefs.end();
}

bool addrEqual(const DeviceAddress &a, const DeviceAddress &b) {
  for (int i = 0; i < 8; i++) if (a[i] != b[i]) return false;
  return true;
}

int findSlotByAddr(const DeviceAddress &addr) {
  for (int i = 0; i < MAX_SENSORS; i++)
    if (slots[i].used && addrEqual(slots[i].addr, addr)) return i;
  return -1;
}

int findFreeSlot() {
  for (int i = 0; i < MAX_SENSORS; i++) if (!slots[i].used) return i;
  return -1;
}

/* ================== setup() ================== */
void setup() {
  Serial.begin(115200);
  pinMode(BUTTON_PIN, INPUT_PULLUP);

  led.begin();
  led.clear();
  led.show();

  dallas.begin();
  dallas.setResolution(9);

  loadSlots();

  int found = dallas.getDeviceCount();
  DeviceAddress addr;

  for (int i = 0; i < found && i < MAX_SENSORS; i++) {
    if (!dallas.getAddress(addr, i)) continue;
    int slot = findSlotByAddr(addr);
    if (slot == -1) {
      slot = findFreeSlot();
      if (slot == -1) continue;
      memcpy(slots[slot].addr, addr, 8);
      slots[slot].used = true;
      saveSlot(slot);
    }
  }

  for (int i = 0; i < MAX_SENSORS; i++) if (slots[i].used) activeSensorCount++;

  for (int i = 0; i < MAX_SENSORS; i++) {
    zbTemp[i].setManufacturerAndModel("Custom", "ESP32-H2-DS18B20");
    zbTemp[i].setMinMaxValue(-40, 85);
    zbTemp[i].setTolerance(1);
    Zigbee.addEndpoint(&zbTemp[i]);
  }

  Zigbee.begin();
  while (!Zigbee.connected()) ledRedBlinkFast();

  ledBlueJoin();
  checkFactoryReset();

  dallas.requestTemperatures();
  for (int i = 0; i < MAX_SENSORS; i++) {
    if (!slots[i].used) continue;
    int temp = (int)lroundf(dallas.getTempC(slots[i].addr));
    zbTemp[i].setTemperature(temp);
    zbTemp[i].reportTemperature();
  }

#ifndef DEBUG_NO_SLEEP
  esp_sleep_enable_timer_wakeup(SLEEP_TIME_US);
  esp_deep_sleep_start();
#endif
}

/* ================== loop() ================== */
void loop() {
#ifdef DEBUG_NO_SLEEP
  static unsigned long lastReport = 0;
  if (millis() - lastReport >= REPORT_INTERVAL_MS) {
    lastReport = millis();
    dallas.requestTemperatures();
    for (int i = 0; i < MAX_SENSORS; i++) {
      if (!slots[i].used) continue;
      int temp = (int)lroundf(dallas.getTempC(slots[i].addr));
      Serial.printf("[DEBUG] Sensor%d: %d °C\n", i + 1, temp);
      zbTemp[i].setTemperature(temp);
      zbTemp[i].reportTemperature();
    }
    ledGreen(activeSensorCount);
  }
#else
  delay(100);
#endif
}
