#pragma once

// Config access by path ("mqtt.host", "pages[0].tiles[2].title") on a JSON document.
#include <ArduinoJson.h>

#include <functional>
#include <string>
#include <vector>

namespace console {

// Finds the value at `path`; unbound/null if it does not exist. An empty path is the root.
JsonVariantConst findPath(JsonVariantConst root, const std::string& path);

// Parses one JSON value; text after it is an error (ArduinoJson alone would ignore it).
bool parseJson(const std::string& text, JsonDocument& doc, std::string& error);

// Puts `text` at `path`, converted to the type the value has now. Strings are taken as they are or
// as a "JSON string", groups and lists need JSON. An index one past the end of a list appends.
bool setPath(JsonDocument& doc, const std::string& path, const std::string& text, std::string& error);

// Checks that everything in `wanted` is in `actual` with the same value; explains the first difference.
// `mask`: a string that stands for "unchanged" (nullptr = none).
bool sameValues(JsonVariantConst wanted, JsonVariantConst actual, const char* mask, std::string& difference,
                const std::string& path = "");

// A single value in the form setPath() accepts.
std::string formatValue(JsonVariantConst v);

// Calls `f` for every single value below `v`.
void eachValue(JsonVariantConst v, const std::string& path,
               const std::function<void(const std::string& path, JsonVariantConst value)>& f);

// Completions for a partly typed path. Groups end with ".", lists with "[".
std::vector<std::string> completePath(JsonVariantConst root, const std::string& partial);

}  // namespace console
