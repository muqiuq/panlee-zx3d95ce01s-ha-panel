#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

#include <vector>

namespace app {

constexpr size_t kTilesPerPage = 4;
constexpr size_t kMaxPages = 10;

enum class TileType : uint8_t {
    Empty,
    Thermostat,
    Switch,
    Light,
    Cover,
    Sensor,
    BinarySensor,
    Scene,
    Button,
    Media,
    Lock,
    Fan,
    Clock,
    PageLink,
    PanelClimate,
    Symbol,  // only a big icon, not clickable
};

// Largest font for the value of a tile; longer texts use a smaller one.
enum class ValueSize : uint8_t { Large, Medium, Small };

// Normal: small icon, value and title. The others show only a big symbol, with or without the title below it.
enum class TileLook : uint8_t { Normal, SymbolAndTitle, Symbol };

const char* tileTypeName(TileType type);
TileType tileTypeFromName(const char* name);

struct WifiConfig {
    String ssid;
    String password;
    String hostname;
    bool rebootOnLoss = true;
    uint16_t rebootAfterMinutes = 5;
};

struct MqttConfig {
    String host;
    uint16_t port = 1883;
    String user;
    String password;
    String baseTopic;
    bool discovery = true;
    String discoveryPrefix = "homeassistant";
};

enum class PnmtSuite : uint8_t { None = 0, HmacSha1_64 = 11 };

struct PnmtConfig {
    bool enabled = false;
    String host;
    uint16_t port = 5028;
    uint32_t deviceId = 0;
    PnmtSuite suite = PnmtSuite::HmacSha1_64;
    String key;  // 32 hex characters
    uint16_t heartbeatSeconds = 60;
    bool requestAck = true;
    uint16_t responseTimeoutMs = 2000;
    bool allowCommands = true;
};

struct DisplayConfig {
    uint16_t dimSeconds = 30;
    uint16_t sleepSeconds = 60;
    uint8_t brightness = 200;
    uint8_t dimBrightness = 40;
    bool returnToFirstPage = true;
};

struct ThemeConfig {
    String preset = "dark";
    String bg = "#101418";
    String tileBg = "#1E252D";
    String text = "#FFFFFF";
    String textSecondary = "#9AA4AE";
    String accent = "#4FC3F7";
    String on = "#FFB300";
    String off = "#5F6B76";
    String warning = "#E53935";
    String dialog = "#1A2129";
    uint8_t tileOpacity = 85;
};

struct TimeConfig {
    String timezone = "CET-1CEST,M3.5.0,M10.5.0/3";
    String ntpServer = "pool.ntp.org";
};

struct WebConfig {
    String password;
};

struct SensorConfig {
    float temperatureOffset = 0;
    float humidityOffset = 0;
    uint16_t publishSeconds = 300;
    float temperatureDelta = 0.3f;
    float humidityDelta = 2.0f;
};

// Topic meaning depends on the type; see TYPES in web/index.html for per-type labels.
struct TileConfig {
    TileType type = TileType::Empty;
    TileLook look = TileLook::Normal;
    String title;
    String icon;
    String color;
    bool confirm = false;
    String stateTopic;
    String commandTopic;
    String valueTopic;
    String valueCommandTopic;
    String modeTopic;
    String modeCommandTopic;
    String actionTopic;
    String payloadOn = "ON";
    String payloadOff = "OFF";
    String payload;
    String labelOn;
    String labelOff;
    String unit;
    float min = 0;
    float max = 100;
    float step = 1;
    uint8_t decimals = 1;
    ValueSize valueSize = ValueSize::Large;
    uint8_t page = 0;
};

struct PageConfig {
    String name;
    TileConfig tiles[kTilesPerPage];
};

struct Config {
    WifiConfig wifi;
    MqttConfig mqtt;
    PnmtConfig pnmt;
    DisplayConfig display;
    ThemeConfig theme;
    TimeConfig time;
    WebConfig web;
    SensorConfig sensor;
    std::vector<PageConfig> pages;
};

extern Config config;

// Built-in sensor readings with offsets applied; NAN if unavailable.
float panelTemperature();
float panelHumidity();

String deviceId();
Config defaultConfig();

// Mounts LittleFS and loads /config.json (falls back to backup, then defaults).
void configBegin();
bool configSave();
void configFactoryReset();

// `allKeys` also writes the texts of tiles that are empty (they are left out in the stored file).
void configToJson(const Config& c, JsonDocument& doc, bool maskSecrets, bool allKeys = false);
// Merges `j` onto `c`; masked secrets keep their current value. Values are clamped.
void configFromJson(JsonVariantConst j, Config& c);

}  // namespace app
