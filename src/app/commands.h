#pragma once

// One dispatcher for MQTT (<base>/<path>, payload = argument) and PNMT ("<path> <argument>").
#include <Arduino.h>

namespace app {

struct CommandResult {
    uint8_t status = 0;  // pnmt::Status values: 0 OK, 1 unknown, 2 invalid argument, 3 failed, 4 busy
    String result = "OK";
    bool restart = false;  // the caller restarts after delivering the result (cmd/reboot)
};

// Paths: cmd/wake, cmd/sleep, cmd/brightness, cmd/page, cmd/message, cmd/reboot, get/state, get/sensor,
// get/message, get/info, ping
// True for the paths listed above.
bool isCommandPath(const String& path);
constexpr size_t kCommandPathCount = 11;
extern const char* const kCommandPaths[kCommandPathCount];

// `source` ("mqtt", "pnmt") logs the command; the CLI logs its lines itself.
CommandResult runCommand(const String& path, const String& arg, const char* source = nullptr);

// Splits "<path> <argument>" (PNMT command text).
void splitCommand(const String& text, String& path, String& arg);

// Cuts to at most maxBytes without splitting a UTF-8 character.
String utf8Truncate(const String& s, size_t maxBytes);

}  // namespace app
