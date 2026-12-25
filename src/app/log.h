#pragma once

// Log lines go into a ring buffer (shown by the CLI command "log") and to the serial console, where the
// CLI prints them above the input line. Can be called from any task. Never log passwords or keys.
#include <Arduino.h>

namespace app {

enum class LogLevel : uint8_t { Error, Warning, Info };

struct LogEntry {
    uint32_t seq = 0;
    uint32_t ms = 0;
    LogLevel level = LogLevel::Info;
    bool quiet = false;  // not printed on the serial console
    char text[140] = "";
};

void logError(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void logWarning(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void logInfo(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
// Ring buffer only: commands typed on the serial console, which are on the screen already.
void logQuiet(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// Fetches the first line after `seq` that is still stored and advances `seq`.
bool logNext(uint32_t& seq, LogEntry& out);

// Until a printer is set, lines are written straight to Serial. Afterwards it is called for new lines
// logged by the calling task of this function; lines of other tasks wait until it runs the next time.
void logSetPrinter(void (*printer)());

// "[   12.345] W text"
String logFormat(const LogEntry& e);

}  // namespace app
