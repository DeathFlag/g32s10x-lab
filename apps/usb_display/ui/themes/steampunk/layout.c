#define HUB_THEME_PROVIDER steampunk_
#include "ui/hub_theme.h"
#include "layout.h"
#include <string.h>
#include "assets/steam_layout.inc"

const steam_layout_t *steam_layout(const hub_ui_t *s) { return &layouts[s->rotation & 1]; }
const hub_button_t *steam_home_buttons(const hub_ui_t *s) { return buttons[s->rotation & 1]; }
void hub_theme_settings_rect(const hub_ui_t *s, hub_rect_t *r) { *r = steam_layout(s)->modal; }
void hub_theme_slider_rect(const hub_ui_t *s, bool volume, hub_rect_t *r)
{
    *r = steam_layout(s)->tracks[volume ? 0 : 1];
}

int hub_theme_buttons(const hub_ui_t *s, hub_button_t out[16])
{
    if (s->settings) {
        const steam_layout_t *l = steam_layout(s);
        hub_rect_t close = l->close, mute = l->options[2], orb = l->options[1];
#if !HUB_THEME_BUNDLE
        orb.x = mute.x;
        orb.w = mute.w;
#endif
        out[0] = (hub_button_t){close.x, close.y, close.w, close.h, HUB_SETTINGS_CLOSE, "关闭"};
        out[1] = (hub_button_t){mute.x, mute.y, mute.w, mute.h, HUB_MUTE, "静音"};
        out[2] = (hub_button_t){orb.x, orb.y, orb.w, orb.h, HUB_ORB_TOGGLE, "悬浮球"};
#if HUB_THEME_BUNDLE
        hub_rect_t sw = l->options[0];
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
