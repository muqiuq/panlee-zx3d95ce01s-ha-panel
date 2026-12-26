#pragma once

// Finds an icon by its name in assets/mdi.txt: line n describes the character U+F0000 + n as "name" or "name,<more>".
#include <cstdint>
#include <cstring>
#include <string_view>

namespace iconnames {

constexpr uint32_t kFirst = 0xF0000;

// The character, 0 if there is no icon with this name.
inline uint32_t find(std::string_view file, std::string_view name) {
    if (name.empty() || name.find_first_of(",\n") != std::string_view::npos) {
        return 0;
    }
    const char* line = file.data();
    const char* const end = line + file.size();
    for (uint32_t code = kFirst; line < end; ++code) {
        const char* next = static_cast<const char*>(memchr(line, '\n', end - line));
        if (!next) {
            next = end;
        }
        const size_t length = next - line;
        if (length >= name.size() && memcmp(line, name.data(), name.size()) == 0 &&
            (length == name.size() || line[name.size()] == ',')) {
            return code;
        }
        line = next + 1;
    }
    return 0;
}

}  // namespace iconnames
