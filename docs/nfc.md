# NFC in Mosscode (Stand 02.12.2026)

Das PaperMono hat einen ST25R3916 (NFC-Frontend von ST) am System-I2C
(Adresse 0x50, IRQ an GPIO 6, Enable/Reset über M5IOE1 PYG4). Der Chip liest
und beschreibt Karten und Anhänger und kann selbst eine Karte sein
(Kartenemulation). Mosscode nutzt das über:

- Treiber `mc_drv_st25r3916` (L2, C++, nur Gerät) auf **M5Unit-NFC** von M5Stack,
- Dienst `mc_nfc` (L3, C): einziger Besitzer des Chips,
- Bibliothek `mc_ndef` (L0, C): NDEF-Nachrichten lesen und bauen, auch für Apps,
- Gate-ABI 0.19 (Recht `NFC`, C- und WASM-Apps),
- eingebaute App „NFC“ (`os.mosscode.nfc`) und eine NFC-Prüfung im Gerätetest.

Auf echter Hardware ist das alles noch ungetestet (Lieferung ab 16.12.2026,
Checkliste in `bringup.md`, Abschnitt 11).

## Entscheidungen

| Frage | Entscheidung | Grund |
| --- | --- | --- |
| Treiber | **M5Unit-NFC** (MIT) mit M5UnitUnified, M5Utility, M5HAL (MIT), als Submodule in `third_party/`, in die Komponente `mc_drv_st25r3916` gebaut | eigener Treiber von M5Stack für genau diesen Chip, ohne ST-RFAL; kann NFC-A/B/F/V, MIFARE Classic (Crypto1), NDEF, Emulation; ESP-IDF ohne Arduino; von M5 für das PaperMono dokumentiert |
| ST RFAL | **nicht** verwendet | Lizenz SLA0052: Klausel 5 verbietet, die Software unter eine Open-Source-Lizenz (ausdrücklich GPL) zu bringen, Klausel 4 bindet sie an ST-Chips. Mit dem OS unter GPL-3.0 (inkl. GxEPD2-Code) unvereinbar; eine Ausnahme wie `LICENSE-EXCEPTION` geht nicht, weil fremder GPL-Code im OS steckt |
| `heap_caps_*` im M5-Code | `adapter_gpio_v2.cpp` bekommt `src/m5_no_heap_caps.h` per `-include` (→ `malloc`/`free`) | Speicher gehört `mc_mem` (Symbolprüfung); der Puffer wird nur für GPIO-Units angelegt, nie für den I2C-Chip |
| Wer darf was | ein Recht `NFC` für Lesen, Schreiben und Nachahmen | eine Capability gab es schon; der Rechte-Dialog nennt alle drei |
| Gefährliche Blöcke | Schreiben lehnt der Dienst ab: NTAG/Ultralight Seiten 0–3 (UID, Lock-Bytes, Capability Container) und alles nach dem Nutzerspeicher (Dynamic Lock, Konfiguration, Passwort); MIFARE Classic Block 0 und alle Sector Trailer | ein falsches Byte dort sperrt die Karte für immer; dafür gibt es bewusst keinen Weg |
| Kartenemulation | NTAG215 (540 Byte, NDEF bis 491 Byte), zufällige UID mit 0x04 (NXP) bei jedem Start | Telefone lesen NTAG215 ohne App; MIFARE Classic kann der ST25R3916 laut ST nicht nachahmen (Paritätsbits) |
| Emulations-Task | eigener Task des Dienstes mit Priorität 1, ruft den Treiber in Scheiben von 50 ms, schläft nach 20 Scheiben einen Tick | die Bibliothek wartet aktiv auf den Leser; niedrige Priorität hält Anzeige und Apps flüssig |
| Ruhezustand | während der Emulation keiner: der Task meldet alle 3 s Aktivität (`mc_power_activity`) | ein schlafendes Gerät antwortet dem Telefon nicht; die Emulation startet nur auf Wunsch und endet mit der App |
| Feld | nach jedem Aufruf aus | Strom; jeder Aufruf schaltet ein, aktiviert die Karte neu, schaltet aus |

## Dienst (`mc_nfc.h`)

- `mc_nfc_scan(owner, timeout, &tag)`: sucht bis zu 5 s nach einer Karte (NFC-A, dann NFC-V, NFC-B, FeliCa) und merkt sie sich als aktuelle Karte von `owner`. Alle weiteren Aufrufe arbeiten auf ihr; eine andere App bekommt `MC_ERR_INVALID_STATE`.
- `mc_nfc_ndef_read/write`: NDEF-Nachricht ohne TLV (der Treiber packt das TLV ein und aus). Schreiben prüft, dass es eine NDEF-Nachricht ist und auf die Karte passt (`MC_ERR_FULL`); eine leere NTAG/Ultralight wird vorher formatiert.
- `mc_nfc_block_read/write`: einzelne Blöcke (4 Byte bei NTAG/Ultralight und den meisten ISO-15693-Tags, 16 bei MIFARE Classic). Classic braucht einen Schlüssel (NULL = Schlüssel A `FFFFFFFFFFFF`), falscher Schlüssel = `MC_ERR_DENIED`.
- `mc_nfc_emulate_start/stop/status`: eine App zur Zeit; Lesen ist währenddessen gesperrt. `mc_nfc_release(owner)` beim App-Ende (über das Gate) beendet ihre Emulation.
- Unterstützt: NTAG21x und MIFARE Ultralight (NDEF Typ 2), MIFARE Classic (Blöcke; NDEF nur, wenn M5Unit-NFC es für die Karte meldet), ISO-DEP/Typ 4 (NDEF, wenn die Bibliothek es unterstützt), ISO 15693 (NDEF Typ 5, Blöcke). NFC-B und FeliCa werden erkannt (Typ, ID), mehr nicht.

## Gate (ABI 0.19)

`mc_gate_nfc_status`, `_scan`, `_ndef_read`, `_ndef_write`, `_block_read`, `_block_write`, `_emulate`, `_emulate_stop`, alle mit Recht `NFC`; dieselben Funktionen als WASM-Importe `mc_nfc_*`. Strukturen mit fester Größe (48/8/8 Byte), im SDK-Header mit `_Static_assert` geprüft.

## App „NFC“

Start mit drei Wegen:

- **Karte lesen:** Typ, UID, Technik, Speicher, dann der Inhalt (Text, Link, Kontakt, andere Datensätze). Ein Link öffnet sich als QR-Code für die Kamera eines Telefons. „Speicher ansehen“ zeigt die Blöcke in Seiten zu 16 (Hex und lesbare Zeichen), geschützte mit Schloss; ein Block lässt sich als Hex überschreiben (zweimal tippen). Bei MIFARE Classic gibt es ein Feld für den Schlüssel und die Wahl A/B.
- **Auf Karte schreiben:** Text (mit der Sprache des Geräts), Link oder Kontakt (vCard 3.0: Name, Telefon, E-Mail), danach Karte anhalten. „Karte leeren“ schreibt einen leeren Datensatz.
- **Karte nachahmen:** dasselbe Formular; das Gerät ist dann ein NTAG215, den ein Telefon liest. Die App zeigt, ob gerade gelesen wird und wie oft. Endet mit „Beenden“ oder wenn die App geschlossen wird.

Das Formular merkt sich den letzten Inhalt (Key/Value-Speicher der App).

## Simulator

`sim/sim_nfc.c` simuliert drei Karten: NTAG215 mit Text und Link, MIFARE Classic 1K (Sektor 15 mit eigenem Schlüssel `4D4F53534344`), ICODE SLIX (formatiert, leer). Taste `n` legt die nächste Karte auf (und zuletzt keine), `p` lässt ein simuliertes Telefon die nachgeahmte Karte lesen. Die Demo prüft Lesen, QR-Code, Speicher, geschützte Blöcke, den fremden Schlüssel, Schreiben und Zurücklesen, Kontakt-Emulation und die NFC-Zeile im Gerätetest (Bilder 72–80).

## Offen

- Alles auf dem Gerät prüfen (`bringup.md`, Abschnitt 11): I2C-Adresse, Enable-Pin, IRQ, Reichweite, die Umschaltung zwischen Leser und Emulation (`config.emulation` zur Laufzeit) und ob die Antwortzeiten der Emulation reichen.
- Stromaufnahme messen (Feld an beim Suchen, Emulation mit aktivem Warten).
- SDK: Hilfsfunktionen für NDEF (wie `mc_ndef`) für WASM-Apps.
