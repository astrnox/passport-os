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

static const char *TAG = "launcher";

namespace {

// 抽屉改成 3 列 × 4 行图标网格，参考社区「百宝袋」的切换方式：一屏看全，
// 上下键线性移动，跨页时整页平滑滑动。图标仍用 17×17 字形，只是按 2px 格绘制。
constexpr int kCols = 3;
constexpr int kRows = 4;
constexpr int kPageSize = kCols * kRows;
constexpr int kMaxTiles = 16;
constexpr int kTileW = 68;
constexpr int kTileH = 54;
constexpr int kTileStepX = 72;
constexpr int kTileStepY = 58;
constexpr int kGridX = 14;
constexpr int kGridY = 30;
constexpr int kPageWidth = 240;

// 旅行仪器配色:与首页(app_home.cc)完全同源,风格统一。
#define kBg (UI_BG)          // 屏底炭黑
#define kCardBg (UI_SURFACE)      // 卡片底
#define kPhos (UI_ACCENT)        // 琥珀:图标/标题/选中态
#define kPhosDim (UI_TEXT_DIM)     // 灰米色:副标题/未选中
#define kPhosBorder (UI_BORDER)  // 卡片/底板描边
#define kStatus (ui_theme_is_multicolor() ? UI_TEXT : kPhos)

lv_obj_t *s_screen;
lv_obj_t *s_grid;
lv_obj_t *s_frame;
lv_obj_t *s_clock;
lv_obj_t *s_page_label;
lv_obj_t *s_tile_labels[kMaxTiles];
passport_app_id_t s_tile_ids[kMaxTiles];
uint32_t s_tile_colors[kMaxTiles];
size_t s_tile_count;
lv_obj_t *s_wifi_bars[3];
ui_pixel_battery_t s_battery;
size_t s_selected_index;
size_t s_page;

const char *app_chinese_name(passport_app_id_t id);

const char *short_name(passport_app_id_t id) {
    // 3 列网格每格 68px，16px 中文只能放 4 个字。这里只缩短“显示名”，
    // 完整名称仍以注册表为准；设置页和语音控制不受影响。
    switch (id) {
        case APP_ID_NETEASE: return "网易云";
        case APP_ID_TETRIS: return "俄罗斯";
        case APP_ID_GAME: return "狗叫";
        case APP_ID_SOUND_JUMP: return "跳一跳";
        case APP_ID_REMINDERS: return "提醒";
        case APP_ID_POMODORO: return "番茄钟";
        default: return app_chinese_name(id);
    }
}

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

void set_x_anim(void *obj, int32_t value) { lv_obj_set_x(static_cast<lv_obj_t *>(obj), value); }
void set_y_anim(void *obj, int32_t value) { lv_obj_set_y(static_cast<lv_obj_t *>(obj), value); }

void animate_xy(lv_obj_t *obj, int x, int y, uint32_t ms) {
    if (!obj) return;
    lv_anim_delete(obj, set_x_anim);
    lv_anim_delete(obj, set_y_anim);
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, obj);
    lv_anim_set_exec_cb(&anim, set_x_anim);
    lv_anim_set_values(&anim, lv_obj_get_x(obj), x);
    lv_anim_set_duration(&anim, ms);
    lv_anim_set_path_cb(&anim, lv_anim_path_ease_out);
    lv_anim_start(&anim);
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, obj);
    lv_anim_set_exec_cb(&anim, set_y_anim);
    lv_anim_set_values(&anim, lv_obj_get_y(obj), y);
    lv_anim_set_duration(&anim, ms);
    lv_anim_set_path_cb(&anim, lv_anim_path_ease_out);
    lv_anim_start(&anim);
}


const char *app_chinese_name(passport_app_id_t id) {
    // 2026-09-13 修复(D1):名称原本在 launcher 里硬编码一份、在 passport_app_t
    // 里又各写一份,两边悄悄跑偏(注册表"城市收音机" vs 抽屉"收音机",
    // "随身 AI 语音" vs "AI语音")。改成**以注册表为唯一来源**,只有没注册进
    // 注册表的内置页(配网/设置)才走兜底表。
    const passport_app_t *app = app_registry_get_by_id(id);
    if (app != nullptr && app->name != nullptr && app->name[0] != '\0') {
        return app->name;
    }
    switch (id) {
        case APP_ID_WIFI: return "无线网络";
        case APP_ID_SETTINGS: return "设置";
        default: return "";
    }
}

// One line-icon vocabulary: a 17x17 grid of 2px cells drawn in the app color.
constexpr int kGlyphCells = 17;
constexpr int kGlyphCell = 2;
constexpr int kGlyphOriginX = (kTileW - kGlyphCells * kGlyphCell) / 2;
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

// 图标画进磁贴自身；每个磁贴只多一个 label，不创建额外对象。
void draw_tile_icon(lv_event_t *event) {
    auto *obj = static_cast<lv_obj_t *>(lv_event_get_target(event));
    const size_t index = reinterpret_cast<uintptr_t>(lv_obj_get_user_data(obj));
    if (index >= s_tile_count) return;
    const IconGlyph *glyph = nullptr;
    for (const IconGlyph &g : kIconGlyphs) {
        if (g.id == s_tile_ids[index]) {
            glyph = &g;
            break;
        }
    }
    if (!glyph) return;
    pixel_scene::Ink ink(event);
    for (int y = 0; y < kGlyphCells; ++y) {
        const char *row = glyph->rows[y];
        for (int x = 0; x < kGlyphCells;) {
            if (row[x] != '#') {
                ++x;
                continue;
            }
            const int start = x;
            while (x < kGlyphCells && row[x] == '#') ++x;
            ink.box(kGlyphOriginX + start * kGlyphCell, kGlyphOriginY + y * kGlyphCell,
                    (x - start) * kGlyphCell, kGlyphCell, s_tile_colors[index]);
        }
    }
}

void slide_page(size_t page, bool animate) {
    if (!s_grid) return;
    const int target = -static_cast<int>(page) * kPageWidth;
    lv_anim_delete(s_grid, set_x_anim);
    if (!animate) {
        lv_obj_set_x(s_grid, target);
        return;
    }
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, s_grid);
    lv_anim_set_exec_cb(&anim, set_x_anim);
    lv_anim_set_values(&anim, lv_obj_get_x(s_grid), target);
    lv_anim_set_duration(&anim, 220);
    lv_anim_set_path_cb(&anim, lv_anim_path_ease_out);
    lv_anim_start(&anim);
}

void update_selection(bool animate) {
    if (!s_tile_count) return;
    s_selected_index %= s_tile_count;
    const size_t page = s_selected_index / kPageSize;
    const size_t slot = s_selected_index % kPageSize;
    const int frame_x = static_cast<int>(page) * kPageWidth + kGridX +
                        static_cast<int>(slot % kCols) * kTileStepX;
    const int frame_y = static_cast<int>(slot / kCols) * kTileStepY;
    const bool page_changed = page != s_page;
    s_page = page;
    if (page_changed) {
        // 翻页时选中框直接落在新页，跟随整页一起滑入。
        lv_anim_delete(s_frame, set_x_anim);
        lv_anim_delete(s_frame, set_y_anim);
        lv_obj_set_pos(s_frame, frame_x, frame_y);
        slide_page(page, animate);
    } else if (animate) {
        animate_xy(s_frame, frame_x, frame_y, 150);
    } else {
        lv_anim_delete(s_frame, set_x_anim);
        lv_anim_delete(s_frame, set_y_anim);
        lv_obj_set_pos(s_frame, frame_x, frame_y);
        slide_page(page, false);
    }
    for (size_t i = 0; i < s_tile_count; ++i) {
        if (s_tile_labels[i])
            ui_pixel_text_color(s_tile_labels[i], i == s_selected_index ? UI_TEXT : UI_TEXT_DIM);
    }
    char text[16];
    const size_t pages = (s_tile_count + kPageSize - 1) / kPageSize;
    std::snprintf(text, sizeof(text), "%u / %u", static_cast<unsigned>(page + 1),
                  static_cast<unsigned>(pages));
    ui_pixel_label_set_text(s_page_label, text);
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
    s_page_label = ui_pixel_label(s_screen, "", &lv_font_montserrat_14, UI_TEXT_DIM);
    ui_pixel_status_text_align(s_page_label, 176, 52, LV_TEXT_ALIGN_RIGHT);

    s_tile_count = app_registry_get_count();
    if (s_tile_count > kMaxTiles) s_tile_count = kMaxTiles;
    const size_t pages = s_tile_count ? (s_tile_count + kPageSize - 1) / kPageSize : 1;

    s_grid = lv_obj_create(s_screen);
    lv_obj_remove_style_all(s_grid);
    lv_obj_set_pos(s_grid, 0, kGridY);
    lv_obj_set_size(s_grid, static_cast<int>(pages) * kPageWidth, kRows * kTileStepY);
    lv_obj_remove_flag(s_grid, LV_OBJ_FLAG_SCROLLABLE);

    s_frame = lv_obj_create(s_grid);
    lv_obj_remove_style_all(s_frame);
    lv_obj_set_size(s_frame, kTileW, kTileH);
    lv_obj_remove_flag(s_frame, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(s_frame, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_frame, 1, 0);
    lv_obj_set_style_border_color(s_frame, lv_color_hex(UI_ACCENT), 0);
    lv_obj_set_style_radius(s_frame, ui_theme_is_studio() ? 10 : 0, 0);

    for (size_t i = 0; i < s_tile_count; ++i) {
        const passport_app_t *app = app_registry_get_by_index(i);
        if (!app) break;
        s_tile_ids[i] = app->id;
        s_tile_colors[i] = icon_color(app->id);
        const size_t page = i / kPageSize;
        const size_t slot = i % kPageSize;
        lv_obj_t *tile = lv_obj_create(s_grid);
        lv_obj_remove_style_all(tile);
        lv_obj_set_size(tile, kTileW, kTileH);
        lv_obj_set_pos(tile, static_cast<int>(page) * kPageWidth + kGridX +
                                 static_cast<int>(slot % kCols) * kTileStepX,
                       static_cast<int>(slot / kCols) * kTileStepY);
        lv_obj_remove_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_user_data(tile, reinterpret_cast<void *>(static_cast<uintptr_t>(i)));
        lv_obj_add_event_cb(tile, draw_tile_icon, LV_EVENT_DRAW_MAIN, nullptr);
        s_tile_labels[i] = ui_pixel_label(tile, short_name(app->id), &buddy_font_16,
                                          UI_TEXT_DIM);
        lv_obj_set_pos(s_tile_labels[i], 0, 33);
        lv_obj_set_size(s_tile_labels[i], kTileW, 20);
        lv_obj_set_style_text_align(s_tile_labels[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(s_tile_labels[i], LV_LABEL_LONG_DOT);
    }

    ui_pixel_footer(s_screen, "上下选择 · 确定打开", "长按确定返回首页", &buddy_font_16);

    s_page = 0;
    update_selection(false);
    launcher_ui_update_status();
    lv_scr_load(s_screen);
    bsp_lvgl_unlock();
    ESP_LOGI(TAG, "Launcher grid initialized, %u apps", (unsigned)s_tile_count);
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
    s_grid = nullptr;
    s_frame = nullptr;
    s_clock = nullptr;
    s_page_label = nullptr;
    s_tile_count = 0;
    s_page = 0;
    for (size_t i = 0; i < kMaxTiles; ++i) s_tile_labels[i] = nullptr;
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
