# Hardware-Bring-up PaperMono (Welle 1)

Die Treiber für L1/L2 sind ohne Gerät geschrieben: aus der M5Stack-Doku (PinMap, Schaltplan V0.6.2) und den MIT-Projekten `m5stack/M5PaperMono-OTP-Demo`, `m5stack/M5IOE1` und `m5stack/M5PM1`. Sie bauen, sind aber ungetestet. Diese Liste in der Reihenfolge abarbeiten; jeder Schritt baut auf dem vorigen auf.

Abgeglichen mit der Firmware [Launcher](https://github.com/bmorcelli/Launcher) (MIT), die auf dem PaperMono läuft (ab 2.9, Darstellung und Touch dort auf dem Gerät behoben): Pins, M5IOE1-Belegung (EPD-Strom/-Reset, Touch-Strom/-Reset, SD-Strom), SD 4 Bit, Touch 0x38/GPIO 4 und Tasten 2/3 stimmen mit unseren überein; die SSD1677-Register (Booster, Gate-Zeilen, Border, `0x22` = `0xF7` voll / `0xFF` teilweise) auch. Übernommen (v0.25.0): M5IOE1-I2C-Schlaf aus, M5PM1-Watchdog aus, LDO-Haltung an, Laden/DC-DC/LDO an, „lädt“ über die Stromquelle (USB), Frontlicht 5 kHz mit Gamma 2, Ausschalten über den M5PM1. Aus Launchers Panel-Treiber (DisplayDrivers, GPL-3.0, von GxEPD2 abgeleitet) ist ab v0.26.0 der Teil-Refresh im Fenster samt Abgleich von RAM 2 übernommen (das OS steht seitdem unter GPL-3.0).

## Ablauf ab dem 16.12.

Reihenfolge nach Risiko: Was das Namensschild am 40C3 (27.–30.12.) trägt, kommt zuerst. **Muss** = muss bis zum Kongress gehen. **Kann** = darf warten oder ausfallen. Die Abschnittsnummern verweisen auf die Listen unten. Läuft ein Tag schlecht, rutscht alles Spätere nach hinten; der Puffer am Ende (24.–26.12.) ist dafür da.

| Tag | Thema | Abschnitte | Muss / Kann |
| --- | --- | --- | --- |
| 16.12. | Auspacken, **Sicherung des Werks-Flash** (`tools/device.sh backup`), erster Start, Log, I2C-Bus, PSRAM | Vorher, 1, 2 | Muss |
| 17.–18.12. | **Anzeige** (größtes Risiko): Start weiß, Ausrichtung, 4 Graustufen, Teil-Refresh, Schlieren, Zeiten. Bei Problemen „Plan B“ und Refresh-Art „Ganz“/„Nur voll“ | 3, Plan B | Muss: Bild lesbar und ausgerichtet, Namensschild sauber. Kann: Teil-Refresh im Fenster, Grau im Teil-Refresh |
| 18.12. | Touch (Achsen, Ränder), Gerätetest durchlaufen | 4 | Muss |
| 19.12. | Strom, Ruhezustand, Akku, Tasten, Ausschalten, Frontlicht; erste Strommessung | 5, 8 | Muss: Akku-Anzeige, Ruhezustand, Ausschalten mit stehendem Schild. Kann: Frontlicht-Feinheiten, Messwerte |
| 20.12. | microSD, Flash-Speicher (LittleFS), RTC | 6, 7, 12 | Muss: SD (Katalog, Namensschild laden), Uhrzeit hält. Kann: Stromausfalltest |
| 21.12. | Neue Widgets auf dem echten Panel (Textfeld, Tab-Leiste, Bilder), Store inkl. Rollback | 13, 15 | Kann (Textfeld für Chat-Eingabe: Muss, falls Funk getestet wird) |
| 22.–23.12. | **Funk**: MeshCore (Kontakte, Kanäle, Repeater, Bereich), Meshtastic, Strom im Empfang | 10, 14 | Muss: MeshCore Senden/Empfangen. Kann: Repeater-Verwaltung, Meshtastic, Bereich |
| 23.12. | Wecker und Summer | 9 | Kann |
| 24.12. | NFC (Chip, Karten lesen/schreiben, Emulation) | 11 | Kann |
| 25.12. | **40C3-Namensschild** auf dem Gerät: App laden, Name eingeben, Editor, Schild im Ruhezustand, Ausschalten, Akkulaufzeit über einen Tag hochrechnen | 16 | Muss |
| 26.12. | Puffer: offene Fehler, Neu-Flashen aus sauberem Zustand üben, Gerät vollladen, Sicherung der Einstellungen (MeshCore-Export), Gerät einpacken | alle | Muss: Gerät kongressfertig und geladen |

Entscheidungspunkte: Ist die Anzeige am 18.12. nicht brauchbar, entscheidet sich dort, ob das Namensschild mit „Nur voll“ (jede Änderung blinkt) fährt; Plan B kostet dann die Tage 19.–20.12. Funk und NFC dürfen nur wandern, nicht das Namensschild.

## Was mitnehmen / vorbereiten

Vor dem 16.12. bereitlegen:

- [ ] USB-C-Datenkabel (kein reines Ladekabel) und ein Rechner mit ESP-IDF und `tools/device.sh`; Zugriff auf den seriellen Port (Gruppe `uucp`/`dialout`) vorab prüfen.
- [ ] Zweites USB-Kabel und Netzteil bzw. Powerbank (geladen), zum Laden und Messen.
- [ ] USB-Strommesser oder Multimeter für die Strommessungen (Ruhezustand, Betrieb, Funk, NFC-Feld).
- [ ] microSD-Karte (FAT32) und Kartenleser; Karte einhängen und `tools/sd-card.sh MOUNTPUNKT` (Katalog aus `spores/dist/`, mit `--release` aus dem GitHub-Release) legt den signierten Katalog nach `/store/` und die Testbücher nach `/books/`. Eine zweite Karte zum Gegenprüfen.
- [ ] Zweites LoRa-Gerät oder ein Repeater (MeshCore, EU-868-Voreinstellung wie im Netz am Kongress); für Meshtastic ein Gerät mit Meshtastic-Firmware (LongFast).
- [ ] Telefon mit den Apps MeshCore und Meshtastic (zum Gegenprüfen von Nachrichten, Kanal-Links, QR-Codes).
- [ ] NFC-Karten der genannten Typen: NTAG (213/215), MIFARE Classic 1K, ISO 15693 (ICODE/Bibliotheksetikett), eine leere NTAG; Android- und iPhone-Telefon für die Emulation.
- [ ] Persönliche Daten fürs Namensschild (Name, Bilder) und die Sicherung der MeshCore-Identität an einem Ort, der nicht im Repo liegt.
- [ ] Offline verfügbare Unterlagen: Schaltplan V0.6.2, PinMap, diese Liste, Link zur Werksfirmware (M5Burner).
- [ ] Download-Modus von Hand kennen (laut M5-Doku): USB-Kabel dran, **Ein-Taste halten, bis die rote LED blinkt**, dann loslassen. GPIO 0 hängt am M5PM1 (`G0_BOOT_OUT`, Schaltplan V0.6.2); Pinzette oder Testpunkt sind nicht nötig.
- [ ] Ersatz für den Kongress: Lanyard bzw. Hülle für das Gerät, Ladekabel, kleine Powerbank.

## Vorher

- [ ] MeshCore-Identität sichern, falls schon eine andere Firmware drauf war (`/backup/` auf SD).
- [ ] Werksfirmware merken: <https://burner.m5stack.com/firmware/2089640807996628993/> (Factory Reset).
- [ ] **Vor dem ersten Flashen** den ganzen Flash sichern: `tools/device.sh backup [PORT]` schreibt 16 MB nach `build-device/backup/<Zeit>.bin` (Werksfirmware samt ihren Einstellungen; nicht ins Repo, `build-*/` ist ignoriert). Zurück mit `tools/device.sh restore DATEI [PORT]`. Weg zurück im Notfall: Abschnitt „Wenn etwas schiefgeht“ unten.
- [ ] `tools/device.sh run [PORT]`: baut, flasht und schneidet den seriellen Log mit (`build-device/logs/`). Nach einem Absturz: `tools/device.sh coredump`.

Sobald Anzeige und Touch grob gehen (Schritte 3 und 4), führt die App **Gerätetest** durch den Rest: Uhrzeit, Akku, SD-Karte, Funk und NFC (Chip bereit) prüft sie sofort; Anzeige (Ausrichtung, Graustufen), Schlieren nach Teil-Refreshs, Touch (drei Kreuze, erkennt gespiegelte oder vertauschte Achsen), Frontlicht und Summer fragt sie ab. Das **Akku-Protokoll** darin schreibt jede Minute Laufzeit, Spannung und Laden nach `akku.csv` im Datenordner der App – für die Strommessung (Schritt 8).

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
- [ ] Voll-Refresh (Einstellungen → „Bildschirm neu aufbauen“) zeigt 4 Graustufen **in gleicher Lage** wie die Teilaktualisierung. Steht das Graubild auf dem Kopf, gespiegelt oder in 8-Pixel-Blöcken gespiegelt: Variante „Full refresh with the black-and-white RAM addressing“ (siehe unten), sonst `gray_flip_y` umschalten.
- [ ] Teilaktualisierung (z. B. Uhr mit Sekunden) flackert nicht; Grau erscheint dabei als Punktraster.
- [ ] Teil-Refresh im Fenster: Sekunden der Uhr, ein Tipp in einer Liste. Ändert sich nur der richtige Ausschnitt und nichts daneben? Ein Schalter an und wieder aus: kehrt er vollständig zurück (RAM 2 wird nachgezogen)? Verschobene oder gespiegelte Ausschnitte: Fenster-Zuordnung in `ram_window` prüfen; zum Vergleich `partial_window = false` im Board.
- [ ] Zeiten messen: Teil- und Voll-Refresh (Log-Zeitstempel). Ziel: Teil < 0,5 s, Voll < 3 s.
- [ ] Gerätetest → „Schlieren (Teil-Refresh)“: Nach einem Voll-Refresh wechselt ein Schachbrett mit Teil-Refreshs, bis der nächste ohnehin voll wäre (`MC_DISPLAY_PARTIAL_LIMIT`, 10), dann wird das Feld weiß. Bleiben Schatten: Grenze in `mc_display.h` senken und erneut prüfen, bis das Feld sauber ist; den Wert hier notieren.
- [ ] **Varianten des Treibers (ab 0.38.2)** in `idf.py -B build-device menuconfig` → „Mosscode panel (bring-up)“, danach `tools/device.sh run` (rund eine Minute je Versuch). Reihenfolge, wenn etwas nicht passt:
  1. Graubild verschoben oder in Blöcken gespiegelt → „Full refresh with the black-and-white RAM addressing“ (wie M5GFX).
  2. Graustufen schlecht (zu hell, zu dunkel, fleckig) oder Geisterbilder nach dem Voll-Refresh → Waveform „M5GFX table quality“, dann „text“ (Tabellen aus M5Stacks Firmware statt der OTP-Waveform; nutzen immer die Schwarz-Weiß-Adressierung).
  3. Erster Init hängt („BUSY timeout“) oder Bild blass → „Booster soft start 0x40“.
  4. Alles stabil → „SPI at 40 MHz“ (spart Zeit pro Refresh).
  5. Graue Reste nach Teil-Refreshs: „Partial refreshes drive pixels a full refresh left gray“ ist ab Werk an (Plan B Nr. 2); zum Vergleich ausschalten. Test: Gerätetest mit grauer Fläche, dann Teil-Refresh nach Weiß.
  6. Verschobene Ausschnitte → „Partial refreshes send only the changed rectangle“ aus (wie Refresh-Art „Ganz“).
  Die gewählte Kombination hier notieren und als Standard in `main/Kconfig.projbuild` übernehmen.
- [ ] Ausweichen ohne neu zu flashen: Einstellungen → „Aktualisieren“: **Ausschnitt** (Standard), **Ganz** (Teil-Refresh des ganzen Bildes, wie `partial_window = false`) oder **Nur voll** (jede Änderung blinkt; für das Namensschild reicht das). Die Wahl bleibt gespeichert (`os.display`/`mode`).

## 4. Touch (`mc_drv_ft6336`)

- [ ] Tipp auf eine Kachel öffnet die richtige App. Sonst in `board_papermono.c` `TOUCH_SWAP_XY`/`TOUCH_MIRROR_X`/`TOUCH_MIRROR_Y` setzen (Launchers Tabelle steht dort; sein Hochformat nimmt die Rohwerte unverändert).
- [ ] Ränder: aktive Fläche laut M5Stack x 5…475, y 5…795.

## 5. Frontlicht (`mc_drv_pm1`, PWM0 an PM1-GPIO3)

- [ ] Einstellungen → Licht an, Regler bewegen: Helligkeit ändert sich.
- [ ] Kein hörbares Pfeifen, kein Flackern bei 5 kHz (wie M5GFX und Launcher); Helligkeit wirkt über den Regler gleichmäßig (Gamma 2).

## 6. Uhr (`mc_drv_rx8130`)

- [ ] Zeit stellen in Einstellungen → „Datum und Uhrzeit“ (`24.12.2026 18:30` oder nur `18:30`), Gerät aus- und einschalten: Zeit bleibt (Log beim Start ohne `RTC lost its time`).
- [ ] Wochentag stimmt (RTC zählt ab Sonntag, das OS ab Montag; das OS rechnet ihn beim Stellen selbst aus).
- [ ] Nach längerer Zeit ohne Akku (Pufferung leer): Log `RTC lost its time`, Uhrkarte zeigt keine Zeit, Einstellungen „noch nicht gestellt“.

## 7. microSD (`mc_fs`, SDMMC 4 Bit)

- [ ] Karte (FAT32) einstecken: Log `microSD …, … MiB` und `/sd -> /sdcard`. Ohne Karte: `no microSD card`.
- [ ] Karte mit `tools/sd-card.sh` vorbereiten (siehe oben): Store zeigt den Katalog, Zähler lässt sich installieren und starten.
- [ ] **Kartenwechsel im Betrieb** (Task `sdcard`, TF_DET jede Sekunde): Karte ziehen → nach 1–2 s Log `microSD unmounted` und `microSD card removed`, Store-Apps verschwinden vom Startbildschirm (eine laufende bleibt, bis sie endet). Wieder einstecken → `microSD card inserted`, Apps und Sprachpaket sind zurück. Mehrmals schnell hintereinander: kein Absturz, keine doppelten Einträge.
- [ ] Ohne Karte starten, MeshCore-Nachricht empfangen, dann Karte einstecken: der alte Verlauf von der Karte und die neue Nachricht sind beide da (`card back: messages merged`).

## 8. Ruhezustand und Akku (`mc_power`)

- [ ] Statusleiste zeigt den Akku (Spannung vom M5PM1, Prozent aus der Li-Ion-Kurve); mit Netzteil-Messung vergleichen.
- [ ] Am USB zeigt sie „lädt“, solange der IP2316 lädt (Log bzw. Gerätetest), bei vollem Akku nicht mehr; am Akku nie. Antwortet der IP2316 nicht, gilt „am USB = lädt“.
- [ ] Einstellungen → „Ausschalten“, zweimal tippen: „Ausgeschaltet“ erscheint, am Akku geht das Gerät aus; die Ein-Taste startet es wieder. Am USB bleibt es an, die Einstellungen sagen das.
- [ ] Einstellungen → „Jetzt in den Ruhezustand“: Ruhebildschirm erscheint (Voll-Refresh), Frontlicht geht aus.
- [ ] Antippen weckt das Gerät, ebenso beide Tasten; der Tipp löst nichts auf der Seite darunter aus.
- [ ] Kurzer Druck auf eine Taste (wach): Ruhezustand. Taste 2 s halten: Gerät geht aus; mit dem Namensschild im Vordergrund bleibt das Schild sauber (Voll-Refresh) auf dem E-Paper stehen. Der Druck, der aufweckt, schaltet weder ab noch wieder in den Ruhezustand.
- [ ] Stromaufnahme im Ruhezustand und im Betrieb messen (Ziel festlegen, Akku-Strategie entscheiden).
- [ ] Nach 2 Minuten ohne Berührung geht das Gerät von selbst in den Ruhezustand.

## 9. Wecker und Summer (`mc_alarm`)

- [ ] Uhr → Timer 1 Minute, Gerät in den Ruhezustand: nach einer Minute wacht es auf, der Hinweis erscheint, der Summer piept im 0,4-s-Takt.
- [ ] Antippen beendet das Klingeln; ohne Antippen hört es nach 60 s auf.
- [ ] „Schlummern, 10 min“ und ein kurzer Tastendruck während des Klingelns: Ruhe, die Uhrkarte zeigt „Schlummert bis …“, nach 10 min klingelt es wieder (auch aus dem Ruhezustand). Der Tastendruck schickt das Gerät dabei nicht in den Ruhezustand.
- [ ] Wecker mit Tagen (z. B. Mo–Fr) und „Einmalig“: klingelt nur an den gewählten Tagen; der einmalige schaltet sich danach aus.
- [ ] Lautstärke und Ton prüfen (2,7 kHz, 50 % Tastgrad); ggf. Frequenz anpassen.

## 10. LoRa und MeshCore (`mc_drv_sx1262`, `mc_radio`, `mc_mesh`)

- [ ] Log `sx1262: 869.618 MHz, BW 62.5 kHz, SF8 …` mit der TCXO-Spannung. Erwartet: TCXO 3,0 V, LDO-Regler, 140 mA Strombegrenzung, DIO2 als Antennenschalter, IOE PYG2 (`SX_ANT_SW`) high – so startet M5Stacks eigene Firmware das Modul (`M5PaperMono-UserDemo`, `main/hal/hal_lora.cpp`). Steht dort „trying without“, stimmt die TCXO-Spannung nicht. `begin: -2` (Chip nicht gefunden): LORA_EN (PM1-GPIO2), Reset (IOE PYG10), NSS 41, BUSY 21 prüfen.
- [ ] Nachrichten → „Bekannt machen“: ein MeshCore-Gerät in der Nähe (Companion-App) sieht den Knoten „Mosscode-XXXX“.
- [ ] Advert des anderen Geräts kommt an, Kontakt erscheint mit Hops.
- [ ] Direktnachricht hin und zurück, Status „zugestellt“; öffentlicher Kanal in beide Richtungen.
- [ ] Reichweite: kommt kaum etwas an, Antennenschalter (IOE PYG2) auf low stellen und DIO2 als RF-Schalter prüfen.
- [ ] Einstellungen → Funk: „Empfangen“ zählt hoch, RSSI/SNR plausibel; Wechsel der Voreinstellung und der Sendeleistung wirkt ohne Neustart.
- [ ] Hashtag-Kanal (z. B. `#test`) mit der MeshCore-App: Nachrichten in beide Richtungen (prüft die Schlüsselableitung).
- [ ] Neustart: Name, Schlüssel, Kontakte und Kanäle bleiben.
- [ ] Stromaufnahme im Empfang messen (Entscheidung, ob MeshCore im Ruhezustand weiterläuft).
- [ ] Längere Nachrichten: Kanalnachrichten sind auf 160 Byte abzüglich „Name: “ begrenzt. Eine Nachricht nahe der Grenze senden und mit der MeshCore-App auf dem Telefon vergleichen (kommt vollständig an, UTF-8 mit Umlauten nicht mitten im Zeichen abgeschnitten?). Eine zu lange Eingabe wird abgelehnt oder gekürzt, nicht halb gesendet.
- [ ] Mit einem **echten Repeater**: Anmelden (Passwort, als Gast), Status, Telemetrie, Regionen, Konsole. Bisher nur gegen den Test-Server geprüft. Falsches Passwort heißt „falsches Passwort oder nicht erreichbar“ (Server antworten dann nicht).
- [ ] Nachbarn und Zugriffsliste eines Repeaters (Konsole): Antwort kommt an und ist lesbar.
- [ ] Bereich (Region) je Kanal: Einstellung setzen, Nachricht senden; ein Repeater mit gleicher Region leitet sie weiter, einer ohne die Region nicht.
- [ ] Regionen verwalten (Befehle `region put`, `region remove`, `region save` über die Konsole am Repeater): Region anlegen, entfernen, speichern; danach „Regionen“ abfragen und die Änderung sehen.
- [ ] Trace über echte Repeater (1-Byte-Weg-Hashes): Ergebnis mit SNR je Sprung; Ping findet den Weg.
- [ ] Eingabe in der MeshCore-App: Chat-Eingabefeld ist das mehrzeilige Textfeld (siehe Abschnitt 13).

## 11. NFC (`mc_drv_st25r3916`, `mc_nfc`, Details `nfc.md`)

- [ ] Log `st25r3916: ready (IRQ 6)`. Sonst „not found at 0x50“: Enable/Reset (IOE PYG4, `MC_IOE_NFC_EN`) muss high sein, Adresse 0x50 mit einem I2C-Scan prüfen.
- [ ] Gerätetest → NFC: eine NTAG-Karte an die Rückseite, Typ und UID erscheinen. Reichweite und beste Stelle notieren.
- [ ] App NFC → Karte lesen: NTAG mit NDEF (z. B. mit einer Telefon-App beschrieben), MIFARE Classic (Speicher mit Standardschlüssel), eine ISO-15693-Karte (Bibliotheksetikett, ICODE).
- [ ] Schreiben: Text, Link, Kontakt auf eine NTAG215; das Telefon liest sie. Leere NTAG formatiert sich beim ersten Schreiben.
- [ ] Karte nachahmen: Link und Kontakt, Android und iPhone lesen sie; „gelesen“ zählt hoch. Danach wieder lesen (Umschalten Emulation → Leser).
- [ ] Stromaufnahme: Suchen (Feld an) und Emulation messen; im Ruhezustand ist das Feld aus.
- [ ] Textfeld im Formular „Text“: langen Text (mehrere Zeilen, bis zur Grenze einer NTAG215, rund 490 Byte) eintippen, schreiben, mit dem Telefon lesen.
- [ ] Geschützte Blöcke (UID, Lock-Bytes, Sector Trailer) lassen sich nicht überschreiben.
- [ ] I2C-Takt: M5Unit-NFC spricht den Chip mit 400 kHz an (`ccfg.clock` in `third_party/m5unit-nfc/src/unit/unit_ST25R3916.hpp`), auf demselben Bus wie PM1, IO-Expander und Touch (sonst 100 kHz). Nach längerem Lesen und Nachahmen: keine I2C-Fehler im Log, kein Neustart (Grund `POWERON`), Akkuwert und Touch weiter plausibel. Sonst den Takt für den NFC-Chip auf 100 kHz senken. Hintergrund: Auf einem anderen PaperMono-Projekt kam der PM1 bei 1 MHz auf dem Bus nicht mehr mit (<https://github.com/ShaunNYC/papermono-touch-debugging>).

## 12. Flash-Speicher (`mc_fs`, LittleFS auf der Partition „storage“)

Neu und bisher nur im Simulator bzw. mit Host-Tests geprüft.

- [ ] Beim Start steht im Log `flash storage … KiB used`; das Volume `/flash` ist eingehängt, kein Fehler beim ersten Start (leere Partition wird formatiert).
- [ ] Datei schreiben, Gerät neu starten (auch mit Aus- und Einschalten): Datei und Inhalt sind noch da.
- [ ] Stromausfall beim Schreiben: während einer größeren Schreibaktion Akku bzw. USB trennen (bei USB: Ein-Taste lang, Kabel ziehen). Nach dem Neustart hängt das Volume ein, die alte oder die neue Datei ist vollständig da, keine halbe. Mehrfach wiederholen.
- [ ] Voll laufen lassen: Belegung im Log gegen die Partitionsgröße (8000 KiB) prüfen; bei vollem Volume kommt ein Fehler, kein Absturz.
- [ ] Zeiten: Schreiben und Lesen einer größeren Datei messen; kein Einfrieren der Anzeige währenddessen.
- [ ] Verhältnis zur SD-Karte: Ohne Karte geht `/flash` trotzdem; mit Karte stören sich beide nicht.
- [ ] MeshCore-Kontakte: nach dem ersten Start mit 0.37 liegt `/flash/mesh/contacts.bin` (Log `contacts moved to the flash volume`, wenn vorher welche im NVS lagen); Kontakt hinzufügen, Neustart: Kontakt ist noch da. Stromausfall kurz nach dem Hinzufügen: alte oder neue Liste vollständig.

## 13. Neue Widgets auf dem echten Panel

Im Simulator sehen sie gut aus; auf dem Panel zählen Lesbarkeit, Graustufen und Teil-Refresh.

- [ ] **Mehrzeiliges Textfeld** (`MC_UI_TEXTAREA`; NFC-Formular, Chat-Eingabe von MeshCore und Meshtastic): Tippen mit der Bildschirmtastatur, Umbruch, Wachsen bis fünf Zeilen, danach Scrollen im Feld. Das Wachsen des Feldes löst keinen Voll-Refresh aus und hinterlässt keine Schatten; 16-px-Schrift gut lesbar. Grenze 500 Zeichen wird eingehalten. Bestätigen löst das Ereignis aus, Zeilenumbrüche tippt die Tastatur nicht.
- [ ] **Tab-Leiste** (`MC_UI_TABS`): Antippen wechselt den Inhalt, aktiver Reiter ist klar erkennbar (Kontrast auch ohne Farbe), Teil-Refresh betrifft nur Leiste und Inhalt. Tippfläche groß genug für den Finger.
- [ ] **Bilder aus Dateien** (`MC_UI_IMAGE` mit einer `.mci`-Datei, 4 Graustufen): ein Bild aus Paket oder Datenordner laden; alle 4 Graustufen sind unterscheidbar, keine Streifen, richtige Lage (nicht gespiegelt). Teil-Refresh: Grau erscheint als Punktraster, nach einem Voll-Refresh sauber. Ladezeit eines großen Bildes messen.
- [ ] Hellgraue Flächen (Symbolkreise, Auswahlleisten) im Teil-Refresh: Raster erträglich, keine Schlieren (siehe Plan B, Nr. 2; Maske ab 0.38.2).
- [ ] Lesbarkeit der 16-px-Schrift und Länge der übersetzten Texte (Englisch, später FR/PL) prüfen.
- [ ] **Scharfe Schrift (Test)**: Einstellungen → Anzeige → „Scharfe Schrift (Test)“ an und aus; Startbildschirm, Einstellungen und eine Chat-Seite vergleichen (Lesbarkeit der 16-px-Schrift, Punktraster an Kanten nach Teil-Refresh). Ergebnis als Standard festlegen.

## 14. Meshtastic (`mc_mtastic`, Details `meshtastic.md`)

Läuft statt MeshCore (Installieren im Store unter „Eingebaut“ tauscht die Apps; Daten bleiben).

- [ ] Wechsel MeshCore → Meshtastic und zurück: Funkmodul wird frei, MeshCore ist danach unverändert; Einstellungen zeigen „Den Funk stellt gerade die Meshtastic-App ein“.
- [ ] Im Log: Frequenz (LongFast, EU_868: 869,525 MHz), Sync-Word 0x2B. Ein Meshtastic-Gerät in der Nähe sieht den Knoten, Knoteninfo kommt an.
- [ ] Nachricht im Hauptkanal in beide Richtungen; Zustand „weitergegeben“, wenn ein Router mithört.
- [ ] Direktnachricht (PKI) an ein Telefon bzw. Gerät: „zugestellt“, Antwort kommt zurück. Ohne bekannten Schlüssel fragt der Dienst die Knoteninfo an.
- [ ] **Längere Nachrichten bis 200 Byte**: Nachricht nahe der Grenze senden und empfangen; Umlaute und Emoji nicht zerstört; Verhalten über der Grenze (abgelehnt, nicht abgeschnitten).
- [ ] Kanal-Link: QR-Code des eigenen Kanals in der Meshtastic-App auf dem Telefon einlesen; umgekehrt ein Link über `clipboard.txt` auf der SD-Karte übernehmen.
- [ ] Traceroute über fremde Router (Hin- und Rückweg mit SNR).
- [ ] Weiterleiten (Rolle CLIENT) ein- und ausschalten; Sendezeit der letzten Stunde bleibt plausibel (unter 10 %).
- [ ] Neustart: Identität, Kanäle, Knoten und Nachrichten bleiben (SD-Karte unter `/sd/mtastic/`).
- [ ] Stromaufnahme im Empfang messen und mit MeshCore vergleichen.

## 15. Store (`app_store`, `mc_pkg`)

- [ ] Katalog von der SD-Karte (`/store/`): Liste, Details, Rechte-Dialog (kritische Rechte zuerst). Signatur des Katalogs gilt, ein älterer Katalog wird abgelehnt.
- [ ] **Suche**: Suchbegriff eintippen, Treffer erscheinen; leere Suche zeigt wieder alles. **Kategorien**: Filter wechseln, Seitenblättern (6 Apps je Seite) arbeitet mit dem Filter.
- [ ] Installieren, Starten, Entfernen (mit und ohne „Daten behalten“) auf echter Karte; Dauer des Prüfens (Hash, Signatur) messen.
- [ ] **Rollback**: eine App einmal aktualisieren (neue Version im Katalog, alte liegt danach in `.prev/`), dann „Vorherige Version wiederherstellen“: die alte Version läuft wieder, Daten bleiben. Danach erneut aktualisieren.
- [ ] Stromausfall während Installieren und Aktualisieren: nach dem Neustart stellt das OS den vorigen Zustand her (kein halbes Paket, keine halbe Markierung).
- [ ] **Rollback-Knopf** nennt die Version („Version 1.1.0 wiederherstellen“).

## 16. 40C3-Namensschild (App „40C3_Namebadge“, Muss)

- [ ] Aus dem Katalog installieren, Name eingeben, Editor bedienen (Teile wechseln, jedes auch „nichts“); Teil-Refresh im Editor ohne Schlieren, sonst Refresh-Art „Ganz“/„Nur voll“.
- [ ] Schild anzeigen: 4 Graustufen sauber, richtige Lage, lesbar aus einem Meter Abstand, auch bei schwachem Licht (Frontlicht).
- [ ] Langes Drücken verlässt das Schild; Ruhezustand und Ausschalten lassen das Schild stehen (Voll-Refresh, keine Schlieren). Nach einigen Stunden unverändert.
- [ ] Akku: Akku-Protokoll (Gerätetest) über Stunden mit Schild; Laufzeit auf einen Kongresstag hochrechnen, Ladepausen planen.
- [ ] Gesamt-Probelauf wie am Kongress: aufladen, Schild an, Funk (MeshCore bzw. Meshtastic) im Hintergrund, Nachrichten empfangen, Tasche/Lanyard, ein halber Tag.

## 17. WLAN, Zeit aus dem Netz, Downloads, OS-Update (Welle 2)

- [ ] Einstellungen → „WLAN und Updates“: WLAN an, „Netze suchen“ zeigt die Netze in Reichweite (stärkstes zuerst), Netz antippen, Passwort eingeben: Status „Verbunden mit …“ mit IP. Falsches Passwort: „falsches Passwort oder nicht erreichbar“, kein Absturz.
- [ ] Neustart: das gespeicherte Netz verbindet sich selbst wieder; Router aus und wieder an: das Gerät verbindet sich nach spätestens einer Minute erneut.
- [ ] Uhr: Log `time from NTP`; Uhrkarte zeigt die richtige Zeit, auch nach Aus- und Einschalten (RTC).
- [ ] Strom: Aufnahme mit WLAN verbunden (Modem-Sleep) und aus messen; Ruhezustand mit WLAN an beobachten.
- [ ] Store: „Katalog aus dem Netz laden“ (sobald es ein Release von `spores` gibt), eine App ohne Paket auf der Karte installieren: das Paket wird geladen und geprüft.
- [ ] OS-Update: mit `spore os` ein `os.json` für ein neueres Image erzeugen, auf einen Webserver legen, `mc_ota_set_url` darauf (oder Release), „Nach Updates suchen“, „Installieren“, „Jetzt neu starten“: neue Version läuft; nach einer Minute Log `new version confirmed`. Rollback testen: ein Image, das beim Start abstürzt, installieren → das Gerät startet wieder das alte.
- [ ] HTTPS zu GitHub (Weiterleitung von `releases/latest/download`, Zertifikatsbündel) funktioniert.
- [ ] Internes RAM mit WLAN: größten freien DMA-fähigen Block im internen RAM loggen (`heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL)`, vor und nach dem Verbinden) und prüfen, dass Display (4 KB SPI-Puffer), LoRa-SPI und SD-Karte mit WLAN an fehlerfrei laufen. Wird es knapp: `CONFIG_ESP_WIFI_IRAM_OPT=n` und `CONFIG_ESP_WIFI_RX_IRAM_OPT=n` in `sdkconfig.defaults` (WLAN-Code bleibt dann im Flash; so löste es ein anderes PaperMono-Projekt, siehe NFC oben).

## Wenn etwas schiefgeht

**Boot-Schutz (ab 0.38.1):** Stürzt microSD, Touch, LoRa oder NFC beim Start ab oder hängt länger als 15 s, startet das Gerät neu und lässt diesen Teil weg (Log: `… crashed or hung while starting: off until the device is switched off`). Aus- und wieder Einschalten versucht ihn erneut. Anzeige und Namensschild laufen so auch dann, wenn Funk oder NFC noch nicht gehen.

- **Anzeige fehlerhaft, aber bedienbar** (verschobene Ausschnitte, Schlieren, Reste): Einstellungen → „Aktualisieren“ → „Ganz“ oder „Nur voll“. Ist die Anzeige gar nicht bedienbar: Varianten in menuconfig „Mosscode panel (bring-up)“ (siehe Abschnitt 3) und neu flashen.
- **Abstürze beim Start:** Nach 2 Abstürzen in 3 Starts startet Mosscode im abgesicherten Modus (keine Hintergrund-Apps). `tools/device.sh coredump` zeigt, wo es abstürzt.
- **Mosscode startet gar nicht (Bootschleife):** Neu flashen geht trotzdem: `tools/device.sh flash` spricht den USB-Seriell/JTAG-Port des ESP32-S3 an, der in Hardware sitzt, und esptool setzt den Chip selbst in den Download-Modus. Klappt das nicht (auch bei `tools/device.sh backup` mit der Werksfirmware möglich), den Download-Modus von Hand wählen: Ein-Taste halten, bis die rote LED blinkt (M5-Doku; GPIO 0 hängt am M5PM1).
- **Zurück zur Werksfirmware:** die Sicherung zurückschreiben (`tools/device.sh restore DATEI`); ohne Sicherung über M5Burner (Link oben, Factory Reset).
- **Zurück zu Launcher** (zum Vergleich, ob ein Fehler an der Hardware oder an Mosscode liegt): Launcher läuft auf dem PaperMono ab 2.9, Installation laut <https://github.com/bmorcelli/Launcher>.

## Plan B: Abgleich mit CrossPoint/FreeInk

**Umgesetzt (01.12.2026, ungetestet):** Teil-Refresh weckt den Controller wie der Voll-Refresh (Soft-Reset `0x12`, RAM bleibt; `0x18`, `0x0C`, `0x01` neu, Funktion `wake`); 100 ms statt 10 ms nach EPD-Strom an; 500 µs Pause nach jedem I2C-Zugriff auf M5PM1 und M5IOE1; RX8130 `CONTROL1 |= 0x30` (CHGEN, INIEN); FT6336 `0x00 = 0x00`, `0xA4 = 0x00`. **Offen:** Deep Sleep `0x03` statt `0x01`. Grau-Reste im Teil-Refresh (Nr. 2) ab 0.38.2 mit Maske „grau auf dem Glas“ umgesetzt, ungetestet. Laut Schaltplan V0.6.2 geklärt (05.12.2026): IOE-Index 1 (PYG2) ist `SX_ANT_SW`, SD-Strom ist PYG14 (`TF_EN`, Lastschalter AW35122 auf `TF_3V3_L3`); alle M5IOE1-Zuordnungen in `mc_board.h` stimmen.

Verglichen mit [FreeInk](https://github.com/MarsTechHAN/freeink-sdk-mono) (FI, Stand `f5518c7`) und dem PaperMono-Fork von [CrossPoint](https://github.com/MarsTechHAN/crosspoint-reader-mono) (CP, Stand `87a191f`); beide laut Commits und Doku auf einem echten PaperMono abgestimmt. Beide stehen unter MIT: Übernehmen wir Code ins OS (GPL-3.0-or-later), gehört der Copyright-Hinweis (FI: „Copyright (c) 2026 FreeInk“, CP: „Copyright (c) 2025 Dave Allie“) samt MIT-Text mit in die Datei, wie bei den M5Stack-Teilen.

Dateien (Repo-Pfade): `Ssd1683Driver.cpp/.h` = FI `libs/display/FreeInkDisplay/src/driver/` (trotz Name der SSD1677-Treiber des PaperMono), `EpdBus.cpp` = FI `libs/display/FreeInkDisplay/src/bus/`, `BoardConfig.h`/`M5Pm1.h` = FI `libs/hardware/BoardConfig/include/`, `InputManager.cpp`/`Rtc.cpp`/`SdmmcBlockDevice.cpp` = FI `libs/hardware/<Name>/src/`, `PaperMonoBoard.cpp` = CP `lib/PaperMonoBoard/src/`, `PanelLab.cpp` = CP `src/` (Messprogramm für das Panel), `waveform.md` = CP `docs/paper-mono-waveform.md`.

**Belegt** = steht so im FI/CP-Code oder ist dort als Messung auf dem Gerät beschrieben. **Einschätzung** = unsere Folgerung, auf dem Gerät prüfen.

**Klare Fehler (falscher Pin, falsche Polarität): keine gefunden.** Pins, SPI (20 MHz, Modus 0), BUSY high-aktiv, IOE-Bits für EPD-Strom (2) und EPD-Reset (4), Touch, Tasten, SD-Pins und Frontlicht stimmen überein. Zwei Punkte im Treiber sind aber **starker Verdacht** (Nr. 1 und 2 unten) und sollten vor dem ersten Test geändert werden.

### Anzeige, nach Wichtigkeit für Bild und gegen Schlieren

| Nr. | Was | Mosscode | FreeInk/CP | Einschätzung |
| --- | --- | --- | --- | --- |
| 1 | **Teil-Refresh nach Hardware-Reset ohne Neu-Init** | `mc_ssd1677_partial`: Hardware-Reset (weckt aus Deep Sleep), dann nur `0x3C`, Fenster, `0x21`, `0x22 = 0xFF`. Kein `0x12`, kein `0x18 = 0x80`, kein `0x0C`, kein `0x01`. | Nach jedem Reset vollständige Init: `0x12`, `0x18 0x80`, `0x0C`, `0x01`, `0x3C`, `0x11`, Fenster, `0x21` (`Ssd1683Driver.cpp:318–362`, `:894–897`; Herstellerablauf in `PanelLab.cpp:267–306`). | **Wahrscheinlich Fehler.** Der Hardware-Reset setzt die Register auf Einschaltwerte zurück; `0xFF` lädt die Temperatur (Bit 5) dann vom externen Sensor (Einschaltwert von `0x18`; laut SSD1677-Datenblatt gegenprüfen), den das PaperMono nicht hat, also falsche OTP-Waveform; Booster und Gate-Zahl stehen ebenfalls auf Einschaltwerten. Der Software-Reset `0x12` lässt das RAM stehen (Datenblatt; FI und GxEPD2 verlassen sich darauf), der Kommentar „no soft reset, the RAM stays“ ist also kein Grund. Abhilfe: im Teil-Refresh denselben Registerblock wie `init_mono` senden (ohne RAM-Schreiben). |
| 2 | **Grau auf dem Glas vor einem Teil-Refresh** | Nach dem Voll-Refresh (4 Graustufen) lädt `load_baseline` das 2×2-Punktraster in RAM 1 und RAM 2. Ein Pixel, das auf dem Glas grau ist und dessen Rasterwert schon dem neuen Ziel entspricht, wird nicht angesteuert. | Führt ein Modell des Glases (weiß/grau/schwarz je Pixel); für graue Pixel setzt es RAM 2 („alt“) auf das Gegenteil des Ziels, damit die OTP-Waveform sie sicher treibt (`Ssd1683Driver.cpp:686–690`). | **Wahrscheinlich Fehler (Konzeptlücke), typische Schlieren-Quelle.** Wird eine hellgraue Fläche per Teil-Refresh weiß, bleiben 3 von 4 Pixeln hellgrau; schwarzer Text auf früher hellgrauem Grund bleibt in jedem 4. Pixel grau, jeweils bis zum nächsten Voll-Refresh. Abhilfe: 1-Bit-Maske „grau auf dem Glas“ (48 KB PSRAM); vor dem Teil-Refresh im Fenster für diese Pixel RAM 2 = Gegenteil des Ziels schreiben, danach die Maske im Fenster löschen. Test: Gerätetest mit grauer Fläche, dann Teil-Refresh nach Weiß. |
| 3 | Deep Sleep des Controllers | `0x10 = 0x01` (Modus 1, RAM bleibt) nach jedem Refresh; Teil-Refresh setzt auf das erhaltene RAM 2. | `0x10 = 0x03`; Kommentar und Doku: „0x01 does not enter sleep“ (`Ssd1683Driver.cpp:1104–1105`, `waveform.md:93`). Danach ist das RAM weg, beide Ebenen werden aus dem Host-Modell neu geschrieben. | **Belegt ist nur die Aussage von FI.** Für das Bild unkritisch (bleibt der Controller wach, bleibt das RAM erst recht). Falls 0x01 wirklich nicht schläft: höherer Ruhestrom. Strom messen (Schritt 8). Wechsel auf `0x03` nur zusammen mit einer Host-Kopie des letzten Schwarz-Weiß-Bildes (+48 KB), sonst ist RAM 2 verloren. |
| 4 | I2C zu M5IOE1/M5PM1 | `i2c_master_transmit_receive` ohne Pause zwischen Registeradresse und Lesen; `mc_ioe_output` liest und schreibt 5 Register je Pin (Lesen-Ändern-Schreiben). | 500 µs Pause nach jedem Zugriff; ohne sie liefert der PM1 alte Werte („VBAT 150 mV“, gemessen) (`M5Pm1.h:130–135`). CP macht beim IOE dasselbe und hält die Ausgänge in einer Schattenkopie statt sie zurückzulesen (`PaperMonoBoard.cpp:68–88`, `:106–114`). | **Wahrscheinlich Fehler/Risiko.** Ein veralteter Lesewert kann beim Zurückschreiben andere IOE-Ausgänge umschalten, darunter EPD-Strom und EPD-Reset, und die Akkuspannung verfälschen. Abhilfe: Pause nach der Registeradresse (getrenntes Schreiben/Lesen), Ausgänge des IOE als Schattenregister. |
| 5 | Wartezeit nach EPD-Strom an | 10 ms, dann Reset. | 100 ms in `EpdBus.cpp:57–60` plus 100 ms in CP `setEpdPower` (`PaperMonoBoard.cpp:330–333`); auch `PanelLab.cpp:2595–2596`. | **Einschätzung:** 10 ms ist knapp (Gefahr „BUSY timeout“ beim ersten Init). Auf 100 ms erhöhen, kostet nur beim Start. |
| 6 | RAM-Zähler vor RAM 2 im Voll-Refresh | `mc_ssd1677_full` schreibt RAM 1 und direkt danach RAM 2, ohne `0x4E`/`0x4F` neu zu setzen. | Setzt die Zähler vor jeder Ebene neu (`Ssd1683Driver.cpp:374–377`, `PanelLab.cpp:308–310`). | **Einschätzung:** vermutlich gleichwertig (Zähler läuft am Fensterende auf den Anfang zurück), aber eine Zeile Aufwand und robuster. Fällt die zweite Graustufen-Ebene versetzt aus, ist das die Ursache. |
| 7 | Ausrichtung | Schwarz-Weiß: Data Entry `0x03` (X+, Y+), RAM X = OS-y, RAM Y = OS-x; Grau: `0x02` (X−) mit `gray_flip_y = true`. | Alles mit `0x02` (X−, Y+), 180° per Software (Bytes und Bits umgedreht); „X+/Y+ adds a visible left/right mirror on this hardware“ (`Ssd1683Driver.cpp:337–341`, `:374–395`). Touch: Rohwerte tauschen und Y spiegeln, damit er zum Bild passt (`BoardConfig.h:810–815`). | **Einschätzung (nachgerechnet):** Aus FIs Bildzuordnung und Touch-Einstellung folgt für das Hochformat genau unsere Zuordnung mit `flip_x = flip_y = false` und unveränderten Touch-Rohwerten; `gray_flip_y = true` gleicht den Unterschied `0x02`/`0x03` richtig aus. Bild und Touch sollten also zueinander passen; ob das Bild aufrecht oder um 180° gedreht steht, zeigt erst das Gerät. |
| 8 | Graustufen im Voll-Refresh | OTP-4-Grau: `0x1A = 0x5A`, `0x22 = 0xD7` (ohne Temperatur-Laden); RAM `0x24` = Bit 0, `0x26` = Bit 1 (weiß 00, hell 01, dunkel 10, schwarz 11). | Gleich im Messprogramm: `g4` = `0x1A 0x5A` + `0xD7`, dieselbe Bit-Belegung (`PanelLab.cpp:518–531`, `:419–446`); `0x1A = 0x6A` + `0xD7` ist dort eine schnellere OTP-Waveform. Im Produkt nutzt FI das OTP-Grau gar nicht (siehe Nr. 10). | **Gleichwertig, belegt.** Grau ohne Temperaturausgleich (fester Wert 0x5A) bei beiden; bei Kälte prüfen. |
| 9 | Voll auffrischen: wann und wie | Nach 10 Teil-Refreshs oder ab 60 % Fläche, blinkend mit 4 Graustufen. | Alle 10 Seiten (`refreshFrequency`, `waveform.md:250–252`), aber **ohne Blinken**: Schwarz-Weiß über die OTP-Teil-Waveform mit jedem Pixel erzwungen (RAM 2 = Gegenteil des Ziels, `Ssd1683Driver.cpp:666–673`); Grau über eine eigene „corrective“-LUT, die jedes Pixel treibt. | **Takt gleich; nur Optimierung.** Der FI-Trick (alle Pixel per Teil-Waveform treiben) wäre eine nicht blinkende Auffrischung für reine Schwarz-Weiß-Seiten. |
| 10 | Grau im Teil-Refresh | Nicht vorgesehen (`partial_gray = false`), Grau als Punktraster. | Eigene 111-Byte-LUT, ein Durchlauf ohne Blinken (s. u.). | **Nur Optimierung**, erst nach stabilem Schwarz-Weiß angehen. |
| 11 | Teil-Refresh-Auslöser | `0x22 = 0xFF` (OTP Modus 2, danach Analog aus), dann Deep Sleep. | `0xFC` (dieselbe OTP-Waveform, Analog bleibt an), Folge-Refreshs `0x0C`, erst im Leerlauf `0x03` (`Ssd1683Driver.cpp:30–41`, `:404–415`). | **Gleichwertig** im Bild; FI spart bei schnell aufeinanderfolgenden Refreshs die Anlaufzeit (≈ 80 ms laut `waveform.md:394`). |
| 12 | Fenster und RAM 2 | Nur das Fenster in RAM 1, Refresh, danach dasselbe Fenster in RAM 2 (GxEPD2). | Immer beide ganzen Ebenen; RAM 2 aus dem Host-Modell erzeugt (`Ssd1683Driver.cpp:649–699`). | **Gleichwertig**, solange das RAM zwischen den Refreshs erhalten bleibt (Nr. 3). |
| 13 | Reset-Puls | low 10 ms, high 10 ms. | high 10, low 10, high 10 ms (`EpdBus.cpp:76–93`, `PanelLab.cpp:249–256`). | Gleichwertig. |
| 14 | Init-Register | `0x0C AE C7 C3 C0 80`, `0x01 DF 01 02`, `0x21 00`, Border `0x01` (voll) / `0x80` (teilweise). | Identisch (`Ssd1683Driver.cpp:324–358`, Border `0x80` in `:695–696`; Hersteller `0x01` in `PanelLab.cpp:302–303`). | Gleichwertig. Unser Kommentar „border floats“ stimmt nicht: `0x80` ist VCOM, frei schwebend wäre `0xC0` (`waveform.md:91`). |
| 15 | Erstes Bild nach dem Start | Erste Ausgabe ist ein Voll-Refresh (`mc_display`). | Erste Ausgabe treibt jedes Pixel (`_needsFull`, `Ssd1683Driver.cpp:886–911`). | Gleichwertig. |

**Wie FreeInk Grau ohne Blinken macht** (belegt, `Ssd1683Driver.cpp:106–137`, `:417–641`, `:721–787`; `waveform.md:129–252`), für später:

- Die SSD1677-LUT hat 111 Bytes: 5 Einträge × 10 Gruppen Spannungswahl (0–49), Phasenlängen und Wiederholungen (50–99), Bildrate (100–104), dazu die Analogwerte, die FI als Register schreibt: VGH `0x17` (`0x03`), VSH1 `0x41` / VSH2 `0xA8` / VSL `0x32` (`0x04`), VCOM `0x30` (`0x2C`). Ohne diese Werte bei jedem LUT-Laden: grauer Hintergrund und weiße Kantenglättung (`waveform.md:210–228`).
- Pixelklasse = (RAM `0x26` << 1) | RAM `0x24`: Eintrag 0 hält (keine Spannung), 1 = Ziel weiß, 2 = Ziel grau, 3 = Ziel schwarz. Getrieben werden nur geänderte Pixel und Grau; unverändertes Weiß und Schwarz bleiben auf Eintrag 0.
- Grau läuft über die schwache Schiene +5 V (VSH2, 24 Frames ≈ 40 % Ton), Schwarz/Weiß über ±15 V; jede Klasse ist für sich gleichspannungsfrei (Summe V × Frames = 0), Verläufe enden auf das Ziel hin. 5 ms je Frame (Code `0x08`), 48 Frames (≈ 240 ms) je Seite laut Code (`Ssd1683Driver.cpp:519–524`; die Doku nennt noch 56).
- Auslöser `0xCC` (kalt) bzw. `0x0C` (warm), **ohne** die Bits `0x10`/`0x20`, sonst ersetzt der Controller die geladene LUT durch die OTP-Waveform.
- „Corrective sweep“ alle 10 Seiten: dieselbe LUT mit längerem Anstoß (16/32 Frames), jedes Pixel wird getrieben.
- Die Werte sind für diese Folie gemessen; FI warnt ausdrücklich, LUT-Bytes eines anderen Panels zu übernehmen.

### Board (nicht Anzeige)

| Was | Mosscode | FreeInk/CP | Einschätzung |
| --- | --- | --- | --- |
| RTC RX8130 | Nur Flag lesen und Zeit setzen. | Setzt `CONTROL1` (0x1F) \|= `0x30` (CHGEN, INIEN: Laden und Umschalten auf Pufferung), Offset 0x30 = 0, `CONTROL0` = 0, Ereignis-Flags löschen; „passt zur Verdrahtung, wie M5Unified“ (`Rtc.cpp:107–123`). | **Wahrscheinlich Fehler:** ohne CHGEN/INIEN überlebt die Zeit das Ausschalten evtl. nicht (Schritt 6). Übernehmen. |
| IOE-Pin Index 1 (PYG2) | `MC_IOE_LORA_ANT_SW`, blaue LED auf Index 8. | Blaue LED auf Index 1 („IO2“), grüne auf 7 (`PaperMonoBoard.cpp:21–27`). | **Geklärt (Schaltplan V0.6.2):** PYG2 = `PYB_LoRa_ANT_SW`, blaue LED = PYG9 (Index 8), grüne = PYG8 (Index 7). Mosscode stimmt, CP zählt anders. |
| microSD-Strom | Nur wenn `TF_DET` (Index 0, aus der PinMap erschlossen) low meldet. | Schaltet SD-Strom (Index 13) immer ein, 20 ms, liest keine Kartenerkennung (`PaperMonoBoard.cpp:353–356`). Pull-ups an CMD/D0 zusätzlich per `gpio_pullup_en`, weil das Slot-Flag auf dem S3 oft nicht greift (`SdmmcBlockDevice.cpp:45–50`). | **Schaltplan V0.6.2:** `TF_DET` = PYG1 (Index 0), Kartenschalter gegen Masse, Erkennung über den internen Pull-up des M5IOE1 (Notiz im Schaltplan; setzt `mc_ioe_input(…, true, …)`) plus 1 MΩ; funktioniert also auch bei ausgeschaltetem SD-Strom. Pull-ups an CMD/D0 weiter übernehmen. |
| Touch FT6336 | Chip-ID lesen, dann Punkte lesen. | Schreibt `0x00 = 0x00` (Arbeitsmodus) und `0xA4 = 0x00` (INT bleibt low, solange berührt) wie M5GFX (`InputManager.cpp:908–913`); 0x38, INT GPIO 4 low-aktiv. | **Einschätzung:** übernehmen; unser Wecken aus Light Sleep setzt auf einen INT-Pegel, nicht auf einen Puls. |
| IOE-Adresse | Nur 0x4F. | 0x4F, sonst 0x6F („early bring-up units“) (`PaperMonoBoard.cpp:11–13`). | Optimierung: 0x6F als Ausweichadresse. |
| PM1-Ein-Taste | Unberührt. | Setzt in `BTN_CFG_1` (0x49) Bit 0 (Neustart per Einzelklick aus), lässt den Download-Pfad an (`M5Pm1.h:186–197`). | **Nicht übernehmen:** M5Stacks eigene Firmware schaltet Neustart per Einzelklick und Ausschalten per Doppelklick ausdrücklich ein (`M5PaperMono-UserDemo`, `hal_board.cpp`); Mosscode lässt die Register unberührt. |
| PM1 `PWR_CFG` (0x06) | Bits 0–2 an (Laden, DC-DC, LDO). | Löscht Bit 4 (rote Status-LED) beim Start (`PaperMonoBoard.cpp:187–189`), vor dem Abschalten Bit 3 und 4 (`:377–396`); nennt Bit 3 (BOOST_EN) den Aufwärtswandler des Frontlichts, setzt ihn auf dem PaperMono aber nirgends. | Rote LED aus übernehmen. Bit 3 (BOOST) gehört laut M5Unified zum Mikrofon, nicht zum Frontlicht (M5GFX treibt das Frontlicht ohne BOOST). |
| PM1 LDO-Haltung (0x07 Bit 5) | Beim Start an, vor dem Abschalten aus. | Nur für Wecken per Bewegungssensor; kostet Ruhestrom (`M5Pm1.h:315–319`). Das Gerät bleibt bei CP auch ohne sie an. | Harmlos, aber für „bleibt an“ offenbar nicht nötig. |
| PM1 abschalten | Haltung aus, sofort `0x0C = 0xA1`. | 120 ms warten, dann `0xA1` (`M5Pm1.h:205–210`). | Kleine Pause übernehmen. |
| PM1 Watchdog, I2C-Schlaf | 0x0A = 0, 0x09 = 0. | Gleich (`M5Pm1.h:116–128`). | Gleichwertig. |
| Frontlicht | PWM0 an PM1-GPIO3, 5 kHz, Gamma 2. | 5 kHz, gleiche Register; Tastgrad vor dem Umschalten auf PWM auf 0 (kein Aufblitzen beim Start), Kurve nach CIE L* (`PaperMonoBoard.cpp:29–66`, `:151–197`). | Gleichwertig. |
| Tasten | GPIO 2/3, low-aktiv, Pull-up. | Gleich (`BoardConfig.h:805`). | Gleichwertig. |
| Light Sleep | GPIO-Wecken auf 2, 3, 4. | Kein Gegenstück: CP schläft tief bzw. schaltet über den PM1 ab (Wecken per Taste oder PM1-GPIO 4). | Nichts zu übernehmen. |

## Abgleich mit M5Stacks eigener Firmware (05.12.2026)

Verglichen mit [M5PaperMono-UserDemo](https://github.com/m5stack/M5PaperMono-UserDemo) (MIT, läuft auf echter Hardware; die Treiber stecken in den dort gepinnten Bibliotheken M5GFX und M5Unified). Bestätigt: Pins, I2C-Adressen, alle M5IOE1-Zuordnungen, Ausrichtung (`flip_x = flip_y = false`, Bild aufrecht) und Touch ohne Tauschen oder Spiegeln, SD 4 Bit mit `TF_DET` über den IOE-Pull-up, Frontlicht, Akkuspannung, Tasten, Summer, Ausschalten.

**Übernommen in 0.38.1 (ungetestet):**
- LoRa: TCXO 3,0 V statt 1,6 V, LDO statt DC-DC, Strombegrenzung 140 mA (RadioLib setzt sonst 60 mA, zu wenig für 22 dBm), `SX_ANT_SW` high.
- Start: 500 ms nach dem Einschalten warten, dann M5PM1 und M5IOE1 bis zu dreimal im Abstand von 150 ms ansprechen (vorher ein Versuch; ohne IOE gibt es weder Anzeige noch Touch).
- M5PM1: Wecken über GPIO 0/4 aus und IRQ-Status löschen (die Werksfirmware lässt beim Ausschalten das Wecken per Bewegung an).
- RX8130: `CONTROL0 = 0` (löscht STOP) und Offset `0x30 = 0`, wie M5Unified.
- microSD: 300 ms nach `TF_EN` (vorher 20 ms). NFC: 50 ms nach `NFC_EN`, bis zu fünf Versuche, ob der Chip antwortet.
- Lader-I2C (IOE PYG11) und Mikrofon (PYG12) beim Start auf low.
- Ruhezustand: bis zu 1 s warten, bis der Finger weg ist (Touch-INT high), sonst weckt der noch liegende Finger sofort.
- Boot-Schutz für microSD, Touch, LoRa und NFC (siehe „Wenn etwas schiefgeht“).

**Offen, erst am Gerät entscheiden (Anzeige); ab 0.38.2 als Varianten in menuconfig, siehe Abschnitt 3:**
- Graustufen-Adressierung: M5GFX nutzt für alle Modi `0x11 = 0x01` (X vorwärts, Y rückwärts); wir im Voll-Refresh `0x02` (X rückwärts) mit `gray_flip_y = true`. Ist das Graustufenbild in 8-Pixel-Blöcken gespiegelt, auf die Adressierung des Schwarz-Weiß-Wegs (`0x03`) umstellen und `gray_flip_y = false`.
- Booster-Softstart `0x0C`, letztes Byte: M5GFX `0x40`, wir (wie FreeInk/CrossPoint) `0x80`. Beide laufen auf Geräten.
- SPI 40 MHz statt 20 MHz (bei M5 erprobt), Touch/RTC/NFC mit 400 kHz statt 100 kHz.
- M5GFX schickt den Controller nie in den Deep Sleep, sondern schaltet nach 500 ms nur Analog und Takt ab (`0x22 = 0x03`, `0x20`); den Soft-Reset `0x12` vor jedem Refresh behalten (sonst vertauscht der Controller laut M5GFX auf jeder zweiten Seite hell- und dunkelgrau).
- Ausweg für Grau und Schlieren: M5GFX nutzt auf dem PaperMono gar keine OTP-Waveforms, sondern vier eigene LUTs (MIT, `Panel_SSD1677.cpp`).

**Sonst noch:** Es gibt eine Lite-Variante ohne LoRa und NFC; M5 erkennt sie daran, dass unter 0x50 kein NFC-Chip antwortet. Der Ladezustand kommt ab 0.38.2 aus dem IP2316 (IOE PYG11 high, 2 ms, I2C 0x75, Register `0xC7` Bit 7; antwortet er nicht, gilt wie bisher „am USB = lädt“).

## Aus der Doku erschlossen, unbedingt prüfen

| Was | Annahme | Quelle |
| --- | --- | --- |
| M5IOE1-Pins | Index = PYGn − 1; alle Zuordnungen in `mc_board.h` stimmen mit dem Schaltplan V0.6.2 überein, PYG7 ist frei | Schaltplan V0.6.2 (geprüft 05.12.2026) |
| TP_RST, TP_PWR, TF_EN, TF_DET, LORA_RST, LORA_ANT_SW | PYG6, PYG13, PYG14, PYG1, PYG10, PYG2 | Schaltplan V0.6.2 (geprüft) |
| Gray-Modus-Spiegelung | RAM X läuft im Graumodus rückwärts | Kommentar im M5-Beispiel |
| M5PM1 Schlafmodus | I2C-Schlaf abgeschaltet (Register 0x09) | M5PM1-Bibliothek |
| IP2315 (Lader) | nicht dauerhaft am Bus lassen, PYG11 bleibt aus | M5Stack-Doku |
| Wecken aus Light Sleep | FT6336-INT (GPIO 4) und Tasten (GPIO 2, 3) sind low-aktiv, Pull-ups intern; der Touch-Controller meldet im Ruhezustand eine Berührung per INT | Schaltplan, FT6336-Datenblatt (Modus „Monitor“) |
| Ladezustand | am USB: Register `0xC7` Bit 7 des IP2316 (0x75, über IOE PYG11 an den Bus); antwortet er nicht, „am USB = lädt“ | M5Unified |
| Panel-Reset | 10 ms low, 10 ms high (Launcher: 8 ms/2 ms; GxEPD2 nennt 10 ms) | GxEPD2, Launcher |
| Summer | passiver Piezo an GPIO 42, per PWM (LEDC) | Pinout |
| SX1262 TCXO, Regler, Strom | 3,0 V an DIO3, LDO, 140 mA (ab OS 0.38.1; vorher 1,6 V, DC-DC, 60 mA) | M5Stack `M5PaperMono-UserDemo` `hal_lora.cpp` (MIT) |
| SX1262 Antennenpfad | DIO2 schaltet TX/RX, IOE PYG2 (`SX_ANT_SW`) dauerhaft high | M5Stack `M5PaperMono-UserDemo` `hal_lora.cpp`, Schaltplan V0.6.2 |
| SX1262 Strom | PM1-GPIO2 (LORA_EN) high schaltet das Modul ein | PinMap |
| ST25R3916 | I2C 0x50, IRQ GPIO 6 steigende Flanke, Enable/Reset M5IOE1 PYG4 high, 3,3 V | M5-Doku PaperMono NFC, PinMap |
