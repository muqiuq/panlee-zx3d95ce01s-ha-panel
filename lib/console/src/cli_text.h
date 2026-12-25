#pragma once

// Text helpers of the CLI: arguments, completion and the redaction used when commands are logged.
#include <functional>
#include <string>
#include <vector>

namespace console {

std::string trim(const std::string& s);
std::string lower(std::string s);

// Takes the next word off `rest` (which is left trimmed at the start). "Quoted words" may contain spaces;
// \" and \\ are escapes inside quotes. Returns false on a missing closing quote or text glued to it.
bool nextToken(std::string& rest, std::string& token);

// The last argument of a command: a "quoted" word or, unquoted, the rest of the line as it is.
bool lastArgument(const std::string& rest, std::string& value);

// Quotes `s` so that nextToken() (and a JSON parser) reads it back unchanged.
std::string quote(const std::string& s);

// Longest common prefix.
std::string commonPrefix(const std::vector<std::string>& words);
// The words starting with `prefix`.
std::vector<std::string> matching(const std::vector<std::string>& words, const std::string& prefix);

// True for config paths that hold a password or key ("mqtt.password", "pnmt.key").
bool isSecretPath(const std::string& path);

enum class KeyKind { Unknown, Group, Value };

// What redactCommand() has to know about the CLI.
struct RedactRules {
    std::function<bool(const std::string&)> isCommand;  // command names
    std::function<KeyKind(const std::string&)> key;     // config keys
    std::function<bool(const std::string&)> isPath;     // paths for "cmd"
};

// The form of a command line that may be logged. Only arguments known to be harmless are kept, everything
// else becomes ***: it may be a password, a key or a mistyped one.
std::string redactCommand(const std::string& line, const RedactRules& rules);

}  // namespace console
