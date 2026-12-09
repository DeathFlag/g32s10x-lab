#ifndef HUB_THEME_H
#define HUB_THEME_H
#include "core/hub_draw.h"
#include "hub_theme_config.h"
/* One statically linked implementation. Themes do not own scanout, USB,
 * shared state mutation, framebuffer allocation, or hardware callbacks.
 * Ball footprint is deliberately shared: radius 25, safe margin 29.
 * Rendering is RX-owner only; actions always use the common HUB_* IDs. */
typedef struct {
    const char *id,*version;
    uint32_t background;
    uint16_t transition_ms; /* Nonzero, <= 1000. Shared cubic easing. */
    bool home_glass,settings_glass;
} hub_theme_info_t;
extern const hub_theme_info_t hub_theme;
void hub_theme_settings_rect(const hub_ui_t*,hub_rect_t*);
void hub_theme_slider_rect(const hub_ui_t*,bool,hub_rect_t*);
int hub_theme_buttons(const hub_ui_t*,hub_button_t out[16]);
void hub_theme_render(const hub_ui_t*,uint16_t*,uint32_t,const uint16_t*,hub_settings_cache_t*);
bool hub_theme_prepare_glass(const hub_ui_t*,const uint16_t*,uint16_t*);
/* Optional interactive theme hooks (weak no-op defaults in hub_ui.c). */
void hub_theme_start(void);
void hub_theme_stop(void);
bool hub_theme_touch(const hub_ui_t*,bool down,int x,int y,uint32_t now);
bool hub_theme_needs_redraw(void);
bool hub_theme_touch_redraw(void);
/* A fully opened opaque page replaces every pixel without video material. */
bool hub_theme_is_opaque(void);
bool hub_theme_can_skip_idle(void);
void hub_theme_on_present(uint32_t submit_us);
void hub_theme_print_status(void);
int  hub_theme_shell_cmd(int argc,char *argv[]);
#endif
