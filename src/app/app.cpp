#include "app.h"

#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_attr.h>
#include <esp_system.h>
#include <esp_heap_caps.h>
#include <esp_task_wdt.h>

#include "cli.h"
#include "commands.h"
#include "hw/climate_sensor.h"
#include "hw/display.h"
#include "log.h"
#include "net/mqtt_service.h"
#include "net/pnmt_client.h"
#include "net/web_portal.h"
#include "net/wifi_manager.h"
#include "power.h"
#include "ui/background.h"
#include "ui/lvgl_port.h"
#include "ui/page_manager.h"
#include "ui/splash.h"
#include "ui/ui.h"
#include "version.h"

namespace app {

namespace {

constexpr uint32_t kTelemetryIntervalMs = 60000;
constexpr size_t kInternalMaxBytes = 128;
constexpr uint32_t kLowHeapBytes = 25000;
constexpr uint32_t kRestartMagic = 0x52535400;  // "RST" + reason in the low byte

// Survives software restarts: the reason of a restart this firmware asked for.
RTC_NOINIT_ATTR uint32_t restartMarker;

uint8_t bootReason = 0;
bool uiReady = false;
uint32_t restartAtMs = 0;
RestartReason restartReason = RestartReason::Software;
bool telemetryRequested = false;
uint32_t lastTelemetryMs = 0;
uint32_t lastSensorPublishMs = 0;
float publishedTemperature = NAN;
float publishedHumidity = NAN;
uint32_t seenConnections = 0;
bool mdnsStarted = false;
uint32_t lastWifiOkMs = 0;

uint8_t computeBootReason() {
    const uint32_t marker = restartMarker;
    restartMarker = 0;
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON: return 1;
        case ESP_RST_TASK_WDT:
        case ESP_RST_INT_WDT:
        case ESP_RST_WDT: return 2;
        case ESP_RST_BROWNOUT: return 3;
        case ESP_RST_PANIC: return 128;
        case ESP_RST_SW:
            if ((marker & 0xFFFFFF00u) == kRestartMagic) {
                return static_cast<uint8_t>(marker & 0xFF);
            }
            return 4;
        default: return 0;
    }
}

void configureTime() {
    configTzTime(config.time.timezone.c_str(), config.time.ntpServer.c_str());
}

void configureMqtt() {
    net::MqttSettings s;
    s.host = config.mqtt.host;
    s.port = config.mqtt.port;
    s.user = config.mqtt.user;
    s.password = config.mqtt.password;
    s.clientId = config.wifi.hostname;
    s.baseTopic = config.mqtt.baseTopic;
    s.topics = ui::subscriptions();
    net::mqttConfigure(s);
}

void publishTelemetry() {
    JsonDocument doc;
    doc["rssi"] = WiFi.RSSI();
    doc["ip"] = WiFi.localIP().toString();
    doc["uptime"] = millis() / 1000;
    doc["heap"] = ESP.getFreeHeap();
    doc["psram"] = ESP.getFreePsram();
    doc["brightness"] = config.display.brightness;
    doc["display"] = powerStateName();
    doc["page"] = ui::currentPage();
    doc["pnmt"] = net::pnmtStateName();
    String out;
    serializeJson(doc, out);
    net::mqttPublish(config.mqtt.baseTopic + "/telemetry", out, true);
}

void publishDiscoveryEntity(const char* component, const char* key, JsonDocument& doc) {
    const String id = "panel_" + deviceId();
    const String base = config.mqtt.baseTopic;
    doc["unique_id"] = id + "_" + key;
    doc["object_id"] = config.wifi.hostname + "_" + key;
    doc["availability_topic"] = base + "/status";
    JsonObject dev = doc["device"].to<JsonObject>();
    dev["identifiers"].to<JsonArray>().add(id);
    dev["name"] = config.wifi.hostname;
    dev["manufacturer"] = "uisa.ch";
    dev["model"] = DEVICE_MODEL;
    dev["sw_version"] = FIRMWARE_VERSION;
    dev["configuration_url"] = "http://" + WiFi.localIP().toString() + "/";

    String payload;
    serializeJson(doc, payload);
    net::mqttPublish(config.mqtt.discoveryPrefix + "/" + component + "/" + id + "/" + key + "/config", payload, true);
}

void publishDiscovery() {
    if (!config.mqtt.discovery) {
        return;
    }
    const String base = config.mqtt.baseTopic;
    const String telemetry = base + "/telemetry";
    {
        JsonDocument d;
        d["name"] = "WiFi signal";
        d["state_topic"] = telemetry;
        d["value_template"] = "{{ value_json.rssi }}";
        d["unit_of_measurement"] = "dBm";
        d["device_class"] = "signal_strength";
        d["state_class"] = "measurement";
        d["entity_category"] = "diagnostic";
        publishDiscoveryEntity("sensor", "rssi", d);
    }
    {
        JsonDocument d;
        d["name"] = "Uptime";
        d["state_topic"] = telemetry;
        d["value_template"] = "{{ value_json.uptime }}";
        d["unit_of_measurement"] = "s";
        d["device_class"] = "duration";
        d["entity_category"] = "diagnostic";
        publishDiscoveryEntity("sensor", "uptime", d);
    }
    {
        JsonDocument d;
        d["name"] = "Display";
        d["state_topic"] = telemetry;
        d["value_template"] = "{{ value_json.display }}";
        publishDiscoveryEntity("sensor", "display", d);
    }
    {
        JsonDocument d;
        d["name"] = "Brightness";
        d["state_topic"] = telemetry;
        d["value_template"] = "{{ value_json.brightness }}";
        d["command_topic"] = base + "/cmd/brightness";
        d["min"] = 10;
        d["max"] = 255;
        d["entity_category"] = "config";
        publishDiscoveryEntity("number", "brightness", d);
    }
    {
        JsonDocument d;
        d["name"] = "Reboot";
        d["command_topic"] = base + "/cmd/reboot";
        d["payload_press"] = "1";
        d["device_class"] = "restart";
        d["entity_category"] = "config";
        publishDiscoveryEntity("button", "reboot", d);
    }
    {
        JsonDocument d;
        d["name"] = "Wake display";
        d["command_topic"] = base + "/cmd/wake";
        d["payload_press"] = "1";
        publishDiscoveryEntity("button", "wake", d);
    }
    {
        JsonDocument d;
        d["name"] = "Message";
        d["command_topic"] = base + "/cmd/message";
        publishDiscoveryEntity("notify", "message", d);
    }
    if (hw::climateAvailable()) {
        const String sensorTopic = base + "/sensor";
        {
            JsonDocument d;
            d["name"] = "Temperature";
            d["state_topic"] = sensorTopic;
            d["value_template"] = "{{ value_json.temperature }}";
            d["unit_of_measurement"] = "°C";
            d["device_class"] = "temperature";
            d["state_class"] = "measurement";
            publishDiscoveryEntity("sensor", "temperature", d);
        }
        {
            JsonDocument d;
            d["name"] = "Humidity";
            d["state_topic"] = sensorTopic;
            d["value_template"] = "{{ value_json.humidity }}";
            d["unit_of_measurement"] = "%";
            d["device_class"] = "humidity";
            d["state_class"] = "measurement";
            publishDiscoveryEntity("sensor", "humidity", d);
        }
    }
}

void publishSensor() {
    const float t = panelTemperature();
    const float h = panelHumidity();
    JsonDocument doc;
    doc["temperature"] = roundf(t * 10) / 10;
    doc["humidity"] = roundf(h * 10) / 10;
    String out;
    serializeJson(doc, out);
    net::mqttPublish(config.mqtt.baseTopic + "/sensor", out, true);
    publishedTemperature = t;
    publishedHumidity = h;
    lastSensorPublishMs = millis();
}

// Publishes every `publishSeconds`, or earlier when a value moved by more than the configured delta.
void maintainSensorPublishing(bool force) {
    if (!hw::climateAvailable() || !net::mqttConnected() || isnan(hw::climateTemperature())) {
        return;
    }
    const auto& s = config.sensor;
    const bool due = millis() - lastSensorPublishMs >= s.publishSeconds * 1000UL;
    const bool changed = isnan(publishedTemperature) ||
                         fabsf(panelTemperature() - publishedTemperature) >= s.temperatureDelta ||
                         (!isnan(panelHumidity()) && fabsf(panelHumidity() - publishedHumidity) >= s.humidityDelta);
    if (force || due || changed) {
        publishSensor();
    }
}

void processMqtt() {
    const String cmdPrefix = config.mqtt.baseTopic + "/cmd/";
    net::MqttMessage msg;
    for (int i = 0; i < 16 && net::mqttPoll(msg); ++i) {
        if (msg.topic.startsWith(cmdPrefix)) {
            const String path = msg.topic.substring(config.mqtt.baseTopic.length() + 1);
            const CommandResult r = runCommand(path, msg.payload, "mqtt");
            if (r.restart) {
                scheduleRestart(500, RestartReason::Command);
            }
        } else {
            ui::dispatch(msg.topic, msg.payload);
        }
    }

    const uint32_t connections = net::mqttConnectionCount();
    if (connections != seenConnections) {
        seenConnections = connections;
        logInfo("MQTT connected to %s", config.mqtt.host.c_str());
        publishDiscovery();
        publishTelemetry();
        lastTelemetryMs = millis();
        maintainSensorPublishing(true);
    }
    if (net::mqttConnected() && (telemetryRequested || millis() - lastTelemetryMs > kTelemetryIntervalMs)) {
        telemetryRequested = false;
        lastTelemetryMs = millis();
        publishTelemetry();
    }
    maintainSensorPublishing(false);
}

void maintainMdns() {
    if (!mdnsStarted && net::wifiState() == net::WifiState::Connected) {
        mdnsStarted = MDNS.begin(config.wifi.hostname.c_str());
        if (mdnsStarted) {
            MDNS.addService("http", "tcp", 80);
        }
    }
}

void maintainWifiWatchdog() {
    const auto& w = config.wifi;
    // Someone using the setup AP must not be interrupted by a reboot.
    if (!w.rebootOnLoss || w.ssid.isEmpty() || net::wifiReachable() ||
        WiFi.softAPgetStationNum() > 0) {
        lastWifiOkMs = millis();
        return;
    }
    if (millis() - lastWifiOkMs > w.rebootAfterMinutes * 60000UL) {
        logError("WiFi lost for %u min, rebooting", w.rebootAfterMinutes);
        restartNow(RestartReason::Software);
    }
}

void maintainHeapWarning() {
    static uint32_t checkedMs = 0;
    static bool warned = false;
    if (warned || millis() - checkedMs < 1000) {
        return;
    }
    checkedMs = millis();
    if (ESP.getMinFreeHeap() < kLowHeapBytes) {
        warned = true;
        logWarning("Internal memory was low: %u bytes, now %u", ESP.getMinFreeHeap(), ESP.getFreeHeap());
    }
}

}  // namespace

uint32_t wifiOfflineSeconds() {
    return (millis() - lastWifiOkMs) / 1000;
}

uint8_t bootReasonCode() {
    return bootReason;
}

const char* resetReasonName() {
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON: return "power on";
        case ESP_RST_EXT: return "external";
        case ESP_RST_SW: return "software";
        case ESP_RST_PANIC: return "panic";
        case ESP_RST_INT_WDT: return "interrupt watchdog";
        case ESP_RST_TASK_WDT: return "task watchdog";
        case ESP_RST_WDT: return "watchdog";
        case ESP_RST_BROWNOUT: return "brownout";
        default: return "unknown";
    }
}

void requestTelemetry() {
    telemetryRequested = true;
}

void setup() {
    // Larger blocks go to the PSRAM. The default is 4096, so that JSON documents, icons and copies of the configuration
    // used up the internal RAM, which the WiFi driver cannot do without.
    heap_caps_malloc_extmem_enable(kInternalMaxBytes);

    bootReason = computeBootReason();
    Serial.setRxBufferSize(4096);  // long lines pasted while the UI is drawing
    Serial.setTxBufferSize(2048);
    Serial.begin(115200);
    logInfo("HA Panel " FIRMWARE_VERSION ", last reset: %s", resetReasonName());

    // Reboot if the main loop hangs for 30 s.
    esp_task_wdt_init(kWatchdogSeconds, true);
    esp_task_wdt_add(nullptr);

    configBegin();
    net::wifiBegin();
    configureTime();

    const bool displayOk = hw::displayBegin();
    if (!displayOk) {
        logError("Display init failed");
    } else if (!ui::lvglBegin()) {
        logError("LVGL init failed");
    } else {
        ui::backgroundLoad();
        ui::build();
        ui::showPage(0);
        ui::splashShow();
        powerBegin();
        uiReady = true;
    }
    // Touch init already set up the shared I2C bus.
    hw::climateBegin(displayOk);

    net::mqttBegin();
    configureMqtt();
    net::webBegin();
    net::pnmtBegin();

    logInfo("Ready. Heap %u (lowest %u), PSRAM %u", ESP.getFreeHeap(), ESP.getMinFreeHeap(), ESP.getFreePsram());
    cliBegin();
}

void loop() {
    esp_task_wdt_reset();
    net::wifiLoop();
    net::webLoop();
    cliLoop();
    maintainMdns();
    maintainWifiWatchdog();
    maintainHeapWarning();
    hw::climateLoop();
    processMqtt();
    net::pnmtLoop();
    if (uiReady) {
        powerLoop();
        ui::lvglLoop();
    }
    if (restartAtMs && static_cast<int32_t>(millis() - restartAtMs) >= 0) {
        restartNow(restartReason);
    }
    delay(5);
}

void applyConfig(const Config& previous) {
    if (uiReady) {
        ui::rebuild(false);
        powerApply();
    }
    if (previous.wifi.ssid != config.wifi.ssid || previous.wifi.password != config.wifi.password ||
        previous.wifi.hostname != config.wifi.hostname) {
        mdnsStarted = false;
        MDNS.end();
        net::wifiBegin();
    }
    if (previous.time.timezone != config.time.timezone || previous.time.ntpServer != config.time.ntpServer) {
        configureTime();
    }
    configureMqtt();
    // Otherwise published after connecting only.
    if (previous.mqtt.discovery != config.mqtt.discovery ||
        previous.mqtt.discoveryPrefix != config.mqtt.discoveryPrefix) {
        publishDiscovery();
    }
    requestTelemetry();
    net::pnmtConfigure();
}

void scheduleRestart(uint32_t delayMs, RestartReason reason) {
    restartReason = reason;
    restartAtMs = millis() + delayMs;
    if (restartAtMs == 0) {
        restartAtMs = 1;
    }
}

void restartNow(RestartReason reason) {
    restartMarker = kRestartMagic | static_cast<uint8_t>(reason);
    Serial.flush();
    delay(50);
    ESP.restart();
}

}  // namespace app
