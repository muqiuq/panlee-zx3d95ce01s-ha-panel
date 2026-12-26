#include "wifi_manager.h"

#include <WiFi.h>
#include <esp_random.h>
#include <lwip/etharp.h>
#include <lwip/tcpip.h>
#include <ping/ping_sock.h>

#include <atomic>

#include "app/config.h"
#include "app/log.h"
#include "mqtt_service.h"

namespace net {

namespace {

constexpr uint32_t kConnectTimeoutMs = 20000;
constexpr uint32_t kProbeMs = 10000;
constexpr uint32_t kDeadMs = 60000;  // no sign of life from the network for this long: restart WiFi

WifiState state = WifiState::Idle;
uint32_t connectStartedMs = 0;
String apSsidValue;
String apPasswordValue;

// The driver can report "connected" while nothing gets through any more, so the router is pinged all the time.
esp_ping_handle_t probe = nullptr;
std::atomic<bool> pingAnswered{false};  // since the start of the panel
std::atomic<bool> alive{false};         // any sign of life since WiFi connected
std::atomic<uint32_t> aliveMs{0};       // the last one, or when WiFi connected

void signOfLife() {
    aliveMs = millis();
    alive = true;
}

// Runs in the network task.
void checkArp(void*) {
    netif* n = netif_default;
    if (!n) {
        return;
    }
    eth_addr* mac;
    const ip4_addr_t* ip;
    if (etharp_find_addr(n, netif_ip4_gw(n), &mac, &ip) >= 0) {
        signOfLife();
    }
}

void probeStart() {
    alive = false;
    aliveMs = millis();
    const IPAddress gateway = WiFi.gatewayIP();
    if (static_cast<uint32_t>(gateway) == 0) {
        return;
    }
    esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
    cfg.count = ESP_PING_COUNT_INFINITE;
    cfg.interval_ms = kProbeMs;
    cfg.timeout_ms = 2000;
    IP_ADDR4(&cfg.target_addr, gateway[0], gateway[1], gateway[2], gateway[3]);
    esp_ping_callbacks_t callbacks = {};
    callbacks.on_ping_success = [](esp_ping_handle_t, void*) {
        pingAnswered = true;
        signOfLife();
    };
    callbacks.on_ping_timeout = [](esp_ping_handle_t, void*) {
        // Some routers do not answer pings, but every working one tells its hardware address.
        if (!pingAnswered) {
            tcpip_callback(checkArp, nullptr);
        }
    };
    if (esp_ping_new_session(&cfg, &callbacks, &probe) != ESP_OK) {
        probe = nullptr;
        app::logWarning("WiFi: network check not started");
        return;
    }
    esp_ping_start(probe);
}

void probeStop() {
    if (probe) {
        esp_ping_stop(probe);
        esp_ping_delete_session(probe);
        probe = nullptr;
    }
}

String randomPassword() {
    static const char kChars[] = "abcdefghjkmnpqrstuvwxyz23456789";
    String pw;
    for (int i = 0; i < 10; ++i) {
        pw += kChars[esp_random() % (sizeof(kChars) - 1)];
    }
    return pw;
}

void startAccessPoint() {
    apSsidValue = "HA-Panel-" + app::deviceId();
    apPasswordValue = randomPassword();
    // AP+STA keeps WiFi scanning available for the setup page.
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP(apSsidValue.c_str(), apPasswordValue.c_str());
    state = WifiState::AccessPoint;
    app::logInfo("AP %s started, IP %s", apSsidValue.c_str(), WiFi.softAPIP().toString().c_str());
}

void startStation() {
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);  // power saving delays or loses incoming packets with some access points
    WiFi.setAutoReconnect(true);
    WiFi.begin(app::config.wifi.ssid.c_str(), app::config.wifi.password.c_str());
    connectStartedMs = millis();
    state = WifiState::Connecting;
}

}  // namespace

void wifiBegin() {
    probeStop();
    WiFi.persistent(false);
    WiFi.setHostname(app::config.wifi.hostname.c_str());
    if (app::config.wifi.ssid.isEmpty()) {
        startAccessPoint();
    } else {
        startStation();
    }
}

void wifiLoop() {
    const bool connected = WiFi.status() == WL_CONNECTED;
    switch (state) {
        case WifiState::Connecting:
            if (connected) {
                state = WifiState::Connected;
                app::logInfo("WiFi connected, IP %s, %d dBm", WiFi.localIP().toString().c_str(), WiFi.RSSI());
                probeStart();
            } else if (millis() - connectStartedMs > kConnectTimeoutMs) {
                startAccessPoint();
            }
            break;
        case WifiState::AccessPoint:
            // Keep retrying the station in the background; drop the AP once it connects.
            if (connected) {
                WiFi.softAPdisconnect(true);
                WiFi.mode(WIFI_STA);
                state = WifiState::Connected;
                probeStart();
            }
            break;
        case WifiState::Connected:
            if (!connected) {
                app::logWarning("WiFi connection lost");
                probeStop();
                connectStartedMs = millis();
                state = WifiState::Connecting;
                break;
            }
            if (mqttConnected()) {
                signOfLife();
            }
            if (probe && millis() - aliveMs > kDeadMs) {
                app::logWarning("WiFi is connected, but the router does not answer: restarting WiFi (%d dBm, heap %u, lowest %u)",
                                WiFi.RSSI(), ESP.getFreeHeap(), ESP.getMinFreeHeap());
                probeStop();
                WiFi.disconnect(true);
                startStation();
            }
            break;
        case WifiState::Idle:
            break;
    }
}

WifiState wifiState() {
    return state;
}

bool wifiReachable() {
    return state == WifiState::Connected && (!probe || (alive && millis() - aliveMs <= kDeadMs));
}

const char* wifiStateName() {
    switch (state) {
        case WifiState::Connecting: return "Connecting";
        case WifiState::Connected: return "Connected";
        case WifiState::AccessPoint: return "Setup AP";
        default: return "Idle";
    }
}

const String& apSsid() {
    return apSsidValue;
}

const String& apPassword() {
    return apPasswordValue;
}

}  // namespace net
