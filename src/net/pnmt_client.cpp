#include "pnmt_client.h"

#include <Preferences.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <esp_attr.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_random.h>
#include <esp_system.h>
#include <mbedtls/md.h>
#include <pnmt.h>

#include <atomic>

#include "app/app.h"
#include "app/commands.h"
#include "app/config.h"
#include "app/log.h"
#include "version.h"

namespace net {

namespace {

constexpr uint32_t kCounterBlock = 16;
constexpr uint8_t kMaxRetransmissions = 2;
constexpr uint8_t kProblemAfter = 3;
constexpr size_t kMaxResult = 400;
constexpr uint32_t kResolveRetryMs = 30000;

// ---- Execute once: the last 32 CMD_IDs with their result, kept across software restarts ----

constexpr size_t kDedupeEntries = 32;
constexpr size_t kStoredResult = 96;
constexpr uint8_t kRecompute = 0xFF;  // result too long to store; read-only command, run again
constexpr uint32_t kRtcMagic = 0x504E4D54;  // "PNMT"

struct RtcEntry {
    uint8_t used;
    uint8_t id;
    uint8_t status;
    uint8_t len;
    char result[kStoredResult];
};

struct RtcTable {
    uint32_t magic;
    uint32_t node;  // hash of device id, server and key: CMD_IDs only mean something per node
    uint32_t head;
    RtcEntry entries[kDedupeEntries];
    uint32_t checksum;
};

RTC_NOINIT_ATTR RtcTable rtc;

uint32_t rtcChecksum() {
    // FNV-1a over everything but the checksum itself.
    const auto* p = reinterpret_cast<const uint8_t*>(&rtc);
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < offsetof(RtcTable, checksum); ++i) {
        h = (h ^ p[i]) * 16777619u;
    }
    return h;
}

void rtcInit() {
    if (esp_reset_reason() == ESP_RST_POWERON || esp_reset_reason() == ESP_RST_BROWNOUT || rtc.magic != kRtcMagic ||
        rtc.checksum != rtcChecksum()) {
        memset(&rtc, 0, sizeof(rtc));
        rtc.magic = kRtcMagic;
        rtc.checksum = rtcChecksum();
    }
}

// A different node (other id, server or key) starts with an empty table.
void rtcSetNode(uint32_t node) {
    if (rtc.node != node) {
        memset(&rtc, 0, sizeof(rtc));
        rtc.magic = kRtcMagic;
        rtc.node = node;
        rtc.checksum = rtcChecksum();
    }
}

uint32_t nodeHash(const app::PnmtConfig& c) {
    uint32_t h = 2166136261u;
    auto mix = [&h](const uint8_t* p, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            h = (h ^ p[i]) * 16777619u;
        }
    };
    mix(reinterpret_cast<const uint8_t*>(&c.deviceId), sizeof(c.deviceId));
    mix(reinterpret_cast<const uint8_t*>(c.host.c_str()), c.host.length());
    mix(reinterpret_cast<const uint8_t*>(&c.port), sizeof(c.port));
    mix(reinterpret_cast<const uint8_t*>(c.key.c_str()), c.key.length());
    const uint8_t suite = static_cast<uint8_t>(c.suite);
    mix(&suite, 1);
    return h;
}

const RtcEntry* rtcFind(uint8_t id) {
    for (const RtcEntry& e : rtc.entries) {
        if (e.used && e.id == id) {
            return &e;
        }
    }
    return nullptr;
}

void rtcUpdate(RtcEntry& e, uint8_t id, uint8_t status, const String& result, bool readOnly) {
    e.id = id;
    e.status = status;
    if (result.length() > kStoredResult && readOnly) {
        e.len = kRecompute;
    } else {
        const String stored = app::utf8Truncate(result, kStoredResult);
        e.len = static_cast<uint8_t>(stored.length());
        memcpy(e.result, stored.c_str(), e.len);
    }
    rtc.checksum = rtcChecksum();
}

RtcEntry* rtcStore(uint8_t id, uint8_t status, const String& result, bool readOnly) {
    RtcEntry& e = rtc.entries[rtc.head % kDedupeEntries];
    rtc.head = (rtc.head + 1) % kDedupeEntries;
    e.used = 1;
    rtcUpdate(e, id, status, result, readOnly);
    return &e;
}

// ---- Protocol state ----

struct Exchange {
    uint8_t buf[pnmt::kMaxDatagram];
    size_t len = 0;
    uint32_t fcnt = 0;
    bool ack = false;
    pnmt::Type type = pnmt::Type::Heartbeat;
    uint8_t retries = 0;
    uint32_t sentMs = 0;
};

WiFiUDP udp;
bool udpStarted = false;
uint16_t localPort = 0;
Preferences prefs;
pnmt::Node node;
bool configValid = false;
IPAddress serverIp;
bool resolved = false;
uint32_t lastResolveMs = 0;
uint32_t nextFcnt = 1;
uint32_t reservedUntil = 1;
bool bootPending = true;
bool sendNow = false;
uint32_t nextHeartbeatMs = 0;
bool waiting = false;
Exchange ex;
uint8_t failures = 0;
bool restartAfter = false;
PnmtStats stats;

void hmacSha1(const uint8_t* key, size_t keyLen, const uint8_t* msg, size_t msgLen, uint8_t out[20]) {
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA1), key, keyLen, msg, msgLen, out);
}

// Block reservation (spec section 6): the stored value is always above every counter used, so a
// restart skips at most 16 values and never reuses one.
void reserveCounters() {
    reservedUntil = nextFcnt + kCounterBlock;
    prefs.putUInt("fcnt", reservedUntil);
}

uint32_t takeCounter() {
    const uint32_t f = nextFcnt++;
    if (nextFcnt >= reservedUntil) {
        reserveCounters();
    }
    stats.fcnt = nextFcnt;
    return f;
}

void transmit() {
    udp.beginPacket(serverIp, app::config.pnmt.port);
    udp.write(ex.buf, ex.len);
    udp.endPacket();
    ex.sentMs = millis();
}

void startUplink(pnmt::Type type, const uint8_t* payload = nullptr, size_t payloadLen = 0, uint8_t cmdId = 0,
                 uint8_t status = 0) {
    const uint32_t f = takeCounter();
    const bool ack = type != pnmt::Type::Heartbeat || app::config.pnmt.requestAck;
    size_t len = 0;
    switch (type) {
        case pnmt::Type::Boot:
            len = pnmt::buildBoot(node, f, ack, app::bootReasonCode(), FIRMWARE_VERSION, ex.buf, sizeof(ex.buf));
            break;
        case pnmt::Type::CmdResult:
            len = pnmt::buildCmdResult(node, f, ack, cmdId, status, payload, payloadLen, ex.buf, sizeof(ex.buf));
            break;
        default:
            len = pnmt::buildHeartbeat(node, f, ack, ex.buf, sizeof(ex.buf));
            break;
    }
    if (len == 0) {
        app::logError("PNMT: cannot build uplink");
        return;
    }
    ex.len = len;
    ex.fcnt = f;
    ex.ack = ack;
    ex.type = type;
    ex.retries = 0;
    transmit();
    waiting = true;
    sendNow = false;
    ++stats.sent;
    stats.lastUplinkMs = millis();
    nextHeartbeatMs = millis() + app::config.pnmt.heartbeatSeconds * 1000UL;
}

void handleCommand(const pnmt::Downlink& d) {
    uint8_t status = pnmt::kStatusOk;
    String result;
    bool restart = false;
    const RtcEntry* prev = rtcFind(d.cmdId);

    if (prev && prev->len != kRecompute) {
        // Repeat of an executed command: answer with the stored result, do not run it again.
        status = prev->status;
        result.concat(prev->result, prev->len);
    } else if (!app::config.pnmt.allowCommands) {
        status = pnmt::kStatusCommandsDisabled;
        result = "commands disabled";
    } else if (!pnmt::isValidUtf8(d.command, d.commandLen)) {
        status = pnmt::kStatusUnknownCommand;
        result = "not UTF-8 text";
    } else {
        String text;
        text.concat(reinterpret_cast<const char*>(d.command), d.commandLen);
        String path;
        String arg;
        app::splitCommand(text, path, arg);
        const bool readOnly = path.startsWith("get/") || path == "ping";
        if (prev && !readOnly) {
            // Only read-only commands are recomputed; anything else must not run twice.
            status = prev->status;
            result = "OK";
        } else {
            // A command that crashes the device must not run again after the restart: store a
            // provisional "failed" entry first and replace it with the real result.
            RtcEntry* entry = nullptr;
            if (!prev && !readOnly) {
                entry = rtcStore(d.cmdId, pnmt::kStatusFailed, "failed: restarted while running", false);
            }
            const app::CommandResult r = app::runCommand(path, arg, "pnmt");
            status = r.status;
            result = app::utf8Truncate(r.result, kMaxResult);
            restart = r.restart;
            if (!prev) {
                ++stats.commands;
                if (entry) {
                    rtcUpdate(*entry, d.cmdId, status, result, readOnly);
                } else {
                    rtcStore(d.cmdId, status, result, readOnly);
                }
            }
        }
        stats.lastCommand = app::utf8Truncate(text, 64);
    }
    stats.lastCommandId = d.cmdId;
    stats.lastStatus = status;
    if (restart) {
        restartAfter = true;
    }
    startUplink(pnmt::Type::CmdResult, reinterpret_cast<const uint8_t*>(result.c_str()), result.length(), d.cmdId,
                status);
}

void finishExchange() {
    waiting = false;
    if (restartAfter) {
        app::restartNow(app::RestartReason::Command);
    }
}

bool handleDatagram(const uint8_t* in, size_t len) {
    pnmt::Downlink d;
    const pnmt::ParseResult r = pnmt::parseDownlink(node, ex.fcnt, in, len, d);
    if (r != pnmt::ParseResult::Ok) {
        ++stats.rejected;
        stats.lastReject = pnmt::parseResultName(r);
        return false;
    }
    ++stats.answered;
    stats.lastAnswerMs = millis();
    failures = 0;
    if (ex.type == pnmt::Type::Boot) {
        bootPending = false;
    }
    waiting = false;
    if (d.type == pnmt::Type::Command) {
        handleCommand(d);  // its CMD_RESULT opens the next slot
        return true;
    }
    if (d.more) {
        sendNow = true;  // fetch the next queued command
    }
    finishExchange();
    return true;
}

void pollResponse() {
    uint8_t in[pnmt::kMaxDatagram + 4];
    for (int size = udp.parsePacket(); size > 0; size = udp.parsePacket()) {
        const int len = udp.read(in, sizeof(in));
        // WiFiUDP keeps the rest of a longer datagram and then reports no new packets at all.
        udp.flush();
        const bool fromServer = udp.remoteIP() == serverIp && udp.remotePort() == app::config.pnmt.port;
        if (!fromServer || size > static_cast<int>(pnmt::kMaxDatagram) || len <= 0) {
            ++stats.rejected;
            stats.lastReject = fromServer ? "too long" : "other sender";
            continue;
        }
        if (waiting && handleDatagram(in, static_cast<size_t>(len))) {
            return;
        }
        if (!waiting) {
            ++stats.rejected;  // late or duplicate downlink: the slot is closed
            stats.lastReject = "no open slot";
        }
    }
    if (!waiting || millis() - ex.sentMs < app::config.pnmt.responseTimeoutMs) {
        return;
    }
    if (ex.ack && ex.retries < kMaxRetransmissions) {
        ++ex.retries;
        transmit();  // identical bytes, same counter (spec section 6)
        return;
    }
    if (ex.ack) {
        ++stats.timeouts;
        if (failures < 255) {
            ++failures;
        }
    }
    finishExchange();
}

// ---- Server address: DNS runs in a short-lived task, because WiFi.hostByName can block for
// ~30 s (it also waits for lookups of other tasks), which would freeze the UI and the watchdog.

enum ResolveStatus : uint8_t { kResolveIdle, kResolveRunning, kResolveOk, kResolveFailed };
std::atomic<uint8_t> resolveStatus{kResolveIdle};
uint32_t resolvedAddress = 0;  // written by the task before it sets kResolveOk
String resolveHost;            // set before the task starts, only read by it
uint32_t configGeneration = 0;
uint32_t resolveGeneration = 0;

void resolveTask(void*) {
    IPAddress ip;
    const bool ok = WiFi.hostByName(resolveHost.c_str(), ip) == 1;
    resolvedAddress = static_cast<uint32_t>(ip);
    resolveStatus = ok ? kResolveOk : kResolveFailed;
    vTaskDelete(nullptr);
}

void useAddress(const IPAddress& ip) {
    serverIp = ip;
    resolved = true;
    stats.serverIp = ip.toString();
}

bool resolveServer() {
    if (resolved) {
        return true;
    }
    switch (resolveStatus.load()) {
        case kResolveRunning:
            return false;
        case kResolveOk:
        case kResolveFailed: {
            const bool ok = resolveStatus == kResolveOk;
            resolveStatus = kResolveIdle;
            if (resolveGeneration != configGeneration) {
                lastResolveMs = 0;  // the config changed meanwhile: resolve the new host
                return false;
            }
            if (ok) {
                useAddress(IPAddress(resolvedAddress));
            }
            return resolved;
        }
        default:
            break;
    }
    if (lastResolveMs && millis() - lastResolveMs < kResolveRetryMs) {
        return false;
    }
    lastResolveMs = millis();
    IPAddress ip;
    if (ip.fromString(app::config.pnmt.host)) {
        useAddress(ip);
        return true;
    }
    resolveHost = app::config.pnmt.host;
    resolveGeneration = configGeneration;
    resolveStatus = kResolveRunning;
    if (xTaskCreatePinnedToCore(resolveTask, "pnmt-dns", 4096, nullptr, 1, nullptr, 0) != pdPASS) {
        resolveStatus = kResolveIdle;
    }
    return false;
}

}  // namespace

void pnmtBegin() {
    rtcInit();
    prefs.begin("pnmt", false);
    nextFcnt = prefs.getUInt("fcnt", 1);
    if (nextFcnt == 0) {
        nextFcnt = 1;
    }
    reserveCounters();
    stats.fcnt = nextFcnt;
    localPort = static_cast<uint16_t>(40000 + esp_random() % 20000);
    pnmtConfigure();
}

void pnmtConfigure() {
    const auto& c = app::config.pnmt;
    node = pnmt::Node();
    node.deviceId = c.deviceId;
    node.hmac = hmacSha1;
    node.suite = c.suite == app::PnmtSuite::None ? pnmt::Suite::None : pnmt::Suite::HmacSha1_64;
    bool keyOk = true;
    if (node.suite == pnmt::Suite::HmacSha1_64) {
        keyOk = pnmt::parseKeyHex(c.key.c_str(), node.key);
    }
    configValid = c.enabled && !c.host.isEmpty() && keyOk && pnmt::nodeValid(node);
    rtcSetNode(nodeHash(c));
    ++configGeneration;
    resolved = false;
    lastResolveMs = 0;
    waiting = false;
    failures = 0;
    nextHeartbeatMs = millis();
}

void pnmtLoop() {
    if (!app::config.pnmt.enabled || !configValid) {
        return;
    }
    if (WiFi.status() != WL_CONNECTED) {
        // A reboot command whose result cannot be delivered now: reboot anyway. PNMTD delivers the
        // command again and gets the stored result, without a second reboot.
        if (restartAfter) {
            app::restartNow(app::RestartReason::Command);
        }
        if (udpStarted) {
            udp.stop();
            udpStarted = false;
        }
        resolved = false;
        waiting = false;
        return;
    }
    if (!udpStarted) {
        udpStarted = udp.begin(localPort) == 1;
        if (!udpStarted) {
            return;
        }
    }
    if (!resolveServer()) {
        return;
    }
    if (waiting) {
        pollResponse();
        return;
    }
    // Drain anything that arrives outside an open slot.
    while (udp.parsePacket() > 0) {
        udp.flush();
        ++stats.rejected;
        stats.lastReject = "no open slot";
    }
    if (bootPending && static_cast<int32_t>(millis() - nextHeartbeatMs) >= 0) {
        startUplink(pnmt::Type::Boot);
    } else if (sendNow || static_cast<int32_t>(millis() - nextHeartbeatMs) >= 0) {
        startUplink(bootPending ? pnmt::Type::Boot : pnmt::Type::Heartbeat);
    }
}

void pnmtSendNow() {
    sendNow = true;
}

void pnmtResetCounter() {
    nextFcnt = 1;
    reserveCounters();
    stats.fcnt = nextFcnt;
}

const char* pnmtStateName() {
    if (!app::config.pnmt.enabled) {
        return "disabled";
    }
    if (!configValid) {
        return "invalid_config";
    }
    if (WiFi.status() != WL_CONNECTED) {
        return "waiting_wifi";
    }
    if (failures >= kProblemAfter) {
        return "no_answer";
    }
    return stats.lastAnswerMs ? "ok" : "starting";
}

bool pnmtProblem() {
    return app::config.pnmt.enabled && (!configValid || failures >= kProblemAfter);
}

const PnmtStats& pnmtStats() {
    return stats;
}

}  // namespace net
