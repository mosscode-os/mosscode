# Mosscode

[English](README.md) · **Deutsch**

> [!WARNING]
> **Noch nie auf echter Hardware getestet.** Mosscode lief bisher nur im Simulator auf dem PC und in Host-Tests. Die Treiber für das M5Stack PaperMono (E-Paper, Touch, LoRa, NFC, Energie) liefen noch auf keinem echten Gerät; die Inbetriebnahme beginnt Mitte Dezember 2026. Flashen kann fehlschlagen oder das Gerät in einen Zustand bringen, der eine Wiederherstellung braucht. Nutzung auf eigene Gefahr.

Mosscode ist ein Betriebssystem für das M5Stack PaperMono (ESP32-S3, E-Paper 480 × 800, LoRa, NFC). Es bringt ein Mesh-Funknetz mit, entweder MeshCore oder Meshtastic, dazu NFC, WLAN und Updates über die Luft (OTA). Weitere Apps laufen als WebAssembly in einer Sandbox und kommen aus dem signierten Store „Spores“. Der Stand ist Version 0.38.0 (Beta); bisher läuft alles nur im Simulator.

Bilder aus dem Simulator, deutsche Oberfläche:

<table>
<tr><td align="center"><img src="docs/images/01-startbildschirm.png" width="200" alt="Startbildschirm"><br>Startbildschirm</td><td align="center"><img src="docs/images/02-uhr.png" width="200" alt="Uhr"><br>Uhr</td><td align="center"><img src="docs/images/41-einstellungen-frontlicht.png" width="200" alt="Einstellungen"><br>Einstellungen</td><td align="center"><img src="docs/images/45-timer-klingelt.png" width="200" alt="Timer"><br>Timer</td></tr>
<tr><td align="center"><img src="docs/images/07-store.png" width="200" alt="Store"><br>Store</td><td align="center"><img src="docs/images/19-meshcore-chats.png" width="200" alt="MeshCore: Chats"><br>MeshCore: Chats</td><td align="center"><img src="docs/images/28-meshcore-chat.png" width="200" alt="MeshCore: Chat"><br>MeshCore: Chat</td><td align="center"><img src="docs/images/63-meshtastic-chats.png" width="200" alt="Meshtastic: Chats"><br>Meshtastic: Chats</td></tr>
<tr><td align="center"><img src="docs/images/73-nfc-karte-gelesen.png" width="200" alt="NFC: Karte gelesen"><br>NFC: Karte gelesen</td><td align="center"><img src="docs/images/77-nfc-schreiben.png" width="200" alt="NFC: Karte beschreiben"><br>NFC: Karte beschreiben</td><td align="center"><img src="docs/images/15-leser-seite-1.png" width="200" alt="Leser"><br>Leser</td><td align="center"><img src="docs/images/49-namensschild.png" width="200" alt="Namensschild"><br>Namensschild</td></tr>
</table>

## Repos

Alle Repos liegen in der Organisation [mosscode-os](https://github.com/mosscode-os):

- [sdk](https://github.com/mosscode-os/sdk): SDK
- [spores](https://github.com/mosscode-os/spores): Store-Katalog
- [meshcore-app](https://github.com/mosscode-os/meshcore-app): eingebaute MeshCore-App
- [meshtastic-app](https://github.com/mosscode-os/meshtastic-app): eingebaute Meshtastic-App
- [counter](https://github.com/mosscode-os/counter): Beispiel-App Zähler
- [radiolog](https://github.com/mosscode-os/radiolog): Funkbuch
- [40c3-namebadge](https://github.com/mosscode-os/40c3-namebadge): Namensschild
- [reader](https://github.com/mosscode-os/reader): Leser (abgelöst durch die eingebaute App `app_reader`)
- [lang-fr](https://github.com/mosscode-os/lang-fr): Sprachpaket Französisch
- [lang-pl](https://github.com/mosscode-os/lang-pl): Sprachpaket Polnisch
- [kbd-fr](https://github.com/mosscode-os/kbd-fr): Tastatur Französisch
- [kbd-pl](https://github.com/mosscode-os/kbd-pl): Tastatur Polnisch
- [Wiki](https://github.com/mosscode-os/mosscode/wiki) (deutsch): Dokumentation zu OS, SDK, Apps, Store und Abläufen

Architektur nach Vorbild von Lichen OS.

## Aufbau

Sieben Schichten, Aufrufe nur nach unten. Apps sprechen nur mit dem Gate, jede Ressource hat genau einen Owner-Dienst.

| Schicht | Komponenten | Inhalt |
| --- | --- | --- |
| L6 Apps | `apps/app_clock`, `apps/app_diag`, `apps/app_hello`, `apps/app_meshcore`, `apps/app_meshtastic`, `apps/app_notes`, `apps/app_reader`, `apps/app_settings`, `apps/app_store`, `apps/app_nfc` | Uhr, Diagnose, Beispiel-App, MeshCore, Meshtastic, Notizen, Leser, Einstellungen, Store, NFC (C, nutzen nur `mc_gate.h`, dazu reine Bibliotheken wie `mc_ndef`); WebAssembly-Apps kommen von der SD-Karte |
| L5 Shell, WASM, Pakete | `mc_shell`, `mc_wasm`, `mc_pkg` | eingebaute Apps starten und beenden, Vordergrund-Wechsel, Statusleiste, Startbildschirm, App-Seiten (UI-Ops des Gates); `mc_wasm` führt WebAssembly-Apps in WAMR aus und bildet ihre Importe auf das Gate ab; `mc_pkg` findet, prüft und meldet signierte Apps von der SD-Karte an |
| L4 Gate | `mc_gate` | Capabilities, App-Kontext, Quoten, Ops-Tabelle, App-UI als Widget-Baum mit Ereignissen, Voll-Refresh nur mit `EPD_REFRESH` |
| L3 Dienste | `mc_mem`, `mc_tasks`, `mc_settings`, `mc_fs`, `mc_display`, `mc_notify`, `mc_clock`, `mc_frontlight`, `mc_power`, `mc_alarm`, `mc_radio`, `mc_mesh`, `mc_nfc`, `mc_crash` | Owner von `heap_caps_*`, `xTaskCreate*`, `nvs_open*`, Dateien (microSD), Framebuffer, LVGL und E-Paper-Refresh; Mitteilungen, Uhrzeit, Frontlicht, Ruhezustand und Akku, Wecker und Timer, LoRa-Funk (Einstellungen, Sendezeit) und MeshCore-Knoten (Identität, Kontakte, Nachrichten), NFC (Karten lesen und beschreiben, Kartenemulation, siehe [docs/nfc.md](docs/nfc.md)), Absturzbuch und abgesicherter Modus |
| L2 Treiber | `mc_drv_ssd1677`, `mc_drv_ft6336`, `mc_drv_rx8130`, `mc_drv_ioe`, `mc_drv_pm1`, `mc_drv_sx1262`, `mc_drv_st25r3916` | E-Paper (OTP-Waveforms), Touch, RTC, IO-Expander, Power-IC, LoRa-Funk (RadioLib 7.8.1), NFC (ST25R3916 über M5Unit-NFC); nur Gerät, ungetestet |
| L1 Board | `mc_board` | Pins und Adressen des PaperMono, System-I2C-Bus (Owner) |
| L0 | `mc_base`, `mc_fonts`, `mc_crypto`, `mc_spore`, `mc_meshcore`, `mc_ndef`, ESP-IDF, LVGL, WAMR, Monocypher | Typen, Log, Locks, JSON-Leser, Zufall; Schriften (IBM Plex) mit Umlauten; SHA-256 und Ed25519; Paketformat `.spore`; MeshCore-Bibliothek ohne Arduino-Kern; NDEF-Nachrichten; LVGL 9.6, WAMR 2.4.6, Monocypher 4.0.2, MeshCore 1.18.0, RadioLib 7.8.1, Crypto (rweather), base64, M5Unit-NFC, M5UnitUnified, M5Utility und M5HAL als Submodule in `third_party/` |

`main/` ist der Boot; `main/board_papermono.c` verbindet auf dem Gerät die Treiber mit den Diensten (Checkliste: [docs/bringup.md](docs/bringup.md)). Der Boot startet die Dienste, füllt und versiegelt das Gate, meldet die eingebauten Apps bei der Shell an und startet die Shell.

Die Regeln stehen in [layers.conf](layers.conf). [tools/check_layers.py](tools/check_layers.py) prüft Includes, CMake-Abhängigkeiten und per `nm` den Symbolbesitz. Bekannte Verstöße stehen in [layers.baseline](layers.baseline); die Liste darf nur schrumpfen.

## Klonen

LVGL, WAMR, Monocypher, MeshCore, RadioLib, Crypto, base64 und die NFC-Bibliotheken von M5Stack sind Git-Submodule, ebenso die eingebaute MeshCore-App (`apps/app_meshcore`, Repo [mosscode-os/meshcore-app](https://github.com/mosscode-os/meshcore-app)):

```sh
git clone --recurse-submodules https://github.com/mosscode-os/mosscode.git
# oder in einem bestehenden Klon:
git submodule update --init
```

Die LVGL-Konfiguration für Gerät und Host steht in [third_party/lv_conf.h](third_party/lv_conf.h). Code, der `lv_*`-Funktionen aufruft, hält dabei `mc_display_ui_lock()`.

## Bauen

Host (Tests und Boot-Ablauf am PC):

```sh
cmake -S host -B build-host
cmake --build build-host
ctest --test-dir build-host --output-on-failure
./build-host/mc_host_boot
```

Gerät (ESP-IDF 5.5):

```sh
. $IDF_PATH/export.sh
idf.py build
python3 tools/check_layers.py --libs build/esp-idf --nm xtensa-esp32s3-elf-nm
```

Nur die Quellen prüfen: `python3 tools/check_layers.py`.

## Schriften

Die Schriften in `components/mc_fonts` sind aus IBM Plex Sans (Text, 16/20/28 px) und IBM Plex Mono (Zahlen 20/48 px, nur Ziffern für die großen Uhren 72/120 px) mit Umlauten und den LVGL-Symbolen erzeugt und eingecheckt, dazu Symbol-Schriften (Font Awesome, 20/32 px) für die runden Symbole. Die Moos-Grafiken (Uhrkarte, Ruhebildschirm, Bild-Widget) erzeugt `tools/art/gen_art.py` (nur Python-Standardbibliothek) als 1-Bit-Bilder in `components/mc_shell/src/mc_art.c`. Quellen und Lizenzen: [tools/fonts/src](tools/fonts/src/README.md). Neu erzeugen, wenn Größen oder Zeichen sich ändern (braucht Node.js):

```sh
tools/fonts/gen_fonts.sh
```

## WebAssembly-Apps

Store-Apps laufen als WebAssembly in WAMR (schneller Interpreter). Sie werden mit dem [SDK](https://github.com/mosscode-os/sdk) gebaut, importieren nur die Funktionen aus `mosscode.h` und können außerhalb ihres Speichers nichts lesen oder schreiben. Jeder Zeiger wird gegen ihren Speicher geprüft, jeder Aufruf gegen ihre Capabilities, ihr Speicher gegen die Quote aus dem Manifest. Strukturen kopiert der Host byteweise (keine Zeiger darin, gleiches Layout auf wasm32 und im OS); ihre Größen sind Teil des Gate-ABI und auf beiden Seiten mit `_Static_assert` festgehalten. Seit Gate-ABI 0.8 erreichen WebAssembly-Apps auch Frontlicht, Voll-Refresh, Systeminfo, Akku, Wecker und Timer, den Mesh-Knoten und die Funkeinstellungen (lesen), seit 0.12 ein eigenes Bild über den ganzen Bildschirm (Recht `CANVAS`, Tipps als Ereignis, langes Drücken führt immer zum Start) und die Dateien in `assets/` ihres Pakets. Die Sandbox-Tests in `test/wasm` werden mit clang gebaut, wenn es vorhanden ist; `imports.c` prüft jeden Import auf Zeiger und Rechte, `spin.c` dass sich auch eine App ohne OS-Aufrufe beenden lässt (WAMR mit Thread-Manager).

Die Store-Apps haben je ein eigenes Repo: [counter](https://github.com/mosscode-os/counter) (Zähler, die erste), [reader](https://github.com/mosscode-os/reader) (Leser, abgelöst durch die eingebaute App `app_reader`), [radiolog](https://github.com/mosscode-os/radiolog) (Funkbuch, nutzt die Mesh- und Funk-Importe) und [40c3-namebadge](https://github.com/mosscode-os/40c3-namebadge) (Namensschild mit Canvas und Dateien im Paket). Der Demo-Katalog (`test/store/`) enthält von allen vier eine gebaute Kopie.

## Apps auf der SD-Karte

Installierte Apps liegen gepackt auf der microSD: `/sd/apps/<id>/app.spore` (ZIP ohne Kompression mit `app.json` und Modul) und `app.sig` (Ed25519-Signatur über den SHA-256 des Pakets, hex). Beim Boot prüft `mc_pkg` Signatur, Paket und Manifest und meldet die App an; beim Start liest es das Modul neu und vergleicht es mit dem geprüften Hash. Apps mit zu neuem `os_min` erscheinen als „braucht Update“ und starten nicht. Im Entwicklermodus (Einstellungen → Apps) laden auch Pakete ohne gültige Signatur und entpackte Apps (`app.json` + Modul im Ordner).

Das Werkzeug `spore` (`tools/spore`, wird im Host-Build mitgebaut) nutzt denselben Formatcode wie das OS:

```sh
./build-host/spore keygen KEY                  # Schlüsselpaar KEY / KEY.pub (nie ins Repo)
./build-host/spore pack APPDIR                 # -> <id>-<version>.spore
./build-host/spore sign KEY PAKET              # -> PAKET.sig
./build-host/spore index --name N --key KEY --url-base URL --out DIR PAKETE...   # signierter Katalog
./build-host/mc_sim --sd DIR --catalog-key KEY.pub   # Ordner als SD-Karte, Schlüssel vertrauen
```

Das Gerät vertraut den Schlüsseln in [main/mc_catalog_keys.h](main/mc_catalog_keys.h).

## Dateien und Bücher

Apps mit dem Recht `SD` lesen und schreiben in ihrem eigenen Ordner `/sd/data/<id>/` und lesen den gemeinsamen Ordner `/sd/books/` (Gate `mc_gate_fs_*`, im SDK `mc_fs_*`). Pfade außerhalb sind nicht erreichbar. Der Leser aus dem Store zeigt Textdateien aus `/sd/books/` mit dem Widget `MC_UI_PAGE` seitenweise an.

## Store

Die Store-App liest den signierten Katalog `/sd/store/index.json` (+ `index.json.sig`) und zeigt die Apps seitenweise. Mit WLAN lädt sie den Katalog selbst aus dem Netz (Standard: Release von `spores`) und ersetzt den Katalog auf der Karte nur, wenn er korrekt signiert und nicht älter ist; ohne Netz genügt die SD-Karte. Vor dem Installieren stehen die Rechte als Sätze da, kritische zuerst. Installieren kopiert das Paket aus `/sd/store/` nach `/sd/apps/<id>/`, prüft dabei SHA-256 und Signatur und vergleicht `app.json` im Paket mit dem Katalog (`id`, `version`, `caps`). Ein Update behält die alte Version in `.prev/`. Entfernen löscht App, Dateien unter `/sd/data/<id>/` und ihre Einstellungen (außer „Daten behalten“). Ein Katalog, der älter ist als der zuletzt geladene, wird abgelehnt. IDs, die mit `os.` beginnen, gehören dem System.

Den offiziellen Katalog baut [mosscode-os/spores](https://github.com/mosscode-os/spores). Für den Simulator entsteht beim Host-Build ein Demo-Katalog mit dem Zähler in `build-host/demo-sd/` (Schlüssel nur im Build-Ordner):

```sh
./build-host/mc_sim --sd build-host/demo-sd --catalog-key build-host/demo-catalog.key.pub
```

## MeshCore

Das OS ist ein MeshCore-Client (Companion ohne Telefon): `mc_mesh` betreibt einen Knoten aus der MeshCore-Bibliothek (Version companion-v1.18.0) und spricht damit mit allen MeshCore-Geräten und -Repeatern. Standardfunk wie MeshCore EU/UK (schmal): 869,618 MHz, 62,5 kHz, SF8, CR 4/5. Die Identität (Ed25519) entsteht beim ersten Start und bleibt in den Einstellungen, ebenso Name, bis zu 32 Kontakte und die eigenen Kanäle. Der Knoten leitet keine Pakete weiter. Frequenz, Bandbreite, SF und Sendeleistung stehen in den Einstellungen unter „Funk“ (Voreinstellungen EU/UK schmal und Portugal 868, sonst eigene Werte).

Die App „MeshCore“ zeigt Namen und Schlüssel des Geräts, macht es bekannt (Advert), listet Kanäle und Kontakte mit Hops und schreibt direkt (mit Zustellbestätigung) oder in einen Kanal. Neben dem öffentlichen Kanal gibt es drei eigene: `#name` ist der Hashtag-Kanal, den jede MeshCore-App unter diesem Namen findet (Schlüssel = SHA-256 des Namens); `Name Schlüssel` tritt einem privaten Kanal bei; ein Name allein legt einen neuen privaten Kanal mit Zufallsschlüssel an, den die App zum Weitergeben zeigt. Kontakte lassen sich vergessen (sie kommen mit ihrem nächsten Advert wieder). Neue Nachrichten erscheinen als Mitteilung. Apps nutzen den Knoten über das Gate (`mc_gate_mesh_*`, Rechte `LORA_RX` zum Lesen und `LORA_TX` zum Senden, Kanäle und Kontakte ändern); Funkeinstellungen lesen alle (`mc_gate_radio_get`), ändern nur Apps mit `SYSTEM`.

Repeater, Räume und Sensoren lassen sich verwalten wie in der MeshCore-App: anmelden (Passwort oder als Gast), Status abfragen (Akku, Laufzeit, Pakete, Signal), Regionen eines Repeaters abfragen und als Admin Befehle schicken (Konsole). Räume schicken nach dem Anmelden ihre Beiträge; sie erscheinen im Chat des Raums mit ihrem Autor. Jeden Kontakt kann man nach Telemetrie fragen (Cayenne LPP: Akku, Position, Sensoren); der eigene Knoten antwortet mit dem Akku und, wenn „Position mitsenden“ an ist, mit der Position. Ein Bereich (Region) gibt allen Floods den Transport-Code dieser Region mit (Schlüssel aus `#name`, wie MeshCore), damit Repeater mit Regionen sie weitergeben. „Positionen“ listet die Kontakte nach Entfernung und Richtung von der eigenen Position. Identität (mit privatem Schlüssel) und Einstellungen lassen sich als `meshcore-export.json` in den Ordner der App auf der Karte exportieren und von dort importieren; die Datei darf auch nur einen privaten Schlüssel enthalten, wie ihn die MeshCore-App exportiert. Den Schlüssel liest nur das OS, die App sieht ihn nicht.

MeshCore ist für Arduino geschrieben. Statt des Arduino-Kerns bringt `components/mc_meshcore/shim/` die wenigen Typen mit, die die Bibliothek braucht; Zufall kommt aus `mc_random`. Auf dem Gerät steuert RadioLib den SX1262 über seine ESP-IDF-Schicht.

Als Alternative gibt es Meshtastic auf demselben Funkmodul ([docs/meshtastic.md](docs/meshtastic.md), App [meshtastic-app](https://github.com/mosscode-os/meshtastic-app)); es läuft immer nur eines der beiden Netze.

## Simulator

`mc_sim` startet den Boot am PC mit einem SDL2-Fenster (480 × 800, 4 Graustufen) als E-Paper und der Maus als Touch. Die Oberfläche zeichnet LVGL. Das Frontlicht erscheint als warmer Schimmer. Ein farbiger Rahmen zeigt, welchen Refresh der Planer gewählt hat: grün = schneller Teil-Refresh, blau = Teil-Refresh mit Graustufen, rot = Voll-Refresh (mit Flackern). Diese Rahmen gibt es nur im Simulator; Taste `r` schaltet sie aus.

```sh
./build-host/mc_sim            # Maus tippt; Pfeil oben links = zurück; Tasten: 1 Uhr, f Voll-Refresh, r Refresh-Rahmen, s Ruhezustand,
                               # n nächste simulierte NFC-Karte, p simuliertes Telefon liest die nachgeahmte Karte, q Ende
./build-host/mc_sim --demo --sd build-host/demo-sd --catalog-key build-host/demo-catalog.key.pub
                               # vorgegebener Ablauf mit simulierten Taps, installiert den Zähler aus dem Demo-Katalog
./build-host/mc_sim --real-size                  # echte Größe (3,97", 235 ppi)
./build-host/mc_sim --real-size --monitor-ppi 90 # falls SDL die Pixeldichte des Monitors falsch meldet
./build-host/mc_sim --demo --headless --shots DIR   # ohne Fenster, Bilder der Schritte
./build-host/mc_sim --epd-ms 400,2000             # Dauer von Teil- und Voll-Refresh (Standard; Demo: 0,0)
```

Das Panel hat etwa 235 ppi, ein üblicher Monitor 90–110: In 1:1 wirkt das Bild deshalb gut doppelt so groß und gröber als auf dem Gerät. `--scale P` setzt die Fenstergröße in Prozent; skaliert wird geglättet.

Simulatoren auf einem Rechner funken untereinander (UDP-Multicast 239.77.77.77:47777 auf Loopback, mit nachgestellter Sendezeit). `mc_mesh_echo [NAME] [SEKUNDEN]` ist ein Knoten ohne Bildschirm, der sich alle 5 s bekannt macht und jede Direktnachricht mit „Echo: …“ beantwortet; die Demo startet ihn mit.

Braucht SDL2 (`pacman -S sdl2-compat` bzw. `apt install libsdl2-dev`). Ohne SDL2: `cmake -S host -B build-host -DMC_BUILD_SIM=OFF`.

## CI (lokal)

Die CI läuft vorerst nur lokal: [tools/ci.sh](tools/ci.sh) prüft die Schichten, baut und testet auf dem Host (auch mit ASan/UBSan und TSan) und baut die Firmware samt Symbolprüfung. Die Simulator-Demo läuft mit ASan/UBSan und mit TSan nebeneinander, jede auf eigenem simuliertem Funk (`MC_SIM_RADIO_PORT`), parallel zum Firmware-Build; sie wartet nicht feste Zeiten, sondern bis alle Apps auf Ereignisse warten und das Panel fertig ist (rund 2 Minuten insgesamt). Ein Git-Hook startet sie vor jedem Push; ein Push nur von Tags läuft ohne CI. Einmal pro Klon aktivieren:

```sh
git config core.hooksPath .githooks
```

Ohne Firmware-Build: `MC_CI_SKIP_ESP=1 tools/ci.sh`. ESP-IDF wird unter `$IDF_PATH` oder `~/esp/esp-idf` gesucht.

## Lizenz

Ab Version 0.26.0 GPL-3.0-or-later, siehe [LICENSE](LICENSE). Versionen bis 0.25.x sind unter MIT erschienen und bleiben unter MIT nutzbar.

Grund: Der E-Paper-Treiber übernimmt Teile von [GxEPD2](https://github.com/ZinggJM/GxEPD2) (Jean-Marc Zingg, GPL-3.0) in der PaperMono-Fassung, die die Firmware [Launcher](https://github.com/bmorcelli/Launcher) nutzt (`components/mc_drv_ssd1677`).

Store-Apps (WebAssembly) dürfen jede Lizenz haben: Eine Zusatzerlaubnis nach Abschnitt 7 der GPL nimmt Apps aus, die Mosscode nur über die Importe aus `mosscode.h` nutzen, siehe [LICENSE-EXCEPTION](LICENSE-EXCEPTION). Das [SDK](https://github.com/mosscode-os/sdk) bleibt unter MIT. Eingebaute Apps sind Teil der Firmware; die MeshCore-App ([meshcore-app](https://github.com/mosscode-os/meshcore-app)) steht unter MIT und darf so in die GPL-Firmware.

Fremder Code behält seine Lizenz und seinen Copyright-Hinweis: LVGL, MeshCore, RadioLib, base64, Crypto (rweather), M5Unit-NFC, M5UnitUnified, M5Utility, M5HAL (M5Stack) MIT; WAMR Apache-2.0 (mit GPL-3.0 verträglich); Monocypher BSD-2-Clause oder CC0; Registerangaben und Abläufe aus den MIT-Projekten von M5Stack; Schriften und ihre Lizenzen in [tools/fonts/src](tools/fonts/src/README.md). STs NFC-Bibliothek RFAL ist bewusst nicht dabei: Ihre Lizenz (SLA0052) verbietet die Weitergabe unter GPL.
