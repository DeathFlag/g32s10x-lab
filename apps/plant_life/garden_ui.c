#include "garden_ui.h"
#include "garden_board.h"
#include "lvgl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

LV_FONT_DECLARE(lv_font_chat_sc_16);

enum {
    C_BG=0x09111b, C_CARD=0x14242f, C_MODAL=0x101d27, C_EDGE=0x29424a,
    C_TEXT=0xe5f2ee, C_MUTED=0x99b0ae, C_MINT=0x8de4bf, C_AMBER=0xefc98b,
    C_GREEN=0x21584c, C_ALERT=0xef9b81
};
enum { PAGE_SEEDS, PAGE_MARKET, PAGE_LIGHT, PAGE_STORAGE, PAGE_PERF, PAGE_COUNT };
enum { ACTION_CAPACITY=32, SHOWCASE_Y=(GARDEN_HEIGHT-HABITAT_H)/2 };

static garden_ui_state_t *current;
static garden_action_t queue[ACTION_CAPACITY];
static unsigned action_head, action_count;

static lv_obj_t *scene, *date_text, *funds_text, *headline_order, *validation_text;
static lv_obj_t *view_buttons[GARDEN_VIEW_COUNT], *pot_buttons[WORLD_MAX_POTS], *pot_text[WORLD_MAX_POTS];
static lv_obj_t *mini_leaf[WORLD_MAX_POTS],*mini_stem[WORLD_MAX_POTS],*mini_pot[WORLD_MAX_POTS];
static lv_obj_t *condition, *plant_status, *water_text, *light_text, *scene_button, *scene_button_text;
static lv_obj_t *plant_control, *plant_control_text, *time_pause_text, *time_speed_text;
static lv_obj_t *care_actions, *life_actions, *life_paint_text, *life_pause_text, *life_mode_text;
static lv_obj_t *life_grid_text, *life_speed_text, *life_rule_text;
static lv_obj_t *hud, *hud_text, *modal, *pages[PAGE_COUNT], *tabs[PAGE_COUNT];
static lv_obj_t *confirm_box, *confirm_text, *menu_notice;
static lv_obj_t *seed_info[PLANT_CROP_COUNT], *seed_buy[PLANT_CROP_COUNT], *seed_sow[PLANT_CROP_COUNT];
static lv_obj_t *order_text[WORLD_MAX_ORDERS], *order_ship[WORLD_MAX_ORDERS], *stock_text, *stock_sell;
static lv_obj_t *env_text, *soil_select[PLANT_SOIL_COUNT], *drainage, *expand, *expand_text, *rescue;
static lv_obj_t *storage_text, *stats_text, *hud_toggle_text;
static unsigned page;
static garden_action_kind_t confirm_action;

static lv_image_dsc_t scene_image;
static lv_obj_t *garden_screen,*showcase_screen,*showcase_scene,*showcase_surround,*showcase_controls;
static lv_image_dsc_t showcase_surround_image;
static lv_image_dsc_t showcase_baked_image;
static uint16_t showcase_room[GARDEN_WIDTH*GARDEN_HEIGHT];
static unsigned showcase_room_light=UINT16_MAX;
static lv_obj_t *showcase_turn_text,*showcase_speed_text,*showcase_pattern_text;
static uint32_t showcase_control_touched;
static habitat_view_t pose;
static struct {
    habitat_view_t from,target;
    uint32_t start,duration,last;
    uint8_t pot;
    int ready;
} growth;
static int pose_ready, dirty, orbit, erase;
static int16_t yaw=-18;
static uint8_t inspection_zoom=100;
static lv_point_t stroke_point;
static uint32_t stroke_us, last_bake_us;

uint32_t garden_ui_bake_us(void) { return last_bake_us; }

static void emit(garden_action_kind_t kind, unsigned a, unsigned b)
{
    if (action_count == ACTION_CAPACITY) return;
    queue[(action_head + action_count) % ACTION_CAPACITY] =
        (garden_action_t){kind, (uint8_t)a, (uint8_t)b};
    action_count++;
}

int garden_ui_take_action(garden_action_t *out)
{
    if (!action_count) return 0;
    *out = queue[action_head];
    action_head = (action_head + 1U) % ACTION_CAPACITY;
    action_count--;
    return 1;
}

static void text(lv_obj_t *obj, const char *caption)
{
    if (strcmp(lv_label_get_text(obj), caption)) lv_label_set_text(obj, caption);
}

static void hide(lv_obj_t *obj, int hidden)
{
    if (hidden) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

static void enable(lv_obj_t *obj, int enabled)
{
    if (enabled) lv_obj_remove_state(obj, LV_STATE_DISABLED);
    else lv_obj_add_state(obj, LV_STATE_DISABLED);
}

static void selected(lv_obj_t *obj, int active)
{
    if (active) lv_obj_add_state(obj, LV_STATE_CHECKED);
    else lv_obj_remove_state(obj, LV_STATE_CHECKED);
}

static lv_obj_t *label(lv_obj_t *parent, const char *caption, int x, int y, uint32_t color)
{
    lv_obj_t *obj=lv_label_create(parent);
    lv_obj_set_pos(obj,x,y);
    lv_obj_set_style_text_font(obj,&lv_font_chat_sc_16,0);
    lv_obj_set_style_text_color(obj,lv_color_hex(color),0);
    lv_label_set_text(obj,caption);
    return obj;
}

static lv_obj_t *panel(lv_obj_t *parent, int x, int y, int width, int height, uint32_t color)
{
    lv_obj_t *obj=lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_size(obj,width,height);
    lv_obj_set_pos(obj,x,y);
    lv_obj_remove_flag(obj,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(obj,lv_color_hex(color),0);
    lv_obj_set_style_bg_opa(obj,LV_OPA_COVER,0);
    lv_obj_set_style_radius(obj,12,0);
    return obj;
}

static lv_obj_t *button(lv_obj_t *parent, const char *caption, int x, int y, int w, int h,
                        int primary, lv_event_cb_t cb, uintptr_t data, lv_obj_t **caption_out)
{
    lv_obj_t *obj=lv_button_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj,LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_obj_set_style_bg_opa(obj,LV_OPA_COVER,0);
    lv_obj_set_size(obj,w,h);
    lv_obj_set_pos(obj,x,y);
    lv_obj_set_style_radius(obj,10,0);
    lv_obj_set_style_pad_all(obj,0,0);
    lv_obj_set_style_shadow_width(obj,0,0);
    lv_obj_set_style_border_color(obj,lv_color_hex(primary?0x69b597:C_EDGE),0);
    lv_obj_set_style_border_width(obj,1,0);
    lv_obj_set_style_bg_color(obj,lv_color_hex(primary?C_GREEN:C_CARD),0);
    lv_obj_set_style_bg_color(obj,lv_color_hex(0x2c6960),LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(obj,lv_color_hex(0x355b56),LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(obj,lv_color_hex(0x121c22),LV_STATE_DISABLED);
    lv_obj_set_style_text_color(obj,lv_color_hex(0x738785),LV_STATE_DISABLED);
    lv_obj_t *name=label(obj,caption,0,0,primary?C_MINT:C_TEXT);
    lv_obj_center(name);
    lv_obj_add_event_cb(obj,cb,LV_EVENT_CLICKED,(void *)data);
    if (caption_out) *caption_out=name;
    return obj;
}

static uintptr_t action(garden_action_kind_t kind, unsigned arg)
{
    return (uintptr_t)kind | ((uintptr_t)arg << 8);
}

static void send_action(lv_event_t *event)
{
    uintptr_t data=(uintptr_t)lv_event_get_user_data(event);
    emit((garden_action_kind_t)(data & 255U),data >> 8,0);
}

static void show_page(unsigned index)
{
    garden_board_note_input();
    page=index;
    hide(modal,0);
    hide(confirm_box,1);
    for (unsigned i=0; i<PAGE_COUNT; i++) {
        hide(pages[i],i!=page);
        selected(tabs[i],i==page);
    }
}

static void open_page(lv_event_t *event) { show_page((unsigned)(uintptr_t)lv_event_get_user_data(event)); }

static void close_page(lv_event_t *event)
{
    (void)event;
    hide(modal,1);
    dirty=1;
    garden_board_note_input();
}

static void export_frame(lv_event_t *event)
{
    close_page(event);
    emit(GARDEN_ACT_EXPORT,0,0);
}

static void confirm(lv_event_t *event)
{
    confirm_action=(garden_action_kind_t)(uintptr_t)lv_event_get_user_data(event);
    text(confirm_text,confirm_action==GARDEN_ACT_RESET?"开始新游戏并保存？":"清理这盆现有植株？");
    hide(confirm_box,0);
    lv_obj_move_foreground(confirm_box);
}

static void finish_confirm(lv_event_t *event)
{
    if ((uintptr_t)lv_event_get_user_data(event)) emit(confirm_action,0,0);
    hide(confirm_box,1);
}

static void change_view(lv_event_t *event)
{
    orbit=0;
    inspection_zoom=100;
    emit(GARDEN_ACT_SET_VIEW,(unsigned)(uintptr_t)lv_event_get_user_data(event),0);
}

static void plant_event(lv_event_t *event)
{
    (void)event;
    if (!current->pot.crop) show_page(PAGE_SEEDS);
    else if (!current->pot.alive) emit(GARDEN_ACT_CLEAR_POT,0,0);
    else emit(GARDEN_ACT_HARVEST,0,0);
}

static void rotate(lv_event_t *event)
{
    (void)event;
    orbit=!orbit;
    inspection_zoom=orbit?121U:100U;
    dirty=1;
    garden_board_note_input();
    text(scene_button_text,orbit?"退出观察":"观察植株");
}

static void toggle_paint(lv_event_t *event)
{
    (void)event;
    erase=!erase;
    text(life_paint_text,erase?"擦除":"投放");
    garden_board_note_input();
}

static void stroke(lv_event_t *event)
{
    lv_indev_t *pointer=lv_indev_active();
    if (!pointer) return;
    lv_point_t p;
    lv_indev_get_point(pointer,&p);
    int first=lv_event_get_code(event)==LV_EVENT_PRESSED;
    uint32_t now=garden_board_us();
    if (orbit && current->view==GARDEN_VIEW_PLANT) {
        if (first) {
            stroke_point=p;
            stroke_us=now;
        } else if (now-stroke_us>=50000U) {
            const int dx=p.x-stroke_point.x,dy=p.y-stroke_point.y;
            if(abs(dx)+abs(dy)<4)return;
            if(abs(dx)>=abs(dy)){
                yaw=(int16_t)((yaw+dx)%360);
            }else{
                int zoom=inspection_zoom-dy/2;
                inspection_zoom=(uint8_t)(zoom<100?100:zoom>166?166:zoom);
            }
            stroke_point=p;
            stroke_us=now;
            dirty=1;
            garden_board_note_input();
        }
        return;
    }
    if (current->view==GARDEN_VIEW_LIFE) {
        if (!first && (now-stroke_us<44000U ||
            abs(p.x-stroke_point.x)+abs(p.y-stroke_point.y)<5)) return;
        uint16_t x,y;
        if (!habitat_touch_to_grid(p.x,p.y,256,&x,&y)) return;
        emit(erase?GARDEN_ACT_LIFE_ERASE:GARDEN_ACT_LIFE_PERTURB,x,y);
    } else {
        if (!first && now-stroke_us<260000U) return;
        int x=p.x-HABITAT_X, y=p.y-HABITAT_Y;
        if (current->view==GARDEN_VIEW_ROOT) {
            uint8_t column;
            if (!habitat_root_touch_to_pot(x,y,&column)) return;
            emit(GARDEN_ACT_WATER,column,1);
        } else {
            if (x<87 || x>352 || y<304 || y>455) return;
            emit(GARDEN_ACT_WATER,(unsigned)(x-87)*255U/265U,1);
        }
    }
    stroke_point=p;
    stroke_us=now;
    dirty=1;
}

static const char *short_crop(unsigned crop)
{
    static const char *const names[]={"空盆","罗勒","生菜","番茄"};
    return crop<PLANT_CROP_COUNT?names[crop]:"空盆";
}

static const char *harvest_kind(unsigned kind)
{
    static const char *const names[]={"","按批采叶","整株采收","按批采果"};
    return kind<=PLANT_HARVEST_FRUIT?names[kind]:"";
}

static void create_menu(lv_obj_t *screen)
{
    static const char *const names[]={"种子","市场","环境","存档","性能"};
    modal=panel(screen,14,110,452,730,C_MODAL);
    lv_obj_add_flag(modal,LV_OBJ_FLAG_CLICKABLE);
    label(modal,"温室管理",15,15,C_TEXT);
    button(modal,"返回",357,7,80,40,0,close_page,0,NULL);
    menu_notice=label(modal,"",15,682,C_AMBER);
    for (unsigned i=0; i<PAGE_COUNT; i++) {
        tabs[i]=button(modal,names[i],12+86*(int)i,58,82,43,0,open_page,i,NULL);
        pages[i]=panel(modal,12,111,428,558,C_MODAL);
    }
    for (unsigned crop=PLANT_CROP_BASIL; crop<PLANT_CROP_COUNT; crop++) {
        const plant_crop_def_t *def=plant_crop_def((uint8_t)crop);
        lv_obj_t *card=panel(pages[PAGE_SEEDS],0,(int)(crop-1)*172,428,158,C_CARD);
        label(card,def->name,12,12,C_TEXT);
        seed_info[crop]=label(card,"",12,38,C_MUTED);
        seed_buy[crop]=button(card,"买种",199,104,100,43,0,send_action,
                              action(GARDEN_ACT_BUY_SEED,crop),NULL);
        seed_sow[crop]=button(card,"播种",311,104,103,43,1,send_action,
                              action(GARDEN_ACT_SOW,crop),NULL);
    }

    lv_obj_t *market=pages[PAGE_MARKET];
    stock_text=label(market,"库存为空",8,10,C_TEXT);
    stock_sell=button(market,"出售库存",287,94,134,44,1,send_action,action(GARDEN_ACT_SELL,0),NULL);
    label(market,"当前订单",8,153,C_TEXT);
    for (unsigned i=0; i<WORLD_MAX_ORDERS; i++) {
        lv_obj_t *card=panel(market,0,180+105*(int)i,428,94,C_CARD);
        order_text[i]=label(card,"",12,12,C_MUTED);
        order_ship[i]=button(card,"交付",318,25,94,43,1,send_action,action(GARDEN_ACT_ORDER,i),NULL);
    }

    lv_obj_t *env=pages[PAGE_LIGHT];
    env_text=label(env,"",8,9,C_TEXT);
    button(env,"日照 / 遮阴",7,64,200,47,0,send_action,action(GARDEN_ACT_TOGGLE_SHADE,0),NULL);
    button(env,"补光开关",221,64,200,47,1,send_action,action(GARDEN_ACT_TOGGLE_LAMP,0),NULL);
    label(env,"基质",8,134,C_TEXT);
    for (unsigned i=0; i<PLANT_SOIL_COUNT; i++) {
        char title[42];
        const plant_soil_def_t *def=plant_soil_def((uint8_t)i);
        snprintf(title,sizeof(title),"%s %u金",def->name,def->price);
        soil_select[i]=button(env,title,5+141*(int)i,163,137,52,0,send_action,action(GARDEN_ACT_BUY_SOIL,i),NULL);
    }
    drainage=button(env,"改善排水 4金",5,242,201,53,1,send_action,action(GARDEN_ACT_IMPROVE_DRAINAGE,0),NULL);
    expand=button(env,"购买盆位",220,242,201,53,0,send_action,action(GARDEN_ACT_BUY_POT,0),&expand_text);
    rescue=button(env,"领取救援种子",5,323,201,53,0,send_action,action(GARDEN_ACT_RESCUE,0),NULL);
    button(env,"清理当前盆位",220,323,201,53,0,confirm,GARDEN_ACT_CLEAR_POT,NULL);
    label(env,"保水土适合易干环境\n快排土和排水升级可减少积水\n补光每盆每游戏小时消耗 1 金",8,409,C_MUTED);
    button(env,"观赏模式",5,494,416,48,1,send_action,action(GARDEN_ACT_SHOWCASE,0),NULL);

    lv_obj_t *save=pages[PAGE_STORAGE];
    storage_text=label(save,"SD 卡 /plant_life/",8,11,C_TEXT);
    button(save,"手动保存",5,70,201,55,1,send_action,action(GARDEN_ACT_SAVE,0),NULL);
    button(save,"继续经营",220,70,201,55,0,send_action,action(GARDEN_ACT_LOAD,0),NULL);
    button(save,"导出画面 BMP",5,150,416,55,1,export_frame,0,NULL);
    button(save,"保存生态种子",5,230,201,55,0,send_action,action(GARDEN_ACT_SAVE_SEED,0),NULL);
    button(save,"读取生态种子",220,230,201,55,0,send_action,action(GARDEN_ACT_LOAD_SEED,0),NULL);
    label(save,"生态种子保存网格、规则和初始种子。\n读取后从同一初始状态重新演化。",8,307,C_MUTED);
    button(save,"新游戏",5,421,201,53,0,confirm,GARDEN_ACT_RESET,NULL);

    lv_obj_t *stats=pages[PAGE_PERF];
    stats_text=label(stats,"",8,15,C_MINT);
    button(stats,"显示性能叠加",5,308,270,53,1,send_action,action(GARDEN_ACT_TOGGLE_PERF,0),&hud_toggle_text);
    label(stats,"触摸耗时从板端读取事件算到提交。\nP95 使用近期样本。",8,381,C_MUTED);

    confirm_box=panel(modal,16,275,420,175,0x253943);
    lv_obj_add_flag(confirm_box,LV_OBJ_FLAG_CLICKABLE);
    confirm_text=label(confirm_box,"",16,22,C_AMBER);
    button(confirm_box,"取消",15,90,166,54,0,finish_confirm,0,NULL);
    button(confirm_box,"确认",220,90,185,54,1,finish_confirm,1,NULL);
    show_page(PAGE_SEEDS);
    hide(modal,1);
}

void garden_ui_create(garden_ui_state_t *state)
{
    current=state;
    lv_obj_t *screen=lv_screen_active();
    garden_screen=screen;
    lv_obj_set_style_bg_color(screen,lv_color_hex(C_BG),0);
    lv_obj_set_style_bg_opa(screen,LV_OPA_COVER,0);
    lv_obj_remove_flag(screen,LV_OBJ_FLAG_SCROLLABLE);
    label(screen,"植物生命箱",20,12,C_TEXT);
    date_text=label(screen,"",20,36,C_MUTED);
    funds_text=label(screen,"",379,11,C_AMBER);
    validation_text=label(screen,"验证中",255,11,C_ALERT);
    hide(validation_text,1);
    headline_order=label(screen,"",177,36,C_MINT);
    const char *views[]={"园景","根区","生态纹样"};
    for (unsigned i=0; i<GARDEN_VIEW_COUNT; i++)
        view_buttons[i]=button(screen,views[i],20+109*(int)i,60,101,39,0,change_view,i,NULL);
    button(screen,"管理",347,60,113,39,0,open_page,PAGE_MARKET,NULL);

    scene_image.header.magic=LV_IMAGE_HEADER_MAGIC;
    scene_image.header.cf=LV_COLOR_FORMAT_RGB565;
    scene_image.header.w=HABITAT_W;
    scene_image.header.h=HABITAT_H;
    scene_image.header.stride=HABITAT_W*sizeof(uint16_t);
    scene_image.data_size=HABITAT_W*HABITAT_H*sizeof(uint16_t);
    scene_image.data=(const uint8_t *)habitat_pixels();
    scene=lv_image_create(screen);
    lv_image_set_src(scene,&scene_image);
    lv_obj_set_pos(scene,HABITAT_X,HABITAT_Y);
    lv_obj_add_flag(scene,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(scene,stroke,LV_EVENT_PRESSED,NULL);
    lv_obj_add_event_cb(scene,stroke,LV_EVENT_PRESSING,NULL);
    scene_button=button(screen,"观察植株",323,544,125,42,0,rotate,0,&scene_button_text);

    for (unsigned i=0; i<WORLD_MAX_POTS; i++){
        pot_buttons[i]=button(screen,"",20+111*(int)i,605,107,47,0,send_action,action(GARDEN_ACT_SELECT_POT,i),&pot_text[i]);
        lv_obj_align(pot_text[i],LV_ALIGN_LEFT_MID,32,0);
        mini_stem[i]=panel(pot_buttons[i],18,13,2,12,0x74b08b);
        mini_leaf[i]=panel(pot_buttons[i],13,12,12,6,0x5f9f79);
        mini_pot[i]=panel(pot_buttons[i],12,23,15,10,0x407d79);
        lv_obj_set_style_radius(mini_pot[i],4,0);
        for(unsigned part=0;part<3;part++){
            lv_obj_t *shape=part==0?mini_stem[i]:part==1?mini_leaf[i]:mini_pot[i];
            lv_obj_remove_flag(shape,LV_OBJ_FLAG_CLICKABLE);
        }
    }

    lv_obj_t *care=panel(screen,20,660,440,73,C_CARD);
    plant_status=label(care,"",11,7,C_TEXT);
    condition=label(care,"",11,43,C_MUTED);
    lv_obj_set_width(condition,418);
    lv_label_set_long_mode(condition,LV_LABEL_LONG_DOT);
    water_text=label(care,"",231,7,C_MINT);
    light_text=label(care,"",329,7,C_AMBER);

    care_actions=panel(screen,20,742,440,104,C_BG);
    plant_control=button(care_actions,"种植",0,0,136,46,1,plant_event,0,&plant_control_text);
    button(care_actions,"定量浇水",147,0,138,46,1,send_action,action(GARDEN_ACT_WATER,128),NULL);
    button(care_actions,"光照",296,0,144,46,0,open_page,PAGE_LIGHT,NULL);
    button(care_actions,"自动推进",0,54,108,42,0,send_action,action(GARDEN_ACT_TOGGLE_PAUSE,0),&time_pause_text);
    button(care_actions,"+1 小时",117,54,101,42,0,send_action,action(GARDEN_ACT_STEP_HOUR,0),NULL);
    button(care_actions,"+6 小时",228,54,101,42,0,send_action,action(GARDEN_ACT_STEP_SIX,0),NULL);
    button(care_actions,"1 倍",339,54,101,42,0,send_action,action(GARDEN_ACT_TOGGLE_SPEED,0),&time_speed_text);

    life_actions=panel(screen,20,742,440,104,C_BG);
    button(life_actions,"投放",0,0,106,46,1,toggle_paint,0,&life_paint_text);
    button(life_actions,"暂停纹样",113,0,106,46,0,send_action,action(GARDEN_ACT_LIFE_PAUSE,0),&life_pause_text);
    button(life_actions,"单步",226,0,106,46,0,send_action,action(GARDEN_ACT_LIFE_STEP,0),NULL);
    button(life_actions,"规则",339,0,101,46,0,send_action,action(GARDEN_ACT_LIFE_PRESET,0),&life_rule_text);
    button(life_actions,"Gray-Scott",0,54,133,42,0,send_action,action(GARDEN_ACT_LIFE_MODE,0),&life_mode_text);
    button(life_actions,"网格 256",143,54,137,42,0,send_action,action(GARDEN_ACT_LIFE_GRID,0),&life_grid_text);
    button(life_actions,"每帧 1 步",290,54,150,42,0,send_action,action(GARDEN_ACT_LIFE_SPEED,0),&life_speed_text);

    hud=panel(screen,27,113,426,70,0x13252e);
    lv_obj_set_style_bg_opa(hud,LV_OPA_80,0);
    hud_text=label(hud,"",9,5,C_MINT);
    hide(hud,1);
    create_menu(screen);
    action_head=action_count=0;
    pose_ready=0;
    dirty=1;
}

static int order_ready(const garden_ui_state_t *s, const world_order_t *order)
{
    if (!order->active || s->day>order->deadline_day) return 0;
    for (unsigned i=0; i<WORLD_MAX_INVENTORY; i++) {
        const world_item_t *item=&s->inventory[i];
        if (item->crop==order->crop && item->units>=order->units && item->quality>=order->min_quality) return 1;
    }
    return 0;
}

static void update_menu(const garden_ui_state_t *s)
{
    if (lv_obj_has_flag(modal,LV_OBJ_FLAG_HIDDEN)) return;
    text(menu_notice,s->notice);
    char line[384];
    switch (page) {
    case PAGE_SEEDS:
        for (unsigned crop=PLANT_CROP_BASIL; crop<PLANT_CROP_COUNT; crop++) {
            const plant_crop_def_t *def=plant_crop_def((uint8_t)crop);
            snprintf(line,sizeof(line),"库存 %u　种价 %u 金\n湿度 %u-%u%%　光照偏好 %u%%　%s",
                     s->seeds[crop],def->seed_price,def->comfort_low/10U,
                     def->comfort_high/10U,def->light_hi/10U,harvest_kind(def->harvest));
            text(seed_info[crop],line);
            enable(seed_buy[crop],s->coins>=def->seed_price && s->seeds[crop]<255U);
            enable(seed_sow[crop],!s->pot.crop && s->seeds[crop]);
        }
        break;
    case PAGE_MARKET:{
        unsigned used=0;
        size_t offset=0;
        for (unsigned i=0; i<WORLD_MAX_INVENTORY; i++) {
            const world_item_t *item=&s->inventory[i];
            if (!item->units) continue;
            int n=snprintf(line+offset,sizeof(line)-offset,"%s%s %u　品质 %u　%u金/份",
                           used?"\n":"",short_crop(item->crop),item->units,item->quality,item->batch_price);
            if (n<0 || (size_t)n>=sizeof(line)-offset) break;
            offset+=(size_t)n;
            used++;
        }
        text(stock_text,used?line:"库存为空");
        enable(stock_sell,used);
        for (unsigned i=0; i<WORLD_MAX_ORDERS; i++) {
            const world_order_t *order=&s->orders[i];
            snprintf(line,sizeof(line),"%s %u 份　最低品质 %u\n第%u天前交付　额外 %u 金",
                     short_crop(order->crop),order->units,order->min_quality,(unsigned)order->deadline_day,order->reward);
            text(order_text[i],order->active?line:"没有订单");
            enable(order_ship[i],order_ready(s,order));
        }
        break;
    }
    case PAGE_LIGHT:
        snprintf(line,sizeof(line),"第 %u 盆　%s　%d C\n%s　补光%s",s->active_pot+1U,plant_soil_def(s->pot.soil)->name,
                 s->environment.temp_c,s->shade?"遮阴区":"日照区",s->lamp_on?"开启":"关闭");
        text(env_text,line);
        for (unsigned i=0; i<PLANT_SOIL_COUNT; i++) {
            enable(soil_select[i],s->pot.soil!=i && s->coins>=plant_soil_def((uint8_t)i)->price);
            selected(soil_select[i],s->pot.soil==i);
        }
        enable(drainage,!(s->drainage_mask&(1U<<s->active_pot)) && s->coins>=WORLD_DRAINAGE_PRICE);
        snprintf(line,sizeof(line),"扩盆 %u 金",s->next_pot_price);
        text(expand_text,s->pot_slots<4?line:"盆位已满");
        enable(expand,s->pot_slots<4 && s->coins>=s->next_pot_price);
        enable(rescue,s->can_rescue);
        break;
    case PAGE_STORAGE:
        snprintf(line,sizeof(line),"SD 卡 /plant_life/\n%s",s->storage_status[0]?s->storage_status:"等待操作");
        text(storage_text,line);
        break;
    case PAGE_PERF:
        snprintf(line,sizeof(line),"本次循环 %u ms　P95 %u ms\n面板帧 P95 %u ms\n生态步 %u ms　合成 %u ms\n绘制 %u ms　面板 %u ms\n触摸 P95 %u ms　样本 %u\n堆余量 %u KiB　最低 %u KiB\n已提交 %u 帧　错误 %u\n最近文件操作 %u ms\nTNPU 任务 %u　搬运 %u ms\n提交 %u ms　等待 %u ms",
                (unsigned)(s->frame_us/1000U),(unsigned)(s->frame_us_p95/1000U),(unsigned)(s->panel_frame_p95/1000U),
                (unsigned)(s->life_step_us/1000U),(unsigned)(s->render_us/1000U),
                (unsigned)(s->drawn_us/1000U),(unsigned)(s->panel_us/1000U),
                (unsigned)(s->touch_p95/1000U),(unsigned)s->touch_samples,
                (unsigned)(s->heap_free/1024U),(unsigned)(s->heap_min/1024U),
                (unsigned)s->presented,(unsigned)s->io_errors,(unsigned)(s->storage_us/1000U),
                (unsigned)s->tnpu_jobs,(unsigned)(s->tnpu_pack/1000U),
                (unsigned)(s->tnpu_submit/1000U),(unsigned)(s->tnpu_wait/1000U));
        text(stats_text,line);
        text(hud_toggle_text,s->show_perf?"隐藏性能叠加":"显示性能叠加");
        break;
    }
}

static void apply_pose(habitat_view_t next)
{
    if (!pose_ready || next.plant!=pose.plant || next.canopy!=pose.canopy ||
        next.emergence!=pose.emergence || next.health!=pose.health || next.droop!=pose.droop ||
        next.traits_seed!=pose.traits_seed || next.fruit_progress!=pose.fruit_progress ||
        next.fruit_picked!=pose.fruit_picked || next.bolt_progress!=pose.bolt_progress ||
        next.stage!=pose.stage || next.bolted!=pose.bolted || next.zoom!=pose.zoom ||
        next.uptake_extent!=pose.uptake_extent || next.waterlog_at!=pose.waterlog_at ||
        next.daylight!=pose.daylight || next.root_view!=pose.root_view ||
        next.life_view!=pose.life_view || next.yaw!=pose.yaw) {
        pose=next;
        dirty=1;
        pose_ready=1;
        uint32_t start=garden_board_us();
        habitat_bake(&pose);
        last_bake_us=garden_board_us()-start;
    }
}

static habitat_view_t growth_pose(uint32_t now)
{
    habitat_view_t frame=growth.target;
    if(!growth.duration)return frame;
    const uint32_t elapsed=now-growth.start;
    if(elapsed>=growth.duration){
        growth.duration=0;
        return frame;
    }
    float t=(float)elapsed/growth.duration;
    t=t*t*(3.0f-2.0f*t);
    const float canopy=growth.from.canopy+(frame.canopy-growth.from.canopy)*t;
    frame.canopy=(unsigned)(canopy*16.0f+0.5f)/16.0f;
    frame.emergence=plant_render_emergence(frame.plant,frame.canopy);
    const float fruit=growth.from.fruit_progress+(frame.fruit_progress-growth.from.fruit_progress)*t;
    frame.fruit_progress=(unsigned)(fruit*64.0f+0.5f)/64.0f;
    frame.bolt_progress=growth.from.bolt_progress+(frame.bolt_progress-growth.from.bolt_progress)*t;
    frame.health=(uint8_t)(growth.from.health+((int)frame.health-growth.from.health)*t+0.5f);
    frame.droop=(uint8_t)(growth.from.droop+((int)frame.droop-growth.from.droop)*t+0.5f);
    return frame;
}

static void set_garden_pose(habitat_view_t next,uint8_t pot,uint32_t now)
{
    if(!next.plant || next.root_view || next.life_view){
        growth.ready=0;
        growth.duration=0;
        apply_pose(next);
        return;
    }
    if(!growth.ready || !pose_ready || pot!=growth.pot || next.plant!=growth.target.plant ||
       next.traits_seed!=growth.target.traits_seed || next.canopy<growth.target.canopy ||
       next.fruit_progress<growth.target.fruit_progress){
        growth.ready=1;
        growth.duration=0;
        growth.pot=pot;
    }else if(next.canopy!=growth.target.canopy || next.fruit_progress!=growth.target.fruit_progress ||
             next.bolt_progress!=growth.target.bolt_progress || next.health!=growth.target.health ||
             next.droop!=growth.target.droop){
        growth.from=growth_pose(now);
        growth.start=now;
        growth.duration=next.canopy-growth.from.canopy>1.0f?560000U:310000U;
    }
    growth.target=next;
    growth.last=now;
    apply_pose(growth_pose(now));
}

void garden_ui_growth_tick(uint32_t now)
{
    /* One pose bake at most per display period during an hourly transition. */
    if(!growth.duration || now-growth.last<33000U)return;
    growth.last=now;
    apply_pose(growth_pose(now));
}

void garden_ui_refresh(garden_ui_state_t *state)
{
    if (!scene) return;
    current=state;
    const plant_crop_def_t *crop=plant_crop_def(state->pot.crop);
    const int ecological=state->view==GARDEN_VIEW_LIFE;
    const unsigned illumination=plant_light_permille(&state->environment,state->pot.crop)/10U;
    char line[160];
    snprintf(line,sizeof(line),"第%u天　%02u:00　%s",(unsigned)state->day,state->hour,state->paused?"暂停":"自动");
    text(date_text,line);
    snprintf(line,sizeof(line),"%u 金",(unsigned)state->coins);
    text(funds_text,line);
    hide(validation_text,!state->validation);
    const world_order_t *ord=&state->orders[0];
    snprintf(line,sizeof(line),"订单 %s %u 份",short_crop(ord->crop),ord->units);
    text(headline_order,ord->active?line:"暂无订单");

    for (unsigned i=0; i<GARDEN_VIEW_COUNT; i++) selected(view_buttons[i],i==state->view);
    for (unsigned i=0; i<WORLD_MAX_POTS; i++) {
        snprintf(line,sizeof(line),"%u %s",i+1U,short_crop(state->pot_crop[i]));
        text(pot_text[i],i<state->pot_slots?line:"未开放");
        enable(pot_buttons[i],i<state->pot_slots);
        selected(pot_buttons[i],i==state->active_pot);
        hide(mini_pot[i],i>=state->pot_slots);
        hide(mini_stem[i],i>=state->pot_slots || !state->pot_crop[i]);
        hide(mini_leaf[i],i>=state->pot_slots || !state->pot_crop[i]);
    }
    if (crop) snprintf(line,sizeof(line),"%s　%s",short_crop(state->pot.crop),
                       state->pot.alive?plant_pot_stage_name(&state->pot):"枯萎");
    else snprintf(line,sizeof(line),"空盆　%s",plant_soil_def(state->pot.soil)->name);
    text(plant_status,line);
    snprintf(line,sizeof(line),"水分 %u%%",state->pot.moisture/10U);text(water_text,line);
    snprintf(line,sizeof(line),"光照 %u%%",illumination);text(light_text,line);
    const char *problem=plant_pot_problem(&state->pot,&state->environment);
    if (ecological) {
        text(condition,erase?"青色表示浓度　拖动擦除":"青色表示浓度　触碰投放纹样");
    } else if (state->view==GARDEN_VIEW_ROOT) {
        snprintf(line,sizeof(line),"棕干　青湿　金色取水区　%s",problem?problem:"可在土层浇水");
        text(condition,line);
    } else if (orbit) {
        text(condition,"横拖旋转 · 竖拖缩放");
    } else {
        text(condition,problem?problem:"按住花盆局部浇水");
    }
    hide(scene_button,state->view!=GARDEN_VIEW_PLANT);
    text(scene_button_text,orbit?"退出观察":"观察植株");
    hide(care_actions,ecological);
    hide(life_actions,!ecological);
    text(plant_control_text,!crop?"种植":!state->pot.alive?"清理":"收获");
    enable(plant_control,!crop||!state->pot.alive||state->pot.harvest_units);
    text(time_pause_text,state->paused?"自动推进":"暂停");
    snprintf(line,sizeof(line),"%u 倍",state->speed);text(time_speed_text,line);
    text(life_mode_text,state->life_mode==LIFE_MODE_LENIA?"Lenia":"Gray-Scott");
    text(life_pause_text,state->life_paused?"继续纹样":"暂停纹样");
    snprintf(line,sizeof(line),"网格 %u",state->life_grid);text(life_grid_text,line);
    snprintf(line,sizeof(line),"每帧 %u 步",state->life_steps_per_frame);text(life_speed_text,line);
    const char *rule=state->life_mode==LIFE_MODE_LENIA?life_lenia_preset(state->life_preset)->name:
                     life_gray_scott_preset(state->life_preset)->name;
    text(life_rule_text,rule);

    hide(hud,!state->show_perf);
    if (state->show_perf) {
        snprintf(line,sizeof(line),"循环 P95 %u ms　合成 %u ms　网格 %u\n触摸 %u ms　步骤 %u　堆最低 %u KiB",
               (unsigned)(state->frame_us_p95/1000U),(unsigned)(state->render_us/1000U),state->life_grid,
               (unsigned)(state->touch_p95/1000U),(unsigned)state->life_steps,(unsigned)(state->heap_min/1024U));
        text(hud_text,line);
    }
    update_menu(state);

    const int plant_view=state->view==GARDEN_VIEW_PLANT;
    const unsigned canopy=plant_pot_canopy(&state->pot);
    const float visible=plant_view?(unsigned)(plant_pot_render_canopy(&state->pot)*8.0f+0.5f)/8.0f
                                  :(float)(canopy/2U*2U);
    habitat_view_t next={
        .plant=state->pot.alive?(uint8_t)state->pot.crop:0,
        .stage=plant_pot_visible_stage(&state->pot),.bolted=state->pot.bolted,
        .canopy=visible,.emergence=ecological?0.0f:plant_render_emergence(state->pot.crop,visible),
        .traits_seed=state->traits_seed,.fruit_progress=plant_render_fruit_progress(&state->pot),
        .fruit_picked=state->pot.harvest_total,.bolt_progress=plant_render_bolt_progress(&state->pot),
        .uptake_extent=(uint8_t)(state->view==GARDEN_VIEW_ROOT && state->pot.stage>=2U?canopy:0U),
        .waterlog_at=(state->view==GARDEN_VIEW_ROOT && crop)?crop->wet_line:0U,
        .health=(uint8_t)(state->pot.health*20.0f)*5U,
        .droop=(uint8_t)(plant_pot_droop(&state->pot)/10U*10U),
        .fruit=state->pot.crop==PLANT_CROP_TOMATO?(state->pot.harvest_units>5U?5U:state->pot.harvest_units):0,
        .daylight=(uint8_t)(illumination/20U*20U),.root_view=state->view==GARDEN_VIEW_ROOT,
        .life_view=ecological,.zoom=inspection_zoom,
        .yaw=(state->view==GARDEN_VIEW_ROOT)?-18:yaw
    };
    set_garden_pose(next,state->active_pot,garden_board_us());
}

int garden_ui_needs_scene(void) { return dirty; }

static void invalidate_scene(lv_obj_t *image,int scene_y)
{
    const habitat_rect_t damage=habitat_damage();
    if(damage.right>damage.left && damage.bottom>damage.top){
        const lv_area_t area={HABITAT_X+damage.left,scene_y+damage.top,
                              HABITAT_X+damage.right-1,scene_y+damage.bottom-1};
        lv_obj_invalidate_area(image,&area);
    }
}

int garden_ui_draw_scene(const life_sim_t *life,const habitat_soil_t *soil)
{
    if(!scene || !pose_ready)return 0;
    /* Compose off-screen as well, so export can use the current scene. */
    habitat_compose(life,soil,current->view==GARDEN_VIEW_ROOT);
    invalidate_scene(scene,HABITAT_Y);
    dirty=0;
    return 1;
}

static void wake_showcase_controls(lv_event_t *event)
{
    (void)event;
    showcase_control_touched=garden_board_us();
    hide(showcase_controls,0);
    garden_board_note_input();
}

static void use_showcase_control(lv_event_t *event)
{
    showcase_control_touched=garden_board_us();
    send_action(event);
}

static void create_showcase(void)
{
    showcase_screen=lv_obj_create(NULL);
    lv_obj_remove_flag(showcase_screen,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(showcase_screen,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(showcase_screen,lv_color_hex(0x080f16),0);
    lv_obj_set_style_bg_grad_color(showcase_screen,lv_color_hex(0x111c22),0);
    lv_obj_set_style_bg_grad_dir(showcase_screen,LV_GRAD_DIR_VER,0);
    lv_obj_set_style_bg_opa(showcase_screen,LV_OPA_COVER,0);
    lv_obj_add_event_cb(showcase_screen,wake_showcase_controls,LV_EVENT_CLICKED,NULL);

    showcase_surround_image.header.magic=LV_IMAGE_HEADER_MAGIC;
    showcase_surround_image.header.cf=LV_COLOR_FORMAT_RGB565;
    showcase_surround_image.header.w=GARDEN_WIDTH;
    showcase_surround_image.header.h=GARDEN_HEIGHT;
    showcase_surround_image.header.stride=GARDEN_WIDTH*sizeof(uint16_t);
    showcase_surround_image.data_size=sizeof(showcase_room);
    showcase_surround_image.data=(const uint8_t *)showcase_room;
    showcase_surround=lv_image_create(showcase_screen);
    lv_image_set_src(showcase_surround,&showcase_surround_image);
    lv_obj_remove_flag(showcase_surround,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);

    showcase_baked_image=scene_image;
    showcase_baked_image.data=(const uint8_t *)habitat_baked_pixels();
    showcase_scene=lv_image_create(showcase_screen);
    lv_image_set_src(showcase_scene,&showcase_baked_image);
    lv_obj_set_pos(showcase_scene,HABITAT_X,SHOWCASE_Y);
    lv_obj_remove_flag(showcase_scene,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);

    showcase_controls=panel(showcase_screen,16,GARDEN_HEIGHT-82,448,66,C_MODAL);
    lv_obj_set_style_bg_opa(showcase_controls,LV_OPA_90,0);
    lv_obj_add_flag(showcase_controls,LV_OBJ_FLAG_CLICKABLE);
    button(showcase_controls,"返回",8,9,88,47,0,use_showcase_control,action(GARDEN_ACT_SHOWCASE_EXIT,0),NULL);
    button(showcase_controls,"慢转 开",103,9,106,47,1,use_showcase_control,action(GARDEN_ACT_SHOWCASE_TURN,0),&showcase_turn_text);
    button(showcase_controls,"生长 中",216,9,108,47,0,use_showcase_control,action(GARDEN_ACT_SHOWCASE_SPEED,0),&showcase_speed_text);
    button(showcase_controls,"纹样 关",331,9,109,47,0,use_showcase_control,action(GARDEN_ACT_SHOWCASE_PATTERN,0),&showcase_pattern_text);
    hide(showcase_controls,1);
}

void garden_ui_showcase_open(void)
{
    if(!showcase_screen)create_showcase();
    growth.ready=0;
    growth.duration=0;
    hide(modal,1);
    hide(showcase_controls,1);
    pose_ready=0;
    dirty=1;
    lv_screen_load(showcase_screen);
}

void garden_ui_showcase_close(void)
{
    pose_ready=0;
    dirty=1;
    lv_screen_load(garden_screen);
}

void garden_ui_showcase_controls(uint32_t now,int rotate,unsigned speed,int pattern)
{
    if(lv_obj_has_flag(showcase_controls,LV_OBJ_FLAG_HIDDEN))return;
    /* A click can be timestamped inside the current LVGL timer pass. */
    if((int32_t)(now-showcase_control_touched)>=5000000){
        hide(showcase_controls,1);
        return;
    }
    static const char *const rates[]={"生长 中","生长 快","生长 慢"};
    text(showcase_turn_text,rotate?"慢转 开":"慢转 关");
    text(showcase_speed_text,rates[speed]);
    text(showcase_pattern_text,pattern?"纹样 开":"纹样 关");
}

int garden_ui_showcase_draw(const habitat_view_t *view,const life_sim_t *life,int pattern_changed)
{
    apply_pose(*view);
    if(showcase_room_light!=view->daylight){
        showcase_room_light=view->daylight;
        habitat_fill_surround(showcase_room,GARDEN_WIDTH,GARDEN_HEIGHT,SHOWCASE_Y);
        lv_obj_invalidate(showcase_surround);
    }
    if(!dirty && !pattern_changed)return 0;
    habitat_compose_showcase(life,pattern_changed);
    const lv_image_dsc_t *image=life?&scene_image:&showcase_baked_image;
    if(lv_image_get_src(showcase_scene)!=image)lv_image_set_src(showcase_scene,image);
    invalidate_scene(showcase_scene,SHOWCASE_Y);
    dirty=0;
    return 1;
}
