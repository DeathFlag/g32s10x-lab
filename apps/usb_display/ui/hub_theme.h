#ifndef HUB_THEME_H
#define HUB_THEME_H
#include "core/hub_draw.h"
#include "core/hub_render.h"
#include "hub_theme_config.h"

/* Themes render on the media worker and share the HUB_* action IDs.
 * Scanout, USB, UI state and buffer ownership stay in the adapter. */
typedef struct {
    const char *id,*version;
    uint32_t background;
    uint16_t transition_ms; /* Nonzero, <= 1000. Shared cubic easing. */
    bool home_glass,settings_glass,home_spectrum;
    bool static_settings;
} hub_theme_info_t;

#if HUB_THEME_BUNDLE
typedef struct {
    const hub_theme_info_t *info;
    void (*settings_rect)(const hub_ui_t*,hub_rect_t*);
    void (*slider_rect)(const hub_ui_t*,bool,hub_rect_t*);
    int (*buttons)(const hub_ui_t*,hub_button_t[16]);
    void (*render)(const hub_ui_t*,uint16_t*,uint32_t,const uint16_t*,hub_settings_cache_t*);
    bool (*render_retained)(const hub_ui_t*,uint16_t*,uint32_t,const uint16_t*,hub_retained_frame_t*);
    unsigned (*frame_period)(const hub_ui_t*,uint32_t);
    bool (*prepare_glass)(const hub_ui_t*,const uint16_t*,uint16_t*);
    uint32_t (*ball_color)(int,int,int);
    void (*start)(void);
    void (*stop)(void);
    bool (*is_opaque)(void);
    bool (*can_skip_idle)(void);
    bool (*has_live_motion)(void);
    void (*print_status)(void);
} hub_theme_ops_t;

extern const hub_theme_ops_t steampunk_ops,endfield_ops;
#define HUB_DEFAULT_THEME (&endfield_ops)

#ifdef HUB_THEME_PROVIDER
/* Only provider sources use namespaced symbols. Single-theme builds keep
 * the direct-call API and don't need even a one-entry dispatch table. */
#define HUB_THEME_JOIN_(a,b) a##b
#define HUB_THEME_JOIN(a,b) HUB_THEME_JOIN_(a,b)
#define HUB_THEME_FN(name) HUB_THEME_JOIN(HUB_THEME_PROVIDER,name)
#define hub_theme HUB_THEME_FN(info)
#define hub_theme_settings_rect HUB_THEME_FN(settings_rect)
#define hub_theme_slider_rect HUB_THEME_FN(slider_rect)
#define hub_theme_buttons HUB_THEME_FN(buttons)
#define hub_theme_render HUB_THEME_FN(render)
#define hub_theme_render_retained HUB_THEME_FN(render_retained)
#define hub_theme_frame_period HUB_THEME_FN(frame_period)
#define hub_theme_prepare_glass HUB_THEME_FN(prepare_glass)
#define hub_theme_start HUB_THEME_FN(start)
#define hub_theme_stop HUB_THEME_FN(stop)
#define hub_theme_is_opaque HUB_THEME_FN(is_opaque)
#define hub_theme_can_skip_idle HUB_THEME_FN(can_skip_idle)
#define hub_theme_has_live_motion HUB_THEME_FN(has_live_motion)
#define hub_theme_print_status HUB_THEME_FN(print_status)
#else
/* Selection is published by the media worker under the UI critical section. */
extern const hub_theme_ops_t *hub_theme_active;
const hub_theme_ops_t *hub_theme_find(const char *id);
void hub_theme_select(const hub_theme_ops_t *next);
#define hub_theme                   (*hub_theme_active->info)
#define hub_theme_settings_rect     (hub_theme_active->settings_rect)
#define hub_theme_slider_rect       (hub_theme_active->slider_rect)
#define hub_theme_buttons           (hub_theme_active->buttons)
#define hub_theme_render            (hub_theme_active->render)
#define hub_theme_render_retained   (hub_theme_active->render_retained)
#define hub_theme_frame_period      (hub_theme_active->frame_period)
#define hub_theme_prepare_glass     (hub_theme_active->prepare_glass)
#define hub_theme_ball_color        (hub_theme_active->ball_color)
#define hub_theme_start             (hub_theme_active->start)
#define hub_theme_stop              (hub_theme_active->stop)
#define hub_theme_is_opaque         (hub_theme_active->is_opaque)
#define hub_theme_can_skip_idle     (hub_theme_active->can_skip_idle)
#define hub_theme_has_live_motion   (hub_theme_active->has_live_motion)
static inline void hub_theme_print_status(void)
{
    const hub_theme_ops_t *theme=hub_theme_active;
    if(theme->print_status)theme->print_status();
}
#endif
#endif

#if !HUB_THEME_BUNDLE || defined(HUB_THEME_PROVIDER)
extern const hub_theme_info_t hub_theme;
void hub_theme_settings_rect(const hub_ui_t*,hub_rect_t*);
void hub_theme_slider_rect(const hub_ui_t*,bool,hub_rect_t*);
int hub_theme_buttons(const hub_ui_t*,hub_button_t out[16]);
void hub_theme_render(const hub_ui_t*,uint16_t*,uint32_t,const uint16_t*,hub_settings_cache_t*);
bool hub_theme_render_retained(const hub_ui_t*,uint16_t*,uint32_t,const uint16_t*,hub_retained_frame_t*);
unsigned hub_theme_frame_period(const hub_ui_t*,uint32_t);
bool hub_theme_prepare_glass(const hub_ui_t*,const uint16_t*,uint16_t*);
void hub_theme_start(void);
void hub_theme_stop(void);
bool hub_theme_is_opaque(void);
bool hub_theme_can_skip_idle(void);
bool hub_theme_has_live_motion(void);
void hub_theme_print_status(void);
#endif

/* Interactive hooks are used by the single-theme handheld_rt build.
 * The bundle uses the same no-op hooks as the two original themes. */
bool hub_theme_touch(const hub_ui_t*,bool down,int x,int y,uint32_t now);
bool hub_theme_needs_redraw(void);
bool hub_theme_touch_redraw(void);
void hub_theme_on_present(uint32_t submit_us);
int  hub_theme_shell_cmd(int argc,char *argv[]);
#endif
