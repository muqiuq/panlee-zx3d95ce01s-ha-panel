#include <Arduino.h>

#include "app/app.h"

// Drawing an icon from its outline takes up to 2.5 KB on top of LVGL; leaves some reserve compared to the default of 8 KB.
SET_LOOP_TASK_STACK_SIZE(12 * 1024);

void setup() {
    app::setup();
}

void loop() {
    app::loop();
}
