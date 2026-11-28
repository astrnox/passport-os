// 验证器（TOTP）：本地保存的 2FA 账户、30 秒动态码与平滑倒计时环。
#include "apps/app_base.h"
#include "apps/totp/totp_core.h"
#include "apps/totp/totp_store.h"
#include "launcher/app_registry.h"
#include "apps/home/home_clock.h"
#include "bsp_display.h"
#include "bsp_battery.h"
#include "app_fonts.h"
#include "ui_pixel.h"
#include "ui/status_wifi.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_log.h"

#include <cstdio>
#include <cstring>
#include <ctime>

namespace {

constexpr char kTag[] = "totp";
constexpr int kArcX = 52;
constexpr int kArcY = 72;
constexpr int kArcSize = 136;
constexpr int kCodeY = 112;
constexpr int kNameY = 34;

totp_account_t s_accounts[TOTP_MAX_ACCOUNTS];
size_t s_count;
size_t s_index;
uint64_t s_counter;
bool s_have_code;
bool s_arc_warning;

lv_obj_t *s_screen;
lv_obj_t *s_name;
lv_obj_t *s_index_label;
lv_obj_t *s_arc;
lv_obj_t *s_code_label;
lv_obj_t *s_remain;
lv_obj_t *s_empty;
lv_obj_t *s_footer;
lv_timer_t *s_timer;
ui_pixel_battery_t s_battery{};
lv_obj_t *s_wifi_bars[3] = {nullptr, nullptr, nullptr};
uint64_t s_battery_us;

void set_y_anim(void *obj, int32_t value) { lv_obj_set_y(static_cast<lv_obj_t *>(obj), value); }

void slide_in(lv_obj_t *obj, int base_y, uint32_t ms) {
    if (!obj) return;
    lv_anim_delete(obj, set_y_anim);
    lv_obj_set_y(obj, base_y + 6);
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, obj);
    lv_anim_set_exec_cb(&anim, set_y_anim);
    lv_anim_set_values(&anim, base_y + 6, base_y);
    lv_anim_set_duration(&anim, ms);
    lv_anim_set_path_cb(&anim, lv_anim_path_ease_out);
    lv_anim_start(&anim);
}

void set_visible(lv_obj_t *obj, bool visible) {
    if (!obj) return;
    if (visible) lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

lv_obj_t *label(lv_obj_t *parent, int x, int y, int w, int h, const lv_font_t *font,
                uint32_t color) {
    lv_obj_t *obj = ui_pixel_label(parent, "", font, color);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(obj, LV_LABEL_LONG_DOT);
    return obj;
}

void build_arc() {
    s_arc = lv_arc_create(s_screen);
    lv_obj_remove_flag(s_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(s_arc, kArcX, kArcY);
    lv_obj_set_size(s_arc, kArcSize, kArcSize);
    lv_arc_set_rotation(s_arc, 270);
    lv_arc_set_bg_angles(s_arc, 0, 360);
    lv_arc_set_range(s_arc, 0, 1000);
    lv_arc_set_value(s_arc, 1000);
    lv_obj_remove_style(s_arc, nullptr, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(s_arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s_arc, 0, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(s_arc, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_arc, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_arc, 0, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_arc, 6, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_arc, 6, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_arc, lv_color_hex(UI_SURFACE_ALT), LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_arc, lv_color_hex(UI_ACCENT), LV_PART_INDICATOR);
}

void set_empty_state(bool empty) {
    set_visible(s_arc, !empty);
    set_visible(s_code_label, !empty);
    set_visible(s_name, !empty);
    set_visible(s_index_label, !empty);
    set_visible(s_remain, !empty);
    set_visible(s_empty, empty);
    if (s_footer) ui_pixel_label_set_text(s_footer, empty ? "手机设置里添加账户" : "确定刷新 · 上下切换");
}

void refresh() {
    if (!s_screen) return;
    const uint64_t now_us = esp_timer_get_time();
    if (!s_battery_us || now_us - s_battery_us >= 5000000ULL) {
        ui_pixel_battery_set(&s_battery, bsp_battery_soc());
        ui_status_wifi_refresh(s_wifi_bars);
        s_battery_us = now_us;
    }
    if (s_count == 0) {
        set_empty_state(true);
        return;
    }
    set_empty_state(false);
    if (s_index >= s_count) s_index = 0;
    const totp_account_t &account = s_accounts[s_index];
    ui_pixel_label_set_text(s_name, account.label);
    char text[32];
    std::snprintf(text, sizeof(text), "%u / %u", static_cast<unsigned>(s_index + 1),
                  static_cast<unsigned>(s_count));
    ui_pixel_label_set_text(s_index_label, text);

    const time_t now = time(nullptr);
    const bool time_ok = home_clock_valid();
    if (!time_ok) {
        ui_pixel_label_set_text(s_code_label, "      ");
        ui_pixel_label_set_text(s_remain, "等待校时");
        lv_arc_set_value(s_arc, 1000);
        return;
    }
    const uint64_t counter = static_cast<uint64_t>(now) / account.period;
    if (counter != s_counter || !s_have_code) {
        s_counter = counter;
        s_have_code = true;
        const uint32_t code_value =
            totp_code(account.secret, account.secret_len, counter, account.digits);
        char code[12];
        std::snprintf(code, sizeof(code), "%0*u", static_cast<int>(account.digits),
                      static_cast<unsigned>(code_value));
        ui_pixel_label_set_text(s_code_label, code);
        slide_in(s_code_label, kCodeY, 180);
    }
    const unsigned remain = account.period - static_cast<unsigned>(now % account.period);
    std::snprintf(text, sizeof(text), "%u 秒", remain);
    ui_pixel_label_set_text(s_remain, text);
    const int value = static_cast<int>((static_cast<uint64_t>(remain) * 1000) / account.period);
    lv_arc_set_value(s_arc, value);
    const bool warning = remain <= 5;
    if (warning != s_arc_warning) {
        s_arc_warning = warning;
        lv_obj_set_style_arc_color(s_arc, lv_color_hex(warning ? UI_WARNING : UI_ACCENT),
                                   LV_PART_INDICATOR);
        ui_pixel_text_color(s_remain, warning ? UI_WARNING : UI_TEXT_DIM);
    }
}

void tick(lv_timer_t *) {
    if (app_registry_screen_is_on()) refresh();
}

void start() {
    if (!bsp_lvgl_lock(1000)) return;
    if (s_screen) {
        bsp_lvgl_unlock();
        return;
    }
    s_count = totp_store_load(s_accounts, TOTP_MAX_ACCOUNTS);
    s_index = 0;
    s_have_code = false;
    s_arc_warning = false;
    s_battery_us = 0;
    home_clock_start();

    const uint32_t before = esp_get_free_heap_size();
    s_screen = lv_obj_create(nullptr);
    ui_pixel_background(s_screen);
    lv_obj_t *top = ui_pixel_top_bar(s_screen);
    ui_pixel_wifi_bars_create(top, UI_STATUS_WIFI_X, 18, s_wifi_bars);
    lv_obj_t *title = ui_pixel_label(top, "验证器", &buddy_font_16, UI_TEXT);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 42, 0);
    s_battery = ui_pixel_battery_create(top, UI_STATUS_BATTERY_X, 6, UI_TEXT,
                                        &lv_font_montserrat_14);

    s_name = label(s_screen, 12, kNameY, 216, 20, &buddy_font_16, UI_TEXT);
    s_index_label = label(s_screen, 12, 54, 216, 18, &lv_font_montserrat_14, UI_TEXT_DIM);

    build_arc();
    s_code_label = label(s_screen, 12, kCodeY, 216, 40, &ui_digits_32, UI_TEXT);
    lv_obj_set_style_text_letter_space(s_code_label, 2, 0);
    s_remain = label(s_screen, 12, 214, 216, 22, &buddy_font_16, UI_TEXT_DIM);

    s_empty = label(s_screen, 12, 110, 216, 70, &buddy_font_16, UI_TEXT_DIM);
    lv_obj_set_style_text_line_space(s_empty, 6, 0);
    lv_label_set_long_mode(s_empty, LV_LABEL_LONG_WRAP);
    lv_label_set_text(s_empty, "暂无账户\n在手机设置里添加");

    s_footer = ui_pixel_footer(s_screen, "确定刷新 · 上下切换", "长按确定返回", &buddy_font_16);
    refresh();
    lv_screen_load(s_screen);
    s_timer = lv_timer_create(tick, 100, nullptr);
    ESP_LOGI(kTag, "started; accounts=%u heap_delta=%ld free=%u",
             static_cast<unsigned>(s_count), static_cast<long>(before) - static_cast<long>(esp_get_free_heap_size()),
             static_cast<unsigned>(esp_get_free_heap_size()));
    bsp_lvgl_unlock();
}

void stop() {
    if (!bsp_lvgl_lock(-1)) return;
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = nullptr;
    }
    if (s_screen) {
        lv_obj_delete(s_screen);
        s_screen = nullptr;
    }
    s_name = s_index_label = s_arc = s_code_label = s_remain = s_empty = s_footer = nullptr;
    for (auto &bar : s_wifi_bars) bar = nullptr;
    s_battery = {};
    s_have_code = false;
    home_clock_stop();
    bsp_lvgl_unlock();
}

void on_key(uint8_t button, app_btn_event_t event, uint16_t) {
    if (event != BTN_EVT_CLICK || !bsp_lvgl_lock(500)) return;
    if (s_screen && s_count) {
        if (button == BSP_BTN_UP) {
            s_index = (s_index + s_count - 1) % s_count;
            s_have_code = false;
            slide_in(s_name, kNameY, 160);
        } else if (button == BSP_BTN_DOWN) {
            s_index = (s_index + 1) % s_count;
            s_have_code = false;
            slide_in(s_name, kNameY, 160);
        } else if (button == BSP_BTN_OK) {
            s_have_code = false;
        }
        refresh();
    }
    bsp_lvgl_unlock();
}

}  // namespace

extern const passport_app_t g_totp_app = {
    .id = APP_ID_TOTP,
    .name = "验证器",
    .en_name = "2FA",
    .desc = "本地动态口令\n离线可用",
    .tag = "OFFLINE",
    .theme_color = 0x8CF5A6,
    .init = nullptr,
    .start = start,
    .stop = stop,
    .on_key = on_key,
};
