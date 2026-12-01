# Hardware-Bring-up PaperMono (Welle 1)

Die Treiber für L1/L2 sind ohne Gerät geschrieben: aus der M5Stack-Doku (PinMap, Schaltplan V0.6.2) und den MIT-Projekten `m5stack/M5PaperMono-OTP-Demo`, `m5stack/M5IOE1` und `m5stack/M5PM1`. Sie bauen, sind aber ungetestet. Diese Liste in der Reihenfolge abarbeiten; jeder Schritt baut auf dem vorigen auf.

Abgeglichen mit der Firmware [Launcher](https://github.com/bmorcelli/Launcher) (MIT), die auf dem PaperMono läuft (ab 2.9, Darstellung und Touch dort auf dem Gerät behoben): Pins, M5IOE1-Belegung (EPD-Strom/-Reset, Touch-Strom/-Reset, SD-Strom), SD 4 Bit, Touch 0x38/GPIO 4 und Tasten 2/3 stimmen mit unseren überein; die SSD1677-Register (Booster, Gate-Zeilen, Border, `0x22` = `0xF7` voll / `0xFF` teilweise) auch. Übernommen (v0.25.0): M5IOE1-I2C-Schlaf aus, M5PM1-Watchdog aus, LDO-Haltung an, Laden/DC-DC/LDO an, „lädt“ über die Stromquelle (USB), Frontlicht 5 kHz mit Gamma 2, Ausschalten über den M5PM1. Aus Launchers Panel-Treiber (DisplayDrivers, GPL-3.0, von GxEPD2 abgeleitet) ist ab v0.26.0 der Teil-Refresh im Fenster samt Abgleich von RAM 2 übernommen (das OS steht seitdem unter GPL-3.0).

## Vorher

- [ ] MeshCore-Identität sichern, falls schon eine andere Firmware drauf war (`/backup/` auf SD).
- [ ] Werksfirmware merken: <https://burner.m5stack.com/firmware/2089640807996628993/> (Factory Reset).
- [ ] **Vor dem ersten Flashen** den ganzen Flash sichern: `tools/device.sh backup [PORT]` schreibt 16 MB nach `build-device/backup/<Zeit>.bin` (Werksfirmware samt ihren Einstellungen; nicht ins Repo, `build-*/` ist ignoriert). Zurück mit `tools/device.sh restore DATEI [PORT]`. Weg zurück im Notfall: Abschnitt „Wenn etwas schiefgeht“ unten.
- [ ] `tools/device.sh run [PORT]`: baut, flasht und schneidet den seriellen Log mit (`build-device/logs/`). Nach einem Absturz: `tools/device.sh coredump`.

Sobald Anzeige und Touch grob gehen (Schritte 3 und 4), führt die App **Gerätetest** durch den Rest: Uhrzeit, Akku, SD-Karte und Funk prüft sie sofort; Anzeige (Ausrichtung, Graustufen), Schlieren nach Teil-Refreshs, Touch (drei Kreuze, erkennt gespiegelte oder vertauschte Achsen), Frontlicht und Summer fragt sie ab. Das **Akku-Protokoll** darin schreibt jede Minute Laufzeit, Spannung und Laden nach `akku.csv` im Datenordner der App – für die Strommessung (Schritt 8).

## 1. Start und Speicher

- [ ] Log zeigt `Mosscode 0.x`, kein Absturz.
- [ ] PSRAM erkannt (8 MB Octal). Wenn nicht: `CONFIG_SPIRAM_MODE_OCT` prüfen, `SPIRAM_IGNORE_NOTFOUND` danach abschalten.

## 2. I2C-Bus (`mc_board`, 100 kHz)

- [ ] `M5IOE1 firmware …` und `M5PM1 firmware …` im Log. Wenn nicht: Adressen 0x4F/0x6E, SDA 47/SCL 48.
- [ ] Gerät bleibt an, nachdem die Ein-Taste losgelassen wurde (LDO-Haltung, PM1-Register 0x07 Bit 5), und startet nicht nach einiger Zeit neu (Watchdog 0x0A = 0).
- [ ] Nach einigen Minuten Ruhe antworten M5PM1 und M5IOE1 noch (I2C-Schlaf aus: PM1 0x09, IOE 0x23).
- [ ] Touch meldet `touch chip id …` (0x38).
- [ ] RTC antwortet (0x32); beim ersten Start „RTC lost its time“ ist normal.

## 3. E-Paper (`mc_drv_ssd1677`)

- [ ] Panel wird nach dem Start weiß, ohne Fehler „BUSY timeout“.
- [ ] Startbildschirm erscheint. **Ausrichtung prüfen:** Statusleiste oben, Kacheln links oben. Sonst in `board_papermono.c` `flip_x`/`flip_y` setzen.
- [ ] Voll-Refresh (Einstellungen → „Bildschirm neu aufbauen“) zeigt 4 Graustufen **in gleicher Lage** wie die Teilaktualisierung. Steht das Graubild auf dem Kopf oder gespiegelt: `gray_flip_y` umschalten.
- [ ] Teilaktualisierung (z. B. Uhr mit Sekunden) flackert nicht; Grau erscheint dabei als Punktraster.
- [ ] Teil-Refresh im Fenster: Sekunden der Uhr, ein Tipp in einer Liste. Ändert sich nur der richtige Ausschnitt und nichts daneben? Ein Schalter an und wieder aus: kehrt er vollständig zurück (RAM 2 wird nachgezogen)? Verschobene oder gespiegelte Ausschnitte: Fenster-Zuordnung in `ram_window` prüfen; zum Vergleich `partial_window = false` im Board.
- [ ] Zeiten messen: Teil- und Voll-Refresh (Log-Zeitstempel). Ziel: Teil < 0,5 s, Voll < 3 s.
- [ ] Gerätetest → „Schlieren (Teil-Refresh)“: Nach einem Voll-Refresh wechselt ein Schachbrett mit Teil-Refreshs, bis der nächste ohnehin voll wäre (`MC_DISPLAY_PARTIAL_LIMIT`, 10), dann wird das Feld weiß. Bleiben Schatten: Grenze in `mc_display.h` senken und erneut prüfen, bis das Feld sauber ist; den Wert hier notieren.
- [ ] Ausweichen ohne neu zu flashen: Einstellungen → „Aktualisieren“: **Ausschnitt** (Standard), **Ganz** (Teil-Refresh des ganzen Bildes, wie `partial_window = false`) oder **Nur voll** (jede Änderung blinkt; für das Namensschild reicht das). Die Wahl bleibt gespeichert (`os.display`/`mode`).

## 4. Touch (`mc_drv_ft6336`)

- [ ] Tipp auf eine Kachel öffnet die richtige App. Sonst in `board_papermono.c` `TOUCH_SWAP_XY`/`TOUCH_MIRROR_X`/`TOUCH_MIRROR_Y` setzen (Launchers Tabelle steht dort; sein Hochformat nimmt die Rohwerte unverändert).
- [ ] Ränder: aktive Fläche laut M5Stack x 5…475, y 5…795.

## 5. Frontlicht (`mc_drv_pm1`, PWM0 an PM1-GPIO3)

- [ ] Einstellungen → Licht an, Regler bewegen: Helligkeit ändert sich.
- [ ] Kein hörbares Pfeifen, kein Flackern bei 5 kHz (wie M5GFX und Launcher); Helligkeit wirkt über den Regler gleichmäßig (Gamma 2).

## 6. Uhr (`mc_drv_rx8130`)

- [ ] Zeit stellen (noch keine Oberfläche: per `mc_clock_set` im Code oder später NTP), Gerät aus- und einschalten: Zeit bleibt.
- [ ] Wochentag stimmt (RTC zählt ab Sonntag, das OS ab Montag).

## 7. microSD (`mc_fs`, SDMMC 4 Bit)

- [ ] Karte (FAT32) einstecken: Log `microSD …, … MiB` und `/sd -> /sdcard`. Ohne Karte: `no microSD card`.
- [ ] Inhalt von `spores/dist/` nach `/store/` auf der Karte kopieren: Store zeigt den Katalog, Zähler lässt sich installieren und starten.

## 8. Ruhezustand und Akku (`mc_power`)

- [ ] Statusleiste zeigt den Akku (Spannung vom M5PM1, Prozent aus der Li-Ion-Kurve); mit Netzteil-Messung vergleichen.
- [ ] Am USB zeigt sie „lädt“ (PM1-Stromquelle 5VIN), am Akku nicht.
- [ ] Einstellungen → „Ausschalten“, zweimal tippen: „Ausgeschaltet“ erscheint, am Akku geht das Gerät aus; die Ein-Taste startet es wieder. Am USB bleibt es an, die Einstellungen sagen das.
- [ ] Einstellungen → „Jetzt in den Ruhezustand“: Ruhebildschirm erscheint (Voll-Refresh), Frontlicht geht aus.
- [ ] Antippen weckt das Gerät, ebenso beide Tasten; der Tipp löst nichts auf der Seite darunter aus.
- [ ] Kurzer Druck auf eine Taste (wach): Ruhezustand. Taste 2 s halten: Gerät geht aus; mit dem Namensschild im Vordergrund bleibt das Schild sauber (Voll-Refresh) auf dem E-Paper stehen. Der Druck, der aufweckt, schaltet weder ab noch wieder in den Ruhezustand.
- [ ] Stromaufnahme im Ruhezustand und im Betrieb messen (Ziel festlegen, Akku-Strategie entscheiden).
- [ ] Nach 2 Minuten ohne Berührung geht das Gerät von selbst in den Ruhezustand.

## 9. Wecker und Summer (`mc_alarm`)

- [ ] Uhr → Timer 1 Minute, Gerät in den Ruhezustand: nach einer Minute wacht es auf, der Hinweis erscheint, der Summer piept im 0,4-s-Takt.
- [ ] Antippen beendet das Klingeln; ohne Antippen hört es nach 60 s auf.
- [ ] Lautstärke und Ton prüfen (2,7 kHz, 50 % Tastgrad); ggf. Frequenz anpassen.

## 10. LoRa und MeshCore (`mc_drv_sx1262`, `mc_radio`, `mc_mesh`)

- [ ] Log `sx1262: 869.618 MHz, BW 62.5 kHz, SF8 …` mit der TCXO-Spannung. Steht dort „trying without“, hat der Chip keinen TCXO an DIO3 (oder eine andere Spannung, 1,8 V probieren). `begin: -2` (Chip nicht gefunden): LORA_EN (PM1-GPIO2), Reset (IOE PYG10), NSS 41, BUSY 21 prüfen.
- [ ] Nachrichten → „Bekannt machen“: ein MeshCore-Gerät in der Nähe (Companion-App) sieht den Knoten „Mosscode-XXXX“.
- [ ] Advert des anderen Geräts kommt an, Kontakt erscheint mit Hops.
- [ ] Direktnachricht hin und zurück, Status „zugestellt“; öffentlicher Kanal in beide Richtungen.
- [ ] Reichweite: kommt kaum etwas an, Antennenschalter (IOE PYG2) auf low stellen und DIO2 als RF-Schalter prüfen.
- [ ] Einstellungen → Funk: „Empfangen“ zählt hoch, RSSI/SNR plausibel; Wechsel der Voreinstellung und der Sendeleistung wirkt ohne Neustart.
- [ ] Hashtag-Kanal (z. B. `#test`) mit der MeshCore-App: Nachrichten in beide Richtungen (prüft die Schlüsselableitung).
- [ ] Neustart: Name, Schlüssel, Kontakte und Kanäle bleiben.
- [ ] Stromaufnahme im Empfang messen (Entscheidung, ob MeshCore im Ruhezustand weiterläuft).

## Wenn etwas schiefgeht

- **Anzeige fehlerhaft, aber bedienbar** (verschobene Ausschnitte, Schlieren, Reste): Einstellungen → „Aktualisieren“ → „Ganz“ oder „Nur voll“. Ist die Anzeige gar nicht bedienbar: `partial_window = false` in `main/board_papermono.c` und neu flashen.
- **Abstürze beim Start:** Nach 2 Abstürzen in 3 Starts startet Mosscode im abgesicherten Modus (keine Hintergrund-Apps). `tools/device.sh coredump` zeigt, wo es abstürzt.
- **Mosscode startet gar nicht (Bootschleife):** Neu flashen geht trotzdem: `tools/device.sh flash` spricht den USB-Seriell/JTAG-Port des ESP32-S3 an, der in Hardware sitzt, und esptool setzt den Chip selbst in den Download-Modus. Klappt das nicht, den Download-Modus von Hand wählen: GPIO 0 beim Einschalten auf Masse (ob das PaperMono dafür eine Taste oder einen Testpunkt hat, im Schaltplan nachsehen; noch unbestätigt).
- **Zurück zur Werksfirmware:** die Sicherung zurückschreiben (`tools/device.sh restore DATEI`); ohne Sicherung über M5Burner (Link oben, Factory Reset).
- **Zurück zu Launcher** (zum Vergleich, ob ein Fehler an der Hardware oder an Mosscode liegt): Launcher läuft auf dem PaperMono ab 2.9, Installation laut <https://github.com/bmorcelli/Launcher>.

## Aus der Doku erschlossen, unbedingt prüfen

| Was | Annahme | Quelle |
| --- | --- | --- |
| M5IOE1-Pins | Index = PYGn − 1 (EPD_PWR 2, EPD_RST 4 bestätigt durch M5-Beispiel) | M5-Beispiel, PinMap |
| TP_RST, TP_PWR, TF_EN, TF_DET, LORA_RST, LORA_ANT_SW | aus der Spaltenreihenfolge der PinMap | PinMap (flach), Schaltplan prüfen |
| Gray-Modus-Spiegelung | RAM X läuft im Graumodus rückwärts | Kommentar im M5-Beispiel |
| M5PM1 Schlafmodus | I2C-Schlaf abgeschaltet (Register 0x09) | M5PM1-Bibliothek |
| IP2315 (Lader) | nicht dauerhaft am Bus lassen, PYG11 bleibt aus | M5Stack-Doku |
| Wecken aus Light Sleep | FT6336-INT (GPIO 4) und Tasten (GPIO 2, 3) sind low-aktiv, Pull-ups intern; der Touch-Controller meldet im Ruhezustand eine Berührung per INT | Schaltplan, FT6336-Datenblatt (Modus „Monitor“) |
| Ladezustand | Lader IP2315 nicht angebunden; „lädt“ heißt: am USB (PM1-Stromquelle 5VIN) mit eingeschaltetem Laden, auch bei vollem Akku | M5PM1-Bibliothek, Launcher |
| Panel-Reset | 10 ms low, 10 ms high (Launcher: 8 ms/2 ms; GxEPD2 nennt 10 ms) | GxEPD2, Launcher |
| Summer | passiver Piezo an GPIO 42, per PWM (LEDC) | Pinout |
| SX1262 TCXO | 1,6 V an DIO3 wie bei MeshCore, sonst ohne TCXO | MeshCore-Standard, Schaltplan prüfen |
| SX1262 Antennenpfad | DIO2 schaltet TX/RX, IOE PYG2 (LORA_ANT_SW) high | Annahme, Schaltplan prüfen |
| SX1262 Strom | PM1-GPIO2 (LORA_EN) high schaltet das Modul ein | PinMap |
