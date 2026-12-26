#pragma once

#include <Arduino.h>

#include <string>
#include <vector>

namespace net {

struct MqttSettings {
    String host;
    uint16_t port = 1883;
    String user;
    String password;
    String clientId;
    String baseTopic;
    std::vector<String> topics;
};

struct MqttMessage {
    String topic;
    String payload;
};

// Runs the MQTT client in its own task. All functions are safe to call from the main loop.
void mqttBegin();
// Applies new settings and subscriptions. Reconnects only if more than the topics changed; the retained messages of all
// topics arrive again in any case.
void mqttConfigure(const MqttSettings& settings);
void mqttPublish(const String& topic, const String& payload, bool retain);
bool mqttPoll(MqttMessage& out);
bool mqttConnected();
const char* mqttStateName();
// Increments on every successful (re)connect.
uint32_t mqttConnectionCount();

// Search: reads what the broker keeps (retained messages) for some topic filters, for the web interface.
// Runs next to the tiles' subscriptions and takes a few seconds.
enum class MqttSearchState : uint8_t { Idle, Running, Done, Failed };
// False if MQTT is not connected or a search is running. The filters must be valid (topics::validFilter).
bool mqttSearchStart(const std::vector<std::string>& filters);
MqttSearchState mqttSearchState();
// Only while the state is Done: {"messages":[["<topic>","<payload>"],...],"truncated":false}
const std::string& mqttSearchResult();

}  // namespace net
