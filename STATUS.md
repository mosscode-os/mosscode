# STATUS – mosscode (OS)

## Aktueller Stand
- Version 0.20.0. Welle 0 fertig, Teile von Welle 2 (Notify, Shell, App-UI, Uhr, Einstellungen, Energie, Wecker), Welle 3 (MeshCore) und Welle 5 (Apps von SD, Store ohne Download) host-only vorgezogen. Gate-ABI 0.8.
- MeshCore: Bibliothek companion-v1.18.0 als `mc_meshcore` (L0) ohne Arduino-Kern (Shim für Print/Stream/Serial, RNG über `mc_random`), mit rweather Crypto und base64. Funkdienst `mc_radio` (L3: Einstellungen gespeichert, Standard EU/UK schmal, Sendezeit nach Semtech-Formel, Statistik). Mesh-Dienst `mc_mesh` (L3, C++): ein BaseChatMesh-Knoten, Identität/Name/Kontakte in den Einstellungen, 40 Nachrichten im Verlauf, Zustellbestätigung mit Frist, öffentlicher Kanal, Mitteilung bei neuer Nachricht, kein Weiterleiten. Kanäle: öffentlicher Kanal in Slot 0, drei eigene (Hashtag-Kanal `#name` mit Schlüssel aus SHA-256 des Namens, privat mit Base64-Schlüssel oder Zufallsschlüssel), gespeichert; Nachrichten tragen den Slot, entfernte Kanäle verstecken ihre Nachrichten. Kontakte vergessen. Gate `mesh_info/contact/message/channel` (LORA_RX), `mesh_send/send_channel/advert/set_name/contact_remove/channel_add/channel_remove` (LORA_TX), `radio_get` (frei), `radio_set` (SYSTEM). App „Nachrichten“ (`os.mosscode.messages`, 0.2.0) mit Kanälen und Entfernen per Doppeltipp; Einstellungen-Abschnitt „Funk“ (Voreinstellungen, eigene Werte „MHz kHz SF“, Sendeleistung, Empfangsstatistik). Gerät: Treiber `mc_drv_sx1262` (L2, RadioLib 7.8.1 mit ESP-IDF-HAL, SPI3) – ungetestet. Simulator: Funk per UDP-Multicast zwischen Prozessen, Partner `mc_mesh_echo`; Host-Test mit zwei Knoten.
- Wecker und Timer: Dienst `mc_alarm` (L3): bis zu 4 Weckzeiten (Wochentags-Maske, gespeichert) und ein Countdown. Fällig: Hinweis der Shell zum Wegtippen, Mitteilung im Namen der Uhr, Summer (Gerät: LEDC-PWM an GPIO 42, 2,7 kHz im 0,4-s-Takt, ungetestet); hört nach 60 s auf. Weckt das Gerät aus dem Ruhezustand (Power-Dienst schläft nur bis zum nächsten Alarm). Gate `alarm_get/set`, `timer_start/stop/left` (NOTIFY). Uhr-App mit Abschnitten Timer (1/5/10/30 min, zeigt die Endzeit statt herunterzuzählen) und Wecker (Eingabe per Tastatur, antippen schaltet).
- Nach dem Aufwecken wird nur die Berührung ignoriert, die schon besteht oder in den ersten 300 ms beginnt.
- Dateien für Apps (Gate `fs_read/size/list/write/remove`, Recht `SD`, auch als WASM-Importe): eigener Ordner `/sd/data/<id>/`, gemeinsamer Bücherordner `/sd/books/` nur lesend (`mc_fs_app_*`). Dateinamen dürfen jetzt Leerzeichen und UTF-8 enthalten (nicht `/ \ : * ? " < > |`).
- Widget `MC_UI_PAGE`: Text füllt den Rest der Seite, zeigt nur ganze Zeilen und meldet die sichtbaren Bytes (gleicher Zeilenumbruch wie LVGL); Tipp liefert die x-Position; `ui_set_value` wählt die Schriftgröße (20 oder 28 px). Leser (1.1.0, große Schrift als Standard) (`org.mosscode.reader`, SDK-Beispiel) im Demo-Katalog, mit Beispielbuch `test/books/Vom Moos.txt`.
- Energie: Dienst `mc_power` (L3): Ruhezustand nach Untätigkeit (Standard 2 min, 1/2/5/15 min oder nie, gespeichert) oder auf Wunsch; Ruhebildschirm der Shell (Uhrzeit, Datum, Akku), Frontlicht aus, Aufwecken per Touch oder Taste, der Weck-Tipp wird verschluckt. Akku in der Statusleiste. Gerät: Light Sleep mit GPIO-Wecken (Touch-INT, Tasten), Akkuspannung vom M5PM1 – ungetestet. Simulator: Taste `s`, Klick weckt. Gate `power_info` (frei), `power_set_idle`/`power_sleep` (SYSTEM); Einstellungen-Abschnitt „Energie“.
- Store: Store-App (`apps/app_store`, Capability `INSTALL`) mit Katalog, Details, Rechte-Dialog (kritische Rechte zuerst), „Meine Apps“, Installieren, Aktualisieren (alte Version in `.prev/`), Entfernen (mit Daten und Einstellungen, `mc_settings_erase_owner`). Katalog `/sd/store/index.json` signiert, älterer Katalog abgelehnt, Paket gegen Hash, Signatur und `app.json` geprüft. IDs `os.*` sind für das System reserviert. Gate: `store_load/entry/installed/install/remove`.
- Der Zähler ist nicht mehr eingebettet, sondern die erste Store-App (`org.mosscode.counter`). Host-Build erzeugt einen Demo-Katalog in `build-host/demo-sd/`; die Simulator-Demo installiert daraus.
- Apps von der SD-Karte: Dateisystem-Dienst `mc_fs` (L3, Pfade `/sd/...`, nur `[A-Za-z0-9._-]`, kein `..`; Gerät: SDMMC 4 Bit, FAT mit langen Namen; Host: Ordner), Paketformat `mc_spore` (L0: ZIP ohne Kompression, `app.json`, Katalog), `mc_crypto` (L0: SHA-256, Ed25519 über Monocypher 4.0.2), strenger JSON-Leser in `mc_base`. Paketdienst `mc_pkg` (L5) prüft beim Boot `/sd/apps/<id>/app.spore` + `app.sig`, meldet Apps über Hooks bei WASM-Host und Shell an, vergleicht beim Start den Modul-Hash. Entwicklermodus in den Einstellungen (Gate `devmode_get/set`, SYSTEM). Shell und WASM-Host können Apps wieder abmelden; Launcher baut sich neu auf.
- Werkzeug `spore` (`tools/spore`): keygen, pack, sign, verify, index, info. Simulator: `--sd DIR`, `--catalog-key FILE`.
- ESP-IDF-Projekt für ESP32-S3 baut (IDF 5.5.3), Partitionen wie im Plan (storage 8000 KiB).
- Schichtregeln in `layers.conf`, Prüfskript `tools/check_layers.py` mit Tests; Repo ist ohne Verstöße.
- Gate-Skelett: Capabilities, App-Kontext, Ops-Tabelle, Quoten, Ablehnung mit Logzeile; Voll-Refresh nur mit `EPD_REFRESH`.
- Dienste: `mc_mem` (Quoten, Freigabe beim App-Ende), `mc_tasks` (Task-Buch mit Owner), `mc_settings` (NVS bzw. In-Memory).
- Beispiel-App `app_hello`, Host-Tests grün (auch mit ASan/UBSan/TSan).
- Notify-Dienst `mc_notify` (letzte 16 Mitteilungen, ungelesen-Zähler, ein Listener).
- Shell `mc_shell`: eingebaute Apps anmelden, starten, in den Vordergrund holen und beenden (`MC_UI_EV_QUIT`), Statusleiste mit Zurück-Pfeil und Glocke, Startbildschirm mit App-Liste und letzten Mitteilungen.
- App-UI im Gate: Widget-Baum über IDs (Text, Überschrift, Button, Schalter, Liste, Listeneintrag, Fortschritt), Ereignisse per Warteschlange (`mc_gate_ui_next_event`). Nur die Vordergrund-App ist sichtbar.
- Schriften `mc_fonts`: IBM Plex Sans Medium 20/28 px (Text) und IBM Plex Mono Medium 20/48 px (Statusleiste, Uhr, Kachel-Symbole), mit Umlauten, ß, €, typografischen Zeichen und den LVGL-Symbolen; erzeugt mit `tools/fonts/gen_fonts.sh`.
- Mosscode-Theme auf Basis des Mono-Themes: Flächen statt Rahmen (Hellgrau = Panel-Stufe 2), gedrückt schwarz mit weißer Schrift, Regler/Balken als Spur, Listen nur mit Trennlinien.
- Startbildschirm als Kachel-Raster mit Symbolen (`icon` im Manifest), Uhrzeit in der Statusleiste.
- Dienste `mc_clock` (Laufzeit, Ortszeit Europe/Berlin; Gerät: unbekannt bis RTC/NTP) und `mc_frontlight` (an/aus, 1..100 %, gespeichert; Backend vom Board).
- Gate: `time_local`, `frontlight_set/get` (FRONTLIGHT), `sysinfo` (SYSTEM); Widgets Regler und große Anzeige.
- Apps: Uhr (Minuten- oder Sekundentakt), Hallo, Notizen (Eingabe über OS-Tastatur, Abhaken, gespeichert), Einstellungen (Frontlicht, Bildschirm neu aufbauen, Systeminfo).
- WebAssembly-Apps: `mc_wasm` (L5) mit WAMR 2.4.6 (Submodul, schneller Interpreter, kein AOT/WASI). Importe aus Modul `env` werden auf das Gate abgebildet; Zeiger geprüft (ungültig → `MC_ERR_INVALID_ARG`, kein Absturz), Speicher der Laufzeit über `mc_mem` (Quote `os.wasm`), linearer Speicher gegen die PSRAM-Quote der App geprüft. Sandbox-Tests (Zeiger, Rechte, Trap, Speicher, defektes Modul).
- App-Lebenszyklus (Welle 4 vorgezogen): `mc_shell_stop` mit Frist (3 s); WASM-Apps werden danach beendet (`mc_wasm_terminate`), C-Apps gemeldet. Absturzbuch `mc_crash` (Boot-Zähler, letzte 2 Abstürze je App); 2 Abstürze in 3 Boots = abgesicherter Modus (kein Hintergrund). WASM-Trap oder erzwungenes Ende = Absturz; auf dem Gerät Zuordnung über den Core Dump beim nächsten Boot.
- Welle-1-Vorbereitung: `mc_board` (Pins, I2C-Bus) und Treiber für SSD1677 (OTP-Waveforms nach M5-Beispiel, Teil-Refresh s/w mit Punktraster, Voll-Refresh 4 Graustufen), FT6336G, RX8130, M5IOE1, M5PM1; Board-Verdrahtung in `main/board_papermono.c`, UI-Task. Bauen ohne Warnung, **ungetestet** – Checkliste `docs/bringup.md`.
- Refresh-Planer kennt `partial_gray` des Panels; PaperMono und Simulator: Teilaktualisierung nur s/w, Grau als 2×2-Punktraster bis zum nächsten Voll-Refresh.
- Eingabefeld (`MC_UI_INPUT`, max. 80 Zeichen, Puffer `MC_UI_INPUT_BUF`) und `ui_get_text`; OS-Tastatur der Shell mit deutscher QWERTZ-Belegung (ä, ö, ü, ß), ohne Cursor-Blinken und ohne Tasten-Popups (weniger Refreshs).
- Boot bekommt eine Board-Beschreibung (`mc_board_t`: Panel, Frontlicht); der Simulator zeigt das Frontlicht als warmen Schimmer. Die Demo bedient alle Apps per simulierten Taps.
- Refresh-Task `epd` (`mc_display_refresh_start_task`, startet im Boot): Flush kopiert das Bild und kehrt sofort zurück, der Task aktualisiert das Panel; Änderungen während eines Refreshs werden zu einem zusammengefasst. Simulator stellt die Dauer nach (`--epd-ms`, Standard 400/2000 ms, Demo 0).
- Display-Dienst `mc_display` mit Refresh-Planer (fast/gray/full, Voll-Refresh nach 10 Teil-Refreshs oder ab 60 % Fläche).
- LVGL 9.6.0 (Submodul) im Display-Dienst: L8-Rendering, Reduktion auf 4 Graustufen, Mono-Theme, Montserrat 20, Heap über `mc_mem` (Quote, PSRAM), UI-Lock.
- SDL2-Simulator `mc_sim` mit LVGL-Oberfläche und Maus als Touch, zeigt die Refresh-Arten farbig an.
- CI nur lokal: `tools/ci.sh`, läuft per Pre-Push-Hook (`.githooks/pre-push`).

## Offene Aufgaben
- MeshCore: Verlauf speichern, Weiterlaufen im Ruhezustand (nach Strommessung), Import einer vorhandenen MeshCore-Identität, Hashtag-Kanäle in der Demo (OS-Tastatur hat `#` erst auf der Symbolebene).
- Store: Download von Katalog und Paketen (braucht WLAN/NET, Welle 2), Suche, Kategorien, Rollback auf `.prev` anbieten.
- WASM-Importe für Energie ändern (`power_set_idle/sleep`), Funk ändern, Entwicklermodus und Store (alle SYSTEM/INSTALL, für Store-Apps bisher nicht nötig).
- Leser: EPUB, Seitenzahlen; Bücherliste blättern (zeigt bis zu 10).
- Wecker: Wochentage in der Uhr-App wählbar (der Dienst kann es schon), Schlummern.
- Speicherquote für den Datenordner einer App.
- Flash-Volume (LittleFS auf `storage`) in `mc_fs`; braucht die Komponente `joltwallet/littlefs` (neue Abhängigkeit).
- SD-Karte im laufenden Betrieb wechseln (TF_DET), bisher nur beim Boot.
- Restliche Widgets aus dem Widget-Satz v1: Bild, Tab-Leiste; mehrzeiliges Eingabefeld.
- WASM-Endlosschleifen ohne OS-Aufruf lassen sich noch nicht beenden (WAMR prüft das Ende-Flag nur nach Aufrufen); Lösung: Instruktionslimit oder Thread-Manager von WAMR.
- Pausieren statt Beenden für Apps ohne BACKGROUND (Welle 4).
- Uhrzeit auf dem Gerät stellen: RTC-Treiber RX8130 (Welle 1), NTP über WLAN (Welle 2).
- Einstellungs-App, WLAN-Setup, OTA (Welle 2).
- Refresh-Profil `text`: geglättete Schrift erzeugt Graustufen, daher wählt der Planer bei LVGL-Text fast immer den Teil-Refresh mit Graustufen. Mit echtem Panel abstimmen (1-Bit-Ausgabe für `text`, Dithering).
- UI-Task auf dem Gerät (ruft `mc_display_ui_step()`), sobald es ein Panel gibt.
- Notify-Dienst statt Log-Platzhalter in `main/boot.c`.

## Entscheidungen
- Komponenten-Präfix `mc_`; Apps unter `apps/`, eine Komponente pro App.
- Eine Code-Basis für Gerät und Host: jede Komponente hat `port_esp.c` und `port_host.c`, die CMakeLists unterscheidet per `ESP_PLATFORM`.
- Gate trennt App-API (`mc_gate.h`) und OS-Seite (`mc_gate_os.h`); Apps dürfen nur `mc_gate.h`, `mc_caps.h`, `mc_base.h` einbinden.
- Gate wird einmal beim Boot gefüllt und versiegelt; fehlende Ops liefern `MC_ERR_NOT_SUPPORTED`.
- NVS-Namespace pro Owner: `m` + FNV-1a-Hash der App-ID (NVS erlaubt nur 15 Zeichen).
- Schichtregel: L3-Dienste dürfen sich gegenseitig nutzen, sonst nur nach unten.
- Display-Panel wird beim Boot eingesteckt (`mc_boot(panel)`): Simulator jetzt, E-Paper-Treiber ab Welle 1; ohne Panel läuft das OS ohne Anzeige.
- SDL2 als Abhängigkeit nur für den Simulator (abschaltbar mit `MC_BUILD_SIM=OFF`).
- LVGL als Submodul (fester Tag v9.6.0) statt Component Manager: eine Quelle für Gerät und Host, eine `lv_conf.h` für beide (`CONFIG_LV_CONF_SKIP=n`).
- LVGL-Setup, Timer und Rendering gehören `mc_display` (Besitzregeln in `layers.conf`); Widgets dürfen andere unter dem UI-Lock anlegen.
- CI vorerst nur lokal per Pre-Push-Hook, kein GitHub-Workflow.
- WASM-Apps ohne libc und ohne WASI: Das SDK bringt eine Mini-Laufzeit mit, Bauen braucht nur clang + wasm-ld. Ein 64-KiB-Speicherblock pro App, kein App-Heap.
- Ungültige Zeiger einer WASM-App führen zu einem Fehlercode, nicht zum Abbruch; Strings und Puffer, die WAMR selbst prüft (`$`, `*~`), führen bei Verstoß zum Abbruch der App.
- App-Liste (Registry der eingebauten Apps) liegt in der Shell (L5), nicht wie im Plan in L3: sie braucht Manifest und App-Kontext aus dem Gate (L4). Für Store-Apps später ggf. ein L3-Dienst für installierte Pakete.
- App-UI: Widgets über IDs statt LVGL-Zeigern (passt für WASM), Ereignisse holt die App aus einer Warteschlange statt per Callback (einfacher für eigene Tasks und WASM). Die Shell stellt die UI-Ops als Callbacks im Gate bereit (nach oben nur über registrierte Callbacks).
- Kontexte, die nicht über die Shell gestartet wurden, haben keine Seite: UI-Ops liefern `MC_ERR_NOT_SUPPORTED` wie ohne Display.
- Zurück-Pfeil: Apps ohne `BACKGROUND` (oder im abgesicherten Modus) bekommen `MC_UI_EV_QUIT` mit Frist, mit `BACKGROUND` nur `MC_UI_EV_BACKGROUND`.
- C-Apps werden nie hart beendet (könnten Sperren halten); nur WASM-Apps.
- Schriftwahl IBM Plex (Sans + Mono): technisch, passt zu Funk/Morse, gut lesbar bei 4 Graustufen; Vergleich mit 9 Kandidatinnen in `screenshots/schriften-vergleich.png` (außerhalb des Repos). „Plex“ ist Reserved Font Name, daher heißen die umgewandelten Schriften `mc_font_*`.
- Schriften werden mit `lv_font_conv` (Node.js, per npx) einmalig erzeugt und als C-Dateien eingecheckt; der Build braucht kein Node.js. Quellschriften liegen mit Lizenzhinweis (OFL) in `tools/fonts/src`.
- Textschrift wird am Bildschirm gesetzt und vererbt, weil das Mono-Theme seine Schrift nicht auf alle Widgets anwendet.
- Listen als Flex-Spalte aus Buttons, weil `lv_list` in LVGL 9.6 veraltet ist.
- Shell aktualisiert die Oberfläche nur im UI-Thread: Listener setzen ein Flag, ein LVGL-Timer (250 ms) übernimmt. So gibt es keinen Deadlock auf der UI-Sperre.

- Pakete bleiben gepackt auf der SD-Karte (`app.spore`), statt wie im Plan entpackt zu werden: Das Modul liegt unkomprimiert am Stück im ZIP, Signatur und Inhalt bleiben so prüfbar.
- Signaturen (Pakete und Katalog) sind Ed25519 über den SHA-256 der Datei, als Hex-Text.
- Monocypher statt mbedTLS: mbedTLS im ESP-IDF kann kein Ed25519.
- Strenger eigener JSON-Leser statt cJSON: keine doppelten Schlüssel, kein ungültiges UTF-8, keine Escapes in Schlüsseln, Tiefe begrenzt; eine Quelle für Gerät und Host.
- Das `spore`-Werkzeug liegt im OS-Repo (nicht im SDK), weil es denselben Formatcode nutzt wie das Gerät.
- Der geheime Schlüssel des offiziellen Katalogs liegt nur außerhalb der Repos; das Gerät vertraut dem öffentlichen Schlüssel in `main/mc_catalog_keys.h`.
- Pakete liegen im Store-Ordner neben dem Katalog (letzter Teil der URL), bis es einen Download gibt.
- Neue Capability `INSTALL` für den Store statt `SYSTEM`: Installieren ist ein eigenes, kritisches Recht.
- WASM-Importe (Gate-ABI 0.8) kopieren Strukturen byteweise statt Feld für Feld: keine Zeiger, gleiche Ausrichtung auf wasm32, ESP32-S3 und Host. Größen sind ABI und auf beiden Seiten per `_Static_assert` festgelegt; Bools aus App-Speicher werden normalisiert.
- WASM-Apps bekommen mindestens 16 KiB Task-Stack (Interpreter), unabhängig von `stack_kib` im Manifest.
- L0-Helfer dürfen sich gegenseitig nutzen (`same_layer = 0 3`), z. B. `mc_spore` → `mc_crypto`.

- Im Ruhezustand stehen alle Tasks still, auch Hintergrund-Apps. Ob Hintergrund-Apps (MeshCore) das Gerät wach halten oder periodisch wecken dürfen, entscheiden wir nach den Strommessungen.
- Light Sleep statt Deep Sleep: Apps laufen nach dem Aufwecken weiter, ohne Neustart.
- Wecker brauchen das Recht NOTIFY (kein eigenes Recht): Sie melden sich über eine Mitteilung.
- MeshCore ohne Arduino-Kern: Nur Kern und Chat-Logik werden gebaut, ein kleiner Shim ersetzt Arduino; so bleibt ESP-IDF allein zuständig für Tasks, Speicher und Treiber. RadioLib nutzt seine eigene ESP-IDF-Schicht.
- Funk-Voreinstellungen nur aus den MeshCore-Quellen (EU/UK schmal, Portugal 868); die übrigen verteilt MeshCore über einen Server, daher eigene Werte statt geratener Voreinstellungen.
- Kanäle über feste Slots (MeshCore `setChannel`), damit eine Nachricht ihren Kanal behält, auch wenn andere entfernt werden.
- Der Mesh-Knoten läuft im OS (nicht als App): eine Identität fürs Gerät, Apps teilen ihn über das Gate. Listener werden unter der Sperre des Dienstes aufgerufen; wer darin senden will, merkt es sich und sendet später.
- Fremdcode wird ohne Warnungen gebaut (`-w`, Header als SYSTEM); für MeshCores Ed25519 ist die UBSan-Prüfung `shift-base` aus (Linksschieben negativer Werte, von GCC definiert). `ED25519_NO_SEED`: der Seed kommt aus `mc_random`, nicht aus `/dev/urandom`.
- Der Timer zeigt die Uhrzeit, zu der er endet, statt jede Sekunde herunterzuzählen: jede Änderung kostet einen E-Paper-Refresh.

## Bekannte Probleme
- LoRa auf dem Gerät ungetestet: TCXO, Antennenschalter und DIO2 als RF-Schalter sind Annahmen (`docs/bringup.md`, Schritt 10).
- Gerätetreiber ungetestet: Ausrichtung des E-Papers (flip_x/flip_y/gray_flip_y), Touch-Achsen, aus der flachen PinMap erschlossene IOE-Pins.
- PSRAM-Modus (Octal) und Pins sind noch nicht auf echter Hardware geprüft; `SPIRAM_IGNORE_NOTFOUND` ist an.
- `mc_tasks` legt Stacks im internen SRAM an; PSRAM-Stacks für App-Tasks folgen.
