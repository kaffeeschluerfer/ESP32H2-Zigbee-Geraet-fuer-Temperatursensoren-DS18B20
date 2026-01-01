======================================================================
README
======================================================================

ZIEL
----
Der ESP32‑H2 liest bis zu 6 digitale Temperatursensoren vom Typ
DS18B20 über einen gemeinsamen OneWire‑Bus aus und überträgt die
Messwerte per Zigbee‑Funkstandard an Home Assistant.

Die Einbindung in Home Assistant erfolgt über:
- Zigbee2MQTT
- einen Zigbee Border Router (z. B. Nabu Casa ZBT‑2)

Jeder angeschlossene DS18B20 erscheint in Home Assistant als eigene
Temperatur‑Entität (Sensor1 … Sensor6).

HARDWARE
--------
- ESP32‑H2 (z. B. ESP32‑H2‑DevKitM)
- Bis zu 6× DS18B20 Temperatursensoren
- 4,7 kΩ Pull‑Up‑Widerstand am OneWire‑Bus
- Onboard‑WS2812‑LED (Statusanzeige)

SOFTWARE‑ARCHITEKTUR
--------------------
- OneWireNg + DallasTemperature für DS18B20 (klassische OneWire‑Lib
  ist auf dem ESP32‑H2 nicht kompatibel)
- Persistente Sensor‑Slot‑Zuordnung im Flash (NVS):
  Jeder Sensor behält seine logische Nummer auch nach Reboot
  oder Stromausfall
- Zigbee End Device mit festen Endpunkten (10–15)
- Optionaler Deep‑Sleep‑Betrieb zur Reduzierung des Stromverbrauchs

BETRIEBSMODI
------------
1) DEBUG‑MODUS (DEBUG_NO_SLEEP aktiv):
   - Kein Deep Sleep
   - Alle 30 Sekunden Messung & Zigbee‑Übertragung
   - Serielle Debug‑Ausgabe

2) PRODUKTIVBETRIEB (DEBUG_NO_SLEEP auskommentiert):
   - Einmal messen
   - Messwerte per Zigbee senden
   - Danach Deep Sleep (Standard: 120 s)

LED‑STATUSANZEIGE
-----------------
- Rot blinkend  : Warten auf Zigbee‑Join
- Blau (5 s)    : Erfolgreicher Zigbee‑Join
- Grün blinkend : Datenübertragung (Anzahl Blinksignale = Sensoranzahl)

RESET‑FUNKTION
--------------
- BOOT‑Taste > 3 Sekunden gedrückt halten:
  - Löscht Zigbee‑Konfiguration
  - Löscht Sensor‑Slot‑Zuordnung
  - Neustart (Neu‑Anlernen erforderlich)

HINWEIS
-------
Nach erneutem Flashen der Firmware ist ein erneutes Anlernen in
Zigbee2MQTT erforderlich, da sich der interne Zigbee‑Status ändert.