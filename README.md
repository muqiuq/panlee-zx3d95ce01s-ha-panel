# HA Wall Panel

A wall-mounted touch remote for [Home Assistant](https://www.home-assistant.io/), built on the
**Panlee / Smart Panlee ZX3D95CE01S-TR** (ESP32-S3, 4" 480×480 IPS, capacitive touch).
Everything is configured through a built-in web interface; all communication with Home Assistant runs over **MQTT**.

> **Status:** feature-complete firmware that compiles cleanly; first hardware verification is in progress.
> See [docs/Development.md](docs/Development.md#hardware-verification-checklist) if the display does not come up.

## Features

**On the panel**

- Multiple pages, each with a **2×2 grid of configurable tiles** — switch pages with the ◀ ▶ buttons or by swiping on the bottom bar (no animations)
- **15 tile types:** thermostat, switch, light, cover/blind, sensor, binary sensor, scene/script, button, media player, lock, fan, clock/date, page link, symbol (just a big icon), empty — plus a tile for the **built-in temperature/humidity sensor**
- Controlling tiles don't act on tap — they open a **detail page** with the actual controls
  (toggle, sliders, −/+ for the thermostat, open/stop/close, play/pause, …)
- **7,400 icons**: the complete Material Design Icons set, with the same names as in Home Assistant, searchable in the web interface
- Per-tile **look**: normal, or one **big symbol** with or without the title, in a color of your choice
- Per-tile **"Are you sure?"** confirmation and **text size** of the value
- **Pop-up messages** (info / warning / error / alarm) with optional answer buttons (OK, Yes/No, OK/Cancel), sent via MQTT or the web interface
- **Dim and sleep** after inactivity; a touch wakes the screen without triggering anything
- **Start animation** when the panel starts; a tap skips it
- Built-in **Settings page** (brightness, screen off, last message, version) and **System page** (WiFi, MQTT, device details, reboot)
- Customizable **color scheme** and uploadable **background image**

**Web interface**

- Status, pop-up messages, page & tile editor that finds Home Assistant thermostats, sensors, switches and automations by itself, appearance (presets, color pickers, live preview, background upload), display/sleep/time, WiFi (with scan) & MQTT, firmware update (OTA), config export/import, reboot, factory reset
- Setup access point with captive portal when no WiFi is configured
- Optional password protection

**Command line**

- Serial and web console with history, tab completion, colors and a numbered menu (see [Command line](#command-line))

**Home Assistant**

- Works with plain MQTT topics — e.g. [`mqtt_statestream`](https://www.home-assistant.io/integrations/mqtt_statestream/) for states and automations for commands
- **MQTT discovery** for the panel itself: WiFi signal, uptime, display state, brightness, reboot, wake, built-in temperature & humidity and a `notify` entity for messages
- Availability (LWT) and periodic telemetry

**PNMT-UDP**

- Optional PNMT-UDP v1 node (HMAC-SHA1/64 or NONE): BOOT, HEARTBEAT, and COMMANDs answered with CMD_RESULT (see [PNMT-UDP](#pnmt-udp))

## Hardware

| Component | Specification |
|---|---|
| Board | Panlee ZX3D95CE01S-TR-4848 (TR-V12) |
| MCU | ESP32-S3 (WT32-S3-WROVER-N16R8), 16 MB flash, 8 MB PSRAM |
| Display | 4" IPS 480×480, GC9503V, 16-bit RGB |
| Touch | FT6336U (I²C) |

Pinout and details: [docs/Board.md](docs/Board.md).

## Getting Started

### Requirements

- [PlatformIO](https://platformio.org/) (VS Code extension or CLI)
- A USB-to-UART adapter (3.3 V) if the board has no USB port wired to the ESP32-S3

### Build & flash

```sh
git clone https://github.com/muqiuq/panlee-zx3d95ce01s-ha-panel.git
cd panlee-zx3d95ce01s-ha-panel

# optional: preset WiFi/MQTT credentials (file is git-ignored)
cp include/secrets.example.h include/secrets.h

pio run -t upload -t monitor
```

**Manual boot mode:** hold **IO0** to GND, briefly pull **EN** to GND, start the upload, release IO0 once writing starts, then pulse EN again.

### First setup

1. Without WiFi credentials the panel opens the access point **`HA-Panel-<id>`** — the password is shown on the panel's **System** page.
2. Connect and open any web page (captive portal) or `http://192.168.4.1/`.
3. Configure WiFi and MQTT under **Network**, then save. Afterwards the panel is reachable at `http://<hostname>.local/`.
4. Build your pages under **Pages & Tiles**, and set a web password.

Further firmware updates can be installed from the web interface (**System → Firmware update**).

## MQTT

`<base>` defaults to `panel/<device-id>` and can be changed in the web interface.

| Topic | Direction | Payload |
|---|---|---|
| `<base>/status` | panel → HA | `online` / `offline` (retained) |
| `<base>/telemetry` | panel → HA | JSON: rssi, ip, uptime, heap, brightness, display state, page, pnmt |
| `<base>/sensor` | panel → HA | JSON: temperature, humidity of the built-in sensor (every 5 min or on change) |
| `<base>/cmd/reboot` · `wake` · `sleep` | HA → panel | any |
| `<base>/cmd/brightness` | HA → panel | 10–255 |
| `<base>/cmd/page` | HA → panel | page number (1-based) |
| `<base>/cmd/message` | HA → panel | plain text or JSON (see below) |
| `<base>/message/response` | panel → HA | `{"id","title","answer"}` |

Tile topics are configured individually per tile. Per-type payloads are documented in [docs/Plan.md](docs/Plan.md#11-home-assistant-integration).

### Pop-up messages

```json
{
  "title": "Front door",
  "text": "Lock the front door?",
  "level": "warning",
  "buttons": "yes_no",
  "wake": true,
  "timeout": 60,
  "id": "door1"
}
```

- `level`: `info` · `warning` · `error` · `alarm`
- `buttons`: `none` · `ok` · `yes_no` · `ok_cancel`
- `wake`: turn the screen on (default `true`)
- `timeout`: auto-close after n seconds (0 = never)
- Answers: `yes`, `no`, `ok`, `cancel`, `dismissed`, `timeout`, `replaced`

### Thermostats, sensors, switches and automations from Home Assistant

Set up [`mqtt_statestream`](https://www.home-assistant.io/integrations/mqtt_statestream/) and the automations for the commands, then restart Home Assistant.
The **Home Assistant** tab of the web interface has all of this ready to copy; the automations there are for **Edit in YAML** in the automation editor.

```yaml
# configuration.yaml
mqtt_statestream:
  base_topic: ha
  publish_attributes: true   # required: the temperatures are attributes
  include:
    domains:
      - climate
      - sensor
      - switch
      - automation
```

```yaml
# automations.yaml: panel → HA, for all thermostats
- id: panel_climate_commands
  alias: Panel climate commands
  mode: queued
  max: 20
  triggers:
    - trigger: mqtt
      topic: panel/climate/+/+
  variables:
    entity: "climate.{{ trigger.topic.split('/')[2] }}"
    command: "{{ trigger.topic.split('/')[3] }}"
  conditions:
    - "{{ entity in states.climate | map(attribute='entity_id') | list }}"
  actions:
    - choose:
        - conditions: "{{ command == 'set_temperature' and is_number(trigger.payload) }}"
          sequence:
            - action: climate.set_temperature
              target:
                entity_id: "{{ entity }}"
              data:
                temperature: "{{ trigger.payload | float }}"
        - conditions: "{{ command == 'set_hvac_mode' and trigger.payload in ['heat', 'off'] }}"
          sequence:
            - action: climate.set_hvac_mode
              target:
                entity_id: "{{ entity }}"
              data:
                hvac_mode: "{{ trigger.payload }}"
```

```yaml
# automations.yaml: panel → HA, for all switches
- id: panel_switch_commands
  alias: Panel switch commands
  mode: queued
  max: 20
  triggers:
    - trigger: mqtt
      topic: panel/switch/+/set
  variables:
    entity: "switch.{{ trigger.topic.split('/')[2] }}"
  conditions:
    - "{{ entity in states.switch | map(attribute='entity_id') | list }}"
    - "{{ 'heizung' not in entity }}"   # example: relays that belong to a thermostat
    - "{{ trigger.payload in ['ON', 'OFF'] }}"
  actions:
    - action: "switch.turn_{{ trigger.payload | lower }}"
      target:
        entity_id: "{{ entity }}"
```

To run automations or turn them on and off from the panel, also copy block 4 of the **Home Assistant** tab.

Then open **Pages & Tiles** in the web interface:

1. Click **Find Home Assistant entities**.
2. Click **Add all thermostats** to get new pages with a tile for each one, or select a tile and choose an entity under **Fill from Home Assistant**.
3. Check the tiles and click **Save & apply**.

- An entity appears after its first change since `mqtt_statestream` was set up. The broker keeps the values, so deleted entities stay in the list until their retained topics are removed.
- `base_topic` must be a single level (`ha`, not `home/ha`) for the search.
- `sensor` includes the sensors of the Home Assistant phone app (e.g. location). Use `entity_globs` such as `sensor.*_temperature` instead of the domain to publish less.
- Umlauts are replaced in the titles (ü → ue), because the panel's fonts do not contain them.

The topics can also be entered by hand, e.g. for `climate.living_room`:

| Field | Value |
|---|---|
| Target temperature state topic | `ha/climate/living_room/temperature` |
| Current temperature state topic | `ha/climate/living_room/current_temperature` |
| Target temperature command topic | `panel/climate/living_room/set_temperature` |
| Mode state topic | `ha/climate/living_room/state` |
| Mode command topic | `panel/climate/living_room/set_hvac_mode` |
| Heating state topic for the flame | `ha/climate/living_room/hvac_action` |

## PNMT-UDP

The panel can also be a PNMT-UDP v1 node (subset): it sends **BOOT** after every start and a **HEARTBEAT** every
60 s (configurable), and runs the **COMMAND**s PNMTD delivers in the answer, replying with **CMD_RESULT**.
Configure it under **Network → PNMT**. Commands are UTF-8 text `<path>[ <argument>]`:

| Command | RESULT |
|---|---|
| `cmd/wake`, `cmd/sleep`, `cmd/brightness 120`, `cmd/page 2`, `cmd/message Dinner is ready` | `OK` |
| `cmd/reboot` | `OK`, then restart (BOOT reason 5) |
| `get/state` · `get/sensor` · `get/message` · `get/info` | JSON |
| `ping` | `pong` |

PNMT node setup: key family HMAC-SHA1, suite HMAC-SHA1/64 and/or NONE, session mode without JOIN.
Details: [docs/PNMT.md](docs/PNMT.md), protocol: [docs/PNMT-UDP.md](docs/PNMT-UDP.md).

## Command line

Open the serial console (115200 baud, `pio device monitor`) or the **Console** tab of the web interface and type `help`:

```
panel> wifi "My network" secret-password
panel> set mqtt.host 192.168.1.10
panel> status
```

| Command | Purpose |
|---|---|
| `about` · `status` · `sensor` · `log [lines]` | Version and author, state of the device, built-in sensor, last log lines |
| `wake` · `sleep` · `brightness 120` · `page 2` · `message Dinner is ready` | Control the panel |
| `get [key]` · `set <key> <value>` | Show / change settings, e.g. `get mqtt`, `set pages[0].tiles[0].title Clock` |
| `config export` · `config import <JSON>` | Whole configuration on one line |
| `wifi` · `wifi scan` · `wifi <ssid> [password]` | Show, scan, connect |
| `pnmt [heartbeat \| reset-counter]` · `net dns <host>` · `net tcp <host> <port>` | PNMT and network tests |
| `cmd <path> [argument]` | Run an MQTT/PNMT command, e.g. `cmd get/info` |
| `reboot` · `factory-reset yes` | Restart / erase the configuration |
| `menu` | Numbered menu (serial console only) |

- On the serial console, Tab completes commands and config keys, and the arrow keys recall earlier commands.
- `set` saves and applies immediately. It rejects values that are out of range or too long.
  An empty tile needs a type first: `set pages[0].tiles[1] {"type":"light","title":"Lamp"}`.
- `brightness` is not saved by itself, but the next saved change stores it, too.
- **Passwords are shown** in the output (`get`, `wifi`, `status`, `config export`), but never written to the log.
  Set a web password: without one, anyone in the network can read them in the web console.

## Project Structure

```
src/
  app/    config, power management, orchestration (discovery, telemetry), command dispatcher (MQTT + PNMT), command line, log
  hw/     display, touch and backlight (LovyanGFX)
  net/    WiFi manager, MQTT task, web server / REST API / OTA, PNMT-UDP client
  ui/     LVGL pages, tiles, detail pages, pop-ups, settings & system pages, theme
lib/pnmt/ PNMT-UDP v1 codec (platform-independent; host tests: pio test -e native)
lib/console/ building blocks of the command line (platform-independent, host tests)
lib/topics/ MQTT topic filters and message collection for the entity search (platform-independent, host tests)
lib/rings/ renderer of the start animation (platform-independent)
lib/iconnames/ finds icons by name (platform-independent)
assets/   icon font and names (embedded into the firmware at build time)
web/      web interface (embedded into the firmware at build time)
tools/    build scripts
docs/     board notes, plan, development notes
```

More: [docs/Plan.md](docs/Plan.md) (design) · [docs/Development.md](docs/Development.md) (build, architecture, REST API, hardware checklist).

## Built With

[PlatformIO](https://platformio.org/) · [Arduino-ESP32](https://github.com/espressif/arduino-esp32) ·
[LVGL](https://lvgl.io/) · [LovyanGFX](https://github.com/lovyan03/LovyanGFX) ·
[ArduinoJson](https://arduinojson.org/) · [PubSubClient](https://github.com/knolleary/pubsubclient) ·
[Material Design Icons](https://pictogrammers.com/library/mdi/) ([license](assets/LICENSE-mdi.txt))

Display timing and pinout based on the [openHASP](https://github.com/HASwitchPlate/openHASP) configuration for this board.

## Author

**Philipp Albrecht** · [philipp@uisa.ch](mailto:philipp@uisa.ch) · [www.uisa.ch](https://www.uisa.ch)
