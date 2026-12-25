// Host-side unit tests for lib/console (the CLI building blocks). Run from the project root:
// pio test -e native
#include <unity.h>

#include <string>
#include <vector>

#include "cli_json.h"
#include "cli_menu.h"
#include "cli_text.h"
#include "line_editor.h"

using console::LineEditor;
using console::Menu;

void setUp() {}
void tearDown() {}

namespace {

void eq(const std::string& expected, const std::string& actual) {
    TEST_ASSERT_EQUAL_STRING(expected.c_str(), actual.c_str());
}

// ---- A minimal VT100 screen: fails on anything that would wrap or that it does not know ----

struct Screen {
    std::vector<std::vector<std::string>> rows{1};
    size_t row = 0;
    size_t col = 0;
    size_t written = 0;

    void put(const std::string& s) {
        written += s.size();
        for (size_t i = 0; i < s.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            if (c == '\r') {
                col = 0;
            } else if (c == '\n') {
                rows.resize(++row + 1);
            } else if (c == '\a') {
            } else if (c == 0x1B) {
                TEST_ASSERT_EQUAL('[', s[++i]);
                std::string params;
                while (s[++i] < 0x40) {
                    params += s[i];
                }
                if (s[i] == 'K') {
                    if (rows[row].size() > col) {
                        rows[row].resize(col);
                    }
                } else if (s[i] == 'C') {
                    col += std::stoul(params);
                } else if (s[i] == 'J') {
                    rows.assign(1, {});
                    row = 0;
                } else if (s[i] == 'H') {
                    row = col = 0;
                } else {
                    TEST_ASSERT_EQUAL('m', s[i]);
                }
            } else if ((c & 0xC0) == 0x80) {
                rows[row][col - 1] += s[i];
            } else {
                TEST_ASSERT_LESS_THAN(80, col);
                if (rows[row].size() <= col) {
                    rows[row].resize(col + 1, " ");
                }
                rows[row][col++] = std::string(1, s[i]);
            }
        }
    }

    std::string text(size_t r) const {
        std::string out;
        for (const std::string& cell : rows[r]) {
            out += cell;
        }
        return out;
    }
    std::string current() const { return text(row); }
};

struct Terminal {
    Screen screen;
    std::vector<std::string> words;
    LineEditor editor;
    std::vector<std::string> lines;
    std::vector<LineEditor::Event> events;

    explicit Terminal(size_t maxLine = 1024)
        : editor([this](const std::string& s) { screen.put(s); },
                 [this](const std::string& head, size_t& start) { return console::matching(words, head.substr(start)); },
                 maxLine) {
        editor.setPrompt("\x1b[1m> \x1b[0m");
        editor.show();
    }

    // One batch, as from one pass of the main loop.
    void type(const std::string& s) {
        for (char c : s) {
            const LineEditor::Event e = editor.feed(c);
            if (e != LineEditor::Event::None) {
                events.push_back(e);
                if (e == LineEditor::Event::Line) {
                    lines.push_back(editor.takeLine());
                }
                editor.show();
            }
        }
        editor.refresh();
    }
    void typeSlowly(const std::string& s) {
        for (char c : s) {
            type(std::string(1, c));
        }
    }
};

const std::string kUp = "\x1b[A";
const std::string kDown = "\x1b[B";
const std::string kRight = "\x1b[C";
const std::string kLeft = "\x1b[D";

void test_editor_typing() {
    Terminal t;
    eq("> ", t.screen.current());
    t.typeSlowly("status");
    eq("> status", t.screen.current());
    TEST_ASSERT_EQUAL(8, t.screen.col);
    t.type("\r\n");
    TEST_ASSERT_EQUAL(1, t.lines.size());
    eq("status", t.lines[0]);
    eq("> ", t.screen.current());
}

void test_editor_line_endings() {
    Terminal t;
    t.type("a\rb\nc\r\nd\n\r");  // CR, LF, CRLF; the last two are two lines
    TEST_ASSERT_EQUAL(5, t.lines.size());
    eq("a", t.lines[0]);
    eq("b", t.lines[1]);
    eq("c", t.lines[2]);
    eq("d", t.lines[3]);
    eq("", t.lines[4]);
}

void test_editor_editing() {
    Terminal t;
    t.typeSlowly("helo" + kLeft + "l");
    eq("> hello", t.screen.current());
    TEST_ASSERT_EQUAL(6, t.screen.col);
    t.typeSlowly("\x1b[H\x1b[3~J");  // Home, Delete
    eq("> Jello", t.screen.current());
    t.typeSlowly("\x1b[F!\x7f\x7f");  // End, two Backspaces
    eq("> Jell", t.screen.current());
    t.typeSlowly(" one two\x17");  // Ctrl-W
    eq("> Jell one ", t.screen.current());
    t.typeSlowly("\x1b[1;5D\x0b");  // Ctrl-Left, Ctrl-K
    eq("> Jell ", t.screen.current());
    t.typeSlowly("\x15");  // Ctrl-U
    eq("> ", t.screen.current());
    t.typeSlowly("\x7f" + kLeft + kRight + "\x1b[3~x\r");  // nothing to delete
    eq("x", t.lines[0]);
}

void test_editor_utf8() {
    Terminal t;
    t.typeSlowly("Tür °C");
    eq("> Tür °C", t.screen.current());
    t.typeSlowly(kLeft + "\x7f");
    eq("> Tür C", t.screen.current());
    t.typeSlowly(kLeft + kLeft + "\x7f");
    eq("> Tr C", t.screen.current());
    TEST_ASSERT_EQUAL(3, t.screen.col);
    t.type("ü\r");
    eq("Tür C", t.lines[0]);
}

void test_editor_long_line_scrolls() {
    Terminal t;
    std::string s;
    for (int i = 0; i < 300; ++i) {
        s += static_cast<char>('a' + i % 26);
    }
    t.typeSlowly(s);  // Screen fails if a line wraps
    TEST_ASSERT_EQUAL(0, t.screen.row);
    eq("> " + s.substr(300 - 77), t.screen.current());
    t.typeSlowly("\x01");
    eq("> " + s.substr(0, 77), t.screen.current());
    TEST_ASSERT_EQUAL(2, t.screen.col);
    t.typeSlowly("X\x05Y\r");
    eq("X" + s + "Y", t.lines[0]);
}

void test_editor_deleting_scrolls_back() {
    Terminal t;
    const std::string word(100, 'x');
    t.typeSlowly("config import " + word + "\x17");
    eq("> config import ", t.screen.current());
    TEST_ASSERT_EQUAL(16, t.screen.col);
    t.typeSlowly("\x15" + word);
    for (int i = 0; i < 72; ++i) {
        t.type("\x7f");
    }
    eq("> " + word.substr(72), t.screen.current());
}

void test_editor_paste_is_cheap() {
    Terminal t(50000);
    std::string s(40000, 'x');
    for (size_t i = 0; i < s.size(); i += 57) {
        t.type(s.substr(i, 57));
    }
    t.type("\r");
    eq(s, t.lines[0]);
    TEST_ASSERT_LESS_THAN(3 * s.size(), t.screen.written);
    TEST_ASSERT_EQUAL(0, t.editor.history().size());  // too long to remember
}

void test_editor_too_long() {
    Terminal t(10);
    t.type("0123456789\r");
    eq("0123456789", t.lines[0]);
    t.type("0123456789A\rok\r");
    TEST_ASSERT_EQUAL(2, t.lines.size());
    eq("ok", t.lines[1]);
    TEST_ASSERT_TRUE(t.events[1] == LineEditor::Event::TooLong);
}

void test_editor_history() {
    Terminal t;
    t.type("one\rtwo\rtwo\r\r  \r");
    TEST_ASSERT_EQUAL(2, t.editor.history().size());
    t.typeSlowly("dra" + kUp);
    eq("> two", t.screen.current());
    t.typeSlowly(kUp + kUp);
    eq("> one", t.screen.current());
    t.typeSlowly(kDown + kDown + kDown);
    eq("> dra", t.screen.current());
    t.typeSlowly("\x1bOA\r");  // cursor key in application mode
    eq("two", t.lines.back());
    t.editor.setAssist(false);
    t.typeSlowly("secret" + kUp + "\r");
    eq("secret", t.lines.back());
    TEST_ASSERT_EQUAL(2, t.editor.history().size());
}

void test_editor_history_limit() {
    Terminal t;
    for (int i = 0; i < 30; ++i) {
        t.type("cmd" + std::to_string(i) + "\r");
    }
    TEST_ASSERT_EQUAL(20, t.editor.history().size());
    eq("cmd10", t.editor.history()[0]);
}

void test_editor_cancel_and_unknown_keys() {
    Terminal t;
    t.type("abc\x03");
    TEST_ASSERT_TRUE(t.events[0] == LineEditor::Event::Cancel);
    eq("> abc^C", t.screen.text(0));
    t.typeSlowly("\x1b[15~\x1b[200~\x1bx\x1b\r");  // F5, unknown, Alt-X, Escape + Enter
    eq("x", t.lines[0]);
}

void test_editor_completion() {
    Terminal t;
    t.words = {"mqtt.host", "mqtt.port", "wifi.", "pages["};
    t.typeSlowly("get w\t");
    eq("> get wifi.", t.screen.current());
    t.typeSlowly("\x15get m\t");
    eq("> get mqtt.", t.screen.current());
    t.typeSlowly("\t");  // ambiguous: list
    eq("mqtt.host  mqtt.port  ", t.screen.text(1));
    eq("> get mqtt.", t.screen.current());
    t.typeSlowly("h\t");
    eq("> get mqtt.host ", t.screen.current());
    t.typeSlowly("zzz\t");
    eq("> get mqtt.host zzz", t.screen.current());
    t.typeSlowly("\x15p\t");
    eq("> pages[", t.screen.current());
}

void test_editor_completion_inside_line() {
    Terminal t;
    t.words = {"mqtt.host"};
    t.typeSlowly("set m 1.2.3.4\x01\x1b[1;5C" + kRight + kRight + "\t");
    eq("> set mqtt.host 1.2.3.4", t.screen.current());
    TEST_ASSERT_EQUAL(15, t.screen.col);
}

void test_editor_output_in_between() {
    Terminal t;
    t.typeSlowly("hal" + kLeft);
    t.editor.hide();
    eq("", t.screen.current());
    t.screen.put("log line\r\n");
    t.editor.show();
    eq("log line", t.screen.text(0));
    eq("> hal", t.screen.current());
    TEST_ASSERT_EQUAL(4, t.screen.col);
}

// ---- Text ----

void test_tokens() {
    std::string rest = "  wifi  \"My \\\"best\\\" \\\\ net\"  pass word ";
    std::string t;
    TEST_ASSERT_TRUE(console::nextToken(rest, t));
    eq("wifi", t);
    TEST_ASSERT_TRUE(console::nextToken(rest, t));
    eq("My \"best\" \\ net", t);
    eq("pass word ", rest);
    rest = "\"open";
    TEST_ASSERT_FALSE(console::nextToken(rest, t));
    rest = "\"a\"b";
    TEST_ASSERT_FALSE(console::nextToken(rest, t));
    rest = "   ";
    TEST_ASSERT_TRUE(console::nextToken(rest, t));
    eq("", t);
}

void test_last_argument() {
    std::string v;
    TEST_ASSERT_TRUE(console::lastArgument(" two words ", v));
    eq("two words", v);
    TEST_ASSERT_TRUE(console::lastArgument("\" padded \"", v));
    eq(" padded ", v);
    TEST_ASSERT_TRUE(console::lastArgument("\"\"", v));
    eq("", v);
    TEST_ASSERT_FALSE(console::lastArgument("\"a\" b", v));
    for (const std::string s : {"", "a b", "\"", "\\", "a\\\"b\\\\", "ü"}) {
        TEST_ASSERT_TRUE(console::lastArgument(console::quote(s), v));
        eq(s, v);
    }
}

std::string redact(const std::string& line) {
    const auto oneOf = [](const std::string& s, std::vector<const char*> list) {
        for (const char* known : list) {
            if (s == known) {
                return true;
            }
        }
        return false;
    };
    console::RedactRules rules;
    rules.isCommand = [oneOf](const std::string& c) {
        return oneOf(c, {"set", "get", "wifi", "config", "cmd", "message", "status", "page", "pnmt", "net",
                         "brightness", "log", "factory-reset", "wake"});
    };
    rules.isPath = [oneOf](const std::string& p) { return oneOf(p, {"cmd/page", "get/info", "ping"}); };
    rules.key = [oneOf](std::string k) {
        if (!k.empty() && k.back() == '.') {
            k.pop_back();  // as findPath()
        }
        return oneOf(k, {"", "mqtt", "wifi", "web", "pnmt"}) ? console::KeyKind::Group
               : oneOf(k, {"mqtt.host", "mqtt.password", "pnmt.key", "web.password"}) ? console::KeyKind::Value
                                                                                      : console::KeyKind::Unknown;
    };
    return console::redactCommand(line, rules);
}

void test_redaction() {
    // Nothing secret: as typed.
    eq("status", redact(" STATUS "));
    eq("page 2", redact("page 2"));
    eq("message Hello world", redact("message Hello world"));
    eq("set mqtt.host 10.0.0.5", redact("set mqtt.host 10.0.0.5"));
    eq("get mqtt.password", redact("get mqtt.password"));
    eq("wifi scan", redact("wifi scan"));
    eq("wifi My net", redact("wifi \"My net\""));
    eq("config export", redact("config export"));
    eq("cmd cmd/page 2", redact("cmd cmd/page 2"));
    eq("cmd get/info", redact("cmd get/info"));
    // Secrets.
    eq("set mqtt.password ***", redact("set mqtt.password hunter2"));
    eq("set mqtt.password ***", redact("Set \"mqtt.password\" \"hunter2\""));
    eq("set pnmt.key ***", redact("set pnmt.key 00112233"));
    eq("set mqtt ***", redact("set mqtt {\"password\":\"hunter2\"}"));
    eq("wifi net ***", redact("wifi net hunter2 x"));
    eq("wifi My net ***", redact("WIFI \"My net\" \"hunter2\""));
    eq("wifi ***", redact("wifi \"net hunter2"));
    eq("config import ***", redact("config import {\"wifi\":{\"password\":\"hunter2\"}}"));
    // Typing mistakes around a secret.
    eq("(unknown command)", redact("hunter2"));
    eq("(unknown command)", redact("ste mqtt.password hunter2"));
    eq("(unknown command)", redact("\"hunter2"));
    eq("set ***", redact("set mqtt.pasword hunter2"));
    eq("set ***", redact("set hunter2"));
    eq("get ***", redact("get hunter2"));
    eq("get mqtt.password ***", redact("get mqtt.password hunter2"));
    eq("config ***", redact("config hunter2"));
    eq("cmd ***", redact("cmd set mqtt.password hunter2"));
    eq("cmd ***", redact("cmd cmd/set mqtt.password hunter2"));
    eq("cmd ***", redact("cmd \"hunter2"));
    eq("cmd get/info ***", redact("cmd get/info hunter2"));
    eq("set mqtt.password. ***", redact("set mqtt.password. hunter2"));
    eq("set mqtt ***", redact("set mqtt password hunter2"));
    eq("set mqtt. ***", redact("set mqtt. password hunter2"));
    eq("set mqtt ***", redact("set mqtt '{\"password\":\"hunter2\"}'"));
    eq("set web ***", redact("set web hunter2"));
    eq("set  ***", redact("set \"\" hunter2"));
    for (const char* cmd : {"status", "wake", "pnmt", "pnmt key", "net", "page", "brightness", "log", "factory-reset"}) {
        const std::string logged = redact(std::string(cmd) + " hunter2");
        TEST_ASSERT_TRUE_MESSAGE(logged.find("hunter2") == std::string::npos, logged.c_str());
    }
    eq("page 2 ***", redact("page 2 hunter2"));
    eq("net tcp ***", redact("net tcp host 80 hunter2"));
    eq("net tcp host 80", redact("net tcp host 80"));
    eq("net dns host", redact("net DNS host").replace(4, 3, "dns"));
    eq("pnmt heartbeat", redact("pnmt heartbeat"));
    eq("factory-reset yes", redact("factory-reset yes"));
}

// ---- Menu ----

Menu testMenu() {
    return Menu({{"Status", "status", {}},
                 {"WiFi", "wifi %1 %2", {{"SSID", true}, {"Password", true, true}}},
                 {"Message", "message %1", {{"Text"}}}});
}

void test_menu() {
    Menu m = testMenu();
    std::string cmd;
    TEST_ASSERT_FALSE(m.active());
    m.open();
    eq("menu> ", m.prompt());
    TEST_ASSERT_TRUE(m.text().find("   2  WiFi\n") != std::string::npos);
    TEST_ASSERT_TRUE(m.feed("1", cmd) == Menu::Action::Run);
    eq("status", cmd);
    TEST_ASSERT_TRUE(m.active());

    TEST_ASSERT_TRUE(m.feed(" 2 ", cmd) == Menu::Action::None);
    eq("SSID: ", m.prompt());
    TEST_ASSERT_TRUE(m.feed("My \"net\" %2", cmd) == Menu::Action::None);
    eq("Password: ", m.prompt());
    TEST_ASSERT_TRUE(m.feed(" pass ", cmd) == Menu::Action::Run);
    eq("wifi \"My \\\"net\\\" %2\" \" pass \"", cmd);

    TEST_ASSERT_TRUE(m.feed("2", cmd) == Menu::Action::None);
    TEST_ASSERT_TRUE(m.feed("net", cmd) == Menu::Action::None);
    TEST_ASSERT_TRUE(m.feed("", cmd) == Menu::Action::Run);
    eq("wifi \"net\" \"\"", cmd);
}

void test_menu_navigation() {
    Menu m = testMenu();
    std::string cmd;
    m.open();
    for (const char* s : {"4", "x", "-1", "1x", "99999999999999999999"}) {
        TEST_ASSERT_TRUE(m.feed(s, cmd) == Menu::Action::Invalid);
    }
    TEST_ASSERT_TRUE(m.feed("", cmd) == Menu::Action::ShowList);
    TEST_ASSERT_TRUE(m.feed("3", cmd) == Menu::Action::None);
    TEST_ASSERT_TRUE(m.feed(" ", cmd) == Menu::Action::ShowList);  // empty answer cancels
    eq("menu> ", m.prompt());
    m.feed("3", cmd);
    m.cancel();
    TEST_ASSERT_TRUE(m.active());
    m.cancel();
    TEST_ASSERT_FALSE(m.active());
    m.open();
    TEST_ASSERT_TRUE(m.feed("Q", cmd) == Menu::Action::Closed);
    TEST_ASSERT_FALSE(m.active());
}

// ---- Config paths ----

const char kConfig[] =
    "{\"wifi\":{\"ssid\":\"net\",\"password\":\"12345678\",\"rebootOnLoss\":true},"
    "\"mqtt\":{\"host\":\"\",\"port\":1883},\"sensor\":{\"temperatureDelta\":0.3},"
    "\"pages\":[{\"name\":\"Home\",\"tiles\":[{\"type\":\"clock\",\"title\":\"\"},{\"type\":\"empty\"}]}]}";

JsonDocument load(const char* json = kConfig) {
    JsonDocument doc;
    TEST_ASSERT_TRUE(deserializeJson(doc, json) == DeserializationError::Ok);
    return doc;
}

std::string at(JsonDocument& doc, const std::string& path) {
    return console::formatValue(console::findPath(doc.as<JsonVariantConst>(), path));
}

void test_find_path() {
    JsonDocument doc = load();
    eq("1883", at(doc, "mqtt.port"));
    eq("\"\"", at(doc, "mqtt.host"));
    eq("clock", at(doc, "pages[0].tiles[0].type"));
    TEST_ASSERT_TRUE(console::findPath(doc.as<JsonVariantConst>(), "").is<JsonObjectConst>());
    TEST_ASSERT_TRUE(console::findPath(doc.as<JsonVariantConst>(), "mqtt.").is<JsonObjectConst>());
    for (const char* bad : {"mqtt.hosts", ".", ".mqtt", "mqtt..host", "mqtt.host.x", "pages[1]", "pages[", "pages[]",
                            "pages[x]", "pages[-1]", "pages[0", "pages[0]x", "[0]", "mqtt[0]", "pages.0",
                            "pages[99999999999]"}) {
        TEST_ASSERT_TRUE_MESSAGE(console::findPath(doc.as<JsonVariantConst>(), bad).isNull(), bad);
    }
    TEST_ASSERT_EQUAL(2, doc["mqtt"].size());  // looking up does not create anything
}

std::string setTo(JsonDocument& doc, const std::string& path, const std::string& text) {
    std::string error;
    return console::setPath(doc, path, text, error) ? at(doc, path) : "E: " + error;
}

void test_set_path() {
    JsonDocument doc = load();
    eq("10.0.0.5", setTo(doc, "mqtt.host", " 10.0.0.5 "));
    eq("8883", setTo(doc, "mqtt.port", "8883"));
    eq("0.5", setTo(doc, "sensor.temperatureDelta", "0.5"));
    eq("false", setTo(doc, "wifi.rebootOnLoss", "OFF"));
    eq("true", setTo(doc, "wifi.rebootOnLoss", "1"));
    // Text that looks like a number or JSON stays text.
    eq("87654321", setTo(doc, "wifi.password", "87654321"));
    TEST_ASSERT_TRUE(doc["wifi"]["password"].is<const char*>());
    eq("true", setTo(doc, "wifi.password", "true"));
    TEST_ASSERT_TRUE(doc["wifi"]["password"].is<const char*>());
    eq("{x", setTo(doc, "wifi.password", "{x"));
    eq("two words", setTo(doc, "wifi.password", "two words"));
    eq("\" p\\\"q \"", setTo(doc, "wifi.password", "\" p\\\"q \""));
    eq("\"\"", setTo(doc, "wifi.password", "\"\""));
    eq("Büro", setTo(doc, "pages[0].tiles[0].title", "Büro"));
    // What formatValue() prints can be given to setPath() again.
    for (const std::string s : {"a\nb", " x ", "", "\"q\"", "a\\nb", "\t", "C:\\new"}) {
        doc["mqtt"]["host"] = s;
        const std::string shown = at(doc, "mqtt.host");
        doc["mqtt"]["host"] = "-";
        setTo(doc, "mqtt.host", shown);
        eq(s, doc["mqtt"]["host"].as<std::string>());
    }
}

void test_set_path_errors() {
    JsonDocument doc = load();
    const std::string before = doc.as<std::string>();
    eq("E: unknown key mqtt.hots", setTo(doc, "mqtt.hots", "x"));
    eq("E: expected a number", setTo(doc, "mqtt.port", "abc"));
    eq("E: expected a number", setTo(doc, "mqtt.port", "0x10"));
    eq("E: expected a number", setTo(doc, "mqtt.port", "nan"));
    eq("E: expected a number", setTo(doc, "mqtt.port", "\"1\""));
    eq("E: expected a number", setTo(doc, "mqtt.port", "1 2"));
    eq("E: expected true or false", setTo(doc, "wifi.rebootOnLoss", "maybe"));
    eq("E: missing closing quote", setTo(doc, "wifi.ssid", "\"abc"));
    eq("E: this is a group: set a single key or give a JSON object", setTo(doc, "mqtt", "x"));
    eq("E: expected a JSON list", setTo(doc, "pages", "{}"));
    eq("E: a new entry needs a JSON object", setTo(doc, "pages[1]", "x"));
    eq("E: unknown key pages[2]", setTo(doc, "pages[2]", "{}"));
    eq("E: invalid key", setTo(doc, "", "x"));
    eq("E: this is a group: set a single key or give a JSON object", setTo(doc, "mqtt", "{\"host\":\"a\"},\"port\":1}"));
    eq("E: expected a JSON list", setTo(doc, "pages", "[{\"name\":\"x\"}] ]"));
    eq(before, doc.as<std::string>());
}

void test_set_path_groups() {
    JsonDocument doc = load();
    std::string error;
    TEST_ASSERT_TRUE(console::setPath(doc, "mqtt", "{\"host\":\"h\"}", error));
    eq("{\"host\":\"h\",\"port\":1883}", at(doc, "mqtt"));
    TEST_ASSERT_TRUE(console::setPath(doc, "pages[1]", "{\"name\":\"Two\"}", error));
    eq("Two", at(doc, "pages[1].name"));
    TEST_ASSERT_EQUAL(2, doc["pages"].size());
}

std::string compare(const char* wanted, const char* actual, const char* mask = nullptr) {
    JsonDocument w = load(wanted);
    JsonDocument a = load(actual);
    std::string difference;
    return console::sameValues(w.as<JsonVariantConst>(), a.as<JsonVariantConst>(), mask, difference) ? "" : difference;
}

void test_same_values() {
    eq("", compare(kConfig, kConfig));
    eq("", compare("{\"a\":0.3,\"b\":5}", "{\"a\":0.300000012,\"b\":5.0,\"c\":1}"));
    eq("a: value not accepted, it would be 65535", compare("{\"a\":65536}", "{\"a\":65535}"));
    eq("a: value not accepted, it would be 1883", compare("{\"a\":1883.5}", "{\"a\":1883}"));
    eq("a: value not accepted, it would be 4294967295", compare("{\"a\":4294967296}", "{\"a\":4294967295}"));
    eq("a.b: value not accepted, it would be empty", compare("{\"a\":{\"b\":\"foo\"}}", "{\"a\":{\"b\":\"empty\"}}"));
    eq("a: value not accepted, it would be 1", compare("{\"a\":true}", "{\"a\":1}"));
    eq("unknown key a.x", compare("{\"a\":{\"x\":1}}", "{\"a\":{\"b\":1}}"));
    eq("p[1].x: value not accepted, it would be 1", compare("{\"p\":[{},{\"x\":2}]}", "{\"p\":[{\"x\":1},{\"x\":1}]}"));
    eq("p: must have 1 to 1 entries", compare("{\"p\":[1,2]}", "{\"p\":[1]}"));
    eq("p: must have 1 to 2 entries", compare("{\"p\":[]}", "{\"p\":[1,2]}"));
    eq("", compare("{\"a\":\"****\"}", "{\"a\":\"secret\"}", "****"));
    eq("a: value not accepted, it would be secret", compare("{\"a\":\"****\"}", "{\"a\":\"secret\"}"));
}

void test_format_and_list() {
    JsonDocument doc = load("{\"a\":\"x y\",\"b\":\" x\",\"c\":\"\\\"q\",\"d\":\"l\\nm\",\"e\":[{\"f\":true}],\"g\":null}");
    std::string out;
    console::eachValue(doc.as<JsonVariantConst>(), "", [&out](const std::string& p, JsonVariantConst v) {
        out += p + "=" + console::formatValue(v) + ";";
    });
    eq("a=x y;b=\" x\";c=\"\\\"q\";d=\"l\\nm\";e[0].f=true;g=null;", out);
    JsonDocument f;
    f["x"] = 0.3f;
    eq("0.3", at(f, "x"));
}

std::string completions(const std::string& partial) {
    JsonDocument doc = load();
    std::string out;
    for (const std::string& s : console::completePath(doc.as<JsonVariantConst>(), partial)) {
        out += s + " ";
    }
    return out;
}

void test_complete_path() {
    eq("wifi. mqtt. sensor. pages[ ", completions(""));
    eq("mqtt. ", completions("m"));
    eq("mqtt.host mqtt.port ", completions("mqtt."));
    eq("pages[ ", completions("pag"));
    eq("pages[0]. ", completions("pages["));
    eq("pages[0].tiles[ ", completions("pages[0].t"));
    eq("pages[0].tiles[0]. pages[0].tiles[1]. ", completions("pages[0].tiles["));
    eq("pages[0].tiles[0].title ", completions("pages[0].tiles[0].ti"));
    eq("", completions("mqtt.host.x"));
    eq("", completions("nope."));
}

}  // namespace

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_editor_typing);
    RUN_TEST(test_editor_line_endings);
    RUN_TEST(test_editor_editing);
    RUN_TEST(test_editor_utf8);
    RUN_TEST(test_editor_long_line_scrolls);
    RUN_TEST(test_editor_deleting_scrolls_back);
    RUN_TEST(test_editor_paste_is_cheap);
    RUN_TEST(test_editor_too_long);
    RUN_TEST(test_editor_history);
    RUN_TEST(test_editor_history_limit);
    RUN_TEST(test_editor_cancel_and_unknown_keys);
    RUN_TEST(test_editor_completion);
    RUN_TEST(test_editor_completion_inside_line);
    RUN_TEST(test_editor_output_in_between);
    RUN_TEST(test_tokens);
    RUN_TEST(test_last_argument);
    RUN_TEST(test_redaction);
    RUN_TEST(test_menu);
    RUN_TEST(test_menu_navigation);
    RUN_TEST(test_find_path);
    RUN_TEST(test_set_path);
    RUN_TEST(test_set_path_errors);
    RUN_TEST(test_set_path_groups);
    RUN_TEST(test_same_values);
    RUN_TEST(test_format_and_list);
    RUN_TEST(test_complete_path);
    return UNITY_END();
}
