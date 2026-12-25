#include "commands.h"

#include <ArduinoJson.h>
#include <WiFi.h>

#include "config.h"
#include "hw/climate_sensor.h"
#include "log.h"
#include "net/mqtt_service.h"
#include "power.h"
#include "app.h"
#include "ui/message.h"
#include "ui/page_manager.h"
#include "version.h"

namespace app {

namespace {

CommandResult ok() {
    return CommandResult();
}

CommandResult fail(uint8_t status, const String& message) {
    CommandResult r;
    r.status = status;
    r.result = message;
    return r;
}

CommandResult json(const JsonDocument& doc) {
    CommandResult r;
    r.result = "";
    serializeJson(doc, r.result);
    return r;
}

bool parseInt(String s, long lo, long hi, long& out) {
    s.trim();
    if (s.isEmpty()) {
        return false;
    }
    char* end = nullptr;
    const long v = strtol(s.c_str(), &end, 10);
    if (!end || *end != '\0' || v < lo || v > hi) {
        return false;
    }
    out = v;
    return true;
}

}  // namespace

String utf8Truncate(const String& s, size_t maxBytes) {
    if (s.length() <= maxBytes) {
        return s;
    }
    size_t n = maxBytes;
    // Step back over continuation bytes (10xxxxxx) so the cut lands on a character boundary.
    while (n > 0 && (static_cast<uint8_t>(s[n]) & 0xC0) == 0x80) {
        --n;
    }
    return s.substring(0, n);
}

void splitCommand(const String& text, String& path, String& arg) {
    String t = text;
    while (t.endsWith("\n") || t.endsWith("\r")) {
        t.remove(t.length() - 1);
    }
    const int space = t.indexOf(' ');
    if (space < 0) {
        path = t;
        arg = "";
    } else {
        path = t.substring(0, space);
        arg = t.substring(space + 1);
    }
    path.trim();
}

namespace {

CommandResult dispatch(const String& path, const String& arg) {
    if (path == "cmd/wake") {
        powerWake();
        requestTelemetry();
        return ok();
    }
    if (path == "cmd/sleep") {
        powerSleep();
        requestTelemetry();
        return ok();
    }
    if (path == "cmd/brightness") {
        long b;
        if (!parseInt(arg, 10, 255, b)) {
            return fail(2, "brightness must be 10-255");
        }
        config.display.brightness = static_cast<uint8_t>(b);
        powerApply();
        requestTelemetry();
        return ok();
    }
    if (path == "cmd/page") {
        long page;
        const long count = static_cast<long>(ui::pageCount());
        if (!parseInt(arg, 1, count, page)) {
            return fail(2, "page must be 1-" + String(count));
        }
        powerWake();
        ui::showPage(static_cast<size_t>(page - 1));
        requestTelemetry();
        return ok();
    }
    if (path == "cmd/message") {
        String error;
        if (!ui::messageShow(arg, error)) {
            return fail(2, error);
        }
        return ok();
    }
    if (path == "cmd/reboot") {
        CommandResult r;
        r.restart = true;
        return r;
    }
    if (path == "get/state") {
        JsonDocument doc;
        doc["page"] = ui::currentPage() + 1;
        doc["pages"] = ui::pageCount();
        doc["display"] = powerStateName();
        doc["brightness"] = config.display.brightness;
        return json(doc);
    }
    if (path == "get/sensor") {
        if (!hw::climateAvailable() || isnan(panelTemperature())) {
            return fail(3, "no sensor");
        }
        JsonDocument doc;
        doc["temperature"] = roundf(panelTemperature() * 10) / 10;
        doc["humidity"] = roundf(panelHumidity() * 10) / 10;
        return json(doc);
    }
    if (path == "get/message") {
        const ui::MessageInfo& m = ui::lastMessage();
        JsonDocument doc;
        doc["id"] = m.id;
        doc["open"] = m.open;
        doc["answer"] = m.answer;
        doc["time"] = m.time;
        return json(doc);
    }
    if (path == "get/info") {
        JsonDocument doc;
        doc["version"] = FIRMWARE_VERSION;
        doc["uptime"] = millis() / 1000;
        doc["ip"] = WiFi.localIP().toString();
        doc["rssi"] = WiFi.RSSI();
        doc["heapInternal"] = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        doc["psram"] = ESP.getFreePsram();
        doc["mqtt"] = net::mqttStateName();
        return json(doc);
    }
    if (path == "ping") {
        CommandResult r;
        r.result = "pong";
        return r;
    }
    return fail(1, "unknown command " + utf8Truncate(path, 64));
}

}  // namespace

const char* const kCommandPaths[kCommandPathCount] = {
    "cmd/wake",  "cmd/sleep",  "cmd/brightness", "cmd/page", "cmd/message", "cmd/reboot",
    "get/state", "get/sensor", "get/message",    "get/info", "ping",
};

bool isCommandPath(const String& path) {
    for (const char* p : kCommandPaths) {
        if (path == p) {
            return true;
        }
    }
    return false;
}

CommandResult runCommand(const String& path, const String& arg, const char* source) {
    if (source && !isCommandPath(path)) {
        logWarning("[%s] unknown command", source);  // without its text: it could be a mistyped password
        source = nullptr;
    }
    if (source) {
        const bool withArg = path.startsWith("cmd/") && !arg.isEmpty();
        logInfo("[%s] %s%s%s", source, path.c_str(), withArg ? " " : "", withArg ? arg.c_str() : "");
    }
    const CommandResult r = dispatch(path, arg);
    if (source && r.status != 0) {
        logWarning("[%s] rejected: %s", source, r.result.c_str());
    }
    return r;
}

}  // namespace app
