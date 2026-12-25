#include "topics.h"

#include <ArduinoJson.h>

namespace topics {

namespace {

constexpr const char* kHead = "{\"messages\":[";
constexpr const char* kTail = "],\"truncated\":";
constexpr size_t kTailLength = 20;  // kTail, "false" and "}"

}  // namespace

bool validFilter(const std::string& filter) {
    if (filter.empty() || filter.size() > kMaxFilterLength || filter.find('\0') != std::string::npos) {
        return false;
    }
    for (size_t i = 0; i < filter.size(); ++i) {
        if (filter[i] != '+' && filter[i] != '#') {
            continue;
        }
        const bool last = i + 1 == filter.size();
        if ((i > 0 && filter[i - 1] != '/') || (!last && (filter[i] == '#' || filter[i + 1] != '/'))) {
            return false;
        }
    }
    return true;
}

bool matches(const std::string& filter, const std::string& topic) {
    // Topics of the broker itself ("$SYS/...") are not part of a leading wildcard.
    if (!topic.empty() && topic[0] == '$' && !filter.empty() && (filter[0] == '+' || filter[0] == '#')) {
        return false;
    }
    size_t f = 0;
    size_t t = 0;
    for (;;) {
        const size_t fEnd = filter.find('/', f);
        const size_t tEnd = topic.find('/', t);
        const std::string level = filter.substr(f, fEnd - f);
        if (level == "#") {
            return true;
        }
        if (level != "+" && topic.compare(t, tEnd - t, level) != 0) {
            return false;
        }
        if (tEnd == std::string::npos) {
            // "a/#" also matches "a".
            return fEnd == std::string::npos || filter.compare(fEnd, std::string::npos, "/#") == 0;
        }
        if (fEnd == std::string::npos) {
            return false;
        }
        f = fEnd + 1;
        t = tEnd + 1;
    }
}

void Collector::begin(const std::vector<std::string>& filters, size_t maxBytes) {
    filters_ = filters;
    json_ = kHead;
    maxBytes_ = maxBytes;
    full_ = false;
    ended_ = false;
}

bool Collector::add(const char* topic, const char* payload, size_t length) {
    bool wanted = false;
    for (size_t i = 0; i < filters_.size() && !wanted; ++i) {
        wanted = matches(filters_[i], topic);
    }
    if (!wanted || full_ || ended_) {
        return wanted;
    }
    JsonDocument doc;
    doc.add(topic);
    doc.add(std::string(payload, length));
    std::string entry;
    serializeJson(doc, entry);
    if (json_.size() + 1 + entry.size() + kTailLength > maxBytes_) {
        full_ = true;
        return true;
    }
    if (json_.back() != '[') {
        json_ += ',';
    }
    json_ += entry;
    return true;
}

void Collector::end() {
    if (ended_) {
        return;
    }
    ended_ = true;
    json_ += kTail;
    json_ += full_ ? "true}" : "false}";
}

}  // namespace topics
