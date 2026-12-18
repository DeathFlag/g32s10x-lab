#define HUB_THEME_PROVIDER steampunk_
#include "ui/hub_theme.h"
#include "layout.h"
#include "materials.h"
#include <string.h>

/* Calibrated to the photographed AETHER 2.1 chassis, chronometer arbor,
 * torn top-left gear cavity, and bottom-right flywheel/crank window. */
static const steam_layout_t layouts[2] = {
    {
        .clock_x = 239, .clock_y = 234, .clock_r = 190,
        .aperture = {190, 299, 101, 63},
        .mechanism = {14, 32, 64, 80},
        .crank = {385, 805, 68, 28},
        .gauges = {28, 456, 424, 34},
        .footer_y = HUB_THEME_BUNDLE ? 788 : 782,
        .gauge_x = {101, 240, 379}
    },{
        .clock_x = 212, .clock_y = 151, .clock_r = 141,
        .aperture = {174, 195, 75, 48},
        .mechanism = {9, 22, 64, 80},
        .crank = {754, 440, 68, 28},
        .gauges = {423, HUB_THEME_BUNDLE ? 118 : 148, 400, 34},
        .title_x = 613, .title_y = 69,
        .footer_y = 420,
        .gauge_x = {478, 620, 752}
    }
};

static const hub_button_t buttons[2][STEAM_BUTTONS] = {
    {
        {25, 519, 89, 50, HUB_PREV, "上一首"},
        {128, 519, 225, 50, HUB_PLAY, "播放暂停"},
        {366, 519, 89, 50, HUB_NEXT, "下一首"},
        {26, 586, 99, 52, HUB_FILES, "文件管理"},
        {137, 586, 98, 52, HUB_NOTES, "记事本"},
        {247, 586, 98, 52, HUB_CALC, "计算器"},
        {357, 586, 98, 52, HUB_MUSIC, "音乐空间"},
        {27, 657, 231, 57, HUB_SETTINGS, "副屏设置"},
        {273, 657, 181, 57, HUB_RETURN, "返回投屏"},
#if HUB_THEME_BUNDLE
        {112, 728, 256, 42, HUB_THEME_SWITCH, "ANCHOR"}
#endif
    },{
        {422, 246, 90, 49, HUB_PREV, "上一首"},
        {522, 246, 199, 49, HUB_PLAY, "播放暂停"},
        {732, 246, 94, 49, HUB_NEXT, "下一首"},
        {421, 316, 102, 60, HUB_FILES, "文件管理"},
        {529, 316, 99, 60, HUB_NOTES, "记事本"},
        {631, 316, 93, 60, HUB_CALC, "计算器"},
        {733, 316, 94, 60, HUB_MUSIC, "音乐空间"},
        {29, 316, 197, 60, HUB_SETTINGS, "副屏设置"},
        {240, 316, 165, 60, HUB_RETURN, "返回投屏"},
#if HUB_THEME_BUNDLE
        {506, 174, 234, 46, HUB_THEME_SWITCH, "ANCHOR"}
#endif
    }
};

/* Exact geometry of the photographed THE REGULATOR brass modal plates. */
static const hub_rect_t modals[2] = {{32, 166, 416, 526}, {147, 50, 560, 380}};
static const hub_rect_t sliders[2][2] = {
    {{137, 294, 68, 221}, {277, 294, 69, 221}},
    {{297, 142, 80, 146}, {478, 142, 78, 146}}
};

const steam_layout_t *steam_layout(const hub_ui_t *s) { return &layouts[s->rotation & 1]; }
const hub_button_t *steam_home_buttons(const hub_ui_t *s) { return buttons[s->rotation & 1]; }
void hub_theme_settings_rect(const hub_ui_t *s, hub_rect_t *r) { *r = modals[s->rotation & 1]; }
void hub_theme_slider_rect(const hub_ui_t *s, bool volume, hub_rect_t *r)
{
    *r = sliders[s->rotation & 1][volume ? 0 : 1];
}

hub_rect_t steam_close_rect(const hub_ui_t *s)
{
    hub_rect_t p = modals[s->rotation & 1];
    return (hub_rect_t){p.x + p.w - 67, p.y + 14, 44, 44};
}

hub_rect_t steam_mute_rect(const hub_ui_t *s)
{
    return (s->rotation & 1) ? (hub_rect_t){222, 362, 407, 41}
                             : (hub_rect_t){68, 618, 344, 42};
}

hub_rect_t steam_segment(const hub_ui_t *s, bool current)
{
    (void)current;
    return (s->rotation & 1) ? (hub_rect_t){222, 102, 196, 28}
                             : (hub_rect_t){68, 588, 166, 26};
}

hub_rect_t steam_orb_rect(const hub_ui_t *s)
{
    return (s->rotation & 1) ? (hub_rect_t){433, 102, 196, 28}
                             : (hub_rect_t){246, 588, 166, 26};
}

int hub_theme_buttons(const hub_ui_t *s, hub_button_t out[16])
{
    if (s->settings) {
        hub_rect_t close = steam_close_rect(s), mute = steam_mute_rect(s), orb = steam_orb_rect(s);
        out[0] = (hub_button_t){close.x, close.y, close.w, close.h, HUB_SETTINGS_CLOSE, "关闭"};
        out[1] = (hub_button_t){mute.x, mute.y, mute.w, mute.h, HUB_MUTE, "静音"};
        out[2] = (hub_button_t){orb.x, orb.y, orb.w, orb.h, HUB_ORB_TOGGLE, "浮球"};
#if HUB_THEME_BUNDLE
        hub_rect_t sw = steam_segment(s, false);
        out[3] = (hub_button_t){sw.x, sw.y, sw.w, sw.h, HUB_THEME_SWITCH, "ANCHOR"};
#endif
        return 3 + HUB_THEME_BUNDLE;
    }
    memcpy(out, steam_home_buttons(s), sizeof(buttons[0]));
    return STEAM_BUTTONS;
}

bool steam_clip(hub_canvas_t *c, hub_rect_t r)
{
    if (c->x0 < r.x) c->x0 = r.x;
    if (c->y0 < r.y) c->y0 = r.y;
    if (c->x1 > r.x + r.w) c->x1 = r.x + r.w;
    if (c->y1 > r.y + r.h) c->y1 = r.y + r.h;
    return c->x0 < c->x1 && c->y0 < c->y1;
}

void steam_chinese(hub_canvas_t *c, int cx, int cy, const char *label, uint32_t color)
{
    int width = (int)(strlen(label) / 3) * 20;
    int left = cx - width / 2, top = cy - 10;
    if (left >= c->x1 || left + width <= c->x0 || top >= c->y1 || top + 20 <= c->y0) return;
    const hub_ui_t glyph_ui = {.panel_w = 22, .panel_h = 22, .brightness = 100};
    uint16_t mask[22 * 22];
    hub_canvas_t glyph = {&glyph_ui, mask, 22, 22, 0, 0, 22, 22, 256};
    uint16_t ink = hub_color(c->s, color);
    steam_map_t map = steam_map(c);
    while (*label) {
        char character[] = {label[0], label[1], label[2], 0};
        label += 3;
        if (left < c->x1 && left + 20 > c->x0) {
            memset(mask, 0, sizeof(mask));
            hub_chinese(&glyph, 0, 0, character, 0xffffff);
            for (int y = hub_clampi(c->y0 - top, 0, 20); y < 20 && top + y < c->y1; y++) {
                int sy = y * 22 / 20, fy = y % 10;
                for (int x = hub_clampi(c->x0 - left, 0, 20); x < 20 && left + x < c->x1; x++) {
                    int sx = x * 22 / 20, fx = x % 10, i = sy * 22 + sx;
                    unsigned a = (unsigned)((mask[i] != 0) * (10 - fx) * (10 - fy) +
                        (mask[i + 1] != 0) * (1 + fx) * (10 - fy) +
                        (mask[i + 22] != 0) * (10 - fx) * (1 + fy) +
                        (mask[i + 23] != 0) * (1 + fx) * (1 + fy));
                    if (a) steam_put(c, &map, left + x, top + y, ink, (a * 256U + 60U) / 121U);
                }
            }
        }
        left += 20;
    }
}
