# Mosscode

**English** · [Deutsch](README.de.md)

> [!WARNING]
> **Never tested on real hardware.** Mosscode has so far only run in the desktop simulator and in host tests. The drivers for the M5Stack PaperMono (e-paper, touch, LoRa, NFC, power) have not run on a real device yet; hardware bring-up starts in mid-December 2026. Flashing may fail or leave the device in a state that needs recovery. Use at your own risk.

Mosscode is an operating system for the M5Stack PaperMono (ESP32-S3, 480 × 800 e-paper, LoRa, NFC). It includes a LoRa mesh network, either MeshCore or Meshtastic, plus NFC, Wi-Fi and over-the-air updates (OTA). More apps run as WebAssembly in a sandbox and come from the signed store "Spores". The current version is 0.38.0 (beta); so far everything runs only in the simulator.

Screenshots from the simulator, German UI:

<table>
<tr><td align="center"><img src="docs/images/01-startbildschirm.png" width="200" alt="Home screen"><br>Home screen</td><td align="center"><img src="docs/images/02-uhr.png" width="200" alt="Clock"><br>Clock</td><td align="center"><img src="docs/images/41-einstellungen-frontlicht.png" width="200" alt="Settings"><br>Settings</td><td align="center"><img src="docs/images/45-timer-klingelt.png" width="200" alt="Timer"><br>Timer</td></tr>
<tr><td align="center"><img src="docs/images/07-store.png" width="200" alt="Store"><br>Store</td><td align="center"><img src="docs/images/19-meshcore-chats.png" width="200" alt="MeshCore: chats"><br>MeshCore: chats</td><td align="center"><img src="docs/images/28-meshcore-chat.png" width="200" alt="MeshCore: chat"><br>MeshCore: chat</td><td align="center"><img src="docs/images/63-meshtastic-chats.png" width="200" alt="Meshtastic: chats"><br>Meshtastic: chats</td></tr>
<tr><td align="center"><img src="docs/images/73-nfc-karte-gelesen.png" width="200" alt="NFC: card read"><br>NFC: card read</td><td align="center"><img src="docs/images/77-nfc-schreiben.png" width="200" alt="NFC: writing a card"><br>NFC: writing a card</td><td align="center"><img src="docs/images/15-leser-seite-1.png" width="200" alt="Reader"><br>Reader</td><td align="center"><img src="docs/images/49-namensschild.png" width="200" alt="Name badge"><br>Name badge</td></tr>
</table>

## Repos

All repos live in the organization [mosscode-os](https://github.com/mosscode-os):

- [sdk](https://github.com/mosscode-os/sdk): SDK
- [spores](https://github.com/mosscode-os/spores): store catalog
- [meshcore-app](https://github.com/mosscode-os/meshcore-app): built-in MeshCore app
- [meshtastic-app](https://github.com/mosscode-os/meshtastic-app): built-in Meshtastic app
- [counter](https://github.com/mosscode-os/counter): example app Counter
- [radiolog](https://github.com/mosscode-os/radiolog): radio log
- [40c3-namebadge](https://github.com/mosscode-os/40c3-namebadge): name badge
- [reader](https://github.com/mosscode-os/reader): Reader (superseded by the built-in app `app_reader`)
- [lang-fr](https://github.com/mosscode-os/lang-fr): French language pack
- [lang-pl](https://github.com/mosscode-os/lang-pl): Polish language pack
- [kbd-fr](https://github.com/mosscode-os/kbd-fr): French keyboard
- [kbd-pl](https://github.com/mosscode-os/kbd-pl): Polish keyboard
- [Wiki](https://github.com/mosscode-os/mosscode/wiki) (German): documentation on the OS, SDK, apps, store and workflows

Architecture modeled on Lichen OS.

## Layers

Seven layers, calls only go downward. Apps talk only to the gate, and every resource has exactly one owner service.

| Layer | Components | Contents |
| --- | --- | --- |
| L6 Apps | `apps/app_clock`, `apps/app_diag`, `apps/app_hello`, `apps/app_meshcore`, `apps/app_meshtastic`, `apps/app_notes`, `apps/app_reader`, `apps/app_settings`, `apps/app_store`, `apps/app_nfc` | Clock, diagnostics, example app, MeshCore, Meshtastic, notes, reader, settings, store, NFC (C, use only `mc_gate.h`, plus pure libraries such as `mc_ndef`); WebAssembly apps are installed on the SD card |
| L5 Shell, WASM, packages | `mc_shell`, `mc_wasm`, `mc_pkg` | start and stop built-in apps, foreground switching, status bar, home screen, app pages (UI ops of the gate); `mc_wasm` runs WebAssembly apps in WAMR and maps their imports to the gate; `mc_pkg` finds, verifies and registers signed apps from the SD card |
| L4 Gate | `mc_gate` | capabilities, app context, quotas, ops table, app UI as a widget tree with events, full refresh only with `EPD_REFRESH` |
| L3 Services | `mc_mem`, `mc_tasks`, `mc_settings`, `mc_fs`, `mc_display`, `mc_notify`, `mc_clock`, `mc_frontlight`, `mc_power`, `mc_alarm`, `mc_radio`, `mc_mesh`, `mc_nfc`, `mc_crash` | owners of `heap_caps_*`, `xTaskCreate*`, `nvs_open*`, files (microSD), framebuffer, LVGL and e-paper refresh; notifications, time, frontlight, sleep and battery, alarms and timers, LoRa radio (settings, airtime) and the MeshCore node (identity, contacts, messages), NFC (read and write cards, card emulation, see [docs/nfc.md](docs/nfc.md)), crash log and safe mode |
| L2 Drivers | `mc_drv_ssd1677`, `mc_drv_ft6336`, `mc_drv_rx8130`, `mc_drv_ioe`, `mc_drv_pm1`, `mc_drv_sx1262`, `mc_drv_st25r3916` | e-paper (OTP waveforms), touch, RTC, IO expander, power IC, LoRa radio (RadioLib 7.8.1), NFC (ST25R3916 via M5Unit-NFC); device only, untested |
| L1 Board | `mc_board` | pins and addresses of the PaperMono, system I2C bus (owner) |
| L0 | `mc_base`, `mc_fonts`, `mc_crypto`, `mc_spore`, `mc_meshcore`, `mc_ndef`, ESP-IDF, LVGL, WAMR, Monocypher | types, log, locks, JSON reader, randomness; fonts (IBM Plex) with umlauts; SHA-256 and Ed25519; `.spore` package format; MeshCore library without the Arduino core; NDEF messages; LVGL 9.6, WAMR 2.4.6, Monocypher 4.0.2, MeshCore 1.18.0, RadioLib 7.8.1, Crypto (rweather), base64, M5Unit-NFC, M5UnitUnified, M5Utility and M5HAL as submodules in `third_party/` |

`main/` is the boot code; on the device, `main/board_papermono.c` connects the drivers to the services (checklist: [docs/bringup.md](docs/bringup.md)). The boot starts the services, fills and seals the gate, registers the built-in apps with the shell and starts the shell.

The rules are in [layers.conf](layers.conf). [tools/check_layers.py](tools/check_layers.py) checks includes, CMake dependencies and, via `nm`, symbol ownership. Known violations are listed in [layers.baseline](layers.baseline); the list may only shrink.

## Cloning

LVGL, WAMR, Monocypher, MeshCore, RadioLib, Crypto, base64 and the NFC libraries from M5Stack are Git submodules, as is the built-in MeshCore app (`apps/app_meshcore`, repo [mosscode-os/meshcore-app](https://github.com/mosscode-os/meshcore-app)):

```sh
git clone --recurse-submodules https://github.com/mosscode-os/mosscode.git
# or in an existing clone:
git submodule update --init
```

The LVGL configuration for device and host is in [third_party/lv_conf.h](third_party/lv_conf.h). Code that calls `lv_*` functions must hold `mc_display_ui_lock()`.

## Building

Host (tests and boot sequence on the PC):

```sh
cmake -S host -B build-host
cmake --build build-host
ctest --test-dir build-host --output-on-failure
./build-host/mc_host_boot
```

Device (ESP-IDF 5.5):

```sh
. $IDF_PATH/export.sh
idf.py build
python3 tools/check_layers.py --libs build/esp-idf --nm xtensa-esp32s3-elf-nm
```

Check only the sources: `python3 tools/check_layers.py`.

## Fonts

The fonts in `components/mc_fonts` are generated from IBM Plex Sans (text, 16/20/28 px) and IBM Plex Mono (numbers 20/48 px, digits only for the large clocks 72/120 px) with umlauts and the LVGL symbols, and are checked in. Symbol fonts (Font Awesome, 20/32 px) provide the round icons. The moss graphics (clock card, sleep screen, image widget) are generated by `tools/art/gen_art.py` (Python standard library only) as 1-bit images in `components/mc_shell/src/mc_art.c`. Sources and licenses: [tools/fonts/src](tools/fonts/src/README.md). Regenerate when sizes or characters change (needs Node.js):

```sh
tools/fonts/gen_fonts.sh
```

## WebAssembly apps

Store apps run as WebAssembly in WAMR (a fast interpreter). They are built with the [SDK](https://github.com/mosscode-os/sdk), import only the functions from `mosscode.h` and cannot read or write anything outside their memory. Every pointer is checked against their memory, every call against their capabilities, and their memory against the quota from the manifest. The host copies structs byte by byte (no pointers inside, same layout on wasm32 and in the OS); their sizes are part of the gate ABI and are fixed on both sides with `_Static_assert`. Since gate ABI 0.8, WebAssembly apps can also reach the frontlight, full refresh, system info, battery, alarms and timers, the mesh node and the radio settings (read), since 0.12 their own full-screen image (capability `CANVAS`, taps as an event, a long press always returns to the home screen) and the files in the `assets/` folder of their package. The sandbox tests in `test/wasm` are built with clang if it is available; `imports.c` checks every import for pointers and capabilities, `spin.c` checks that even an app without OS calls can be stopped (WAMR with thread manager).

Each store app has its own repo: [counter](https://github.com/mosscode-os/counter) (Counter, the first one), [reader](https://github.com/mosscode-os/reader) (Reader, superseded by the built-in app `app_reader`), [radiolog](https://github.com/mosscode-os/radiolog) (radio log, uses the mesh and radio imports) and [40c3-namebadge](https://github.com/mosscode-os/40c3-namebadge) (name badge with canvas and files in the package). The demo catalog (`test/store/`) contains a built copy of all four.

## Apps on the SD card

Installed apps are stored packed on the microSD card: `/sd/apps/<id>/app.spore` (uncompressed ZIP with `app.json` and the module) and `app.sig` (Ed25519 signature over the SHA-256 of the package, hex). At boot, `mc_pkg` verifies signature, package and manifest and registers the app; at start it reads the module again and compares it with the verified hash. Apps with too new an `os_min` appear as "needs update" and do not start. In developer mode (Settings → Apps), packages without a valid signature and unpacked apps (`app.json` + module in the folder) load as well.

The `spore` tool (`tools/spore`, built along with the host build) uses the same format code as the OS:

```sh
./build-host/spore keygen KEY                  # key pair KEY / KEY.pub (never commit)
./build-host/spore pack APPDIR                 # -> <id>-<version>.spore
./build-host/spore sign KEY PACKAGE            # -> PACKAGE.sig
./build-host/spore index --name N --key KEY --url-base URL --out DIR PACKAGES...   # signed catalog
./build-host/mc_sim --sd DIR --catalog-key KEY.pub   # folder as SD card, trust the key
```

The device trusts the keys in [main/mc_catalog_keys.h](main/mc_catalog_keys.h).

## Files and books

Apps with the `SD` capability read and write in their own folder `/sd/data/<id>/` and read the shared folder `/sd/books/` (gate `mc_gate_fs_*`, in the SDK `mc_fs_*`). Paths outside are not reachable. The Reader from the store shows text files from `/sd/books/` page by page with the `MC_UI_PAGE` widget.

## Store

The store app reads the signed catalog `/sd/store/index.json` (+ `index.json.sig`) and shows the apps page by page. With Wi-Fi it loads the catalog from the network itself (default: release of `spores`) and replaces the catalog on the card only if it is correctly signed and not older; without a network the SD card is enough. Before installing, the capabilities are shown as sentences, critical ones first. Installing copies the package from `/sd/store/` to `/sd/apps/<id>/`, checking SHA-256 and signature and comparing `app.json` in the package with the catalog (`id`, `version`, `caps`). An update keeps the old version in `.prev/`. Removing deletes the app, the files under `/sd/data/<id>/` and its settings (except "keep data"). A catalog older than the last loaded one is rejected. IDs starting with `os.` belong to the system.

The official catalog is built by [mosscode-os/spores](https://github.com/mosscode-os/spores). For the simulator, the host build creates a demo catalog with the Counter in `build-host/demo-sd/` (key only in the build folder):

```sh
./build-host/mc_sim --sd build-host/demo-sd --catalog-key build-host/demo-catalog.key.pub
```

## MeshCore

The OS is a MeshCore client (companion without a phone): `mc_mesh` runs a node from the MeshCore library (version companion-v1.18.0) and uses it to talk to all MeshCore devices and repeaters. Default radio like MeshCore EU/UK (narrow): 869.618 MHz, 62.5 kHz, SF8, CR 4/5. The identity (Ed25519) is created on first start and kept in the settings, as are the name, up to 32 contacts and your own channels. The node does not forward packets. Frequency, bandwidth, SF and transmit power are in the settings under "Radio" (presets EU/UK narrow and Portugal 868, otherwise custom values).

The "MeshCore" app shows the device's name and key, announces it (advert), lists channels and contacts with hops, and writes directly (with delivery confirmation) or to a channel. Besides the public channel there are three custom kinds: `#name` is the hashtag channel that every MeshCore app finds under this name (key = SHA-256 of the name); `Name Key` joins a private channel; a name alone creates a new private channel with a random key, which the app shows for sharing. Contacts can be forgotten (they return with their next advert). New messages appear as a notification. Apps use the node through the gate (`mc_gate_mesh_*`, capabilities `LORA_RX` to read and `LORA_TX` to send, change channels and contacts); everyone can read the radio settings (`mc_gate_radio_get`), only apps with `SYSTEM` can change them.

Repeaters, rooms and sensors can be managed as in the MeshCore app: log in (password or as guest), query status (battery, uptime, packets, signal), query the regions of a repeater and, as admin, send commands (console). After logging in, rooms send their posts; they appear in the room's chat with their author. You can ask any contact for telemetry (Cayenne LPP: battery, position, sensors); your own node answers with the battery and, if "send position" is on, with the position. A scope (region) adds the transport code of that region to all floods (key from `#name`, as in MeshCore) so that repeaters with regions forward them. "Positions" lists the contacts by distance and direction from your own position. Identity (with private key) and settings can be exported as `meshcore-export.json` to the app's folder on the card and imported from there; the file may also contain only a private key, as exported by the MeshCore app. Only the OS reads the key, the app does not see it.

MeshCore is written for Arduino. Instead of the Arduino core, `components/mc_meshcore/shim/` provides the few types the library needs; randomness comes from `mc_random`. On the device, RadioLib drives the SX1262 through its ESP-IDF layer.

As an alternative, Meshtastic runs on the same radio module ([docs/meshtastic.md](docs/meshtastic.md), app [meshtastic-app](https://github.com/mosscode-os/meshtastic-app)); only one of the two networks runs at a time.

## Simulator

`mc_sim` starts the boot on the PC with an SDL2 window (480 × 800, 4 gray levels) as e-paper and the mouse as touch. LVGL draws the interface. The frontlight appears as a warm glow. A colored frame shows which refresh the planner chose: green = fast partial refresh, blue = partial refresh with gray levels, red = full refresh (with flicker). These frames exist only in the simulator; key `r` turns them off.

```sh
./build-host/mc_sim            # mouse taps; arrow at top left = back; keys: 1 clock, f full refresh, r refresh frame, s sleep,
                               # n next simulated NFC card, p simulated phone reads the emulated card, q quit
./build-host/mc_sim --demo --sd build-host/demo-sd --catalog-key build-host/demo-catalog.key.pub
                               # scripted run with simulated taps, installs the Counter from the demo catalog
./build-host/mc_sim --real-size                  # real size (3.97", 235 ppi)
./build-host/mc_sim --real-size --monitor-ppi 90 # if SDL reports the monitor's pixel density wrongly
./build-host/mc_sim --demo --headless --shots DIR   # without a window, images of the steps
./build-host/mc_sim --epd-ms 400,2000             # duration of partial and full refresh (default; demo: 0,0)
```

The panel has about 235 ppi, a typical monitor 90-110: at 1:1 the image therefore looks a good two times larger and coarser than on the device. `--scale P` sets the window size in percent; scaling is smoothed.

Simulators on one computer talk to each other by radio (UDP multicast 239.77.77.77:47777 on loopback, with simulated airtime). `mc_mesh_echo [NAME] [SECONDS]` is a node without a screen that announces itself every 5 s and answers every direct message with "Echo: ..."; the demo starts it too.

Needs SDL2 (`pacman -S sdl2-compat` or `apt install libsdl2-dev`). Without SDL2: `cmake -S host -B build-host -DMC_BUILD_SIM=OFF`.

## CI (local)

For now, CI runs only locally: [tools/ci.sh](tools/ci.sh) checks the layers, builds and tests on the host (also with ASan/UBSan and TSan) and builds the firmware including the symbol check. The simulator demo runs with ASan/UBSan and with TSan side by side, each on its own simulated radio (`MC_SIM_RADIO_PORT`), in parallel to the firmware build; it does not wait fixed times but until all apps wait for events and the panel is done (about 2 minutes in total). A Git hook starts it before every push; a push of tags only runs without CI. Enable it once per clone:

```sh
git config core.hooksPath .githooks
```

Without the firmware build: `MC_CI_SKIP_ESP=1 tools/ci.sh`. ESP-IDF is searched under `$IDF_PATH` or `~/esp/esp-idf`.

## License

GPL-3.0-or-later from version 0.26.0, see [LICENSE](LICENSE). Versions up to 0.25.x were released under MIT and remain usable under MIT.

Reason: the e-paper driver takes parts from [GxEPD2](https://github.com/ZinggJM/GxEPD2) (Jean-Marc Zingg, GPL-3.0) in the PaperMono version used by the [Launcher](https://github.com/bmorcelli/Launcher) firmware (`components/mc_drv_ssd1677`).

Store apps (WebAssembly) may use any license: an additional permission under section 7 of the GPL exempts apps that use Mosscode only through the imports from `mosscode.h`, see [LICENSE-EXCEPTION](LICENSE-EXCEPTION). The [SDK](https://github.com/mosscode-os/sdk) remains under MIT. Built-in apps are part of the firmware; the MeshCore app ([meshcore-app](https://github.com/mosscode-os/meshcore-app)) is under MIT and may go into the GPL firmware that way.

Third-party code keeps its license and copyright notice: LVGL, MeshCore, RadioLib, base64, Crypto (rweather), M5Unit-NFC, M5UnitUnified, M5Utility, M5HAL (M5Stack) MIT; WAMR Apache-2.0 (compatible with GPL-3.0); Monocypher BSD-2-Clause or CC0; register details and procedures from the MIT projects of M5Stack; fonts and their licenses in [tools/fonts/src](tools/fonts/src/README.md). ST's NFC library RFAL is deliberately not included: its license (SLA0052) forbids redistribution under GPL.
