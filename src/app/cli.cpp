#include "cli.h"

#include <ArduinoJson.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <cli_json.h>
#include <cli_menu.h>
#include <cli_text.h>
#include <esp_task_wdt.h>
#include <line_editor.h>

#include <memory>
#include <string>
#include <vector>

#include "app.h"
#include "commands.h"
#include "config.h"
#include "hw/climate_sensor.h"
#include "log.h"
#include "net/mqtt_service.h"
#include "net/pnmt_client.h"
#include "net/wifi_manager.h"
#include "power.h"
#include "ui/background.h"
#include "ui/page_manager.h"
#include "version.h"

namespace app {

namespace {

constexpr size_t kMaxLine = 48 * 1024;  // "config import" with all pages in use
constexpr const char* kMask = "********";

constexpr const char* kReset = "\x1b[0m";
constexpr const char* kBold = "\x1b[1m";
constexpr const char* kDim = "\x1b[90m";
constexpr const char* kRed = "\x1b[31m";
constexpr const char* kGreen = "\x1b[32m";
constexpr const char* kYellow = "\x1b[33m";
constexpr const char* kCyan = "\x1b[36m";

// Command output: colored with CR LF line ends for the serial terminal, plain text for the web.
class Out : public Print {
public:
    explicit Out(String* text) : text_(text) {}

    size_t write(uint8_t c) override { return write(&c, 1); }

    size_t write(const uint8_t* data, size_t size) override {
        size_t start = 0;
        for (size_t i = 0; i <= size; ++i) {
            if (i < size && data[i] != '\n' && data[i] != '\r') {
                continue;
            }
            if (i > start) {
                if (text_) {
                    text_->concat(reinterpret_cast<const char*>(data + start), i - start);
                } else {
                    Serial.write(data + start, i - start);
                }
            }
            if (i < size && data[i] == '\n') {
                if (text_) {
                    *text_ += '\n';
                } else {
                    Serial.write("\r\n");
                }
            }
            start = i + 1;
        }
        return size;
    }

    bool serial() const { return !text_; }

    void paint(const char* color, const char* s) {
        if (serial()) {
            print(color);
        }
        print(s);
        if (serial()) {
            print(kReset);
        }
    }

    void title(const char* s) {
        paint(kBold, s);
        println();
    }

    // "  Label       "
    void label(const char* s) {
        char buf[20];
        snprintf(buf, sizeof(buf), "  %-12s ", s);
        paint(kCyan, buf);
    }

    void ok(const char* s) {
        paint(kGreen, s);
        println();
    }

    // Returns false, the result of a failed command.
    bool error(const String& s) {
        paint(kRed, "Error: ");
        println(s);
        return false;
    }

    bool usage(const char* s) {
        paint(kYellow, "Usage: ");
        println(s);
        return false;
    }

private:
    String* text_;
};

struct Command {
    const char* name;
    const char* args;
    const char* help;
    std::vector<std::string> words;  // completion of the first argument
    bool (*run)(Out& out, std::string rest);
};

extern const std::vector<Command> kCommands;

bool menuRequested = false;
std::unique_ptr<Config> previousConfig;  // set while a changed config waits to be applied

// ---- Configuration ----

bool saveConfig(Out& out, const Config& candidate) {
    std::unique_ptr<Config> before(new Config(config));
    config = candidate;
    if (!configSave()) {
        config = *before;
        return out.error("saving failed");
    }
    if (!previousConfig) {
        previousConfig = std::move(before);
    }
    return true;
}

void applyPending() {
    if (previousConfig) {
        const std::unique_ptr<Config> previous = std::move(previousConfig);
        applyConfig(*previous);
    }
}

void printValue(Out& out, const std::string& path, JsonVariantConst value) {
    out.paint(kCyan, path.c_str());
    out.printf(" = ");
    out.println(console::formatValue(value).c_str());
}

bool cmdGet(Out& out, std::string rest) {
    const std::string path = console::trim(rest);
    JsonDocument doc;
    configToJson(config, doc, false, !path.empty());
    if (path.empty()) {
        doc.remove("pages");
    }
    const JsonVariantConst v = console::findPath(doc.as<JsonVariantConst>(), path);
    if (v.isNull()) {
        return out.error("unknown key, see \"get\"");
    }
    const std::string base = path.empty() || path.back() != '.' ? path : path.substr(0, path.size() - 1);
    console::eachValue(v, base, [&out](const std::string& p, JsonVariantConst value) { printValue(out, p, value); });
    if (path.empty()) {
        out.printf("%u page(s), see \"get pages\"\n", config.pages.size());
    }
    return true;
}

// A tile that was just set to "empty" has no other keys any more.
void clearEmptiedTiles(JsonDocument& doc) {
    for (size_t p = 0; p < config.pages.size(); ++p) {
        for (size_t t = 0; t < kTilesPerPage; ++t) {
            JsonVariant tile = doc["pages"][p]["tiles"][t];
            if (config.pages[p].tiles[t].type != TileType::Empty && tile["type"] == "empty") {
                tile.clear();
                tile["type"] = "empty";
            }
        }
    }
}

bool cmdSet(Out& out, std::string rest) {
    std::string path;
    if (!console::nextToken(rest, path) || path.empty() || console::trim(rest).empty()) {
        return out.usage("set <key> <value>, e.g. set mqtt.host 192.168.1.10   (\"\" = empty)");
    }
    JsonDocument doc;
    configToJson(config, doc, false, true);
    std::string error;
    if (!console::setPath(doc, path, rest, error)) {
        return out.error(error.c_str());
    }
    clearEmptiedTiles(doc);
    std::unique_ptr<Config> candidate(new Config(config));
    configFromJson(doc.as<JsonVariantConst>(), *candidate);

    // configFromJson() clamps and ignores; here nothing but the exact value is accepted.
    JsonDocument stored;
    configToJson(*candidate, stored, false, true);
    if (!console::sameValues(doc.as<JsonVariantConst>(), stored.as<JsonVariantConst>(), nullptr, error)) {
        return out.error(error.c_str());
    }
    if (!saveConfig(out, *candidate)) {
        return false;
    }
    const JsonVariantConst v = console::findPath(stored.as<JsonVariantConst>(), path);
    if (!v.is<JsonObjectConst>() && !v.is<JsonArrayConst>()) {
        printValue(out, path, v);
    }
    out.ok("Saved.");
    return true;
}

bool cmdConfig(Out& out, std::string rest) {
    std::string sub;
    console::nextToken(rest, sub);
    sub = console::lower(sub);
    if (sub == "export") {
        JsonDocument doc;
        configToJson(config, doc, false);
        serializeJson(doc, out);
        out.println();
        return true;
    }
    if (sub != "import" || rest.empty()) {
        return out.usage("config export | config import <JSON on one line>");
    }
    JsonDocument doc;
    std::string problem = "not an object";
    if (!console::parseJson(rest, doc, problem) || !doc.is<JsonObject>()) {
        return out.error(("invalid JSON: " + problem).c_str());
    }
    std::unique_ptr<Config> candidate(new Config(config));
    configFromJson(doc.as<JsonVariantConst>(), *candidate);
    if (!saveConfig(out, *candidate)) {
        return false;
    }
    // Same rules as the import in the web interface, but say what was not taken over.
    JsonDocument stored;
    configToJson(*candidate, stored, false, true);
    std::string difference;
    if (!console::sameValues(doc.as<JsonVariantConst>(), stored.as<JsonVariantConst>(), kMask, difference)) {
        out.paint(kYellow, "Note: ");
        out.println(difference.c_str());
    }
    out.ok("Saved.");
    return true;
}

// ---- Status ----

void state(Out& out, const char* s, bool good, bool off) {
    out.paint(off ? kDim : good ? kGreen : kYellow, s);
}

String uptime() {
    const uint32_t s = millis() / 1000;
    char buf[32];
    snprintf(buf, sizeof(buf), "%lud %02lu:%02lu:%02lu", static_cast<unsigned long>(s / 86400),
             static_cast<unsigned long>(s / 3600 % 24), static_cast<unsigned long>(s / 60 % 60),
             static_cast<unsigned long>(s % 60));
    return buf;
}

void printWifi(Out& out) {
    out.label("WiFi");
    state(out, net::wifiStateName(), net::wifiState() == net::WifiState::Connected, false);
    out.printf(", SSID \"%s\", password \"%s\"\n", config.wifi.ssid.c_str(), config.wifi.password.c_str());
    if (net::wifiState() == net::WifiState::Connected) {
        out.label("");
        out.printf("IP %s, mask %s, gateway %s, DNS %s\n", WiFi.localIP().toString().c_str(),
                   WiFi.subnetMask().toString().c_str(), WiFi.gatewayIP().toString().c_str(),
                   WiFi.dnsIP().toString().c_str());
        out.label("");
        out.printf("%d dBm, channel %d, BSSID %s\n", WiFi.RSSI(), WiFi.channel(), WiFi.BSSIDstr().c_str());
    } else if (net::wifiState() == net::WifiState::AccessPoint) {
        out.label("Setup AP");
        out.printf("SSID \"%s\", password \"%s\", http://%s/, %d client(s)\n", net::apSsid().c_str(),
                   net::apPassword().c_str(), WiFi.softAPIP().toString().c_str(), WiFi.softAPgetStationNum());
    }
}

void printSensor(Out& out) {
    out.label("Sensor");
    if (!hw::climateAvailable() || isnan(panelTemperature())) {
        out.paint(kDim, hw::climateAvailable() ? "no reading yet" : "not found");
        out.println();
        return;
    }
    out.printf("%.1f °C, %.1f %%\n", panelTemperature(), panelHumidity());
}

void printPnmt(Out& out) {
    const net::PnmtStats& p = net::pnmtStats();
    const String name = net::pnmtStateName();
    out.label("PNMT");
    state(out, name.c_str(), name == "ok", !config.pnmt.enabled);
    if (config.pnmt.enabled) {
        out.printf(", %s:%u, device %lu\n", config.pnmt.host.c_str(), config.pnmt.port,
                   static_cast<unsigned long>(config.pnmt.deviceId));
        out.label("");
        out.printf("sent %u, answered %u, timeouts %u, rejected %u, commands %u, counter %u", p.sent, p.answered,
                   p.timeouts, p.rejected, p.commands, p.fcnt);
    }
    out.println();
}

bool cmdAbout(Out& out, std::string) {
    out.title("HA Panel " FIRMWARE_VERSION);
    out.label("Model");
    out.println(DEVICE_MODEL);
    out.label("Built");
    out.println(__DATE__ " " __TIME__);
    out.label("Author");
    out.println(AUTHOR_NAME);
    out.label("Email");
    out.println(AUTHOR_EMAIL);
    out.label("Web");
    out.println(AUTHOR_WEB);
    return true;
}

bool cmdStatus(Out& out, std::string) {
    out.title("HA Panel " FIRMWARE_VERSION);
    out.label("Device");
    out.printf("%s (id %s), up %s, last reset: %s\n", config.wifi.hostname.c_str(), deviceId().c_str(),
               uptime().c_str(), resetReasonName());
    out.label("Memory");
    out.printf("heap %u KB, PSRAM %u KB free\n", heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024,
               ESP.getFreePsram() / 1024);
    printWifi(out);
    out.label("MQTT");
    state(out, net::mqttStateName(), net::mqttConnected(), config.mqtt.host.isEmpty());
    if (!config.mqtt.host.isEmpty()) {
        out.printf(", %s:%u, topic %s", config.mqtt.host.c_str(), config.mqtt.port, config.mqtt.baseTopic.c_str());
    }
    out.println();
    printPnmt(out);
    out.label("Display");
    out.printf("%s, brightness %u, page %u of %u\n", powerStateName(), config.display.brightness,
               ui::currentPage() + 1, ui::pageCount());
    printSensor(out);
    return true;
}

bool cmdSensor(Out& out, std::string) {
    printSensor(out);
    return hw::climateAvailable();
}

bool cmdLog(Out& out, std::string rest) {
    std::vector<LogEntry> entries;
    LogEntry e;
    for (uint32_t seq = 0; logNext(seq, e);) {
        entries.push_back(e);
    }
    const std::string arg = console::trim(rest);
    const long wanted = arg.empty() ? 20 : atol(arg.c_str());
    if (wanted < 1) {
        return out.usage("log [number of lines]");
    }
    const size_t n = min(static_cast<size_t>(wanted), entries.size());
    for (size_t i = entries.size() - n; i < entries.size(); ++i) {
        out.println(logFormat(entries[i]));
    }
    return true;
}

// ---- Panel: the commands shared with MQTT and PNMT ----

bool runShared(Out& out, const char* path, const std::string& arg) {
    const CommandResult r = runCommand(path, arg.c_str());
    if (r.status != 0) {
        return out.error(r.result);
    }
    out.println(r.result);
    if (r.restart) {
        scheduleRestart(500, RestartReason::Command);
    }
    return true;
}

bool cmdWake(Out& out, std::string) {
    return runShared(out, "cmd/wake", "");
}

bool cmdSleep(Out& out, std::string) {
    return runShared(out, "cmd/sleep", "");
}

bool cmdBrightness(Out& out, std::string rest) {
    if (rest.empty()) {
        out.println(config.display.brightness);
        return true;
    }
    return runShared(out, "cmd/brightness", rest);
}

bool cmdPage(Out& out, std::string rest) {
    if (!rest.empty()) {
        return runShared(out, "cmd/page", rest);
    }
    // The built-in pages follow the configured ones.
    for (size_t i = 0; i < ui::pageCount(); ++i) {
        const char* name = i < config.pages.size()    ? config.pages[i].name.c_str()
                           : i == config.pages.size() ? "Settings"
                                                      : "System";
        out.printf("%s %2u  %s\n", i == ui::currentPage() ? "*" : " ", i + 1, name);
    }
    return true;
}

bool cmdMessage(Out& out, std::string rest) {
    return rest.empty() ? runShared(out, "get/message", "") : runShared(out, "cmd/message", rest);
}

bool cmdPing(Out& out, std::string) {
    return runShared(out, "ping", "");
}

bool cmdCmd(Out& out, std::string rest) {
    String path;
    String arg;
    splitCommand(rest.c_str(), path, arg);
    if (path.isEmpty()) {
        return out.usage("cmd <path> [argument], e.g. cmd get/info");
    }
    return runShared(out, path.c_str(), arg.c_str());
}

bool cmdReboot(Out& out, std::string) {
    out.println("Rebooting ...");
    scheduleRestart(500, RestartReason::Command);
    return true;
}

bool cmdFactoryReset(Out& out, std::string rest) {
    if (console::lower(rest) != "yes") {
        out.println("Type \"factory-reset yes\" to erase the configuration and the background image.");
        return false;
    }
    previousConfig.reset();
    configFactoryReset();
    LittleFS.remove(ui::kBackgroundPath);
    out.println("Configuration erased, rebooting ...");
    scheduleRestart(500, RestartReason::Command);
    return true;
}

// ---- Network ----

bool wifiScan(Out& out) {
    if (out.serial()) {
        out.println("Scanning ...");
        Serial.flush();
    }
    const int n = WiFi.scanNetworks();
    if (n < 0) {
        return out.error("scan failed (busy connecting?), try again");
    }
    for (int i = 0; i < n; ++i) {
        const int rssi = WiFi.RSSI(i);
        char buf[40];
        snprintf(buf, sizeof(buf), "%4d dBm", rssi);
        out.paint(rssi > -67 ? kGreen : rssi > -80 ? kYellow : kRed, buf);
        out.printf("  ch %2d  %s  %s\n", WiFi.channel(i), WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "open  " : "secure",
                   WiFi.SSID(i).c_str());
    }
    out.printf("%d network(s)\n", n);
    WiFi.scanDelete();
    return true;
}

bool cmdWifi(Out& out, std::string rest) {
    if (rest.empty()) {
        printWifi(out);
        return true;
    }
    if (console::lower(rest) == "scan") {
        return wifiScan(out);
    }
    std::string ssid;
    std::string password;
    if (!console::nextToken(rest, ssid) || !console::lastArgument(rest, password)) {
        return out.error("missing closing quote");
    }
    if (ssid.empty() || ssid.size() > 32) {
        return out.error("the SSID must have 1-32 characters");
    }
    if (!password.empty() && (password.size() < 8 || password.size() > 64)) {
        return out.error("the password must have 8-64 characters (none = open network)");
    }
    std::unique_ptr<Config> candidate(new Config(config));
    candidate->wifi.ssid = ssid.c_str();
    candidate->wifi.password = password.c_str();
    if (!saveConfig(out, *candidate)) {
        return false;
    }
    out.printf("Saved. Connecting to \"%s\"%s ...\n", ssid.c_str(), password.empty() ? " (open network)" : "");
    return true;
}

bool cmdPnmt(Out& out, std::string rest) {
    const std::string sub = console::lower(rest);
    if (sub.empty()) {
        printPnmt(out);
        return true;
    }
    if (sub == "heartbeat") {
        if (!config.pnmt.enabled) {
            return out.error("PNMT is disabled");
        }
        net::pnmtSendNow();
        out.println("Heartbeat queued.");
        return true;
    }
    if (sub == "reset-counter") {
        net::pnmtResetCounter();
        out.println("Frame counter reset to 1.");
        return true;
    }
    return out.usage("pnmt [heartbeat | reset-counter]");
}

// Blocks the main loop (DNS up to ~30 s), so its watchdog is paused meanwhile.
bool cmdNet(Out& out, std::string rest) {
    std::string sub;
    std::string host;
    console::nextToken(rest, sub);
    console::nextToken(rest, host);
    sub = console::lower(sub);
    const long port = atol(rest.c_str());
    if (host.empty() || (sub != "dns" && sub != "tcp") || (sub == "tcp" && (port < 1 || port > 65535))) {
        return out.usage("net dns <host> | net tcp <host> <port>");
    }
    if (WiFi.status() != WL_CONNECTED) {
        return out.error("WiFi is not connected");
    }
    esp_task_wdt_delete(nullptr);
    uint32_t start = millis();
    IPAddress ip;
    bool ok = WiFi.hostByName(host.c_str(), ip) == 1;
    out.printf("%s -> %s (%lu ms, DNS server %s)\n", host.c_str(), ok ? ip.toString().c_str() : "not found",
               static_cast<unsigned long>(millis() - start), WiFi.dnsIP().toString().c_str());
    if (ok && sub == "tcp") {
        WiFiClient client;
        start = millis();
        ok = client.connect(ip, static_cast<uint16_t>(port), 5000);
        out.printf("TCP %s:%ld ", ip.toString().c_str(), port);
        out.paint(ok ? kGreen : kRed, ok ? "connected" : "failed");
        out.printf(" (%lu ms)\n", static_cast<unsigned long>(millis() - start));
        client.stop();
    }
    esp_task_wdt_add(nullptr);
    return ok;
}

// ---- Console ----

bool cmdClear(Out& out, std::string) {
    if (out.serial()) {
        out.print("\x1b[2J\x1b[H");
    }
    return true;
}

bool cmdMenu(Out& out, std::string) {
    if (!out.serial()) {
        return out.error("the menu is only available on the serial console");
    }
    menuRequested = true;
    return true;
}

bool cmdHelp(Out& out, std::string) {
    for (const Command& c : kCommands) {
        if (!*c.name) {
            out.title(c.help);
            continue;
        }
        char buf[48];
        snprintf(buf, sizeof(buf), "  %-14s", c.name);
        out.paint(kCyan, buf);
        snprintf(buf, sizeof(buf), "%-26s ", c.args);
        out.paint(kDim, buf);
        out.println(c.help);
    }
    if (out.serial()) {
        out.println("Tab completes commands and config keys, the arrow keys recall earlier commands.");
    }
    return true;
}

// Entries without a name are headings.
const std::vector<Command> kCommands = {
    {"", "", "General", {}, nullptr},
    {"help", "", "this list", {}, cmdHelp},
    {"menu", "", "numbered menu (serial console)", {}, cmdMenu},
    {"about", "", "version, build date, author", {}, cmdAbout},
    {"status", "", "device, WiFi, MQTT, PNMT, display, sensor", {}, cmdStatus},
    {"log", "[lines]", "last log lines", {}, cmdLog},
    {"clear", "", "clear the screen", {}, cmdClear},
    {"", "", "Panel", {}, nullptr},
    {"wake", "", "turn the screen on", {}, cmdWake},
    {"sleep", "", "turn the screen off", {}, cmdSleep},
    {"brightness", "[10-255]", "not saved by itself; to save: set display.brightness", {}, cmdBrightness},
    {"page", "[number]", "list the pages / show a page", {}, cmdPage},
    {"message", "[text | JSON]", "show a pop-up / state of the last one", {}, cmdMessage},
    {"sensor", "", "temperature and humidity", {}, cmdSensor},
    {"", "", "Configuration (passwords are shown)", {}, nullptr},
    {"get", "[key]", "e.g. get mqtt, get pages[0].tiles[1]", {}, cmdGet},
    {"set", "<key> <value>", "e.g. set mqtt.host 192.168.1.10", {}, cmdSet},
    {"config", "export | import <JSON>", "whole configuration on one line", {"export", "import"}, cmdConfig},
    {"", "", "Network", {}, nullptr},
    {"wifi", "[scan | <ssid> [password]]", "show, scan or connect (\"quotes\" for spaces)", {"scan"}, cmdWifi},
    {"pnmt", "[heartbeat|reset-counter]", "PNMT state and actions", {"heartbeat", "reset-counter"}, cmdPnmt},
    {"net", "dns <host> | tcp <host> <port>", "network tests (the panel stops meanwhile)", {"dns", "tcp"}, cmdNet},
    {"", "", "System", {}, nullptr},
    {"cmd", "<path> [argument]", "run an MQTT/PNMT command, e.g. cmd get/info",
     std::vector<std::string>(kCommandPaths, kCommandPaths + kCommandPathCount), cmdCmd},
    {"ping", "", "answers pong", {}, cmdPing},
    {"reboot", "", "", {}, cmdReboot},
    {"factory-reset", "yes", "erase configuration and background image", {}, cmdFactoryReset},
};

const Command* findCommand(const std::string& name) {
    std::string wanted = name == "?" ? "help" : console::lower(name);
    if (wanted == "version") {
        wanted = "about";
    }
    for (const Command& c : kCommands) {
        if (*c.name && wanted == c.name) {
            return &c;
        }
    }
    return nullptr;
}

std::string redacted(const std::string& line) {
    console::RedactRules rules;
    rules.isCommand = [](const std::string& name) { return findCommand(name) != nullptr; };
    rules.isPath = [](const std::string& path) { return isCommandPath(path.c_str()); };
    rules.key = [](const std::string& key) {
        JsonDocument doc;
        configToJson(config, doc, true, true);
        const JsonVariantConst v = console::findPath(doc.as<JsonVariantConst>(), key);
        return v.isNull()                                               ? console::KeyKind::Unknown
               : v.is<JsonObjectConst>() || v.is<JsonArrayConst>() ? console::KeyKind::Group
                                                                        : console::KeyKind::Value;
    };
    return console::redactCommand(line, rules);
}

void execute(const std::string& line, Out& out) {
    std::string rest = line;
    std::string name;
    const bool valid = console::nextToken(rest, name);
    if (valid && name.empty()) {
        return;
    }
    // Before running it: "set" may change what the redaction looks at, "reboot" may not return.
    const std::string shown = redacted(line);
    const char* source = out.serial() ? "serial" : "web";
    if (out.serial()) {
        logQuiet("[%s] %s", source, shown.c_str());
    } else {
        logInfo("[%s] %s", source, shown.c_str());
    }
    const Command* c = valid ? findCommand(name) : nullptr;
    if (!c) {
        out.error("unknown command, type \"help\"");
    } else if (!c->run(out, console::trim(rest))) {
        logQuiet("[%s] failed: %s", source, shown.c_str());
    }
}

// ---- Serial console ----

console::Menu menu({
    {"Status", "status", {}},
    {"Show the configuration (with passwords)", "get", {}},
    {"Scan for WiFi networks", "wifi scan", {}},
    {"Connect to WiFi", "wifi %1 %2", {{"SSID", true}, {"Password (empty = open network)", true, true}}},
    {"Set up MQTT",
     "config import {\"mqtt\":{\"host\":%1,\"user\":%2,\"password\":%3}}",
     {{"Broker host", true}, {"User (empty = none)", true, true}, {"Password (empty = none)", true, true}}},
    {"Brightness", "brightness %1", {{"Brightness 10-255"}}},
    {"Go to page", "page %1", {{"Page number"}}},
    {"Show a message", "message %1", {{"Text"}}},
    {"Screen on", "wake", {}},
    {"Screen off", "sleep", {}},
    {"Send a PNMT heartbeat", "pnmt heartbeat", {}},
    {"Log", "log", {}},
    {"Reboot", "reboot", {}},
    {"Factory reset", "factory-reset %1", {{"Erase everything? Type yes"}}},
});

std::vector<std::string> completeWord(const std::string& head, size_t& wordStart) {
    std::string rest = head.substr(0, wordStart);
    const std::string word = head.substr(wordStart);
    std::string name;
    console::nextToken(rest, name);
    std::vector<std::string> words;
    if (name.empty()) {
        for (const Command& c : kCommands) {
            if (*c.name) {
                words.push_back(c.name);
            }
        }
        return console::matching(words, console::lower(word));
    }
    const Command* c = findCommand(name);
    if (!c || !rest.empty()) {
        return words;  // only the first argument
    }
    if (c->run == cmdGet || c->run == cmdSet) {
        JsonDocument doc;
        configToJson(config, doc, true, true);
        return console::completePath(doc.as<JsonVariantConst>(), word);
    }
    return console::matching(c->words, word);
}

console::LineEditor editor([](const std::string& s) { Serial.write(s.data(), s.size()); }, completeWord, kMaxLine);
bool consoleOpen = false;
uint32_t printedSeq = 0;

// Prints new log lines above the input line.
void printLog() {
    LogEntry e;
    bool hidden = false;
    while (logNext(printedSeq, e)) {
        if (e.quiet) {
            continue;
        }
        if (!hidden && editor.visible()) {
            editor.hide();
            hidden = true;
        }
        Out out(nullptr);
        out.paint(e.level == LogLevel::Error ? kRed : e.level == LogLevel::Warning ? kYellow : kDim,
                  logFormat(e).c_str());
        out.println();
    }
    if (hidden) {
        editor.show();
    }
}

// Saving the configuration writes flash, and the UART cannot receive meanwhile. If more lines are being
// pasted, let them arrive in the receive buffer (4 KB) first.
void waitForInputPause() {
    int n;
    do {
        n = Serial.available();
        delay(30);
    } while (Serial.available() != n && n < 3500);
}

void showPrompt() {
    const std::string text = menu.active() ? menu.prompt() : "panel> ";
    editor.setPrompt(std::string(kBold) + kGreen + text + kReset);
    editor.setAssist(!menu.active());
    editor.show();
}

void showMenu(Out& out) {
    out.title("Menu");
    out.print(menu.text().c_str());
}

void handleLine(const std::string& line, Out& out) {
    if (!menu.active()) {
        execute(line, out);
    } else {
        std::string command;
        switch (menu.feed(line, command)) {
            case console::Menu::Action::Run:
                execute(command, out);
                out.paint(kDim, "Enter = menu, q = leave");
                out.println();
                break;
            case console::Menu::Action::ShowList: showMenu(out); break;
            case console::Menu::Action::Invalid: out.error("no such entry"); break;
            default: break;
        }
    }
    if (menuRequested) {
        menuRequested = false;
        menu.open();
        showMenu(out);
    }
}

}  // namespace

void cliBegin() {
    LogEntry printed;
    while (logNext(printedSeq, printed)) {  // the boot messages are on the screen already
    }
    logSetPrinter(printLog);
    Out out(nullptr);
    out.println("HA Panel " FIRMWARE_VERSION " by " AUTHOR_NAME ", " AUTHOR_WEB);
    out.println("Type \"help\" for the commands or \"menu\" for the menu.");
    consoleOpen = true;
    showPrompt();
}

void cliLoop() {
    if (!consoleOpen) {
        return;
    }
    printLog();
    Out out(nullptr);
    // At most one receive buffer per pass, so that a flood of input cannot block the main loop.
    for (int n = Serial.available(); n > 0; --n) {
        const int c = Serial.read();
        if (c < 0) {
            break;
        }
        const console::LineEditor::Event event = editor.feed(static_cast<char>(c));
        if (event == console::LineEditor::Event::None) {
            continue;
        }
        if (event == console::LineEditor::Event::Line) {
            waitForInputPause();
            handleLine(editor.takeLine(), out);
        } else if (event == console::LineEditor::Event::TooLong) {
            out.error("line too long, ignored");
        } else if (menu.active()) {
            menu.cancel();
        }
        showPrompt();
    }
    editor.refresh();
    applyPending();
}

String cliRun(const String& line) {
    String text;
    Out out(&text);
    const std::string command = console::trim(line.c_str());
    if (command.find('\n') != std::string::npos) {
        // Only JSON may span lines. A second command would end up in the arguments of the first.
        std::string rest = command;
        std::string first;
        std::string second;
        if (!console::nextToken(rest, first) || !console::nextToken(rest, second) ||
            console::lower(first) != "config" || console::lower(second) != "import") {
            out.error("one command at a time");
            return text;
        }
    }
    execute(command, out);
    return text;
}

}  // namespace app
