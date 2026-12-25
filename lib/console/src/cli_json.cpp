#include "cli_json.h"

#include <math.h>
#include <stdlib.h>

#include "cli_text.h"

namespace console {

namespace {

struct Step {
    std::string key;    // used if index < 0
    long index = -1;
};

bool parsePath(const std::string& path, std::vector<Step>& steps) {
    size_t i = 0;
    while (i < path.size()) {
        Step key;
        while (i < path.size() && path[i] != '.' && path[i] != '[') {
            key.key += path[i++];
        }
        if (key.key.empty()) {
            return false;
        }
        steps.push_back(key);
        while (i < path.size() && path[i] == '[') {
            Step idx;
            idx.index = 0;
            const size_t first = ++i;
            while (i < path.size() && path[i] >= '0' && path[i] <= '9' && i - first < 4) {
                idx.index = idx.index * 10 + (path[i++] - '0');
            }
            if (i == first || i >= path.size() || path[i] != ']') {
                return false;
            }
            ++i;
            steps.push_back(idx);
        }
        if (i < path.size() && path[i++] != '.') {  // a trailing "." is fine (left by completion)
            return false;
        }
    }
    return true;
}

template <typename Variant>
Variant childOf(Variant v, const Step& s) {
    const JsonVariantConst c = v;
    if (s.index >= 0) {
        const size_t i = static_cast<size_t>(s.index);
        return c.is<JsonArrayConst>() && i < c.size() ? v[i].template as<Variant>() : Variant();
    }
    return c.is<JsonObjectConst>() && !c[s.key].isNull() ? v[s.key].template as<Variant>() : Variant();
}

// ArduinoJson input that knows how much was read.
struct Reader {
    const std::string& text;
    size_t pos = 0;

    int read() { return pos < text.size() ? static_cast<unsigned char>(text[pos++]) : -1; }
    size_t readBytes(char* buffer, size_t length) {
        const size_t n = text.copy(buffer, length, pos);
        pos += n;
        return n;
    }
};

bool parseJson(const std::string& text, JsonDocument& doc) {
    std::string ignored;
    return console::parseJson(text, doc, ignored);
}

bool sameNumber(double a, double b) {
    // Settings are stored as float or integer; integers must match exactly.
    return a == b || (a != floor(a) && static_cast<float>(a) == static_cast<float>(b));
}

std::string childPath(const std::string& path, const std::string& key) {
    return path.empty() ? key : path + "." + key;
}

}  // namespace

bool parseJson(const std::string& text, JsonDocument& doc, std::string& error) {
    Reader reader{text};
    const DeserializationError err = deserializeJson(doc, reader);
    if (err) {
        error = err.c_str();
        return false;
    }
    if (!trim(text.substr(reader.pos)).empty()) {
        error = "text after the end";
        return false;
    }
    return true;
}

JsonVariantConst findPath(JsonVariantConst root, const std::string& path) {
    std::vector<Step> steps;
    if (!parsePath(path, steps)) {
        return JsonVariantConst();
    }
    for (const Step& s : steps) {
        root = childOf(root, s);
    }
    return root;
}

bool setPath(JsonDocument& doc, const std::string& path, const std::string& text, std::string& error) {
    std::vector<Step> steps;
    if (!parsePath(path, steps) || steps.empty()) {
        error = "invalid key";
        return false;
    }
    JsonVariant v = doc.as<JsonVariant>();
    for (size_t i = 0; i < steps.size(); ++i) {
        const bool last = i + 1 == steps.size();
        if (last && steps[i].index >= 0 && v.is<JsonArray>() && static_cast<size_t>(steps[i].index) == v.size()) {
            JsonDocument value;
            if (!parseJson(text, value) || !value.is<JsonObject>()) {
                error = "a new entry needs a JSON object";
                return false;
            }
            return v.as<JsonArray>().add(value.as<JsonVariantConst>());
        }
        v = childOf(v, steps[i]);
        if (v.isNull()) {
            error = "unknown key " + path;
            return false;
        }
    }

    if (v.is<const char*>()) {
        JsonDocument quoted;
        if (parseJson(text, quoted) && quoted.is<const char*>()) {
            return v.set(quoted.as<JsonVariantConst>());
        }
        std::string value;
        if (!lastArgument(text, value)) {
            error = "missing closing quote";
            return false;
        }
        return v.set(value);
    }
    const std::string word = lower(trim(text));
    if (v.is<bool>()) {
        const bool on = word == "true" || word == "on" || word == "yes" || word == "1";
        if (!on && word != "false" && word != "off" && word != "no" && word != "0") {
            error = "expected true or false";
            return false;
        }
        return v.set(on);
    }
    if (v.is<double>()) {
        // JSON syntax only: no hex, no "nan".
        JsonDocument number;
        if (!parseJson(word, number) || !number.is<double>()) {
            error = "expected a number";
            return false;
        }
        return v.set(number.as<JsonVariantConst>());
    }
    JsonDocument value;
    const bool ok = parseJson(text, value);
    if (!ok || value.is<JsonObject>() != v.is<JsonObject>() || value.is<JsonArray>() != v.is<JsonArray>()) {
        error = v.is<JsonArray>() ? "expected a JSON list" : "this is a group: set a single key or give a JSON object";
        return false;
    }
    if (v.is<JsonArray>()) {
        return v.set(value.as<JsonVariantConst>());
    }
    for (JsonPairConst p : value.as<JsonObjectConst>()) {
        v[p.key()] = p.value();  // keys that are not mentioned stay as they are
    }
    return true;
}

bool sameValues(JsonVariantConst wanted, JsonVariantConst actual, const char* mask, std::string& difference,
                const std::string& path) {
    if (wanted.is<JsonObjectConst>()) {
        for (JsonPairConst p : wanted.as<JsonObjectConst>()) {
            const std::string sub = childPath(path, p.key().c_str());
            const JsonVariantConst a = actual[p.key()];
            if (a.isNull()) {
                difference = "unknown key " + sub;
                return false;
            }
            if (!sameValues(p.value(), a, mask, difference, sub)) {
                return false;
            }
        }
        return true;
    }
    if (wanted.is<JsonArrayConst>()) {
        if (!actual.is<JsonArrayConst>() || wanted.size() > actual.size() || (wanted.size() == 0 && actual.size() > 0)) {
            difference = path + ": must have 1 to " + std::to_string(actual.size()) + " entries";
            return false;
        }
        size_t i = 0;
        for (JsonVariantConst w : wanted.as<JsonArrayConst>()) {
            if (!sameValues(w, actual[i], mask, difference, path + "[" + std::to_string(i) + "]")) {
                return false;
            }
            ++i;
        }
        return true;
    }
    bool same = false;
    if (wanted.is<const char*>() && actual.is<const char*>()) {
        same = wanted.as<std::string>() == actual.as<std::string>() || (mask && wanted.as<std::string>() == mask);
    } else if (wanted.is<bool>() || actual.is<bool>()) {
        same = wanted.is<bool>() && actual.is<bool>() && wanted.as<bool>() == actual.as<bool>();
    } else if (wanted.is<double>() && actual.is<double>()) {
        same = sameNumber(wanted.as<double>(), actual.as<double>());
    }
    if (!same) {
        difference = path + ": value not accepted, it would be " + formatValue(actual);
    }
    return same;
}

std::string formatValue(JsonVariantConst v) {
    if (v.is<const char*>()) {
        const std::string s = v.as<std::string>();
        bool plain = !s.empty() && s[0] != '"' && s == trim(s);
        for (char c : s) {
            plain = plain && static_cast<unsigned char>(c) >= 0x20;
        }
        if (plain) {
            return s;
        }
    }
    std::string out;
    serializeJson(v, out);
    return out;
}

void eachValue(JsonVariantConst v, const std::string& path,
               const std::function<void(const std::string& path, JsonVariantConst value)>& f) {
    if (v.is<JsonObjectConst>()) {
        for (JsonPairConst p : v.as<JsonObjectConst>()) {
            eachValue(p.value(), childPath(path, p.key().c_str()), f);
        }
    } else if (v.is<JsonArrayConst>()) {
        size_t i = 0;
        for (JsonVariantConst e : v.as<JsonArrayConst>()) {
            eachValue(e, path + "[" + std::to_string(i++) + "]", f);
        }
    } else {
        f(path, v);
    }
}

std::vector<std::string> completePath(JsonVariantConst root, const std::string& partial) {
    std::vector<std::string> out;
    const size_t dot = partial.rfind('.');
    const std::string parentPath = dot == std::string::npos ? "" : partial.substr(0, dot);
    const std::string prefix = dot == std::string::npos ? "" : partial.substr(0, dot + 1);
    const JsonVariantConst parent = findPath(root, parentPath);
    for (JsonPairConst p : parent.as<JsonObjectConst>()) {
        const std::string path = prefix + p.key().c_str();
        if (p.value().is<JsonArrayConst>()) {
            if (partial.compare(0, path.size() + 1, path + "[") == 0) {
                for (size_t i = 0; i < p.value().size(); ++i) {
                    out.push_back(path + "[" + std::to_string(i) + "].");
                }
            } else {
                out.push_back(path + "[");
            }
        } else {
            out.push_back(path + (p.value().is<JsonObjectConst>() ? "." : ""));
        }
    }
    return matching(out, partial);
}

}  // namespace console
