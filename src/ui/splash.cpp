#include "splash.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <lvgl.h>
#include <rings.h>

#include "app/log.h"
#include "version.h"

namespace ui {

namespace {

constexpr int kRingsY = 16;
constexpr size_t kFrameBytes = rings::kSize * rings::kSize * sizeof(uint16_t);

lv_obj_t* overlay = nullptr;
lv_obj_t* image = nullptr;
lv_obj_t* title = nullptr;
lv_obj_t* author = nullptr;

// Only allocated while the animation runs.
rings::Renderer renderer;
rings::Renderer::Tables* tables = nullptr;
rings::Renderer::Buffers* buffers = nullptr;
uint16_t* frame = nullptr;
lv_image_dsc_t dsc;

uint32_t startMs = 0;
uint32_t frames = 0;

lv_color_t background() {
    return lv_color_make(rings::kBackground[0], rings::kBackground[1], rings::kBackground[2]);
}

// 0-255: the texts appear one after the other and leave together with the rings.
lv_opa_t textLevel(int32_t ms, int32_t from) {
    const int32_t level = min((ms - from) * 255 / 900, (rings::kDurationMs - 150 - ms) * 255 / 700);
    return static_cast<lv_opa_t>(constrain(level, 0L, 255L));
}

void freeMemory() {
    heap_caps_free(frame);
    heap_caps_free(buffers);
    heap_caps_free(tables);
    frame = nullptr;
    buffers = nullptr;
    tables = nullptr;
}

void close() {
    if (!overlay) {
        return;
    }
    app::logInfo("Start animation: %u frames in %u ms", frames, millis() - startMs);
    lv_anim_delete(overlay, nullptr);
    lv_obj_delete(image);  // before its pixels
    lv_obj_delete_async(overlay);
    overlay = nullptr;
    freeMemory();
}

void animate(void*, int32_t ms) {
    renderer.render(frame, ms);
    lv_obj_invalidate(image);
    lv_obj_set_style_text_color(title, lv_color_mix(lv_color_white(), background(), textLevel(ms, 1500)), 0);
    lv_obj_set_style_text_color(author, lv_color_mix(lv_color_hex(0x9AA8C0), background(), textLevel(ms, 2300)), 0);
    ++frames;
}

lv_obj_t* addText(const char* text, const lv_font_t* font, int letterSpace, int y) {
    lv_obj_t* label = lv_label_create(overlay);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_letter_space(label, letterSpace, 0);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
    return label;
}

}  // namespace

void splashShow() {
    if (!lv_display_get_default()) {  // the display did not start
        return;
    }
    close();

    // The tables are used all the time, so they belong into the fast internal RAM.
    tables = static_cast<rings::Renderer::Tables*>(
        heap_caps_malloc(sizeof(rings::Renderer::Tables), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    buffers = static_cast<rings::Renderer::Buffers*>(
        heap_caps_malloc(sizeof(rings::Renderer::Buffers), MALLOC_CAP_SPIRAM));
    frame = static_cast<uint16_t*>(heap_caps_malloc(kFrameBytes, MALLOC_CAP_SPIRAM));
    if (!tables || !buffers || !frame) {
        app::logWarning("Start animation: not enough memory");
        freeMemory();
        return;
    }
    renderer.begin(tables, buffers);

    memset(&dsc, 0, sizeof(dsc));
    dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    dsc.header.w = rings::kSize;
    dsc.header.h = rings::kSize;
    dsc.header.stride = rings::kSize * sizeof(uint16_t);
    dsc.data_size = kFrameBytes;
    dsc.data = reinterpret_cast<const uint8_t*>(frame);

    overlay = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(overlay);
    lv_obj_set_size(overlay, 480, 480);
    lv_obj_set_style_bg_color(overlay, background(), 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_COVER, 0);
    lv_obj_remove_flag(overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(overlay, [](lv_event_t*) { close(); }, LV_EVENT_CLICKED, nullptr);

    image = lv_image_create(overlay);
    lv_image_set_src(image, &dsc);
    lv_obj_align(image, LV_ALIGN_TOP_MID, 0, kRingsY);

    title = addText("HA Wall Panel", &lv_font_montserrat_28, 2, 378);
    author = addText("created by " AUTHOR_NAME, &lv_font_montserrat_14, 1, 424);

    startMs = millis();
    frames = 0;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, overlay);
    lv_anim_set_values(&a, 0, rings::kDurationMs);
    lv_anim_set_duration(&a, rings::kDurationMs);
    lv_anim_set_exec_cb(&a, animate);
    lv_anim_set_completed_cb(&a, [](lv_anim_t*) { close(); });
    lv_anim_start(&a);

    // Draw it before the backlight goes on, otherwise the page would flash up.
    lv_refr_now(nullptr);
}

}  // namespace ui
