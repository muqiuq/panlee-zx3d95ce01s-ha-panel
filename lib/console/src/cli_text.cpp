#include "cli_text.h"

#include <ctype.h>
#include <stdio.h>

namespace console {

namespace {

constexpr const char* kHidden = "***";

bool isSpace(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

void skipSpaces(std::string& s) {
    size_t i = 0;
    while (i < s.size() && isSpace(s[i])) {
        ++i;
    }
    s.erase(0, i);
}

}  // namespace

std::string trim(const std::string& s) {
    size_t a = 0;
    size_t b = s.size();
    while (a < b && isSpace(s[a])) {
        ++a;
    }
    while (b > a && isSpace(s[b - 1])) {
        --b;
    }
    return s.substr(a, b - a);
}

std::string lower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool nextToken(std::string& rest, std::string& token) {
    token.clear();
    skipSpaces(rest);
    size_t i = 0;
    if (!rest.empty() && rest[0] == '"') {
        bool closed = false;
        for (i = 1; i < rest.size() && !closed; ++i) {
            if (rest[i] == '\\' && i + 1 < rest.size() && (rest[i + 1] == '"' || rest[i + 1] == '\\')) {
                token += rest[++i];
            } else if (rest[i] == '"') {
                closed = true;
            } else {
                token += rest[i];
            }
        }
        if (!closed || (i < rest.size() && !isSpace(rest[i]))) {
            return false;
        }
    } else {
        while (i < rest.size() && !isSpace(rest[i])) {
            token += rest[i++];
        }
    }
    rest.erase(0, i);
    skipSpaces(rest);
    return true;
}

bool lastArgument(const std::string& rest, std::string& value) {
    value = trim(rest);
    if (value.empty() || value[0] != '"') {
        return true;
    }
    std::string r = value;
    return nextToken(r, value) && r.empty();
}

std::string quote(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + "\"";
}

std::string commonPrefix(const std::vector<std::string>& words) {
    if (words.empty()) {
        return "";
    }
    std::string p = words[0];
    for (const std::string& w : words) {
        size_t n = 0;
        while (n < p.size() && n < w.size() && p[n] == w[n]) {
            ++n;
        }
        p.resize(n);
    }
    return p;
}

std::vector<std::string> matching(const std::vector<std::string>& words, const std::string& prefix) {
    std::vector<std::string> out;
    for (const std::string& w : words) {
        if (w.compare(0, prefix.size(), prefix) == 0) {
            out.push_back(w);
        }
    }
    return out;
}

bool isSecretPath(const std::string& path) {
    std::string last = path;
    if (!last.empty() && last.back() == '.') {  // accepted and ignored in config paths
        last.pop_back();
    }
    last.erase(0, last.rfind('.') + 1);
    return last == "password" || last == "key";
}

std::string redactCommand(const std::string& line, const RedactRules& rules) {
    std::string rest = line;
    std::string cmd;
    // An unknown command may be a password typed at the wrong moment.
    if (!nextToken(rest, cmd) || !rules.isCommand(lower(cmd))) {
        return "(unknown command)";
    }
    cmd = lower(cmd);
    rest = trim(rest);
    if (rest.empty()) {
        return cmd;
    }
    if (cmd == "message") {
        return cmd + " " + rest;
    }

    const std::string hidden = cmd + " " + kHidden;
    std::string word;
    if (!nextToken(rest, word)) {
        return hidden;
    }
    const std::string shown = cmd + " " + word;
    const std::string shownOnly = rest.empty() ? shown : shown + " " + kHidden;
    const std::string option = lower(word);

    if (cmd == "set" || cmd == "get") {
        const KeyKind kind = rules.key(word);
        if (kind == KeyKind::Unknown) {
            return hidden;
        }
        const bool plain = cmd == "set" && kind == KeyKind::Value && !isSecretPath(word);
        return plain && !rest.empty() ? shown + " " + rest : shownOnly;
    }
    if (cmd == "wifi") {
        return shownOnly;  // SSID
    }
    if (cmd == "cmd") {
        if (!rules.isPath(word)) {
            return hidden;
        }
        return word.compare(0, 4, "cmd/") == 0 && !rest.empty() ? shown + " " + rest : shownOnly;
    }
    if (cmd == "brightness" || cmd == "page" || cmd == "log") {
        return word.size() <= 4 && word.find_first_not_of("0123456789") == std::string::npos ? shownOnly : hidden;
    }
    if (cmd == "net" && (option == "dns" || option == "tcp")) {
        std::string host;
        std::string port;
        const bool valid = nextToken(rest, host) && nextToken(rest, port) && rest.empty() &&
                           port.find_first_not_of("0123456789") == std::string::npos;
        return valid ? shown + " " + host + (port.empty() ? "" : " " + port) : shown + " " + kHidden;
    }
    const bool known = (cmd == "config" && (option == "export" || option == "import")) ||
                       (cmd == "pnmt" && (option == "heartbeat" || option == "reset-counter")) ||
                       (cmd == "factory-reset" && option == "yes");
    return known ? shownOnly : hidden;
}

}  // namespace console
