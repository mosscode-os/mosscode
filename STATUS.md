# STATUS – mosscode (OS)

## Aktueller Stand
- Version 0.1.0, Welle 0 (host-only) begonnen.
- ESP-IDF-Projekt für ESP32-S3 baut (IDF 5.5.3), Partitionen wie im Plan (storage 8000 KiB).
- Schichtregeln in `layers.conf`, Prüfskript `tools/check_layers.py` mit Tests; Repo ist ohne Verstöße.
- Gate-Skelett: Capabilities, App-Kontext, Ops-Tabelle, Quoten, Ablehnung mit Logzeile.
- Dienste: `mc_mem` (Quoten, Freigabe beim App-Ende), `mc_tasks` (Task-Buch mit Owner), `mc_settings` (NVS bzw. In-Memory).
- Beispiel-App `app_hello`, Host-Tests grün (auch mit ASan/UBSan/TSan).
- Display-Dienst `mc_display` mit Refresh-Planer (fast/gray/full, Voll-Refresh nach 10 Teil-Refreshs oder ab 60 % Fläche).
- SDL2-Simulator `mc_sim` zeigt die Refresh-Arten farbig an.
- CI nur lokal: `tools/ci.sh`, läuft per Pre-Push-Hook (`.githooks/pre-push`).

## Offene Aufgaben (Welle 0)
- LVGL einbinden (neue Abhängigkeit), Flush über `mc_display`, `mc_display` als Owner des LVGL-Locks.
- Gate-Op für Voll-Refresh mit Capability `EPD_REFRESH`.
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
- CI vorerst nur lokal per Pre-Push-Hook, kein GitHub-Workflow.

## Bekannte Probleme
- PSRAM-Modus (Octal) und Pins sind noch nicht auf echter Hardware geprüft; `SPIRAM_IGNORE_NOTFOUND` ist an.
- `mc_tasks` legt Stacks im internen SRAM an; PSRAM-Stacks für App-Tasks folgen.
