# Meshtastic in Mosscode – Konzept (Stand 01.12.2026)

Ziel: Meshtastic als Alternative zu MeshCore auf demselben Funkmodul, als
optionale eingebaute App mit eigenem Dienst. Es läuft immer nur eines der
beiden Netze, weil `mc_radio` genau einen Nutzer hat und sich Sync-Word und
Funkparameter unterscheiden. Für den 40C3 interessant: Dort sind viele
Meshtastic-Knoten unterwegs – ein guter Feldtest.

## Entscheidungen (Vorschlag)

| Frage | Vorschlag | Grund |
| --- | --- | --- |
| Firmware portieren oder selbst schreiben? | **Eigene Umsetzung** des Client-Teils in C, kein Port | Die Meshtastic-Firmware hängt an Arduino, vielen Modulen und eigener Speicherverwaltung; wir brauchen nur Client-Funktionen. Lizenz wäre kein Hindernis (Firmware und Protobufs GPL-3.0, das OS ebenso). |
| Protobuf | **Kleiner eigener Kodierer/Dekodierer** (Varint, Längenfelder, nur die Felder unten) | keine neue Abhängigkeit; nanopb (zlib) wäre die Alternative, falls es mehr Nachrichten werden |
| Krypto | AES aus `third_party/arduinolibs` (rweather, schon für MeshCore da) für AES-CTR; X25519 aus Monocypher; AES-CCM selbst (klein) | keine neue Abhängigkeit |
| Schicht | Dienst `mc_mtastic` (L3, C) wie `mc_mesh`; App `os.mosscode.meshtastic` (L6, C, eigenes Repo als Submodul wie `meshcore-app`) | gleiche Aufteilung wie MeshCore |
| Wechsel MeshCore ↔ Meshtastic | im Store als zwei optionale eingebaute Apps; Installieren der einen hält den Dienst der anderen an | vorhandener Mechanismus (`s_optional` in `main/boot.c`, `mc_mesh_stop/restart`) |

## Protokoll (geprüft im Quelltext, `meshtastic/firmware`, master, 01.12.2026)

- **Funk EU_868, LongFast:** 869,525 MHz (einziger Kanal im Band 869,40–869,65 MHz), BW 250 kHz, SF11, CR 4/5, **Sync-Word 0x2B** (`RadioLibInterface.h`), Präambel 16, CRC an, Duty Cycle 10 %, max. 27 dBm ERP. MediumFast SF9, ShortFast SF7 (je BW 250).
- **Paket auf der Luft:** 16 Byte Kopf, dann verschlüsselte Nutzdaten, max. 255 Byte gesamt. Kopf: `to` u32, `from` u32, `id` u32 (little-endian), `flags` u8 (Bits 0–2 hop_limit, 3 want_ack, 4 via_mqtt, 5–7 hop_start), `channel` u8 (Kanal-Hash), `next_hop` u8, `relay_node` u8 (je letztes Byte der Node-Nummer). Broadcast an `0xFFFFFFFF`.
- **Kanalverschlüsselung:** AES-CTR, 128 oder 256 Bit. Nonce 16 Byte: `id` als u64 (Byte 0–7), `from` als u32 (Byte 8–11), Rest 0 (`CryptoEngine::initNonce`). PSK „AQ==“ (1 Byte, Wert 1) = Standardschlüssel `d4 f1 bb 3a 20 29 07 59 f0 bc ff ab cf 4e 69 01` (`Channels.h`); Wert n verändert das letzte Byte um n−1, 0 = unverschlüsselt. Kanal-Hash = XOR aller Bytes des Namens XOR aller Schlüsselbytes. Name des Standardkanals: Name der Voreinstellung („LongFast“, noch am Gerät bestätigen).
- **Direktnachrichten (PKI, ab 2.5):** X25519 je Knoten, öffentlicher Schlüssel über NodeInfo; gemeinsames Geheimnis → SHA-256 → AES-256-CCM, 13-Byte-Nonce aus `id`, `from` und zufälligem 4-Byte-Zusatz; angehängt 8 Byte Tag + 4 Byte Zusatz. Ohne bekannten Schlüssel keine PKI-DM.
- **Nutzdaten:** Protobuf `Data` (portnum=1, payload=2, want_response=3, dest=4, source=5, request_id=6, reply_id=7, emoji=8, bitfield=9). Ports: TEXT_MESSAGE_APP 1, POSITION_APP 3, NODEINFO_APP 4, ROUTING_APP 5, TELEMETRY_APP 67, TRACEROUTE_APP 70. `User`: id=1 („!xxxxxxxx“), long_name=2, short_name=3, hw_model=5, role=7, public_key=8.
- **Bestätigung:** DM mit want_ack → das Ziel antwortet mit ROUTING_APP (`error_reason`, 0 = ok), bis 5 Versuche; Broadcast: gehörte Weiterleitung gilt als Bestätigung, bis 3 Versuche.
- **Weiterleiten (Managed Flooding):** Duplikate über (from, id) verwerfen; bei hop_limit > 0 nach SNR-abhängiger Wartezeit weitersenden (schwaches Signal = früher), abbrechen, wenn die Weiterleitung schon gehört wurde; hop_limit − 1. Rolle CLIENT tut das, CLIENT_MUTE nie. DMs ab 2.6 mit `next_hop`.
- **Bekanntmachen:** NodeInfo alle 3 h (Standard); Node-Nummer aus den unteren 4 Byte der MAC (noch bestätigen).

## Umfang in Stufen

1. **M1 – Mitlesen und Kanal:** Dienst empfängt LongFast, entschlüsselt mit Standardschlüssel, zeigt Kanal-Nachrichten und Knoten (NodeInfo); sendet Text und eigenes NodeInfo; leitet als CLIENT weiter. App: Kanal-Chat, Knotenliste, Einstellungen (Name, Kurzname, Voreinstellung).
2. **M2 – Direktnachrichten:** PKI (X25519, AES-CCM), ACK/NAK, Wiederholungen, Zustand „zugestellt“.
3. **M3 – Mehr:** eigene Kanäle (PSK, Teilen per URL/QR), Position, Telemetrie (Akku), Traceroute, `next_hop`.

## Nötige Änderungen am OS

- `mc_radio`: **Sync-Word** in `mc_radio_config_t` (der SX1262-Treiber setzt bisher fest `RADIOLIB_SX126X_SYNC_WORD_PRIVATE` für MeshCore), Einstellungen je Netz statt einer gemeinsamen.
- Simulator: der UDP-Funk trägt die Parameter mit, damit MeshCore- und Meshtastic-Pakete sich nicht vermischen; Echo-Partner für Meshtastic.
- Gate: Ops für den neuen Dienst (nur C-Apps), wie bei MeshCore.

## Testen

- Host-Tests mit festen Testvektoren (Kopf, Kanal-Hash, AES-CTR mit Standardschlüssel, Protobuf) – die Vektoren am besten von einem echten Knoten mitschneiden (Meshtastic-Gerät mit Debug-Log oder MQTT-Rohdaten), damit sie nicht nur unsere eigene Lesart prüfen.
- Am 40C3: Mitlesen im öffentlichen LongFast-Kanal, Senden an ein Handy mit Meshtastic-App.

## Offene Fragen

- Node-Nummer: aus der MAC wie Meshtastic oder zufällig (Privatsphäre)?
- Speicher: Knotenliste und Verlauf auf SD wie bei MeshCore (`/sd/mtastic/`).
- Rechtliches: Duty Cycle 10 % im Funkdienst durchsetzen (Sendezeit-Konto, `mc_radio_airtime_ms` gibt es schon).
