// Application drawer: shared phosphor palette and pixel icons.
#include "launcher/launcher.h"
#include "apps/voice/time_sync.h"
#include "launcher/app_registry.h"
#include "wifi_manager.h"
#include "ssid_manager.h"
#include "bsp_battery.h"
#include "bsp_display.h"
#include "ui_pixel.h"
#include "ui/pixel_scene.h"
#include "app_fonts.h"
#include "esp_log.h"
#include "lvgl.h"

#include <cstdio>
#include <cstdint>
#include <cmath>

static const char *TAG = "launcher";

namespace {

// 应用抽屉：Apple Watch 式转盘。16 个图标均匀排在一个圆环上，选中项永远
// 停在正上方；上下键让整圈平滑旋转一格（22.5°），中心只显示当前应用名和
// 序号，比 3×4 网格更清楚，也更适合 240×320 的小屏。
constexpr int kMaxTiles = 16;
constexpr int kRingCx = 120;       // 转盘圆心（屏幕坐标）
constexpr int kRingCy = 148;
constexpr int kRingRadius = 88;
constexpr int kItemBox = 38;       // 选中圈 38×38，正好包住 34×34 字形
constexpr int kSpinScale = 1000;   // 动画用 1/1000 格，避免浮点

// 旅行仪器配色:与首页(app_home.cc)完全同源,风格统一。
#define kBg (UI_BG)          // 屏底炭黑
#define kCardBg (UI_SURFACE)      // 卡片底
#define kPhos (UI_ACCENT)        // 琥珀:图标/标题/选中态
#define kPhosDim (UI_TEXT_DIM)     // 灰米色:副标题/未选中
#define kPhosBorder (UI_BORDER)  // 卡片/底板描边
#define kStatus (ui_theme_is_multicolor() ? UI_TEXT : kPhos)

lv_obj_t *s_screen;
lv_obj_t *s_ring;
lv_obj_t *s_title;
lv_obj_t *s_counter;
lv_obj_t *s_clock;
size_t s_tile_count;
lv_obj_t *s_wifi_bars[3];
ui_pixel_battery_t s_battery;
size_t s_selected_index;
// 转盘相位：以 1/1000 格为单位，0 表示 0 号应用在正上方。
int32_t s_spin_fp;
// 16 个格位的圆心坐标（相对转盘容器），初始化时按 22.5° 步进算一次。
int16_t s_slot_x[kMaxTiles];
int16_t s_slot_y[kMaxTiles];

uint32_t icon_color(passport_app_id_t id) {
    uint32_t color = kPhos;
    if (ui_theme_is_studio()) {
        switch (id) {
            case APP_ID_XIAOZHI: case APP_ID_MUSE: color = UI_ACCENT; break;
            case APP_ID_RADIO: case APP_ID_VOICE: case APP_ID_TETRIS: color = UI_SECONDARY; break;
            case APP_ID_AUDIOBOOK: case APP_ID_GAME: color = UI_TERTIARY; break;
            case APP_ID_PODCAST: case APP_ID_REMINDERS: color = UI_WARNING; break;
            case APP_ID_NETEASE: case APP_ID_POMODORO: color = UI_DANGER; break;
            case APP_ID_STOPWATCH: case APP_ID_LISTS: case APP_ID_SOUND_JUMP: case APP_ID_TOTP:
                color = UI_SUCCESS; break;
            default: color = UI_TEXT; break;
        }
    } else if (ui_theme_is_multicolor()) {
        switch (id) {
            case APP_ID_RADIO: case APP_ID_GAME: case APP_ID_POMODORO: color = UI_TERTIARY; break;
            case APP_ID_VOICE: case APP_ID_TETRIS: case APP_ID_TOTP: color = UI_SECONDARY; break;
            case APP_ID_XIAOZHI: case APP_ID_STOPWATCH: case APP_ID_LISTS: color = UI_SUCCESS; break;
            case APP_ID_REMINDERS: case APP_ID_AUDIOBOOK: color = UI_WARNING; break;
            case APP_ID_NETEASE: color = UI_DANGER; break;
            default: break;
        }
    }
    return color;
}

// 转盘相位的唯一动画回调：改变全局相位并让整圈重绘。C3 没有 FPU，
// 坐标在绘制时用整数插值算出，动画本身不做三角函数。
void spin_anim_cb(void *, int32_t value) {
    s_spin_fp = value;
    if (s_ring) lv_obj_invalidate(s_ring);
}


// One line-icon vocabulary: a 17x17 grid of 2px cells drawn in the app color.
constexpr int kGlyphCells = 17;
constexpr int kGlyphCell = 2;
constexpr int kGlyphPx = kGlyphCells * kGlyphCell;  // 34
constexpr int kGlyphOriginX = 0;
constexpr int kGlyphOriginY = 0;
struct IconGlyph {
    passport_app_id_t id;
    const char *rows[kGlyphCells];
};
constexpr IconGlyph kIconGlyphs[] = {
    {APP_ID_XIAOZHI, {  // antenna robot
        ".................",
        ".......###.......",
        "........#........",
        "..#############..",
        "..#...........#..",
        "..#...........#..",
        "###...#...#...###",
        "###...#...#...###",
        "###...........###",
        "..#...........#..",
        "..#....###....#..",
        "..#...........#..",
        "..#############..",
        "........#........",
        ".....#######.....",
        ".................",
        ".................",
    }},
    {APP_ID_RADIO, {  // radio with antenna
        ".................",
        ".........##......",
        ".......##........",
        ".....##..........",
        "...##............",
        "#################",
        "#...............#",
        "#...............#",
        "#.######..#####.#",
        "#.........#...#.#",
        "#.######..#.#.#.#",
        "#.........#...#.#",
        "#.######..#####.#",
        "#...............#",
        "#################",
        ".................",
        ".................",
    }},
    {APP_ID_PODCAST, {  // broadcast waves and stand
        ".................",
        ".....#######.....",
        "...##.......##...",
        "..#...........#..",
        ".#....#####....#.",
        ".#...#.....#...#.",
        ".#..#.......#..#.",
        ".#..#..###..#..#.",
        ".#..#..#.#..#..#.",
        ".#..#..###..#..#.",
        ".#...#.....#...#.",
        "..#.....#.....#..",
        "...#....#....#...",
        "........#........",
        "........#........",
        ".....#######.....",
        ".................",
    }},
    {APP_ID_AUDIOBOOK, {  // open book
        ".................",
        ".................",
        "..######.######..",
        ".#......#......#.",
        ".#......#......#.",
        ".#..###.#.###..#.",
        ".#......#......#.",
        ".#..###.#.###..#.",
        ".#......#......#.",
        ".#..###.#.###..#.",
        ".#......#......#.",
        ".#......#......#.",
        ".#......#......#.",
        "..######.######..",
        "........#........",
        ".................",
        ".................",
    }},
    {APP_ID_NETEASE, {  // beamed notes
        ".................",
        ".................",
        ".....###########.",
        ".....###########.",
        ".....#.........#.",
        ".....#.........#.",
        ".....#.........#.",
        ".....#.........#.",
        ".....#.........#.",
        ".....#.........#.",
        ".....#.........#.",
        "..####......####.",
        ".#...#.....#...#.",
        ".#...#.....#...#.",
        "..###.......###..",
        ".................",
        ".................",
    }},
    {APP_ID_VOICE, {  // microphone
        ".................",
        ".................",
        "......#####......",
        ".....#.....#.....",
        ".....#.....#.....",
        ".....#.....#.....",
        ".....#.....#.....",
        "..#..#.....#..#..",
        "..#..#.....#..#..",
        "..#...#####...#..",
        "...#.........#...",
        "....#########....",
        "........#........",
        "........#........",
        ".....#######.....",
        ".................",
        ".................",
    }},
    {APP_ID_MUSE, {  // chat bubble with sparkle
        ".................",
        "..............#..",
        ".............###.",
        "..............#..",
        ".###########.....",
        "#...........#....",
        "#...........#....",
        "#...........#....",
        "#..#..#..#..#....",
        "#...........#....",
        "#...........#....",
        "#...........#....",
        ".#.#########.....",
        ".##..............",
        ".#...............",
        ".................",
        ".................",
    }},
    {APP_ID_POMODORO, {  // tomato clock
        "........#........",
        "......##.##......",
        "......#####......",
        "....##.....##....",
        "...#.........#...",
        "..#.....#.....#..",
        "..#.....#.....#..",
        ".#......#......#.",
        ".#......#......#.",
        ".#......####...#.",
        ".#.............#.",
        ".#.............#.",
        "..#...........#..",
        "..#...........#..",
        "...#.........#...",
        "....##.....##....",
        "......#####......",
    }},
    {APP_ID_STOPWATCH, {  // stopwatch
        ".......###.......",
        "........#.....#..",
        "......#####..#...",
        "....##.....##....",
        "...#.........#...",
        "..#...........#..",
        "..#........#..#..",
        ".#........#....#.",
        ".#.......#.....#.",
        ".#......#......#.",
        ".#.............#.",
        ".#.............#.",
        "..#...........#..",
        "..#...........#..",
        "...#.........#...",
        "....##.....##....",
        "......#####......",
    }},
    {APP_ID_REMINDERS, {  // bell
        ".................",
        ".................",
        "........#........",
        "......#####......",
        ".....#.....#.....",
        "....#.......#....",
        "....#.......#....",
        "....#.......#....",
        "....#.......#....",
        "...#.........#...",
        "...#.........#...",
        "..#...........#..",
        ".###############.",
        ".................",
        ".......###.......",
        ".................",
        ".................",
    }},
    {APP_ID_LISTS, {  // list page
        ".................",
        ".................",
        "..#############..",
        "..#...........#..",
        "..#...........#..",
        "..#..#..#####.#..",
        "..#...........#..",
        "..#...........#..",
        "..#..#..#####.#..",
        "..#...........#..",
        "..#...........#..",
        "..#..#..###...#..",
        "..#...........#..",
        "..#...........#..",
        "..#############..",
        ".................",
        ".................",
    }},
    {APP_ID_TETRIS, {  // T tetromino
        ".................",
        ".................",
        ".................",
        "################.",
        "#....#....#....#.",
        "#....#....#....#.",
        "#....#....#....#.",
        "#....#....#....#.",
        "################.",
        ".....#....#......",
        ".....#....#......",
        ".....#....#......",
        ".....#....#......",
        ".....######......",
        ".................",
        ".................",
        ".................",
    }},
    {APP_ID_GAME, {  // paw print
        ".................",
        ".................",
        "....###...###....",
        "...#...#.#...#...",
        "...#...#.#...#...",
        "....###...###....",
        ".###.........###.",
        "#...#.......#...#",
        "#...#..###..#...#",
        ".###..#...#..###.",
        ".....#.....#.....",
        "....#.......#....",
        "....#.......#....",
        "....#.......#....",
        ".....###.###.....",
        ".................",
        ".................",
    }},
    {APP_ID_SOUND_JUMP, {  // Claude character
        ".................",
        ".................",
        "..#############..",
        "..#...........#..",
        "..#...........#..",
        "..#..#.....#..#..",
        "###..#.....#..###",
        "#.#...........#.#",
        "###...........###",
        "..#...........#..",
        "..#...........#..",
        "..#############..",
        "...#.#.....#.#...",
        "...#.#.....#.#...",
        ".................",
        ".................",
        ".................",
    }},
    {APP_ID_TOTP, {  // shield
        ".................",
        "...###########...",
        "...#.........#...",
        "...#.........#...",
        "...#..###....#...",
        "...#.........#...",
        "...#.........#...",
        "....#.......#....",
        "....#.......#....",
        ".....#.....#.....",
        ".....#.....#.....",
        "......#...#......",
        ".......#.#.......",
        "........#........",
        ".................",
        ".................",
        ".................",
    }},
    {APP_ID_SETTINGS, {  // sliders
        ".................",
        ".................",
        "....###..........",
        "#####.###########",
        "....###..........",
        ".................",
        ".................",
        "..........###....",
        "###########.#####",
        "..........###....",
        ".................",
        ".................",
        "..###............",
        "###.#############",
        "..###............",
        ".................",
        ".................",
    }},
};

// 计算某个图标在当前相位下的圆心坐标（相对转盘容器）。相位用 1/1000 格
// 定点，落在相邻两格之间时对两格坐标做线性插值 —— 22.5° 的弧线肉眼看不出
// 弦与弧的差别，却省掉了每帧的 sin/cos。
void ring_slot_position(size_t index, int32_t spin, int *x, int *y) {
    const int32_t slots = static_cast<int32_t>(s_tile_count);
    if (slots <= 0) return;
    int32_t total = static_cast<int32_t>(index) * kSpinScale + spin;
    total %= slots * kSpinScale;
    if (total < 0) total += slots * kSpinScale;
    const int slot = static_cast<int>(total / kSpinScale);
    const int frac = static_cast<int>(total % kSpinScale);
    const int next = (slot + 1) % static_cast<int>(slots);
    *x = s_slot_x[slot] + (s_slot_x[next] - s_slot_x[slot]) * frac / kSpinScale;
    *y = s_slot_y[slot] + (s_slot_y[next] - s_slot_y[slot]) * frac / kSpinScale;
}

// 整圈图标一次画完：不创建 16 个子对象，旋转时只重绘一个容器。
void draw_ring_event(lv_event_t *event) {
    if (!s_tile_count) return;
    pixel_scene::Ink ink(event);
    for (size_t i = 0; i < s_tile_count; ++i) {
        const passport_app_t *app = app_registry_get_by_index(i);
        if (!app) break;
        int cx = 0, cy = 0;
        ring_slot_position(i, s_spin_fp, &cx, &cy);
        const bool selected = i == s_selected_index;
        if (selected) {
            ink.rbox(cx - kItemBox / 2, cy - kItemBox / 2, kItemBox, kItemBox,
                     ui_theme_color_on_dark(UI_COLOR_SURFACE), kItemBox / 2,
                     UI_ACCENT, 1);
        }
        const uint32_t color = selected ? icon_color(app->id) : kPhosDim;
        const IconGlyph *glyph = nullptr;
        for (const IconGlyph &g : kIconGlyphs) {
            if (g.id == app->id) {
                glyph = &g;
                break;
            }
        }
        if (!glyph) continue;
        const int ox = cx - kGlyphPx / 2;
        const int oy = cy - kGlyphPx / 2;
        for (int row = 0; row < kGlyphCells; ++row) {
            const char *bits = glyph->rows[row];
            for (int col = 0; col < kGlyphCells;) {
                if (bits[col] != '#') {
                    ++col;
                    continue;
                }
                const int start = col;
                while (col < kGlyphCells && bits[col] == '#') ++col;
                ink.box(ox + kGlyphOriginX + start * kGlyphCell,
                        oy + kGlyphOriginY + row * kGlyphCell,
                        (col - start) * kGlyphCell, kGlyphCell, color);
            }
        }
    }
}

// 选中项变化：整圈旋转到新的相位。动画只改一个整数，绘制时再插值。
void update_selection(bool animate) {
    if (!s_tile_count) return;
    s_selected_index %= s_tile_count;
    const int32_t full = static_cast<int32_t>(s_tile_count) * kSpinScale;
    const int32_t target = static_cast<int32_t>(s_tile_count - s_selected_index) * kSpinScale % full;
    int32_t current = s_spin_fp % full;
    if (current < 0) current += full;
    int32_t delta = target - current;
    if (delta > full / 2) delta -= full;
    if (delta < -full / 2) delta += full;

    if (s_ring) lv_anim_delete(s_ring, spin_anim_cb);
    if (!animate || delta == 0) {
        s_spin_fp = target;
        if (s_ring) lv_obj_invalidate(s_ring);
    } else {
        lv_anim_t anim;
        lv_anim_init(&anim);
        lv_anim_set_var(&anim, s_ring);
        lv_anim_set_exec_cb(&anim, spin_anim_cb);
        lv_anim_set_values(&anim, current, current + delta);
        lv_anim_set_duration(&anim, 200);
        lv_anim_set_path_cb(&anim, lv_anim_path_ease_out);
        lv_anim_start(&anim);
    }

    const passport_app_t *app = app_registry_get_by_index(s_selected_index);
    ui_pixel_label_set_text(s_title, app && app->name ? app->name : "");
    char text[8];
    const unsigned sel = static_cast<unsigned>(s_selected_index + 1);
    const unsigned total = static_cast<unsigned>(s_tile_count);
    text[0] = static_cast<char>('0' + (sel / 10) % 10);
    text[1] = static_cast<char>('0' + sel % 10);
    text[2] = ' '; text[3] = '/'; text[4] = ' ';
    text[5] = static_cast<char>('0' + (total / 10) % 10);
    text[6] = static_cast<char>('0' + total % 10);
    text[7] = 0;
    ui_pixel_label_set_text(s_counter, text);
}

}  // namespace

void launcher_ui_init(void) {
    bsp_lvgl_lock(-1);

    s_screen = lv_obj_create(nullptr);
    lv_obj_clear_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);
    // 与首页一致的绿磷光底(不再用天空/云/草地的像素风背景)
    lv_obj_set_style_bg_color(s_screen, lv_color_hex(kBg), 0);
    lv_obj_set_style_border_width(s_screen, 0, 0);
    lv_obj_set_style_pad_all(s_screen, 0, 0);

    // ---- 状态栏 (y0..24):与首页同款 —— 炭灰条 + 共享 Wi-Fi 格 + 电池 ----
    ui_pixel_top_bar(s_screen);
    ui_pixel_wifi_bars_create(s_screen, UI_STATUS_WIFI_X, 18, s_wifi_bars);
    s_battery = ui_pixel_battery_create(s_screen, UI_STATUS_BATTERY_X, 6, kStatus,
                                        &lv_font_montserrat_14);

    lv_obj_t *catalogue = ui_pixel_label(s_screen, "应用", &buddy_font_16, UI_TEXT);
    ui_pixel_status_text_align(catalogue, 42, 40, LV_TEXT_ALIGN_LEFT);
    s_clock = ui_pixel_label(s_screen, "--:--", &lv_font_montserrat_14, UI_TEXT);
    ui_pixel_status_text_align(s_clock, 92, 56, LV_TEXT_ALIGN_CENTER);

    s_tile_count = app_registry_get_count();
    if (s_tile_count > kMaxTiles) s_tile_count = kMaxTiles;

    // 转盘容器：一屏一个对象，图标全在 DRAW_MAIN 里直接画。
    s_ring = lv_obj_create(s_screen);
    lv_obj_remove_style_all(s_ring);
    lv_obj_set_pos(s_ring, 0, 24);
    lv_obj_set_size(s_ring, 240, 268);
    lv_obj_remove_flag(s_ring, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(s_ring, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(s_ring, draw_ring_event, LV_EVENT_DRAW_MAIN, nullptr);

    // 16 个格位（0 号在正上方，顺时针排布）。只在初始化时算一次三角函数。
    constexpr float kPi = 3.14159265f;
    constexpr int kLocalCy = kRingCy - 24;
    for (size_t i = 0; i < kMaxTiles; ++i) {
        const float angle = (-90.0f + static_cast<float>(i) * 22.5f) * kPi / 180.0f;
        s_slot_x[i] = static_cast<int16_t>(kRingCx + kRingRadius * std::cos(angle));
        s_slot_y[i] = static_cast<int16_t>(kLocalCy + kRingRadius * std::sin(angle));
    }

    // 圆心只放“应用名 + 序号”，选中项在环上永远正对上方。
    s_title = ui_pixel_label(s_screen, "", &buddy_font_16, UI_TEXT);
    lv_obj_set_pos(s_title, 32, 134);
    lv_obj_set_size(s_title, 176, 20);
    lv_obj_set_style_text_align(s_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_title, LV_LABEL_LONG_DOT);

    s_counter = ui_pixel_label(s_screen, "", &lv_font_montserrat_14, UI_TEXT_DIM);
    lv_obj_set_pos(s_counter, 32, 158);
    lv_obj_set_size(s_counter, 176, 18);
    lv_obj_set_style_text_align(s_counter, LV_TEXT_ALIGN_CENTER, 0);

    ui_pixel_footer(s_screen, "上下旋转 · 确定打开", "长按确定返回首页", &buddy_font_16);

    s_selected_index = 0;
    s_spin_fp = 0;
    update_selection(false);
    launcher_ui_update_status();
    lv_scr_load(s_screen);
    bsp_lvgl_unlock();
    ESP_LOGI(TAG, "Launcher dial initialized, %u apps", (unsigned)s_tile_count);
}

void launcher_ui_show(void) {
    if (!s_screen) {
        launcher_ui_init();
        return;
    }
    bsp_lvgl_lock(-1);
    update_selection(false);
    launcher_ui_update_status();
    lv_scr_load(s_screen);
    bsp_lvgl_unlock();
}

void launcher_ui_hide(void) {
    // Launcher 不与重型 App 同时常驻。Radio 的音频驱动和复杂 UI 会把单核
    // C3 的内部堆推到极限，进入 App 前释放主页可避免 LVGL 分配失败崩溃。
    bsp_lvgl_lock(-1);
    if (s_screen) lv_obj_delete(s_screen);
    s_screen = nullptr;
    s_ring = nullptr;
    s_title = nullptr;
    s_counter = nullptr;
    s_clock = nullptr;
    s_tile_count = 0;
    s_selected_index = 0;
    s_spin_fp = 0;
    s_battery = {nullptr, nullptr};
    for (lv_obj_t *&bar : s_wifi_bars) bar = nullptr;
    bsp_lvgl_unlock();
}

void launcher_ui_update_status(void) {
    if (!s_screen) return;
    char time[8]; time_sync_format_local(time, sizeof(time)); ui_pixel_label_set_text(s_clock, time);
    ui_pixel_battery_set(&s_battery, bsp_battery_soc());

    const bool connected = WifiManager::GetInstance().IsConnected();
    int bars = 0;
    uint32_t color = kPhosDim;
    if (connected) {
        const int rssi = WifiManager::GetInstance().GetRssi();
        bars = rssi >= -60 ? 3 : (rssi >= -75 ? 2 : 1);
        color = kStatus;
    }
    ui_pixel_wifi_bars_set(s_wifi_bars, bars, color);
}

void launcher_ui_on_key(uint8_t btn, app_btn_event_t event) {
    if (event != BTN_EVT_CLICK || !s_tile_count) return;

    if (btn == BSP_BTN_UP) {
        s_selected_index = (s_selected_index + s_tile_count - 1) % s_tile_count;
        bsp_lvgl_lock(-1);
        update_selection(true);
        bsp_lvgl_unlock();
    } else if (btn == BSP_BTN_DOWN) {
        s_selected_index = (s_selected_index + 1) % s_tile_count;
        bsp_lvgl_lock(-1);
        update_selection(true);
        bsp_lvgl_unlock();
    } else if (btn == BSP_BTN_OK) {
        const passport_app_t *app = app_registry_get_by_index(s_selected_index);
        if (app) {
            ESP_LOGI(TAG, "User launched: %s (ID: %d)", app->name, app->id);
            app_registry_switch_to(app->id);
        }
    }
}
