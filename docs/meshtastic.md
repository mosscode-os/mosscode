# Meshtastic in Mosscode (Stand 01.12.2026)

Meshtastic läuft als Alternative zu MeshCore auf demselben Funkmodul: Dienst
`mc_mtastic` (L3, C) und die eingebaute App `os.mosscode.meshtastic` (Repo
`meshtastic-app`, Submodul `apps/app_meshtastic`). Es läuft immer nur eines
der beiden Netze. Meshtastic ist ab Werk nicht installiert; wer es im Store
unter „Eingebaut“ installiert, ersetzt damit MeshCore (dessen Daten bleiben
erhalten, Zurückwechseln geht genauso).

## Entscheidungen

| Frage | Entscheidung | Grund |
| --- | --- | --- |
| Firmware portieren oder selbst schreiben? | **Eigene Umsetzung** des Client-Teils in C | Die Firmware hängt an Arduino, vielen Modulen und eigener Speicherverwaltung; wir brauchen nur Client-Funktionen. Lizenz wäre kein Hindernis (GPL-3.0 wie das OS). |
| Protobuf | **Eigener kleiner Kodierer/Dekodierer** (`src/mt_wire.c`) | keine neue Abhängigkeit; nur die Felder unten |
| Krypto | AES-128/256 (nur Vorwärtsrichtung), CTR und CCM neu in `mc_crypto` (`src/mc_aes.c`); X25519 aus Monocypher (schon da) | keine neue Abhängigkeit; geprüft mit FIPS-197-, SP-800-38A/C-, RFC-3610-, RFC-7748-Vektoren und den Vektoren der Firmware |
| Funkeinstellungen | `mc_radio_use()`: Meshtastic setzt den Funk, ohne MeshCores gespeicherte Einstellungen zu überschreiben; `mc_radio_config_t` hat ein Sync-Word | beim Zurückwechseln ist MeshCore unverändert; die Einstellungen-App zeigt „Den Funk stellt gerade die Meshtastic-App ein“ |
| Wechsel MeshCore ↔ Meshtastic | optionale eingebaute Apps mit Flag `radio` in `main/boot.c`: Installieren der einen entfernt die andere (Daten bleiben) | vorhandener Mechanismus; ein Funk, ein Nutzer |
| Knotennummer | zufällig (nicht 0–3, nicht Broadcast, letztes Byte weder 0 noch 0xFF) | Privatsphäre; die Firmware nimmt die MAC, Kollisionen löst das Netz |
| Direktnachrichten | nur mit PKI (X25519) | die Firmware verwirft seit 2.5 Text-DMs ohne PKI („legacy DM“); ohne bekannten Schlüssel fragt der Dienst die Knoteninfo an und meldet `MC_ERR_NOT_FOUND` |
| Speicher | Knoten und Nachrichten in PSRAM, auf der SD-Karte unter `/sd/mtastic/` (`nodes.bin`, `log.bin`); Identität, Einstellungen, Kanäle im NVS | NVS hat nur 24 KiB; ohne Karte leben Knoten und Nachrichten nur im RAM |
| Position | von Hand (kein GPS), volle Genauigkeit, nur wenn „Position mitsenden“ an ist | der Nutzer bestimmt die Genauigkeit über das, was er einträgt |

## Was der Dienst kann

- **Funk:** Region EU_868 (869,4–869,65 MHz, 10 % Sendezeit, 27 dBm), Voreinstellungen LongSlow, LongMod, LongFast (Standard), MediumSlow, MediumFast, ShortSlow, ShortFast. Frequenz wie die Firmware: djb2 des Namens des Hauptkanals (leer = Name der Voreinstellung) modulo Zahl der Plätze im Band; LongFast liegt auf 869,525 MHz. Sync-Word 0x2B, Präambel 16.
- **Kanäle:** 4 Plätze, Platz 0 Hauptkanal (Standard: Name leer, PSK `AQ==` = Standardschlüssel, Kanal-Hash 0x08). Neue Kanäle mit zufälligem 256-Bit-Schlüssel (`mc_mt_channel_new`), Teilen als Link `https://meshtastic.org/e/#…` (ChannelSet mit LoRa-Einstellungen, URL-sicheres Base64 ohne `=`), Übernehmen aus solchen Links (nur die Kanäle, nicht die Funkeinstellungen). Mitteilungen je Kanal: alle, nur Erwähnungen, keine.
- **Knoten:** bis 80 (der älteste Nicht-Favorit fällt raus), mit Namen, Gerät, Rolle, Schlüssel, Signal (SNR, RSSI, Sprünge), Position, Akku/Spannung/Laufzeit/Kanalbelegung. Favorit, stumm, ignorieren, vergessen. Ein neuer Schlüssel für einen bekannten Knoten wird nicht übernommen (erst nach „Vergessen“).
- **Nachrichten:** bis 200, Kanal und direkt, Zustände gesendet → zugestellt (DM, ACK vom Empfänger) bzw. weitergegeben (Kanal, jemand hat sie weitergesendet = implizites ACK) oder nicht zugestellt (mit Grund aus `Routing.Error`). Bis 3 Sendungen, Wartezeit wie die Firmware (`2·Sendezeit + (2^CWmin + 2·CWmax + 2^5)·Slot + 4,5 s`). Erwähnung über `@Kurzname` oder den langen Namen.
- **Antworten:** ACK auf DMs (immer über den Kanal, nie PKI; Sprünge nach `getHopLimitForResponse`), NodeInfo auf `want_response`, Position (falls geteilt), Telemetrie, Traceroute. NAK `NO_CHANNEL` bzw. `PKI_UNKNOWN_PUBKEY` für unlesbare Pakete an uns.
- **Bekanntmachen:** NodeInfo 5 s nach dem Start, dann alle 3 h (einstellbar 1/3/6/12 h oder aus), mit Position (falls geteilt) und Akku-Telemetrie. Einem neu gehörten Knoten schickt der Dienst die eigene NodeInfo mit `want_response`.
- **Weiterleiten (Rolle CLIENT, abschaltbar = CLIENT_MUTE):** Duplikate über (from, id) für 10 min; Pakete anderer mit Sprüngen übrig nach `2·CWmax·Slot + random(2^CW)·Slot` (CW aus dem SNR, schwaches Signal früher), abbrechen, wenn jemand anderes schneller war; `hop_limit − 1`, `relay_node` = eigenes letztes Byte; Pakete mit `next_hop` nur, wenn wir gemeint sind. Traceroutes trägt der Dienst beim Weiterleiten ein (Knoten und SNR), wie die Firmware. Über 90 % der Sendezeit wird nicht mehr weitergeleitet; eigene Pakete warten, bis wieder Sendezeit frei ist.
- **Traceroute:** Hin- und Rückweg mit SNR je Sprung, unbekannte Sprünge als `?`, Zeitlimit 60 s.

## Protokoll (geprüft im Quelltext, `meshtastic/firmware` master 6d41e27, `meshtastic/protobufs` 1a7bec1)

- **Paket:** 16 Byte Kopf (`to`, `from`, `id` u32 LE, `flags` mit hop_limit 0x07, want_ack 0x08, via_mqtt 0x10, hop_start 0xE0, `channel` = Kanal-Hash bzw. 0 bei PKI, `next_hop`, `relay_node`), dann höchstens 239 Byte verschlüsselte `Data`.
- **Kanal:** AES-CTR (128/256), Nonce `id` u64 LE | `from` u32 LE | 4 Byte Zähler ab 0. Kurz-PSK n = Standardschlüssel mit letztem Byte + n − 1, 0 = unverschlüsselt; kurze Schlüssel werden mit Nullen aufgefüllt; ein weiterer Kanal ohne Schlüssel nimmt den des Hauptkanals. Hash = XOR der Namensbytes XOR XOR der Schlüsselbytes.
- **PKI:** Schlüssel = SHA-256(X25519(eigener geheimer, fremder öffentlicher)), AES-256-CCM mit 8 Byte Tag, 13 Byte Nonce `id` (4 Byte) | Zusatz (4 Byte) | `from` (4 Byte) | 0; Nutzdaten `Chiffrat | Tag | Zusatz`. PKI für alle Unicasts außer NodeInfo, Position, Routing, Traceroute.
- **Protobuf:** `Data` (portnum 1, payload 2, want_response 3, dest 4, source 5, request_id 6, reply_id 7, emoji 8 als fixed32, bitfield 9 – die Firmware sendet es immer), `User` (id, long_name, short_name, hw_model 5, is_licensed 6, role 7, public_key 8, is_unmessagable 9), `Position` (latitude_i/longitude_i sfixed32, altitude int32, time fixed32, location_source 5, precision_bits 23), `Telemetry` (time fixed32, device_metrics 2: battery_level, voltage float, channel_utilization float, air_util_tx float, uptime_seconds), `Routing` (route_request 1, route_reply 2, error_reason 3), `RouteDiscovery` (route, snr_towards, route_back, snr_back; gepackt), `ChannelSet` (settings 1: psk 2, name 3; lora_config 2: use_preset 1, modem_preset 2, region 7, hop_limit 8, tx_enabled 9). Ports: Text 1, Position 3, NodeInfo 4, Routing 5, Telemetrie 67, Traceroute 70. Eigenes Gerät: `hw_model` 255 (PRIVATE_HW).
- Die vollständigen Fundstellen mit Zitaten aus dem Quelltext stehen in der Recherche zur Umsetzung (nicht im Repo); die Tests (`test/host/test_mtastic.c`) halten die wichtigen Werte fest.

## Gate (ABI 0.18, nur C-Apps)

`mc_gate_mt_*`: info, prefs/set_prefs, node/node_find/node_set_flags/node_remove, request (NodeInfo oder Position), traceroute/trace, announce, channel/channel_set/channel_new/channel_remove/channel_url/channel_import, send_channel/send_direct, message/mark_read/message_delete/chat_clear/resend. Lesen braucht `LORA_RX`, alles andere `LORA_TX`. Die Strukturen sind Feld für Feld die des Dienstes (in `main/boot.c` per `_Static_assert` geprüft). Neu für alle Apps: `mc_gate_radio_t.managed` (der Funk gehört gerade Meshtastic; `radio_set` liefert dann `MC_ERR_INVALID_STATE`).

## Die App

Chats (Kanäle zuerst, dann Direktchats nach neuester Nachricht, Ungelesen-Zähler, Filter „nur ungelesene“), Chat (Tages- und Ungelesen-Trenner, Schnellnachrichten, Entwürfe, Zustand unter jeder eigenen Nachricht), Nachricht (Absender, Signal, Verschlüsselung, Zustand mit Grund, im Kanal oder direkt antworten, erneut senden, löschen), Knoten (Filter alle/Favoriten/online/mit Schlüssel, Sortierung zuletzt gehört/Name/Entfernung, Suche nach Name oder `!id`, seitenweise), Knotendetails (Signal, Gerät, Akku, Position mit Entfernung und Richtung, Schlüssel-Fingerabdruck, Favorit/stumm/ignorieren, Traceroute mit Hin- und Rückweg, Knoteninfo und Position anfordern, schreiben, vergessen), Kanal (Schlüsselart, umbenennen, Mitteilungen, QR-Code und Link, Verlauf löschen, entfernen), Kanal hinzufügen (neu mit Zufallsschlüssel, aus Link oder `clipboard.txt`), Suche, Einstellungen (Namen, Voreinstellung auf eigener Seite mit Erklärung, Weiterleiten, Sprünge, eigene Position, automatische Knoteninfo, Sendezeit der letzten Stunde, Schnellnachrichten).

## Testen

- Host: `test_crypto` (AES, CTR, CCM, X25519), `test_mtastic_wire` (echtes PKI-Paket aus `test/test_crypto` der Firmware, RFC-3686-CTR-Vektoren der Firmware, Kanal-Hash LongFast 0x08, Protobuf hin und zurück, Links), `test_mtastic_service` (der Dienst gegen einen im Test nachgebauten zweiten Knoten: NodeInfo, PKI-DM mit ACK, Duplikate, Weiterleiten, implizites ACK, Traceroute, Kanal-Links, Voreinstellungen und Frequenzplätze, Stopp/Neustart/Löschen).
- Simulator: `mc_mt_echo` (ein Meshtastic-Knoten ohne Bildschirm) läuft in der Demo mit; die Demo installiert Meshtastic, schreibt im öffentlichen Kanal (wartet auf „weitergegeben“), macht ein Traceroute, schreibt eine Ende-zu-Ende-DM (wartet auf „zugestellt“ und die Echo-Antwort), legt einen Kanal mit QR-Code an und wechselt die Voreinstellung (Bilder 61–71).
- Offen: am Gerät mit echten Meshtastic-Knoten und der Meshtastic-App (Android/iOS) prüfen – am besten am 40C3 (27.–30.12.2026): Mitlesen im LongFast-Kanal, DM an ein Handy, Kanal-Link per QR-Code in die Meshtastic-App, Traceroute über fremde Router.

## Offene Punkte

- Weitere Regionen (bisher nur EU_868; die Hardware ist für 868 MHz).
- Admin-Nachrichten, Store & Forward, Wegpunkte, Emoji-Reaktionen (`Data.emoji`) werden nicht ausgewertet; Telemetrie anderer Sensoren (Umwelt) nicht.
- `next_hop` lernen (2.6+): eigene DMs gehen immer als Flut.
- Kanalbelegung (`channel_utilization`) misst der Dienst nicht; das Konkurrenzfenster nimmt das kleinste.
