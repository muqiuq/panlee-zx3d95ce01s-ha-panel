#pragma once

// PNMT-UDP v1 node (subset, docs/PNMT.md): BOOT and HEARTBEAT uplinks, COMMAND downlinks
// answered with CMD_RESULT. Runs as a non-blocking state machine in the main loop.
#include <Arduino.h>

namespace net {

struct PnmtStats {
    uint32_t sent = 0;       // uplinks, without retransmissions
    uint32_t answered = 0;   // valid ACK / COMMAND downlinks
    uint32_t timeouts = 0;   // exchanges without the expected answer
    uint32_t rejected = 0;   // datagrams that failed validation
    uint32_t commands = 0;   // commands executed (repeats not counted)
    uint32_t fcnt = 0;       // next frame counter
    uint32_t lastAnswerMs = 0;
    uint32_t lastUplinkMs = 0;
    String lastCommand;
    uint8_t lastCommandId = 0;
    uint8_t lastStatus = 0;
    String lastReject;
    String serverIp;
};

void pnmtBegin();
// Re-reads app::config.pnmt (after a config save).
void pnmtConfigure();
void pnmtLoop();

// Sends a HEARTBEAT as soon as possible (fetches queued commands).
void pnmtSendNow();
// Starts the frame counter at 1 again (only after resetting the node's counter in the PNMT admin).
void pnmtResetCounter();

// disabled | invalid_config | waiting_wifi | starting | ok | no_answer
const char* pnmtStateName();
// True when enabled and the last exchanges got no answer (offline indicator).
bool pnmtProblem();
const PnmtStats& pnmtStats();

}  // namespace net
