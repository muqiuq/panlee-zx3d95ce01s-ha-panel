#include "log.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <mutex>

namespace app {

namespace {

constexpr size_t kLines = 64;

std::mutex mutex;
LogEntry* ring = nullptr;  // PSRAM
uint32_t lastSeq = 0;

void (*printLines)() = nullptr;
TaskHandle_t printerTask = nullptr;

void add(LogLevel level, bool quiet, const char* fmt, va_list args) {
    LogEntry e;
    e.ms = millis();
    e.level = level;
    e.quiet = quiet;
    vsnprintf(e.text, sizeof(e.text), fmt, args);
    for (char* p = e.text; *p; ++p) {
        if (static_cast<uint8_t>(*p) < 0x20 || *p == 0x7F) {
            *p = ' ';  // line breaks and escape sequences from messages or topics
        }
    }
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!ring) {
            ring = static_cast<LogEntry*>(ps_calloc(kLines, sizeof(LogEntry)));
        }
        e.seq = ++lastSeq;
        if (ring) {
            ring[e.seq % kLines] = e;
        }
    }
    if (!printLines) {
        if (!quiet) {
            Serial.println(logFormat(e));
        }
    } else if (xTaskGetCurrentTaskHandle() == printerTask) {
        printLines();
    }
}

}  // namespace

void logError(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    add(LogLevel::Error, false, fmt, args);
    va_end(args);
}

void logWarning(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    add(LogLevel::Warning, false, fmt, args);
    va_end(args);
}

void logInfo(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    add(LogLevel::Info, false, fmt, args);
    va_end(args);
}

void logQuiet(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    add(LogLevel::Info, true, fmt, args);
    va_end(args);
}

bool logNext(uint32_t& seq, LogEntry& out) {
    std::lock_guard<std::mutex> lock(mutex);
    if (!ring || seq >= lastSeq) {
        return false;
    }
    const uint32_t oldest = lastSeq > kLines ? lastSeq - kLines + 1 : 1;
    seq = max(seq + 1, oldest);
    out = ring[seq % kLines];
    return true;
}

void logSetPrinter(void (*printer)()) {
    printerTask = xTaskGetCurrentTaskHandle();
    printLines = printer;
}

String logFormat(const LogEntry& e) {
    static const char kLevels[] = {'E', 'W', 'I'};
    char head[24];
    snprintf(head, sizeof(head), "[%5lu.%03lu] %c ", static_cast<unsigned long>(e.ms / 1000),
             static_cast<unsigned long>(e.ms % 1000), kLevels[static_cast<size_t>(e.level)]);
    return String(head) + e.text;
}

}  // namespace app
