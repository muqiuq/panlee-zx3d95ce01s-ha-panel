#pragma once

#include <Arduino.h>
#include <lvgl.h>

#include <string_view>

namespace ui {

// Material Design Icons, the set of Home Assistant. The outlines stay in the flash; only the icons on the screen take RAM.
// The files are made by tools/build_icons.py, see there for their format.
std::string_view iconFontFile();
std::string_view iconNamesFile();

enum class IconSize : uint8_t { Small, Medium, Large, Huge };
const lv_font_t* iconFont(IconSize size);

// The character for an icon in iconFont(): "mdi:<name>" or one of the names used before v0.6.0. Empty if unknown.
String iconText(const String& name);

}  // namespace ui
