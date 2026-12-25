#pragma once

// Command line for the serial console (115200 baud) and the web console. Type "help".
// Main loop only.
#include <Arduino.h>

namespace app {

// Opens the serial console (after the boot messages).
void cliBegin();
void cliLoop();

// Runs one command line and returns its output. A changed configuration is applied by the next
// cliLoop(), so that the caller can still answer over the current connection.
String cliRun(const String& line);

}  // namespace app
