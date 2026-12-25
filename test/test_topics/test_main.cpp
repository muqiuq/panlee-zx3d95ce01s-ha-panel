// Host-side unit tests for lib/topics (MQTT topic filters, message collection). Run from the project root:
// pio test -e native
#include <ArduinoJson.h>
#include <unity.h>

#include <cstring>
#include <string>

#include "topics.h"

using topics::Collector;
using topics::matches;
using topics::validFilter;

void setUp() {}
void tearDown() {}

namespace {

bool add(Collector& c, const char* topic, const char* payload) {
    return c.add(topic, payload, strlen(payload));
}

void test_valid_filter() {
    for (const char* f : {"a", "a/b", "/", "/a", "a/", "+", "#", "+/+", "a/+/b", "a/#", "+/climate/+/min_temp", "$SYS/#"}) {
        TEST_ASSERT_TRUE_MESSAGE(validFilter(f), f);
    }
    for (const char* f : {"", "a+", "+a", "a/b+/c", "a#", "#/a", "a/#/b", "a/#b", "++", "##", "+#"}) {
        TEST_ASSERT_FALSE_MESSAGE(validFilter(f), f);
    }
    TEST_ASSERT_TRUE(validFilter(std::string(topics::kMaxFilterLength, 'a')));
    TEST_ASSERT_FALSE(validFilter(std::string(topics::kMaxFilterLength + 1, 'a')));
    TEST_ASSERT_FALSE(validFilter(std::string("a\0b", 3)));
}

void test_matches() {
    TEST_ASSERT_TRUE(matches("a/b", "a/b"));
    TEST_ASSERT_FALSE(matches("a/b", "a/bc"));
    TEST_ASSERT_FALSE(matches("a/bc", "a/b"));
    TEST_ASSERT_FALSE(matches("a/b", "a"));
    TEST_ASSERT_FALSE(matches("a", "a/b"));
    TEST_ASSERT_FALSE(matches("a/b", "A/b"));
    TEST_ASSERT_FALSE(matches("a", "a/"));
}

void test_matches_single_level() {
    TEST_ASSERT_TRUE(matches("+/climate/+/min_temp", "ha/climate/kuche/min_temp"));
    TEST_ASSERT_FALSE(matches("+/climate/+/min_temp", "ha/climate/kuche/max_temp"));
    TEST_ASSERT_FALSE(matches("+/climate/+/min_temp", "ha/sensor/kuche/min_temp"));
    TEST_ASSERT_FALSE(matches("+/climate/+/min_temp", "home/ha/climate/kuche/min_temp"));
    TEST_ASSERT_FALSE(matches("+/climate/+/min_temp", "ha/climate/kuche"));
    TEST_ASSERT_TRUE(matches("a/+", "a/"));
    TEST_ASSERT_FALSE(matches("a/+", "a"));
    TEST_ASSERT_FALSE(matches("a/+", "a/b/c"));
    TEST_ASSERT_TRUE(matches("+/+", "/a"));
    TEST_ASSERT_FALSE(matches("+", "/a"));
}

void test_matches_multi_level() {
    TEST_ASSERT_TRUE(matches("#", "a/b/c"));
    TEST_ASSERT_TRUE(matches("a/#", "a/b/c"));
    TEST_ASSERT_TRUE(matches("a/#", "a"));
    TEST_ASSERT_TRUE(matches("+/#", "a"));
    TEST_ASSERT_FALSE(matches("a/#", "ab"));
    TEST_ASSERT_FALSE(matches("a/b/#", "a"));
}

void test_matches_broker_topics() {
    TEST_ASSERT_FALSE(matches("#", "$SYS/uptime"));
    TEST_ASSERT_FALSE(matches("+/uptime", "$SYS/uptime"));
    TEST_ASSERT_TRUE(matches("$SYS/#", "$SYS/uptime"));
}

void test_collect() {
    Collector c;
    c.begin({"+/climate/+/friendly_name", "+/climate/+/min_temp"}, 1000);
    TEST_ASSERT_TRUE(add(c, "ha/climate/kuche/friendly_name", "\"K\\u00fcche\""));
    TEST_ASSERT_FALSE(add(c, "ha/climate/kuche/state", "heat"));
    TEST_ASSERT_TRUE(add(c, "ha/climate/kuche/min_temp", "15"));
    TEST_ASSERT_TRUE(add(c, "ha/climate/bad/min_temp", ""));
    c.end();
    TEST_ASSERT_EQUAL_STRING(
        "{\"messages\":[[\"ha/climate/kuche/friendly_name\",\"\\\"K\\\\u00fcche\\\"\"],"
        "[\"ha/climate/kuche/min_temp\",\"15\"],[\"ha/climate/bad/min_temp\",\"\"]],\"truncated\":false}",
        c.json().c_str());

    JsonDocument doc;
    TEST_ASSERT_TRUE(deserializeJson(doc, c.json()) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_STRING("\"K\\u00fcche\"", doc["messages"][0][1].as<const char*>());
}

void test_collect_nothing_and_again() {
    Collector c;
    c.begin({"a"}, 1000);
    c.end();
    TEST_ASSERT_EQUAL_STRING("{\"messages\":[],\"truncated\":false}", c.json().c_str());
    add(c, "a", "late");
    c.end();
    TEST_ASSERT_EQUAL_STRING("{\"messages\":[],\"truncated\":false}", c.json().c_str());
    c.begin({"b"}, 1000);
    TEST_ASSERT_FALSE(add(c, "a", "1"));
    TEST_ASSERT_TRUE(add(c, "b", "2"));
    c.end();
    TEST_ASSERT_EQUAL_STRING("{\"messages\":[[\"b\",\"2\"]],\"truncated\":false}", c.json().c_str());
}

void test_collect_limit() {
    for (size_t limit = 40; limit < 200; ++limit) {
        Collector c;
        c.begin({"#"}, limit);
        for (int i = 0; i < 50; ++i) {
            TEST_ASSERT_TRUE(add(c, "topic", "\"payload\""));
        }
        TEST_ASSERT_TRUE(c.full());
        c.end();
        TEST_ASSERT_LESS_OR_EQUAL(limit, c.json().size());
        JsonDocument doc;
        TEST_ASSERT_TRUE(deserializeJson(doc, c.json()) == DeserializationError::Ok);
        TEST_ASSERT_TRUE(doc["truncated"].as<bool>());
    }
}

void test_collect_binary_payload() {
    Collector c;
    c.begin({"#"}, 1000);
    TEST_ASSERT_TRUE(c.add("a", "x\0\n\"y", 5));
    c.end();
    JsonDocument doc;
    TEST_ASSERT_TRUE(deserializeJson(doc, c.json()) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL(5, doc["messages"][0][1].as<std::string>().size());
}

}  // namespace

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_valid_filter);
    RUN_TEST(test_matches);
    RUN_TEST(test_matches_single_level);
    RUN_TEST(test_matches_multi_level);
    RUN_TEST(test_matches_broker_topics);
    RUN_TEST(test_collect);
    RUN_TEST(test_collect_nothing_and_again);
    RUN_TEST(test_collect_limit);
    RUN_TEST(test_collect_binary_payload);
    return UNITY_END();
}
