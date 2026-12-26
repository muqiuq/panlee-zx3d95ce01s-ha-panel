# Development Notes

## Build & Flash

PlatformIO CLI is not on `PATH`; use the full path:

```sh
~/.platformio/penv/bin/pio run -e smartpanlee                       # build
~/.platformio/penv/bin/pio run -e smartpanlee -t upload -t monitor  # flash + serial monitor
~/.platformio/penv/bin/pio test -e native                           # unit tests: PNMT codec, console, topics (host)
```

After the first USB flash, updates can be installed via the web interface (System → Firmware update) using `.pio/build/smartpanlee/firmware.bin`, or in one step from the command line:

```sh
tools/ota.sh                                          # build only -> dist/ha-panel-<version>.bin
tools/ota.sh ha-panel-a1b2c3.local                    # build + upload + wait for reboot
PANEL_PASSWORD=secret tools/ota.sh 192.168.1.50       # with web interface password
tools/ota.sh --no-build 192.168.1.50                  # upload the last build only
```

### Update over WiFi from VS Code

The environment `ota` uploads over WiFi. The panel must already run this firmware, so the first flash needs the cable.

1. Create `platformio.local.ini` (git-ignored) next to `platformio.ini`:

   ```ini
   [ota]
   host = 192.168.1.50
   password =
   ```

2. In the PlatformIO sidebar choose **Project Tasks → ota → General → Upload** (reload the project tasks if `ota` is missing),
   or run `~/.platformio/penv/bin/pio run -e ota -t upload`.

### Flashing via USB-UART

With a plain 3.3 V adapter (no auto-reset): hold **IO0** to GND, pulse **EN** to GND, start the upload, release IO0 once writing starts, then pulse EN again to run the new firmware.

### Optional credentials

Copy `include/secrets.example.h` to `include/secrets.h` (git-ignored) to preset WiFi/MQTT defaults. Without WiFi credentials the panel opens the AP `HA-Panel-<id>`; the password is shown on the System page.

## Software Stack

| Area | Choice |
|---|---|
| Platform | `espressif32@6.8.1` (Arduino core 2.0.x), C++17 |
| Display / touch driver | LovyanGFX `^1.1.16` (`Panel_GC9503`, `Bus_RGB`, `Touch_FT5x06`, `Light_PWM`) |
| GUI | LVGL `~9.2.2` |
| LVGL config | No `lv_conf.h`; `-DLV_CONF_SKIP` plus overrides in `platformio.ini` `build_flags` |
| LVGL memory | C library `malloc` (large allocations go to PSRAM) |
| LVGL draw buffers | 2 × 480×48 px RGB565, internal RAM, partial render mode |
| MQTT | PubSubClient `^2.8` in its own FreeRTOS task (core 0), queues to/from the main loop |
| JSON / config | ArduinoJson `^7.2`, LittleFS `/config.json` with `/config.bak.json` backup |
| Web | Arduino `WebServer`, single-page UI gzipped into the firmware by `tools/embed_web.py` |

## Command Line

`src/app/cli.cpp` runs the commands for the serial console (UART0, 115200 baud) and `POST /api/cli`; type `help` for the list.

- **Serial keys:** arrows, Home/End, Ctrl-A/E/K/U/W/L, Tab (completion), Ctrl-P/N (history). Ctrl-C cancels the line, but `pio device monitor` uses it to quit.
- The terminal must understand VT100 codes. `pio device monitor` does with the filter set in `platformio.ini`; its `default` filter would show them as text.
- `set` checks the value by reading the resulting configuration back, so everything `configFromJson()` would clamp, cut or ignore is an error. `config import` follows the rules of the web import and prints a note instead.
- Pasting several lines works up to about 4 KB (receive buffer); use `config import` for more.
- A changed configuration is applied at the end of `cliLoop()`, after a web request has been answered.
- **Log:** use `logInfo()` / `logWarning()` / `logError()` (`src/app/log.*`) instead of `Serial.print`, which would garble the input line. Lines are kept in a 64-line ring buffer (`log`).
- **Passwords** are shown in command output, but must not get into the log: `console::redactCommand()` replaces them, together with anything that could be a mistyped password.
- **New command:** add a function and an entry in `kCommands`. If its arguments can contain a secret, extend `redactCommand()` and its test.

## Threading Model

- **Main loop (core 1):** WiFi state machine, web server, command line, MQTT message dispatch, PNMT state machine (non-blocking UDP), power management, LVGL.
  All LVGL calls and config changes happen here.
- **MQTT task (core 0):** connect/reconnect, subscribe, publish. A write without progress for 3 s closes the connection. Communicates only via mutex-protected queues (`src/net/mqtt_service.cpp`).
- Config changes from the web interface call `app::applyConfig()`, which rebuilds the UI (`ui::rebuild`) and reconfigures MQTT/WiFi/time as needed.
- **Watchdogs:** the main loop and the MQTT task are registered with the ESP task watchdog (30 s, panic → reboot, reset reason "task watchdog").
- **Internal RAM:** WiFi needs it and there is little of it, so `malloc()` takes blocks above 128 bytes from the PSRAM (`heap_caps_malloc_extmem_enable()` in `app::setup()`). The log warns once when less than 25 KB were free.
- **Network check:** while WiFi is connected, the panel pings the router every 10 s, because the driver can report "connected" on a dead link. Without a sign of life for 60 s (ping, ARP or MQTT) it restarts WiFi.
  If WiFi is configured and stays disconnected or without a sign of life longer than `wifi.rebootAfterMinutes` (default 5), the panel reboots — disable via `wifi.rebootOnLoss`; suspended while a client is on the setup AP.

## Home Assistant Entity Search

**Pages & Tiles → Find Home Assistant entities** reads what `mqtt_statestream` has published and fills tiles from it. The tiles and the stored configuration are the same as when entered by hand.

- **Firmware:** only a general search for retained messages (`mqttSearchStart()`), without knowledge of Home Assistant.
  It subscribes to the given filters in the MQTT task, collects up to 128 KB and unsubscribes after 1.5 s without an answer, at the latest after 10 s.
  Tile messages keep running meanwhile; the answers are not passed to the tiles.
- **Web interface:** the table `ENTITIES` in `web/index.html` lists per HA domain which attributes to read and which tile settings follow from them.
- **New domain** (e.g. `light`): add an entry there, and an automation in Home Assistant for its command topics. The firmware needs no change.

## Icons

The tiles use the complete Material Design Icons set, stored as `mdi:<name>` like in Home Assistant. Names from before v0.6.0 (`power`, `tint`, …) still work, see `kOldNames` in `src/ui/icons.cpp`.

- **Memory:** the outlines (1.06 MB) and names (0.23 MB) are part of the firmware and are read directly from the flash. LVGL's `tiny_ttf` draws an icon when it is first shown, in any size; only the last few drawn icons are kept in RAM.
- **Web interface:** the icon picker loads the same two files from the panel, once per firmware version and only when it is opened. The search runs in the browser: it ranks by name, search words and category, corrects typing mistakes and knows German words (`ICON_WORDS`).
- **Update the set:** see `tools/build_icons.py`.

## Source Layout

| Path | Purpose |
|---|---|
| `src/main.cpp` | Calls `app::setup()` / `app::loop()` |
| `src/version.h` | Firmware version |
| `src/app/app.*` | Orchestration: setup, loop, telemetry, HA discovery, mDNS, deferred restart, restart/BOOT reason |
| `src/app/commands.*` | Command dispatcher for MQTT (`<base>/cmd/*`) and PNMT (`<path> <argument>`) |
| `src/app/cli.*` | Command line: serial console and web console |
| `src/app/log.*` | Log ring buffer and serial log output |
| `src/app/config.*` | Config model, JSON (de)serialization with secret masking and clamping, LittleFS storage |
| `src/app/power.*` | Dim / sleep / wake based on LVGL inactivity |
| `src/hw/display.*` | LovyanGFX device: panel, RGB bus, backlight, touch |
| `src/hw/climate_sensor.*` | SHT20 on the touch I²C bus (I2C1, 0x40), non-blocking read every 10 s |
| `src/net/wifi_manager.*` | STA connect with AP fallback (random password) |
| `src/net/mqtt_service.*` | MQTT client task and queues |
| `src/net/pnmt_client.*` | PNMT-UDP node (BOOT, HEARTBEAT, COMMAND → CMD_RESULT), see [PNMT.md](PNMT.md) |
| `lib/pnmt/` | PNMT-UDP v1 codec (platform-independent, HMAC injected) |
| `lib/console/` | Line editor, tokenizer, log redaction, menu, config paths (platform-independent) |
| `lib/topics/` | MQTT topic filters, size-limited collection of messages as JSON (platform-independent) |
| `lib/rings/` | Renderer of the start animation: spinning rings into an RGB565 frame (platform-independent) |
| `lib/iconnames/` | Finds an icon by its name in `assets/mdi.txt` (platform-independent) |
| `assets/` | Material Design Icons 7.4.47: font and names, made by `tools/build_icons.py` |
| `test/test_pnmt/`, `test/test_console/`, `test/test_topics/` | Codec, console and topic tests (native) |
| `src/net/web_portal.*` | REST API, OTA, background upload, captive-portal DNS |
| `src/ui/lvgl_port.*` | LVGL init, tick, flush and touch read (swallows the wake-up touch) |
| `src/ui/ui.*` | Builds/rebuilds all pages from config, dispatches MQTT messages to tiles |
| `src/ui/page_manager.*` | Page screens, background image, bottom navigation bar (buttons + swipe) |
| `src/ui/tile.*` | All tile types, tile faces and detail pages |
| `src/ui/icons.*` | Icon fonts of the tiles and lookup by name |
| `src/ui/splash.*` | Start animation (at boot, from the web interface) |
| `src/ui/font_flame_28.c` | Generated: flame symbol, falls back to Montserrat 28 |
| `src/ui/detail.*` | Full-screen detail overlay and "Are you sure?" confirmation |
| `src/ui/message.*` | Pop-up messages (info/warning/error/alarm, answer buttons) |
| `src/ui/settings_page.*` | Built-in settings: brightness, screen off, last message, version |
| `src/ui/system_page.*` | Technical details, reboot, author |
| `src/ui/theme.*` | Color scheme from config, LVGL default theme |
| `src/ui/background.*` | Loads `/bg.bin` (480×480 RGB565) into PSRAM |
| `web/index.html` | Web interface source (plain HTML/CSS/JS) |
| `tools/embed_web.py` | Pre-build script: gzips `web/index.html` into `src/web/index_html.h` |

## REST API

| Method | Path | Purpose |
|---|---|---|
| GET | `/api/status` | Device, WiFi, MQTT, PNMT, display and last message |
| GET / PUT | `/api/config` | Read (secrets masked) / write and apply the configuration |
| POST | `/api/cli` | Run one command line (text body), answers with its output as text; **shows passwords** |
| GET | `/api/wifi/scan` | Scan for networks |
| POST | `/api/mqtt/search` | Start a search for retained messages; body: JSON array of up to 16 topic filters |
| GET | `/api/mqtt/search` | `{"running":true}` or `{"messages":[["<topic>","<payload>"],…],"truncated":false}` |
| POST | `/api/message` | Show a pop-up (same JSON as MQTT `cmd/message`) |
| POST | `/api/panel?action=wake\|sleep\|splash\|page&page=n` | Control the panel |
| POST | `/api/pnmt?action=heartbeat\|reset-counter` | Send a heartbeat now / start the frame counter at 1 again |
| GET | `/api/icons?file=font\|names&part=n` | Icon font / names, in parts of 64 KB; the last one is shorter |
| GET / POST / DELETE | `/api/background` | Download / upload (multipart, raw RGB565) / remove the background |
| POST | `/api/ota` | Firmware update (multipart) |
| POST | `/api/reboot`, `/api/factory-reset` | Device actions |

Optional HTTP Basic Auth (user `admin`) when a web password is configured.

## Display Configuration (TR-4848)

Source: openHASP `user_setups/esp32s3/zw3d95ce01s_ar.ini`, env `panlee-zw3d95ce01s-tr-4848_16MB` (known working on this board).

| Item | Value |
|---|---|
| RGB data D0–D15 (B0–B4, G0–G5, R0–R4) | 45, 48, 47, 0, 21, 14, 13, 12, 11, 16, 17, 18, 8, 3, 46, 10 |
| DE / VSYNC / HSYNC / PCLK | 40 / 41 / 42 / 39 |
| Init SPI CS / SCLK / MOSI | 38 / 45 / 48 (shared with D0/D1, restored after init) |
| LCD reset | none (auto reset via VSYNC) |
| HSYNC pulse / back / front porch | 10 / 40 / 8, polarity 1 |
| VSYNC pulse / back / front porch | 10 / 40 / 10, polarity 1 |
| Pixel clock | 12 MHz, `pclk_active_neg = 0` |
| Backlight | GPIO 5, PWM channel 7, 20 kHz |
| Touch | FT6336U, I²C port 1, addr 0x38, SDA 15, SCL 6, INT 4, no reset pin |

## Hardware Verification Checklist

Not yet tested on the device. If something does not work, check:

1. **Black or garbled screen** — the GC9503 init sequence built into LovyanGFX may differ from the manufacturer's. Port the init commands from the QMSD BSP / openHASP (Arduino_GFX `gc9503v_type1`) if needed.
2. **Wrong colors or flicker** — toggle `pclk_active_neg`, adjust `freq_write`, or check the RGB data pin order.
3. **Backlight stays off** — GPIO 5 per schematic and openHASP comment; the datasheet states GPIO 4.
4. **Touch offset or mirrored** — adjust `offset_rotation` / `x_min`…`y_max` in `src/hw/display.cpp`.
5. **Flicker while changing brightness** — if it also flickers at a steady partial brightness, try other PWM frequencies (e.g. 1 kHz or 44 kHz); if any redraw glitches the image, it is likely PSRAM bandwidth (lower `freq_write`).
6. **PSRAM reported as 0** — check `board_build.arduino.memory_type = qio_opi` for the N16R8 module.
7. **Built-in sensor not detected** — the serial log prints all devices found on I2C1 (touch is 0x38). The sensor is assumed to be an SHT20 at 0x40 on the touch bus (SDA 15 / SCL 6); adjust `src/hw/climate_sensor.cpp` if the schematic says otherwise.
8. **PNMT** — BOOT appears in PNMTD with the version, heartbeats arrive, a queued `ping` returns `pong`; see [PNMT.md](PNMT.md) §7.

## Reference Projects

- `master-home-control` (sibling project): web interface, REST API, config storage, MQTT and OTA patterns — see [Plan.md](Plan.md) §7.
- [openHASP TR-4848 setup](https://github.com/HASwitchPlate/openHASP/blob/master/user_setups/esp32s3/zw3d95ce01s_ar.ini)
- [Manufacturer BSP](https://github.com/smartpanle/QMSD-ESP32-BSP)
