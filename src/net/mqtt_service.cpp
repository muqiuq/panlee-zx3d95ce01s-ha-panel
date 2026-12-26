#include "mqtt_service.h"

#include <PubSubClient.h>
#include <WiFi.h>
#include <esp_task_wdt.h>
#include <lwip/sockets.h>
#include <topics.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <mutex>

#include "app/log.h"

namespace net {

namespace {

constexpr size_t kMaxQueue = 64;
constexpr uint32_t kRetryMs = 5000;
constexpr uint32_t kWriteTimeoutMs = 3000;
constexpr uint16_t kReadTimeoutS = 5;
constexpr int kForeignBurst = 32;
constexpr size_t kSearchMaxBytes = 128 * 1024;
constexpr uint32_t kSearchQuietMs = 1500;  // no more answers for this long: the search is complete
constexpr uint32_t kSearchMaxMs = 10000;

std::mutex mutex;
MqttSettings pendingSettings;
bool settingsChanged = false;
std::deque<MqttMessage> inbound;
std::deque<MqttMessage> outbound;
std::deque<bool> outboundRetain;

std::atomic<bool> connected{false};
std::atomic<uint32_t> connectionCount{0};
std::atomic<int> lastState{MQTT_DISCONNECTED};
std::atomic<bool> configured{false};

// WiFiClient::write() waits up to 10 s and then keeps the connection, so that a few messages on a dead connection
// block the task until the watchdog restarts the panel. This one gives up earlier and closes the connection.
class MqttSocket : public WiFiClient {
public:
    size_t write(uint8_t data) override { return write(&data, 1); }

    size_t write(const uint8_t* data, size_t size) override {
        size_t sent = 0;
        uint32_t progressMs = millis();
        while (sent < size && WiFiClient::connected()) {
            const int n = send(fd(), data + sent, size - sent, MSG_DONTWAIT);
            if (n > 0) {
                sent += n;
                progressMs = millis();
                esp_task_wdt_reset();
            } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != ENOMEM) {
                break;
            } else if (millis() - progressMs > kWriteTimeoutMs) {
                break;
            } else {
                vTaskDelay(pdMS_TO_TICKS(10));
            }
        }
        if (sent < size) {
            stop();  // the server got only a part, nothing after it would make sense
        }
        return sent;
    }
};

MqttSocket wifiClient;
PubSubClient client(wifiClient);
MqttSettings active;

// The state says who may use `found`: the MQTT task while Requested or Running, otherwise the main loop.
enum class Search : uint8_t { Idle, Requested, Running, Done, Failed };
std::atomic<Search> search{Search::Idle};
topics::Collector found;

// Used by the MQTT task only.
uint32_t searchStartMs = 0;
uint32_t searchAnswerMs = 0;
bool foreignMessage = false;
uint32_t connectedSinceMs = 0;
bool failureLogged = false;
bool reconnectNow = true;

// False for messages that only a search subscribed to.
bool isForPanel(const String& topic) {
    return topic.startsWith(active.baseTopic + "/cmd/") ||
           std::find(active.topics.begin(), active.topics.end(), topic) != active.topics.end();
}

void onMessage(char* topic, byte* payload, unsigned int length) {
    if (search == Search::Running && found.add(topic, reinterpret_cast<const char*>(payload), length)) {
        searchAnswerMs = millis();
    }
    foreignMessage = !isForPanel(topic);
    if (foreignMessage) {
        return;
    }
    MqttMessage msg;
    msg.topic = topic;
    msg.payload.concat(reinterpret_cast<const char*>(payload), length);
    std::lock_guard<std::mutex> lock(mutex);
    if (inbound.size() >= kMaxQueue) {
        inbound.pop_front();
    }
    inbound.push_back(std::move(msg));
}

void connect() {
    const String willTopic = active.baseTopic + "/status";
    const char* user = active.user.isEmpty() ? nullptr : active.user.c_str();
    const char* pass = active.password.isEmpty() ? nullptr : active.password.c_str();
    client.setServer(active.host.c_str(), active.port);
    if (!client.connect(active.clientId.c_str(), user, pass, willTopic.c_str(), 1, true, "offline")) {
        lastState = client.state();
        if (!failureLogged) {
            failureLogged = true;
            app::logWarning("MQTT: no connection to %s: %s", active.host.c_str(), mqttStateName());
        }
        return;
    }
    client.publish(willTopic.c_str(), "online", true);
    client.subscribe((active.baseTopic + "/cmd/#").c_str());
    for (const String& t : active.topics) {
        client.subscribe(t.c_str());
    }
    lastState = MQTT_CONNECTED;
    connectedSinceMs = millis();
    failureLogged = false;
    connected = true;
    ++connectionCount;
}

// One message per pass is enough for the panel, but the answers to a search come by the hundreds.
void receive() {
    int n = 0;
    do {
        foreignMessage = false;
        const uint32_t startMs = millis();
        client.loop();
        if (millis() - startMs >= kReadTimeoutS * 1000U) {
            wifiClient.stop();  // stuck in the middle of a message: what follows could not be understood
        }
    } while (foreignMessage && ++n < kForeignBurst && wifiClient.available());
}

void maintainSearch() {
    const uint32_t now = millis();
    if (search == Search::Requested) {
        for (const std::string& f : found.filters()) {
            client.subscribe(f.c_str());
        }
        searchStartMs = searchAnswerMs = now;
        search = Search::Running;
    } else if (search == Search::Running &&
               (found.full() || now - searchAnswerMs > kSearchQuietMs || now - searchStartMs > kSearchMaxMs)) {
        for (const std::string& f : found.filters()) {
            if (!isForPanel(f.c_str())) {
                client.unsubscribe(f.c_str());
            }
        }
        found.end();
        search = Search::Done;
    }
}

void failSearch() {
    if (search == Search::Requested || search == Search::Running) {
        search = Search::Failed;
    }
}

void flushOutbound() {
    for (int i = 0; i < 16; ++i) {
        MqttMessage msg;
        bool retain;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (outbound.empty()) {
                return;
            }
            msg = std::move(outbound.front());
            retain = outboundRetain.front();
            outbound.pop_front();
            outboundRetain.pop_front();
        }
        client.publish(msg.topic.c_str(), reinterpret_cast<const uint8_t*>(msg.payload.c_str()), msg.payload.length(),
                       retain);
    }
}

// Settings from the main loop. Only new topics do not need a new connection; subscribing again makes the server repeat
// the retained messages, which the rebuilt tiles need.
void takeSettings() {
    MqttSettings next;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!settingsChanged) {
            return;
        }
        next = pendingSettings;
        settingsChanged = false;
    }
    const bool sameServer = next.host == active.host && next.port == active.port && next.user == active.user &&
                            next.password == active.password && next.clientId == active.clientId &&
                            next.baseTopic == active.baseTopic;
    const std::vector<String> oldTopics = std::move(active.topics);
    active = std::move(next);
    if (sameServer && connected && client.connected()) {
        for (const String& t : oldTopics) {
            if (!isForPanel(t)) {
                client.unsubscribe(t.c_str());
            }
        }
        for (const String& t : active.topics) {
            client.subscribe(t.c_str());
        }
        return;
    }
    if (client.connected()) {
        client.disconnect();
    }
    connected = false;
    reconnectNow = true;
}

void task(void*) {
    uint32_t lastAttemptMs = 0;
    esp_task_wdt_add(nullptr);
    for (;;) {
        esp_task_wdt_reset();
        takeSettings();

        if (active.host.isEmpty() || WiFi.status() != WL_CONNECTED) {
            connected = false;
            failSearch();
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        if (!client.connected()) {
            if (connected) {
                lastState = client.state();
                app::logWarning("MQTT connection lost after %u s, WiFi %d dBm, heap %u (lowest %u)",
                                (millis() - connectedSinceMs) / 1000, WiFi.RSSI(), ESP.getFreeHeap(),
                                ESP.getMinFreeHeap());
            }
            connected = false;
            failSearch();
            if (reconnectNow || millis() - lastAttemptMs > kRetryMs) {
                reconnectNow = false;
                lastAttemptMs = millis();
                connect();
            }
        } else {
            receive();
            maintainSearch();
            flushOutbound();
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

}  // namespace

void mqttBegin() {
    client.setBufferSize(2048);
    client.setKeepAlive(30);
    client.setSocketTimeout(kReadTimeoutS);
    client.setCallback(onMessage);
    xTaskCreatePinnedToCore(task, "mqtt", 8192, nullptr, 1, nullptr, 0);
}

void mqttConfigure(const MqttSettings& settings) {
    std::lock_guard<std::mutex> lock(mutex);
    pendingSettings = settings;
    settingsChanged = true;
    configured = !settings.host.isEmpty();
}

void mqttPublish(const String& topic, const String& payload, bool retain) {
    std::lock_guard<std::mutex> lock(mutex);
    if (outbound.size() >= kMaxQueue) {
        outbound.pop_front();
        outboundRetain.pop_front();
    }
    outbound.push_back({topic, payload});
    outboundRetain.push_back(retain);
}

bool mqttPoll(MqttMessage& out) {
    std::lock_guard<std::mutex> lock(mutex);
    if (inbound.empty()) {
        return false;
    }
    out = std::move(inbound.front());
    inbound.pop_front();
    return true;
}

bool mqttConnected() {
    return connected;
}

const char* mqttStateName() {
    if (!configured) {
        return "not configured";
    }
    if (connected) {
        return "connected";
    }
    switch (lastState.load()) {
        case MQTT_CONNECTION_TIMEOUT: return "timeout";
        case MQTT_CONNECTION_LOST: return "connection lost";
        case MQTT_CONNECT_FAILED: return "connect failed";
        case MQTT_CONNECT_BAD_CREDENTIALS: return "bad credentials";
        case MQTT_CONNECT_UNAUTHORIZED: return "unauthorized";
        default: return "disconnected";
    }
}

uint32_t mqttConnectionCount() {
    return connectionCount;
}

bool mqttSearchStart(const std::vector<std::string>& filters) {
    if (!connected || mqttSearchState() == MqttSearchState::Running) {
        return false;
    }
    found.begin(filters, kSearchMaxBytes);
    search = Search::Requested;
    return true;
}

MqttSearchState mqttSearchState() {
    switch (search.load()) {
        case Search::Requested:
        case Search::Running: return MqttSearchState::Running;
        case Search::Done: return MqttSearchState::Done;
        case Search::Failed: return MqttSearchState::Failed;
        default: return MqttSearchState::Idle;
    }
}

const std::string& mqttSearchResult() {
    return found.json();
}

}  // namespace net
