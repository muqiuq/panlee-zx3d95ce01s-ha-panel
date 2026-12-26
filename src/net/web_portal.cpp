#include "web_portal.h"

#include <ArduinoJson.h>
#include <DNSServer.h>
#include <LittleFS.h>
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>
#include <topics.h>

#include "app/app.h"
#include "app/cli.h"
#include "app/config.h"
#include "app/power.h"
#include "hw/climate_sensor.h"
#include "mqtt_service.h"
#include "pnmt_client.h"
#include "ui/background.h"
#include "ui/message.h"
#include "ui/page_manager.h"
#include "ui/icons.h"
#include "ui/splash.h"
#include "ui/ui.h"
#include "version.h"
#include "web/index_html.h"
#include "wifi_manager.h"

namespace net {

namespace {

constexpr const char* kBackgroundTmp = "/bg.tmp";
constexpr size_t kMaxSearchFilters = 16;

WebServer server(80);
DNSServer dns;
bool dnsRunning = false;

bool uploadAuthorized = false;
String uploadError;
File uploadFile;
size_t uploadSize = 0;

bool authorized() {
    const String& pw = app::config.web.password;
    if (pw.isEmpty() || server.authenticate("admin", pw.c_str())) {
        return true;
    }
    server.requestAuthentication(BASIC_AUTH, "HA Panel");
    return false;
}

void sendJson(int code, const JsonDocument& doc) {
    String out;
    serializeJson(doc, out);
    server.sendHeader("Cache-Control", "no-store");
    server.send(code, "application/json", out);
}

void sendOk() {
    server.send(200, "application/json", "{\"ok\":true}");
}

void sendError(int code, const String& message) {
    JsonDocument doc;
    doc["error"] = message;
    sendJson(code, doc);
}

void handleIndex() {
    if (!authorized()) {
        return;
    }
    server.sendHeader("Content-Encoding", "gzip");
    server.sendHeader("Cache-Control", "no-store");
    server.send_P(200, "text/html", reinterpret_cast<const char*>(INDEX_HTML_GZ), INDEX_HTML_GZ_LEN);
}

void handleNotFound() {
    // Captive portal: send every unknown request to the UI while the setup AP is active.
    if (wifiState() == WifiState::AccessPoint && !server.uri().startsWith("/api/")) {
        server.sendHeader("Location", "http://" + WiFi.softAPIP().toString() + "/");
        server.send(302, "text/plain", "");
        return;
    }
    sendError(404, "not found");
}

void handleStatus() {
    if (!authorized()) {
        return;
    }
    JsonDocument doc;
    JsonObject dev = doc["device"].to<JsonObject>();
    dev["id"] = app::deviceId();
    dev["hostname"] = app::config.wifi.hostname;
    dev["model"] = DEVICE_MODEL;
    dev["firmware"] = FIRMWARE_VERSION;
    dev["build"] = __DATE__ " " __TIME__;
    dev["uptime"] = millis() / 1000;
    dev["heapFree"] = ESP.getFreeHeap();
    dev["heapTotal"] = ESP.getHeapSize();
    dev["psramFree"] = ESP.getFreePsram();
    dev["psramTotal"] = ESP.getPsramSize();
    dev["flash"] = ESP.getFlashChipSize();
    dev["sketchSize"] = ESP.getSketchSize();
    dev["sketchFree"] = ESP.getFreeSketchSpace();
    dev["fsUsed"] = LittleFS.usedBytes();
    dev["fsTotal"] = LittleFS.totalBytes();
    dev["chip"] = ESP.getChipModel();
    dev["chipRevision"] = ESP.getChipRevision();
    dev["cores"] = ESP.getChipCores();
    dev["cpuMhz"] = ESP.getCpuFreqMHz();
    dev["resetReason"] = app::resetReasonName();
    dev["watchdogSeconds"] = app::kWatchdogSeconds;
    time_t now = time(nullptr);
    if (now > 1600000000) {
        char buf[32];
        struct tm t;
        localtime_r(&now, &t);
        strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &t);
        dev["time"] = buf;
    }

    JsonObject w = doc["wifi"].to<JsonObject>();
    w["state"] = wifiStateName();
    w["ssid"] = WiFi.SSID();
    w["rssi"] = WiFi.RSSI();
    w["channel"] = WiFi.channel();
    w["ip"] = WiFi.localIP().toString();
    w["gateway"] = WiFi.gatewayIP().toString();
    w["subnet"] = WiFi.subnetMask().toString();
    w["dns"] = WiFi.dnsIP().toString();
    w["mac"] = WiFi.macAddress();
    w["bssid"] = WiFi.BSSIDstr();
    w["rebootOnLoss"] = app::config.wifi.rebootOnLoss;
    w["rebootAfterMinutes"] = app::config.wifi.rebootAfterMinutes;
    w["offlineSeconds"] = wifiState() == WifiState::Connected ? 0 : app::wifiOfflineSeconds();
    if (wifiState() == WifiState::AccessPoint) {
        w["apSsid"] = apSsid();
        w["apIp"] = WiFi.softAPIP().toString();
    }

    JsonObject m = doc["mqtt"].to<JsonObject>();
    m["state"] = mqttStateName();
    m["connected"] = mqttConnected();
    m["host"] = app::config.mqtt.host;
    m["port"] = app::config.mqtt.port;
    m["baseTopic"] = app::config.mqtt.baseTopic;

    const PnmtStats& ps = pnmtStats();
    JsonObject p = doc["pnmt"].to<JsonObject>();
    p["enabled"] = app::config.pnmt.enabled;
    p["state"] = pnmtStateName();
    p["problem"] = pnmtProblem();
    p["serverIp"] = ps.serverIp;
    p["fcnt"] = ps.fcnt;
    p["sent"] = ps.sent;
    p["answered"] = ps.answered;
    p["timeouts"] = ps.timeouts;
    p["rejected"] = ps.rejected;
    p["commands"] = ps.commands;
    p["lastAnswerAgo"] = ps.lastAnswerMs ? static_cast<long>((millis() - ps.lastAnswerMs) / 1000) : -1;
    p["lastCommand"] = ps.lastCommand;
    p["lastCommandId"] = ps.lastCommandId;
    p["lastStatus"] = ps.lastStatus;
    p["lastReject"] = ps.lastReject;

    JsonObject d = doc["display"].to<JsonObject>();
    d["state"] = app::powerStateName();
    d["page"] = ui::currentPage() + 1;
    d["pages"] = ui::pageCount();
    d["background"] = ui::backgroundImage() != nullptr;

    JsonObject sensor = doc["sensor"].to<JsonObject>();
    sensor["available"] = hw::climateAvailable();
    if (!isnan(app::panelTemperature())) {
        sensor["temperature"] = roundf(app::panelTemperature() * 10) / 10;
        sensor["humidity"] = roundf(app::panelHumidity() * 10) / 10;
        sensor["rawTemperature"] = roundf(hw::climateTemperature() * 10) / 10;
        sensor["rawHumidity"] = roundf(hw::climateHumidity() * 10) / 10;
    }

    const ui::MessageInfo& msg = ui::lastMessage();
    if (!msg.time.isEmpty()) {
        JsonObject mo = doc["message"].to<JsonObject>();
        mo["id"] = msg.id;
        mo["title"] = msg.title;
        mo["text"] = msg.text;
        mo["level"] = msg.level;
        mo["buttons"] = msg.buttons;
        mo["time"] = msg.time;
        mo["open"] = msg.open;
        mo["answer"] = msg.answer;
    }

    JsonObject a = doc["author"].to<JsonObject>();
    a["name"] = AUTHOR_NAME;
    a["email"] = AUTHOR_EMAIL;
    a["web"] = AUTHOR_WEB;
    sendJson(200, doc);
}

void handleGetConfig() {
    if (!authorized()) {
        return;
    }
    JsonDocument doc;
    app::configToJson(app::config, doc, true);
    sendJson(200, doc);
}

void handlePutConfig() {
    if (!authorized()) {
        return;
    }
    JsonDocument doc;
    const DeserializationError err = deserializeJson(doc, server.arg("plain"));
    if (err) {
        sendError(400, String("invalid JSON: ") + err.c_str());
        return;
    }
    const app::Config previous = app::config;
    app::configFromJson(doc.as<JsonVariantConst>(), app::config);
    if (!app::configSave()) {
        app::config = previous;
        sendError(500, "saving failed");
        return;
    }
    sendOk();
    app::applyConfig(previous);
}

void handleWifiScan() {
    if (!authorized()) {
        return;
    }
    const int n = WiFi.scanNetworks(false, false);
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();
    for (int i = 0; i < n; ++i) {
        JsonObject o = arr.add<JsonObject>();
        o["ssid"] = WiFi.SSID(i);
        o["rssi"] = WiFi.RSSI(i);
        o["secure"] = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    }
    WiFi.scanDelete();
    sendJson(200, doc);
}

void handleReboot() {
    if (!authorized()) {
        return;
    }
    sendOk();
    app::scheduleRestart(500, app::RestartReason::Command);
}

void handleFactoryReset() {
    if (!authorized()) {
        return;
    }
    app::configFactoryReset();
    LittleFS.remove(ui::kBackgroundPath);
    sendOk();
    app::scheduleRestart(500, app::RestartReason::Command);
}

void handlePanelAction() {
    if (!authorized()) {
        return;
    }
    const String action = server.arg("action");
    if (action == "wake") {
        app::powerWake();
    } else if (action == "sleep") {
        app::powerSleep();
    } else if (action == "splash") {
        app::powerWake();
        ui::splashShow();
    } else if (action == "page") {
        app::powerWake();
        ui::showPage(static_cast<size_t>(max(0L, server.arg("page").toInt() - 1)));
    } else {
        sendError(400, "unknown action");
        return;
    }
    sendOk();
}

void handleMessage() {
    if (!authorized()) {
        return;
    }
    String error;
    if (!ui::messageShow(server.arg("plain"), error)) {
        sendError(400, error);
        return;
    }
    sendOk();
}

// Body: one command line, answer: its output as text. Shows passwords like the serial console.
void handleCli() {
    if (!authorized()) {
        return;
    }
    const String output = app::cliRun(server.arg("plain"));
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "text/plain; charset=utf-8", output);
}

void handlePnmt() {
    if (!authorized()) {
        return;
    }
    const String action = server.arg("action");
    if (action == "heartbeat") {
        pnmtSendNow();
    } else if (action == "reset-counter") {
        pnmtResetCounter();
    } else {
        sendError(400, "unknown action (heartbeat, reset-counter)");
        return;
    }
    sendOk();
}

// Body: JSON array of topic filters. The search runs in the background; GET returns what it found.
void handleSearchStart() {
    if (!authorized()) {
        return;
    }
    JsonDocument doc;
    deserializeJson(doc, server.arg("plain"));
    std::vector<std::string> filters;
    for (JsonVariantConst v : doc.as<JsonArrayConst>()) {
        filters.push_back(v.as<std::string>());
        if (!topics::validFilter(filters.back())) {
            sendError(400, "invalid topic filter");
            return;
        }
    }
    if (filters.empty() || filters.size() > kMaxSearchFilters) {
        sendError(400, "expected a JSON array of 1 to " + String(kMaxSearchFilters) + " topic filters");
        return;
    }
    if (!mqttConnected()) {
        sendError(503, "MQTT is not connected");
        return;
    }
    if (!mqttSearchStart(filters)) {
        sendError(409, "a search is already running");
        return;
    }
    sendOk();
}

void handleSearchResult() {
    if (!authorized()) {
        return;
    }
    switch (mqttSearchState()) {
        case MqttSearchState::Running:
            server.sendHeader("Cache-Control", "no-store");
            server.send(200, "application/json", "{\"running\":true}");
            break;
        case MqttSearchState::Done: {
            const std::string& result = mqttSearchResult();
            server.sendHeader("Cache-Control", "no-store");
            server.send_P(200, "application/json", result.data(), result.size());
            break;
        }
        case MqttSearchState::Failed:
            sendError(503, "MQTT connection lost during the search");
            break;
        case MqttSearchState::Idle:
            sendError(404, "no search");
            break;
    }
}

// Icon font and names for the icon picker, in parts so that the panel stays responsive. The last part is shorter.
void handleIcons() {
    if (!authorized()) {
        return;
    }
    constexpr size_t kPart = 65536;
    const std::string_view file = server.arg("file") == "names" ? ui::iconNamesFile() : ui::iconFontFile();
    const long part = server.arg("part").toInt();
    if (part < 0 || static_cast<size_t>(part) > file.size() / kPart) {
        sendError(404, "no such part");
        return;
    }
    const std::string_view data = file.substr(part * kPart, kPart);
    server.sendHeader("Cache-Control", "private, max-age=31536000, immutable");  // the address contains the version
    server.send_P(200, "application/octet-stream", data.data(), data.size());
}

void handleGetBackground() {
    if (!authorized()) {
        return;
    }
    File f = LittleFS.open(ui::kBackgroundPath, "r");
    if (!f) {
        sendError(404, "no background");
        return;
    }
    server.sendHeader("Cache-Control", "no-store");
    server.streamFile(f, "application/octet-stream");
    f.close();
}

void handleDeleteBackground() {
    if (!authorized()) {
        return;
    }
    LittleFS.remove(ui::kBackgroundPath);
    ui::rebuild(true);
    sendOk();
}

void handleBackgroundUpload() {
    HTTPUpload& up = server.upload();
    switch (up.status) {
        case UPLOAD_FILE_START: {
            const String& pw = app::config.web.password;
            uploadAuthorized = pw.isEmpty() || server.authenticate("admin", pw.c_str());
            uploadError = "";
            uploadSize = 0;
            if (uploadAuthorized) {
                app::powerBlank(true);
                uploadFile = LittleFS.open(kBackgroundTmp, "w");
                if (!uploadFile) {
                    uploadError = "cannot open file";
                }
            }
            break;
        }
        case UPLOAD_FILE_WRITE:
            if (uploadAuthorized && uploadFile && uploadError.isEmpty()) {
                uploadSize += up.currentSize;
                if (uploadSize > ui::kBackgroundBytes) {
                    uploadError = "image too large";
                } else if (uploadFile.write(up.buf, up.currentSize) != up.currentSize) {
                    uploadError = "write failed (filesystem full?)";
                }
            }
            break;
        case UPLOAD_FILE_END:
        case UPLOAD_FILE_ABORTED:
            if (uploadFile) {
                uploadFile.close();
            }
            if (up.status == UPLOAD_FILE_ABORTED) {
                uploadError = "upload aborted";
                app::powerBlank(false);
            }
            break;
    }
}

void handleBackgroundDone() {
    if (!uploadAuthorized) {
        server.requestAuthentication(BASIC_AUTH, "HA Panel");
        return;
    }
    if (uploadError.isEmpty() && uploadSize != ui::kBackgroundBytes) {
        uploadError = "expected 480x480 RGB565 (" + String(ui::kBackgroundBytes) + " bytes)";
    }
    if (!uploadError.isEmpty()) {
        LittleFS.remove(kBackgroundTmp);
        app::powerBlank(false);
        sendError(400, uploadError);
        return;
    }
    LittleFS.remove(ui::kBackgroundPath);
    LittleFS.rename(kBackgroundTmp, ui::kBackgroundPath);
    ui::rebuild(true);
    app::powerBlank(false);
    sendOk();
}

void handleOtaUpload() {
    HTTPUpload& up = server.upload();
    switch (up.status) {
        case UPLOAD_FILE_START: {
            const String& pw = app::config.web.password;
            uploadAuthorized = pw.isEmpty() || server.authenticate("admin", pw.c_str());
            uploadError = "";
            if (uploadAuthorized) {
                app::powerBlank(true);
                if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
                    uploadError = Update.errorString();
                }
            }
            break;
        }
        case UPLOAD_FILE_WRITE:
            if (uploadAuthorized && uploadError.isEmpty() &&
                Update.write(up.buf, up.currentSize) != up.currentSize) {
                uploadError = Update.errorString();
            }
            break;
        case UPLOAD_FILE_END:
            if (uploadAuthorized && uploadError.isEmpty() && !Update.end(true)) {
                uploadError = Update.errorString();
            }
            break;
        case UPLOAD_FILE_ABORTED:
            Update.abort();
            uploadError = "upload aborted";
            app::powerBlank(false);
            break;
    }
}

void handleOtaDone() {
    if (!uploadAuthorized) {
        server.requestAuthentication(BASIC_AUTH, "HA Panel");
        return;
    }
    if (!uploadError.isEmpty()) {
        Update.abort();
        app::powerBlank(false);
        sendError(400, uploadError);
        return;
    }
    // Backlight stays off until the reboot.
    sendOk();
    app::scheduleRestart(1000, app::RestartReason::Software);
}

}  // namespace

void webBegin() {
    server.on("/", HTTP_GET, handleIndex);
    server.on("/api/status", HTTP_GET, handleStatus);
    server.on("/api/config", HTTP_GET, handleGetConfig);
    server.on("/api/config", HTTP_PUT, handlePutConfig);
    server.on("/api/config", HTTP_POST, handlePutConfig);
    server.on("/api/wifi/scan", HTTP_GET, handleWifiScan);
    server.on("/api/reboot", HTTP_POST, handleReboot);
    server.on("/api/factory-reset", HTTP_POST, handleFactoryReset);
    server.on("/api/panel", HTTP_POST, handlePanelAction);
    server.on("/api/message", HTTP_POST, handleMessage);
    server.on("/api/cli", HTTP_POST, handleCli);
    server.on("/api/pnmt", HTTP_POST, handlePnmt);
    server.on("/api/mqtt/search", HTTP_POST, handleSearchStart);
    server.on("/api/mqtt/search", HTTP_GET, handleSearchResult);
    server.on("/api/icons", HTTP_GET, handleIcons);
    server.on("/api/background", HTTP_GET, handleGetBackground);
    server.on("/api/background", HTTP_DELETE, handleDeleteBackground);
    server.on("/api/background", HTTP_POST, handleBackgroundDone, handleBackgroundUpload);
    server.on("/api/ota", HTTP_POST, handleOtaDone, handleOtaUpload);
    server.onNotFound(handleNotFound);
    server.begin();
}

void webLoop() {
    const bool apActive = wifiState() == WifiState::AccessPoint;
    if (apActive && !dnsRunning) {
        dns.start(53, "*", WiFi.softAPIP());
        dnsRunning = true;
    } else if (!apActive && dnsRunning) {
        dns.stop();
        dnsRunning = false;
    }
    if (dnsRunning) {
        dns.processNextRequest();
    }
    server.handleClient();
}

}  // namespace net
