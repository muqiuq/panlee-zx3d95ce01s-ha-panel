#include "icons.h"

#include <iconnames.h>

#include "app/log.h"

// Put into the firmware by board_build.embed_files.
extern const char mdiTtfStart[] asm("_binary_assets_mdi_ttf_start");
extern const char mdiTtfEnd[] asm("_binary_assets_mdi_ttf_end");
extern const char mdiTxtStart[] asm("_binary_assets_mdi_txt_start");
extern const char mdiTxtEnd[] asm("_binary_assets_mdi_txt_end");

namespace ui {

namespace {

struct FontSize {
    int32_t pixels;
    size_t cached;  // drawn icons kept in RAM; a page shows up to four
};

constexpr FontSize kSizes[] = {{36, 8}, {64, 4}, {112, 4}, {160, 4}};

struct OldName {
    const char* name;
    const char* mdi;
};

const OldName kOldNames[] = {
    {"power", "power"},         {"home", "home"},          {"settings", "cog"},
    {"bell", "bell"},           {"charge", "flash"},       {"tint", "water"},
    {"audio", "music"},         {"play", "play"},          {"up", "chevron-up"},
    {"down", "chevron-down"},   {"warning", "alert"},      {"eye", "eye"},
    {"eye_close", "eye-off"},   {"wifi", "wifi"},          {"refresh", "refresh"},
    {"list", "format-list-bulleted"}, {"bars", "menu"},    {"image", "image"},
    {"gps", "navigation"},      {"call", "phone"},         {"envelope", "email"},
    {"ok", "check"},            {"loop", "sync"},          {"shuffle", "shuffle"},
    {"video", "video"},         {"battery", "battery"},    {"bluetooth", "bluetooth"},
    {"keyboard", "keyboard"},   {"drive", "harddisk"},     {"file", "file"},
    {"right", "chevron-right"},
};

}  // namespace

std::string_view iconFontFile() {
    return {mdiTtfStart, static_cast<size_t>(mdiTtfEnd - mdiTtfStart)};
}

std::string_view iconNamesFile() {
    return {mdiTxtStart, static_cast<size_t>(mdiTxtEnd - mdiTxtStart)};
}

const lv_font_t* iconFont(IconSize size) {
    static lv_font_t* fonts[sizeof(kSizes) / sizeof(kSizes[0])] = {};
    const auto i = static_cast<size_t>(size);
    if (!fonts[i]) {
        const std::string_view file = iconFontFile();
        fonts[i] = lv_tiny_ttf_create_data_ex(file.data(), file.size(), kSizes[i].pixels, LV_FONT_KERNING_NONE,
                                              kSizes[i].cached);
        if (!fonts[i]) {
            app::logError("Icon font: not enough memory");
            return &lv_font_montserrat_28;
        }
    }
    return fonts[i];
}

String iconText(const String& name) {
    const char* mdi = name.c_str();
    if (name.startsWith("mdi:")) {
        mdi += 4;
    } else {
        for (const OldName& old : kOldNames) {
            if (name == old.name) {
                mdi = old.mdi;
                break;
            }
        }
    }
    const uint32_t code = iconnames::find(iconNamesFile(), mdi);
    if (!code) {
        return "";
    }
    const char utf8[] = {static_cast<char>(0xF0 | code >> 18), static_cast<char>(0x80 | (code >> 12 & 0x3F)),
                         static_cast<char>(0x80 | (code >> 6 & 0x3F)), static_cast<char>(0x80 | (code & 0x3F)), 0};
    return utf8;
}

}  // namespace ui
