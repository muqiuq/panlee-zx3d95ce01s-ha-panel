# Thermostats: Connecting Home Assistant to the Panel

How the five `generic_thermostat` entities can be shown and controlled on the panel, with the options compared.

**Recommendation:** [option A](#a-statestream--one-automation-no-firmware-change). It works with the current firmware, which is meant to stay largely as it is.
If something is missing in daily use, a few [small additions](#optional-small-firmware-additions) can follow one at a time, without changing the Home Assistant side.

In every option except E, `generic_thermostat` stays in charge of the relays. The panel is only a remote control, so heating keeps working when the panel is off.

## What has to be exchanged

| Entity (expected ID) | Presets home / sleep / away |
|---|---|
| `climate.kuche` | 21 / 18 / 16 |
| `climate.wohnzimmer_raumheizung` | 21 / 18 / 16 |
| `climate.bad_raumheizung` | 21 / 18 / 16 |
| `climate.wohnzimmer_bodenheizung` | 20 / 16 / 14 |
| `climate.dachgeschoss` | 21 / 18 / 16 |

The IDs are derived from the names; check them in Home Assistant under **Developer tools → States**. All five use 15–30 °C in steps of 0.5.

| Value | Home Assistant source | Thermostat tile today |
|---|---|---|
| Current temperature | attribute `current_temperature` | yes |
| Target temperature | attribute `temperature` | yes, can be changed |
| Mode (`heat` / `off`) | state | yes, can be changed |
| Heating right now (`heating` / `idle` / `off`) | attribute `hvac_action` | **no**, guessed from target > current |
| Preset (`none`, `home`, `sleep`, `away`) | attribute `preset_mode` | **no** |

Why the missing values matter:

- **Heating:** because of the tolerances, the tile color can be wrong. With a target of 21 °C the kitchen heats until the sensor is above 21.5 °C, but the tile stops showing "active" at 21 °C.

## Comparison

| | Home Assistant side | Panel firmware | Mode, preset, heating state | Main drawback |
|---|---|---|---|---|
| **A** Statestream + automation (recommended) | ~40 lines of YAML | none; the web interface finds the entities | mode only | no preset, heating state is guessed |
| **A+** A with small additions | same as A | small | mode and heating state | no preset |
| **B** One JSON topic per thermostat | template automation | small | yes | a new template for every kind of entity |
| **C** Entity binding | A, plus preset commands | medium | yes | firmware work |
| **D** Home Assistant API directly | access token only | large | yes | token on the panel, second connection to maintain |
| **E** Panel as the thermostat | replaces `generic_thermostat` | large | yes | heating depends on the panel |
| **F** ESPHome instead of this firmware | ESPHome integration | complete rewrite | yes | gives up the existing firmware |

## A: Statestream + one automation (no firmware change)

`mqtt_statestream` publishes the thermostat values as retained topics. One automation handles the commands of all thermostats.

```yaml
# configuration.yaml
mqtt_statestream:
  base_topic: ha
  publish_attributes: true   # required: the temperatures are attributes
  include:
    domains:
      - climate
      - sensor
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

No entity has to be listed: thermostats added later are included automatically. In return, everybody with access to the broker can set every thermostat.

On the panel, open **Pages & Tiles** in the web interface, click **Find Home Assistant entities**, then **Add all thermostats** and **Save & apply**. This creates two pages with the five tiles, including topics and limits.

Good to know:

- An entity can only be found after it has changed once since `mqtt_statestream` was set up. From then on the broker keeps the last value.
- The panel fonts contain no umlauts, so the title becomes `Kueche`.
- A thermostat that is `off` stays off when a new target is set. Tap **Heat** on its detail page to switch it on.

<details>
<summary>Topics, if the tiles are entered by hand</summary>

| Field | Value (kitchen) |
|---|---|
| Target temperature state topic | `ha/climate/kuche/temperature` |
| Current temperature state topic | `ha/climate/kuche/current_temperature` |
| Target temperature command topic | `panel/climate/kuche/set_temperature` |
| Mode state topic | `ha/climate/kuche/state` |
| Mode command topic | `panel/climate/kuche/set_hvac_mode` |
| Min / Max / Step / Decimals | 15 / 30 / 0.5 / 1 |

</details>

## Optional: small firmware additions

Each of these stands alone and leaves pages, tiles and existing configurations unchanged:

1. **Real heating state** (`src/ui/tile.*`, `src/app/config.*`, `web/index.html`): an optional topic field on the thermostat tile for `hvac_action`, so that the color is correct. If it is empty, the tile behaves as today.
2. **Lost connection** (`src/ui/`): gray out values when MQTT is disconnected or `homeassistant/status` reports `offline`. Today the last values simply stay on the screen.
3. **Old commands** (`src/net/mqtt_service.cpp`): discard tile commands while MQTT is disconnected. Today they are queued and sent on reconnect, so a target could be applied hours later.
4. **Fonts** with umlauts.

Number 3 is the most useful one, because it affects the heating and not just the display.

## B: One JSON topic per thermostat

Instead of statestream, an automation publishes all values of a thermostat as one retained message, e.g. to `panel/climate/kuche/state`:

```json
{"mode":"heat","action":"heating","current":20.4,"target":21,"preset":"home","min":15,"max":30,"step":0.5}
```

- **For:** one topic per tile, all values arrive together, and the limits come from Home Assistant.
- **Against:** the template has to be written and maintained in Home Assistant, and lights or covers would each need their own.
- **Firmware:** the thermostat tile reads JSON, plus the display changes from the small additions.

A good choice if thermostats remain the only entities on the panel.

## C: Entity binding in the firmware

The tile gets a single field, **Entity** = `climate.kuche`, and the panel derives all topics from it:

| Purpose | Topic |
|---|---|
| Read | `ha/climate/kuche/state`, `…/temperature`, `…/current_temperature`, `…/hvac_action`, `…/preset_mode`, `…/min_temp`, `…/max_temp`, `…/target_temp_step` |
| Write | `panel/climate/kuche/set_temperature`, `…/set_hvac_mode`, `…/set_preset_mode` |

The state topics already come from A; the automation would also have to handle the preset. The manual topic fields stay available, so existing tiles keep working, and the same binding can later serve lights, covers and sensors.

Firmware changes, on top of the small additions:

1. **Configuration** (`src/app/config.*`, `web/index.html`): entity per tile, plus one state prefix (`ha`) and one command prefix (`panel`).
2. **Detail page** (`src/ui/tile.*`): buttons for home/sleep/away.
3. **Queue size** (`src/net/mqtt_service.cpp`): the inbound queue holds 64 messages. Five thermostats alone deliver 40 retained values on connect, so it should be larger.

Entering topics is no longer a reason for it, since the web interface finds the entities. Worth it only if presets should be controlled from the panel.

## D: Home Assistant API directly

The panel connects to Home Assistant over WebSocket, subscribes to the entities and calls the climate actions itself. MQTT is not needed for tiles.

- **For:** no statestream, no automation, and the web interface could offer a list of entities to choose from.
- **Against:** needs a WebSocket client with reconnect handling and parsing of large messages on the ESP32.
- **Security:** the long-lived access token is valid for ten years and has all rights of its user. Use a separate non-admin user, and set a web password, because the panel's console shows stored secrets.

The REST API is a simpler variant (`GET /api/states/climate.kuche`, `POST /api/services/climate/set_temperature`), but the panel would have to poll, so changes appear with a delay.

Worth it only if the panel should become a general Home Assistant client without MQTT.

## E: Panel as the thermostat

The panel controls the temperature itself and announces a `climate` entity through MQTT discovery. Home Assistant only switches the relay.

- **For:** one panel per room would be a complete thermostat with its own sensor.
- **Against:** a panel reboot, update or WiFi failure affects the heating, and tolerances, minimum cycle, keep-alive and presets would have to be rebuilt in the firmware.

MQTT discovery does not help with the existing thermostats either: it would create additional `climate` entities instead of showing the ones you have. Not recommended.

## F: ESPHome instead of this firmware

ESPHome lists this board (`ZX3D95CE01S-TR-4848`) for its `mipi_rgb` display driver. It can read climate attributes and call actions over its own encrypted connection, without MQTT.

- **For:** close integration, and the communication part is maintained by the ESPHome project.
- **Against:** pages, web tile editor, pop-ups, command line and PNMT would be lost or have to be rebuilt in YAML, and every layout change needs a new build.

Not an option as long as the existing firmware is to be kept.

## Extra: panel sensor for the bathroom

`Bad Raumheizung` currently uses `sensor.wohnzimmer_temperatur`. If that is only a stopgap, a panel in the bathroom could provide the value: its built-in sensor already appears in Home Assistant through MQTT discovery and can be used as `target_sensor`.

- Calibrate the temperature offset first, since the panel warms its own sensor.
- Reduce the publish threshold from 0.3 to about 0.1 °C, otherwise it adds to the thermostat's tolerance.
- Read the first point below: if the panel goes offline, the thermostat continues with the last value.

## Check in the current thermostat configuration

- **A failed sensor does not stop the heating.** `generic_thermostat` keeps the last temperature, and `keep_alive` keeps repeating the "on" command every 30 seconds. `keep_alive` only protects against a Home Assistant failure, and only if the relay switches itself off without the signal.
- **An empty Shelly H&T battery goes unnoticed.** The MQTT sensors have no `expire_after`, so they show the last value forever instead of becoming `unavailable`. The Shelly reports at least every 2 hours on battery, so add `expire_after: 10800` (3 hours) to each sensor. This alone does not stop the heating: also add an automation that sends a notification, or sets the thermostat to `off`, when a sensor becomes `unavailable`.
- **Bad uses the living room sensor.** The bathroom is therefore heated according to the living room temperature. Intended?
- **Wohnzimmer Bodenheizung:** `away_temp: 14` is below `min_temp: 15`. Use the same value for both, otherwise the panel cannot set the away temperature.

## Next steps

1. Set up A and add the thermostats to the panel.
2. Check both directions: change the target on the panel and in Home Assistant.
3. Use it for a while, then decide which of the small additions are worth it.

## Sources

Home Assistant: [Generic thermostat](https://www.home-assistant.io/integrations/generic_thermostat/) ·
[MQTT Statestream](https://www.home-assistant.io/integrations/mqtt_statestream/) ·
[MQTT climate](https://www.home-assistant.io/integrations/climate.mqtt/) ·
[WebSocket API](https://developers.home-assistant.io/docs/api/websocket) ·
[REST API](https://developers.home-assistant.io/docs/api/rest) ·
[Access tokens](https://developers.home-assistant.io/docs/auth_api).
ESPHome: [mipi_rgb](https://esphome.io/components/display/mipi_rgb/) ·
[Home Assistant sensor](https://esphome.io/components/sensor/homeassistant/)
