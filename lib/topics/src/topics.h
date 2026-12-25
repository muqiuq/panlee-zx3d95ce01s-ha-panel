#pragma once

// MQTT topic filters and the messages found with them.
#include <cstddef>
#include <string>
#include <vector>

namespace topics {

constexpr size_t kMaxFilterLength = 128;

// "+" and "#" must take up a whole level, "#" the last one. A broker drops the connection for anything else.
bool validFilter(const std::string& filter);

bool matches(const std::string& filter, const std::string& topic);

// Collects the messages that match one of its filters as {"messages":[["<topic>","<payload>"],...],"truncated":false}
class Collector {
public:
    // Starts again with an empty result of at most `maxBytes`.
    void begin(const std::vector<std::string>& filters, size_t maxBytes);
    // False if no filter matches. A message that does not fit ends the collection.
    bool add(const char* topic, const char* payload, size_t length);
    // Completes the result; nothing is added afterwards.
    void end();

    const std::vector<std::string>& filters() const { return filters_; }
    bool full() const { return full_; }
    // Valid JSON after end().
    const std::string& json() const { return json_; }

private:
    std::vector<std::string> filters_;
    std::string json_;
    size_t maxBytes_ = 0;
    bool full_ = false;
    bool ended_ = true;
};

}  // namespace topics
