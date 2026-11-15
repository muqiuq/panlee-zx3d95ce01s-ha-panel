# PNMT-UDP Client — Implementation Plan

Goal: make the panel a **PNMT-UDP v1 node**, alongside MQTT. It sends BOOT and HEARTBEAT to PNMTD and runs the COMMANDs PNMTD queues for it, answering with CMD_RESULT.

**Status:** implemented (steps 1–9 of §6); codec tests pass, firmware builds. End-to-end test against PNMTD (§7) is pending.

Reference implementation: `~/source/action-screen-wt32` (Action Screen, WT32-SC01). Its client is generic and not tied to that board, so most of it is **copied verbatim**. Only the command set, the restart/boot-reason plumbing and the UI/status glue differ.

Reference docs to read first:
- `action-screen-wt32/docs/Plan.md` §9 (scope, flow, validation, counter, execute-once, testing)
- `action-screen-wt32/docs/PNMT-UDP.md` (protocol spec, redacted)
- `action-screen-wt32/docs/Development.md` → "PNMT-UDP client"

## 1. Scope (same as the reference)

| Part | Implemented |
|---|---|
| Transport | UDP, server port 5028 (configurable), one random local port per boot (NAT-friendly) |
| Suites | `NONE` (0) and `HMAC-SHA1/64` (11), selectable. No encryption. |
| Uplinks | `HEARTBEAT` (0x0), `CMD_RESULT` (0x3), `BOOT` (0x4) |
| Downlinks | `ACK` (0x8), `COMMAND` (0x9); everything else is rejected |
| Not implemented | `DATA`, `EVENT`, `JOIN`, OTA, other suites |

Behavior copied unchanged: BOOT first after every start (until answered), HEARTBEAT every `heartbeatSeconds`, listen `responseTimeoutMs` after every uplink, up to 2 identical retransmissions with A = 1, `M = 1` triggers an immediate heartbeat, downlinks only from the server's IP/port, async DNS in a short-lived task (`pnmt-dns`), frame counter in NVS with blocks of 16, last 32 CMD_IDs + results in RTC memory (execute once, also across software restarts), offline/“problem” after 3 unanswered exchanges.

PNMTD node setup: key family HMAC-SHA1, suite HMAC-SHA1/64 and/or NONE, session mode without JOIN, ACK mode "on request".

## 2. Files

### 2.1 Copy verbatim

| From `action-screen-wt32` | To this repo | Notes |
|---|---|---|
| `lib/pnmt/library.json`, `lib/pnmt/src/pnmt.h`, `lib/pnmt/src/pnmt.cpp` | `lib/pnmt/` | Platform-independent codec, HMAC injected. No changes. |
| `test/test_pnmt/test_main.cpp` | `test/test_pnmt/` | 56 native codec tests (RFC 2202 + Python-generated vectors). No changes. |
| `docs/PNMT-UDP.md` | `docs/PNMT-UDP.md` | Protocol spec (redacted). |
| `src/net/pnmt_client.h` | `src/net/pnmt_client.h` | No changes (comment: point to `docs/PNMT.md` instead of `docs/Plan.md section 9`). |
| `src/net/pnmt_client.cpp` | `src/net/pnmt_client.cpp` | Unchanged except the include `app/commands.h` (new here, §3) and `app::utf8Truncate` (new here, §2.2). Everything else it uses (`app::config.pnmt`, `app::bootReasonCode()`, `app::restartNow()`, `app::RestartReason`, `FIRMWARE_VERSION`) is added in §2.2/§4. |
| `.gitignore` entry `docs/pnmt-udp-*.md` | `.gitignore` | Raw PNMT admin exports contain the node key. |

### 2.2 Copy and adapt

| Reference | Here | Change |
|---|---|---|
| `src/app/config.h` `PnmtSuite`, `PnmtConfig`; `Config::pnmt` | `src/app/config.h` | Verbatim. |
| `src/app/config.cpp` `suiteName()`, `pnmt` block in `configFromJson` / `configToJson` | `src/app/config.cpp` | Verbatim; the helpers (`readStr`, `readSecret`, `readNum`, `readBool`, `putSecret`) already exist with the same signatures. Key is masked as `********` like the other secrets. |
| `src/app/content.cpp` `utf8Truncate()` | `src/app/commands.cpp` (declared in `commands.h`) | This repo has no `content.*`; put it next to the dispatcher. |
| `src/app/app.cpp` `RestartReason`, `restartMarker` (`RTC_NOINIT_ATTR`), `computeBootReason()`, `bootReasonCode()`, `restartNow()`, `scheduleRestart(delay, reason)` | `src/app/app.h/.cpp` | Verbatim. Replace the existing `scheduleRestart(uint32_t)` and every direct `ESP.restart()` (§4). |
| `src/app/commands.h/.cpp` (`CommandResult`, `splitCommand`, `parseOnOff`, `parseInt`, `ok`, `fail`) | `src/app/commands.h/.cpp` | Keep the skeleton and helpers; **replace the command table** (§3). Drop the `Source` parameter (this repo has no live-state sources). |
| `src/net/web_portal.cpp` `pnmt` block in `handleStatus`, `handlePnmt()`, route `/api/pnmt` | `src/net/web_portal.cpp` | Verbatim. |
| `src/ui/sysinfo.cpp` `sysPnmtText()` | `src/ui/system_page.cpp` | Add a "PNMT" section next to WiFi/MQTT, refreshed like the others. |
| `web/index.html` PNMT card (Network tab), status card/badge, `pnmtKv`, `pnmtUi`, `pnmtProblem`, `KEYRE`, heartbeat / reset-counter buttons, "PNMT commands" cheat sheet | `web/index.html` | Copy markup and JS; adapt to this file's helpers (`api()`, `toast()`, `kv()`, `data-after`). Replace the cheat-sheet rows (`PC`) with the commands from §3. Block saving when `pnmtProblem()` reports an error. |
| `platformio.ini` `test_ignore`, `[env:native]` | `platformio.ini` | See §5. |

## 3. Command set (panel-specific)

COMMAND bytes are UTF-8 text `<path>[ <argument>]` (≤ 480 bytes). The paths are the MQTT topic suffixes, so **MQTT and PNMT share one dispatcher**: `app::runCommand(path, arg)` in `src/app/commands.cpp`. The existing `handleCommand()` in `app.cpp` moves there; `processMqtt()` calls `runCommand("cmd/" + suffix, payload)` and logs non-zero STATUS.

| Command | Example | RESULT | Today (MQTT) |
|---|---|---|---|
| `cmd/wake` | `cmd/wake` | `OK` | `<base>/cmd/wake` |
| `cmd/sleep` | `cmd/sleep` | `OK` | `<base>/cmd/sleep` |
| `cmd/brightness <10-255>` | `cmd/brightness 120` | `OK` (STATUS 2 if out of range) | `<base>/cmd/brightness` |
| `cmd/page <n>` | `cmd/page 2` | `OK` (STATUS 2 unless 1 … page count); wakes the display | `<base>/cmd/page` |
| `cmd/message <text or JSON>` | `cmd/message Dinner is ready` / `cmd/message {"title":"Door","text":"Open?","buttons":"yes_no","id":"door1"}` | `OK`, STATUS 2 with the parser error | `<base>/cmd/message` |
| `cmd/reboot` | `cmd/reboot` | `OK`, then restart with BOOT reason 5 | `<base>/cmd/reboot` |
| `get/state` | | JSON `{page, pages, display, brightness}` | new |
| `get/sensor` | | JSON `{temperature, humidity}` (offsets applied); STATUS 3 `no sensor` if the SHT20 is missing | new (MQTT has `<base>/sensor`) |
| `get/message` | | JSON `{id, open, answer, time}` of the last pop-up | new: the pop-up answer goes to MQTT `message/response` only, PNMT polls it with this |
| `get/info` | | JSON `{version, uptime, ip, rssi, heapInternal, psram, mqtt}` | new |
| `ping` | | `pong` | new |

Notes:
- `get/*` and `ping` are read-only: they are recomputed on a repeated CMD_ID if the stored result (> 96 bytes) was not kept. This logic lives in `pnmt_client.cpp` (`readOnly`) and needs no change as long as the naming stays `get/*`.
- `cmd/brightness` changes `config.display.brightness` without saving (as today) and must still publish telemetry: `runCommand` calls a new `app::requestTelemetry()` (sets a flag; `processMqtt()` publishes on the next pass). Same for `cmd/wake`/`cmd/sleep` so HA sees the display state.
- Behavior change for MQTT: out-of-range `cmd/brightness` / `cmd/page` are now rejected (logged) instead of clamped / ignored. HA discovery already limits brightness to 10–255.
- MQTT subscriptions stay as they are (`<base>/cmd/#`); `get/*` and `ping` are PNMT-only, since MQTT already has the telemetry/sensor topics.
- STATUS values (from the reference): 0 OK, 1 unknown command / not UTF-8, 2 invalid argument, 3 failed, 4 busy (during OTA upload), 128 commands disabled (`pnmt.allowCommands = false`).
- Tile commands (switch/light/cover …) are **not** exposed: they go to HA via MQTT, PNMT has no HA path.

## 4. Integration in this repo

`src/app/app.cpp`:
- `setup()`: `bootReason = computeBootReason();` first; `net::pnmtBegin();` after `net::webBegin()`.
- `loop()`: `net::pnmtLoop();` after `processMqtt()`. Pending restart → `restartNow(restartReason)` instead of `ESP.restart()`.
- `applyConfig()`: `net::pnmtConfigure();` after `configureMqtt()`.
- `maintainWifiWatchdog()`: `restartNow(RestartReason::Software)`.
- `publishTelemetry()`: add `doc["pnmt"] = net::pnmtStateName();`. Optional: an HA discovery diagnostic sensor "PNMT" (`{{ value_json.pnmt }}`).

Restart call sites to convert:

| Where | New call |
|---|---|
| `src/ui/system_page.cpp` reboot button (`ESP.restart()`) | `app::restartNow(app::RestartReason::Command)` |
| `src/net/web_portal.cpp` `/api/reboot`, `/api/factory-reset` | `app::scheduleRestart(500, app::RestartReason::Command)` |
| `src/net/web_portal.cpp` OTA done | `app::scheduleRestart(1000, app::RestartReason::Software)` |
| MQTT `cmd/reboot` (via `runCommand` → `r.restart`) | `scheduleRestart(500, RestartReason::Command)` in `processMqtt()` |
| PNMT `cmd/reboot` | handled inside `pnmt_client.cpp` (restarts after the CMD_RESULT exchange) |

Threading: unchanged model. The PNMT state machine is non-blocking and runs in the main loop (core 1), so `runCommand` can touch LVGL and `config` directly, exactly like MQTT dispatch. Only DNS runs in its own short-lived task.

Status surfaces:
- `GET /api/status` → `pnmt` object (state, problem, serverIp, fcnt, sent, answered, timeouts, rejected, commands, lastAnswerAgo, lastCommand, lastCommandId, lastStatus, lastReject)
- `POST /api/pnmt?action=heartbeat|reset-counter`
- System page section "PNMT", web Status card + badge, MQTT `telemetry.pnmt`

Config (`/config.json`, defaults from the reference):

```json
"pnmt": { "enabled": false, "host": "", "port": 5028, "deviceId": 0, "suite": "hmac-sha1-64",
          "key": "", "heartbeatSeconds": 60, "requestAck": true, "responseTimeoutMs": 2000,
          "allowCommands": true }
```

The frame counter is **not** in the config but in NVS (`Preferences` namespace `pnmt`, key `fcnt`), so config import and factory reset keep it. `default_16MB.csv` already has an NVS partition; nothing else in this firmware uses NVS yet.

## 5. Build

`platformio.ini`:

```ini
[platformio]
default_envs = smartpanlee          ; otherwise `pio run` also tries to build src/ for native

[env:smartpanlee]
...
test_ignore = test_pnmt             ; host-only tests

; Host-side unit tests for the PNMT-UDP codec (lib/pnmt): pio test -e native
[env:native]
platform = native
test_framework = unity
build_flags = -std=c++17
```

No new `lib_deps`: `lib/pnmt` is picked up as a local library; HMAC-SHA1 comes from `mbedtls/md.h` (ESP-IDF), `WiFiUDP` and `Preferences` from the Arduino core.

ESP32-S3 check: the RTC dedupe table (`RTC_NOINIT_ATTR`, ~3.2 KB) plus `restartMarker` must fit RTC memory. If the link fails, lower `kDedupeEntries` to 16.

## 6. Steps

1. Copy `lib/pnmt/`, `test/test_pnmt/`, `docs/PNMT-UDP.md`; update `platformio.ini` (§5); run `~/.platformio/penv/bin/pio test -e native`.
2. Port restart reasons / boot reason into `app.*` and convert all restart call sites (§4).
3. Add `commands.*` with `runCommand` + `utf8Truncate`; move `handleCommand` out of `app.cpp`; MQTT uses the dispatcher. Verify MQTT commands still work.
4. Add `PnmtConfig` + JSON (de)serialization.
5. Copy `pnmt_client.*`; wire `pnmtBegin` / `pnmtLoop` / `pnmtConfigure`; telemetry field.
6. Web portal: status block, `/api/pnmt`; system page section.
7. Web UI: Network-tab PNMT card, status card/badge, command cheat sheet (§3).
8. Docs: link this file from `Plan.md` (architecture diagram: `PNMTD <-- UDP 5028 --> Panel`), add PNMT rows to `Development.md` (source layout, REST API, threading, verification checklist), README section with examples.
9. Build `~/.platformio/penv/bin/pio run -e smartpanlee`.

## 7. Testing

- **Unit:** `pio test -e native` (copied codec tests, unchanged).
- **End-to-end** against a local PNMTD (`<host>:5028`), node with HMAC-SHA1/64:
  1. BOOT appears in PNMTD with the firmware version and reason 1 after power-on.
  2. Heartbeats arrive every `heartbeatSeconds`; "Send heartbeat now" fetches a queued command immediately.
  3. Queue `ping`, `get/state`, `get/sensor`, `cmd/page 2`, `cmd/brightness 50`, `cmd/message Hello`, a bad argument (`cmd/page 99` → STATUS 2), an unknown path (STATUS 1).
  4. `cmd/reboot`: one restart, BOOT reason 5; drop the CMD_RESULT (e.g. stop PNMTD briefly) and check the redelivered command is answered from RTC without a second reboot.
  5. Wrong key → `rejected` grows, state `no_answer` after 3 exchanges, PNMT shown as problem on the status page.
  6. Power cycle → counter continues (≤ 16 skipped), PNMTD accepts it.
  7. Suite NONE works; the web UI shows the warning.

## 8. Open questions

- Should tile presses or message answers also go to PNMT as `EVENT` uplinks? Not in the reference either; leave out for now.
- Should the panel's offline indicator (if added later) include `pnmtProblem()` like the reference?
