# Hardware-Bring-up PaperMono (Welle 1)

Die Treiber für L1/L2 sind ohne Gerät geschrieben: aus der M5Stack-Doku (PinMap, Schaltplan V0.6.2) und den MIT-Projekten `m5stack/M5PaperMono-OTP-Demo`, `m5stack/M5IOE1` und `m5stack/M5PM1`. Sie bauen, sind aber ungetestet. Diese Liste in der Reihenfolge abarbeiten; jeder Schritt baut auf dem vorigen auf.

## Vorher

- [ ] MeshCore-Identität sichern, falls schon eine andere Firmware drauf war (`/backup/` auf SD).
- [ ] Werksfirmware merken: <https://burner.m5stack.com/firmware/2089640807996628993/> (Factory Reset).
- [ ] `idf.py -p PORT flash monitor`

## 1. Start und Speicher

- [ ] Log zeigt `Mosscode 0.x`, kein Absturz.
- [ ] PSRAM erkannt (8 MB Octal). Wenn nicht: `CONFIG_SPIRAM_MODE_OCT` prüfen, `SPIRAM_IGNORE_NOTFOUND` danach abschalten.

## 2. I2C-Bus (`mc_board`, 100 kHz)

- [ ] `M5IOE1 firmware …` und `M5PM1 firmware …` im Log. Wenn nicht: Adressen 0x4F/0x6E, SDA 47/SCL 48.
- [ ] Touch meldet `touch chip id …` (0x38).
- [ ] RTC antwortet (0x32); beim ersten Start „RTC lost its time“ ist normal.

## 3. E-Paper (`mc_drv_ssd1677`)

- [ ] Panel wird nach dem Start weiß, ohne Fehler „BUSY timeout“.
- [ ] Startbildschirm erscheint. **Ausrichtung prüfen:** Statusleiste oben, Kacheln links oben. Sonst in `board_papermono.c` `flip_x`/`flip_y` setzen.
- [ ] Voll-Refresh (Einstellungen → „Bildschirm neu aufbauen“) zeigt 4 Graustufen **in gleicher Lage** wie die Teilaktualisierung. Steht das Graubild auf dem Kopf oder gespiegelt: `gray_flip_y` umschalten.
- [ ] Teilaktualisierung (z. B. Uhr mit Sekunden) flackert nicht; Grau erscheint dabei als Punktraster.
- [ ] Zeiten messen: Teil- und Voll-Refresh (Log-Zeitstempel). Ziel: Teil < 0,5 s, Voll < 3 s.

## 4. Touch (`mc_drv_ft6336`)

- [ ] Tipp auf eine Kachel öffnet die richtige App. Sonst Achsen in `touch_task` tauschen/spiegeln.
- [ ] Ränder: aktive Fläche laut M5Stack x 5…475, y 5…795.

## 5. Frontlicht (`mc_drv_pm1`, PWM0 an PM1-GPIO3)

- [ ] Einstellungen → Licht an, Regler bewegen: Helligkeit ändert sich.
- [ ] Kein hörbares Pfeifen, kein Flackern bei 20 kHz; sonst Frequenz anpassen.

## 6. Uhr (`mc_drv_rx8130`)

- [ ] Zeit stellen (noch keine Oberfläche: per `mc_clock_set` im Code oder später NTP), Gerät aus- und einschalten: Zeit bleibt.
- [ ] Wochentag stimmt (RTC zählt ab Sonntag, das OS ab Montag).

## Aus der Doku erschlossen, unbedingt prüfen

| Was | Annahme | Quelle |
| --- | --- | --- |
| M5IOE1-Pins | Index = PYGn − 1 (EPD_PWR 2, EPD_RST 4 bestätigt durch M5-Beispiel) | M5-Beispiel, PinMap |
| TP_RST, TP_PWR, TF_EN, TF_DET, LORA_RST, LORA_ANT_SW | aus der Spaltenreihenfolge der PinMap | PinMap (flach), Schaltplan prüfen |
| Gray-Modus-Spiegelung | RAM X läuft im Graumodus rückwärts | Kommentar im M5-Beispiel |
| M5PM1 Schlafmodus | I2C-Schlaf abgeschaltet (Register 0x09) | M5PM1-Bibliothek |
| IP2315 (Lader) | nicht dauerhaft am Bus lassen, PYG11 bleibt aus | M5Stack-Doku |
