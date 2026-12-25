#pragma once

#include "config.h"

namespace app {

constexpr uint32_t kWatchdogSeconds = 30;

// Why the firmware restarts itself; reported as the PNMT BOOT reason after the restart.
enum class RestartReason : uint8_t {
    Software = 4,  // OTA update, WiFi watchdog
    Command = 5,   // reboot requested by PNMT, MQTT, the web interface or on the device
};

void setup();
void loop();

// Seconds since WiFi was last connected (0 while connected or when the reboot feature is off).
uint32_t wifiOfflineSeconds();

// Applies `config` after it changed; `previous` is used to detect what needs restarting.
void applyConfig(const Config& previous);
void scheduleRestart(uint32_t delayMs, RestartReason reason);
void restartNow(RestartReason reason);
// PNMT BOOT REASON of the current boot (pnmt::BootReason values).
uint8_t bootReasonCode();
// Why the chip restarted, as text ("power on", "task watchdog", ...).
const char* resetReasonName();
// Publishes telemetry on the next loop pass (after a command changed brightness or display state).
void requestTelemetry();

}  // namespace app
