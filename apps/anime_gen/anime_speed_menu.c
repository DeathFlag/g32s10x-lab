#include "anime_speed.h"
#include "lvgl.h"
#include <stdio.h>

LV_FONT_DECLARE(lv_font_chat_sc_16);

/* All state here belongs to the display thread. Rebuild the list only after
 * LVGL returns from the event that selected a tab or an option. */
static lv_obj_t *panel;
static unsigned current,native_size,shown_assets;
static AnimeSpeedGroup section;
static int dirty,closing;
static unsigned (*read_assets)(void);
static void (*apply_speed)(unsigned);

static lv_obj_t *label(lv_obj_t *parent,const char *text)
{
    lv_obj_t *l=lv_label_create(parent);
    lv_obj_set_style_text_font(l,&lv_font_chat_sc_16,0);
    lv_label_set_text(l,text);
    return l;
}

static lv_obj_t *action(lv_obj_t *parent,const char *text,int width,int height,
                        int selected,lv_event_cb_t callback,unsigned value,int left)
{
    lv_obj_t *b=lv_button_create(parent);
    lv_obj_set_size(b,width,height);
    lv_obj_set_style_shadow_width(b,0,0);
    lv_obj_set_style_radius(b,6,0);
    lv_obj_set_style_pad_all(b,0,0);
    lv_obj_set_style_bg_color(b,lv_color_hex(selected?0x915525:0x35444e),0);
    lv_obj_set_style_text_color(b,lv_color_hex(0xf3f1eb),0);
    lv_obj_add_event_cb(b,callback,LV_EVENT_CLICKED,(void *)(uintptr_t)value);
    lv_obj_t *l=label(b,text);
    if(left)lv_obj_align(l,LV_ALIGN_LEFT_MID,12,0);else lv_obj_center(l);
    return b;
}

static lv_obj_t *bar(int top,int gap)
{
    lv_obj_t *r=lv_obj_create(panel);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r,LV_PCT(95),43);
    lv_obj_align(r,LV_ALIGN_TOP_MID,0,top);
    lv_obj_set_flex_flow(r,LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(r,gap,0);
    lv_obj_remove_flag(r,LV_OBJ_FLAG_SCROLLABLE);
    return r;
}

static void back(lv_event_t *e){(void)e;closing=1;}
static void choose_group(lv_event_t *e)
{
    section=(AnimeSpeedGroup)(uintptr_t)lv_event_get_user_data(e);
    dirty=1;
}
static void choose_size(lv_event_t *e)
{
    native_size=(unsigned)(uintptr_t)lv_event_get_user_data(e);
    dirty=1;
}
static void choose_option(lv_event_t *e)
{
    unsigned i=(unsigned)(uintptr_t)lv_event_get_user_data(e);
    if(i>=anime_speed_count || anime_speed_missing(anime_speeds+i,read_assets())){dirty=1;return;}
    apply_speed(i);
    closing=1;
}

static void render(void)
{
    lv_obj_clean(panel);
    lv_obj_align(label(panel,"速度档位"),LV_ALIGN_TOP_LEFT,15,13);
    lv_obj_align(action(panel,"返回",76,36,0,back,0,0),LV_ALIGN_TOP_RIGHT,-13,5);
    int anima=section!=SPEED_SOTE && section!=SPEED_SDXS;
    lv_obj_t *r=bar(50,6);
    action(r,"SoteMix",137,41,section==SPEED_SOTE,choose_group,SPEED_SOTE,0);
    action(r,"Anima-Turbo",157,41,anima,choose_group,anima?section:SPEED_QUICK,0);
    action(r,"SDXS Anime",143,41,section==SPEED_SDXS,choose_group,SPEED_SDXS,0);
    int y=100;
    if(anima){
        r=bar(y,6);
        action(r,"快画",145,39,section==SPEED_QUICK,choose_group,SPEED_QUICK,0);
        action(r,"混合采样",145,39,section==SPEED_MIXED,choose_group,SPEED_MIXED,0);
        action(r,"原生尺寸",145,39,section==SPEED_NATIVE,choose_group,SPEED_NATIVE,0);
        y+=47;
        if(section==SPEED_NATIVE){
            static const unsigned sizes[]={128,256,320,384,448,512,768,1024};
            r=bar(y,4);
            for(unsigned i=0;i<sizeof(sizes)/sizeof(sizes[0]);i++){
                char pixels[8];snprintf(pixels,sizeof(pixels),"%u",sizes[i]);
                action(r,pixels,52,36,sizes[i]==native_size,choose_size,sizes[i],0);
            }
            y+=44;
        }
    }
    lv_obj_t *hint=label(panel,"约为实板参考，估为推算。重复提示词可能更快。");
    lv_obj_set_style_text_color(hint,lv_color_hex(0xbac6cc),0);
    lv_obj_align(hint,LV_ALIGN_TOP_LEFT,14,y);
    y+=31;
    lv_obj_t *list=lv_obj_create(panel);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list,LV_PCT(95),lv_display_get_vertical_resolution(NULL)-y-12);
    lv_obj_align(list,LV_ALIGN_TOP_MID,0,y);
    lv_obj_set_flex_flow(list,LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list,5,0);
    lv_obj_set_scroll_dir(list,LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list,LV_SCROLLBAR_MODE_AUTO);
    for(unsigned i=0;i<anime_speed_count;i++){
        const AnimeSpeedPreset *p=anime_speeds+i;
        if(p->group!=section || (section==SPEED_NATIVE && p->size!=native_size))continue;
        char name[156],line[192];
        anime_speed_label(p,name,sizeof(name));
        const char *missing=anime_speed_missing(p,shown_assets);
        if(missing)snprintf(line,sizeof(line),"%s\n%s",missing,name);
        else snprintf(line,sizeof(line),"%s%s",i==current?"已选  ":"",name);
        lv_obj_t *b=action(list,line,LV_PCT(98),missing?63:46,i==current,choose_option,i,1);
        if(missing)lv_obj_add_state(b,LV_STATE_DISABLED);
    }
}

void anime_speed_menu_open(unsigned selected,unsigned (*available)(void),void (*select)(unsigned))
{
    if(panel || selected>=anime_speed_count)return;
    current=selected;section=(AnimeSpeedGroup)anime_speeds[selected].group;
    native_size=section==SPEED_NATIVE?anime_speeds[selected].size:512;
    read_assets=available;apply_speed=select;
    panel=lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel,LV_PCT(100),LV_PCT(100));
    lv_obj_align(panel,LV_ALIGN_TOP_LEFT,0,0);
    lv_obj_remove_flag(panel,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(panel,LV_OPA_COVER,0);
    lv_obj_set_style_bg_color(panel,lv_color_hex(0x181d22),0);
    lv_obj_set_style_text_color(panel,lv_color_hex(0xe5e3dd),0);
    dirty=1;closing=0;
    anime_speed_menu_update();
}

void anime_speed_menu_update(void)
{
    if(!panel)return;
    if(closing){lv_obj_delete(panel);panel=NULL;return;}
    unsigned assets=read_assets();
    if(!dirty && assets==shown_assets)return;
    dirty=0;shown_assets=assets;
    render();
}
