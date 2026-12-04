#include "anime_prompt_review.h"
#include "anime_speed.h"
#include "anime_style.h"
#include "lvgl.h"
#include <stdint.h>
#include <string.h>

LV_FONT_DECLARE(lv_font_chat_sc_16);
static lv_obj_t *panel,*editor,*keypad,*styles,*fixed_style,*hint,*confirm;
static unsigned selected_style,excluded;
static int pending,edited,stale,keep_style;
static int (*prepare_prompt)(unsigned,unsigned,int);
static int (*draw_prompt)(const char *);

int anime_prompt_english(const char *prompt)
{
    if(!prompt || strnlen(prompt,ANIME_REVIEW_BYTES)==ANIME_REVIEW_BYTES)return 0;
    int visible=0;
    for(const unsigned char *p=(const unsigned char *)prompt;*p;p++){
        if(*p=='\n' || *p=='\t' || *p=='\r' || *p==' ')continue;
        if(*p<33 || *p>126)return 0;
        visible=1;
    }
    return visible;
}

static lv_obj_t *label(const char *text,int x,int y)
{
    lv_obj_t *obj=lv_label_create(panel);
    lv_obj_set_pos(obj,x,y);lv_label_set_text(obj,text);
    return obj;
}

static lv_obj_t *button(const char *text,int x,int y,int width,lv_event_cb_t cb)
{
    lv_obj_t *obj=lv_button_create(panel);
    lv_obj_set_pos(obj,x,y);lv_obj_set_size(obj,width,42);
    lv_obj_add_event_cb(obj,cb,LV_EVENT_CLICKED,NULL);
    lv_obj_t *name=lv_label_create(obj);lv_label_set_text(name,text);lv_obj_center(name);
    return obj;
}

static void close_review(lv_event_t *event)
{
    (void)event;
    lv_obj_delete(panel);
    panel=NULL;pending=0;
}

static void show_keypad(lv_event_t *event)
{
    (void)event;
    if(!pending)lv_obj_remove_flag(keypad,LV_OBJ_FLAG_HIDDEN);
}

static void hide_keypad(lv_event_t *event)
{
    (void)event;
    lv_obj_add_flag(keypad,LV_OBJ_FLAG_HIDDEN);
}

static void changed(void)
{
    stale=1;
    lv_obj_add_state(confirm,LV_STATE_DISABLED);
    if(!pending)lv_label_set_text(hint,edited?"点更新英文，重新生成会覆盖手动修改":"点更新英文，应用画风和排除项");
}

static void style_change(lv_event_t *event)
{
    (void)event;
    selected_style=lv_dropdown_get_selected(styles);
    keep_style=1;
    changed();
}

static void exclude_change(lv_event_t *event)
{
    unsigned mask=(unsigned)(uintptr_t)lv_event_get_user_data(event);
    excluded^=mask;
    changed();
}

static void text_change(lv_event_t *event)
{
    (void)event;
    if(!pending)edited=1;
}

static void refresh(lv_event_t *event)
{
    (void)event;
    if(pending)return;
    hide_keypad(NULL);
    if(prepare_prompt(selected_style,excluded,keep_style)){
        lv_label_set_text(hint,"设备忙，请稍后更新英文");
        return;
    }
    pending=1;edited=0;stale=0;
    lv_obj_add_state(confirm,LV_STATE_DISABLED);
    lv_obj_add_state(editor,LV_STATE_DISABLED);
    lv_label_set_text(hint,"正在整理提示词");
}

void anime_prompt_review_result(int status,const char *prompt,unsigned unmapped,unsigned style)
{
    if(!panel || !pending)return;
    if(!status)lv_textarea_set_text(editor,prompt);
    pending=0;
    lv_obj_remove_state(editor,LV_STATE_DISABLED);
    if(status){
        lv_label_set_text(hint,status==-2?"提示词过长，请返回缩短描述":"无法整理提示词，请检查主体或词典");
        return;
    }
    if(stale){changed();return;}
    if(styles)lv_dropdown_set_selected(styles,style);
    else lv_label_set_text(fixed_style,anime_style_label(style)+strlen("画风  "));
    lv_obj_remove_state(confirm,LV_STATE_DISABLED);
    if(unmapped)lv_label_set_text_fmt(hint,"%u 项排除无法转换，请核对英文",(unsigned)unmapped);
    else lv_label_set_text(hint,"点击英文可修改，确认后开始画");
    lv_textarea_set_cursor_pos(editor,0);
}

static void draw(lv_event_t *event)
{
    (void)event;
    const char *prompt=lv_textarea_get_text(editor);
    if(!anime_prompt_english(prompt)){
        lv_label_set_text(hint,"请输入非空的英文提示词");
        return;
    }
    if(draw_prompt(prompt)){
        lv_label_set_text(hint,"无法开始画，请检查设备或模型");
        return;
    }
    close_review(NULL);
}

void anime_prompt_review_open(unsigned model,unsigned style,const char *summary,
                              int (*prepare)(unsigned,unsigned,int),int (*start)(const char *))
{
    if(panel)return;
    static const struct {const char *name;unsigned bit;} options[]={
        {"可爱 / Q版",ANIME_AVOID_CUTE},{"圆脸",ANIME_AVOID_ROUND_FACE},
        {"大眼睛",ANIME_AVOID_BIG_EYES},{"笑容",ANIME_AVOID_SMILE},
        {"杂乱背景",ANIME_AVOID_BUSY_BACKGROUND},{"水彩",ANIME_AVOID_SOFT_PAINT},
        {"暖色",ANIME_AVOID_WARM},{"人物",ANIME_AVOID_PEOPLE},
    };
    selected_style=style;excluded=0;pending=0;edited=0;stale=0;keep_style=0;
    prepare_prompt=prepare;draw_prompt=start;
    panel=lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel,LV_PCT(100),LV_PCT(100));
    lv_obj_set_style_bg_opa(panel,LV_OPA_COVER,0);
    lv_obj_set_style_bg_color(panel,lv_color_hex(0x181d22),0);
    lv_obj_set_style_text_color(panel,lv_color_hex(0xe5e3dd),0);
    lv_obj_set_style_text_font(panel,&lv_font_chat_sc_16,0);
    lv_obj_remove_flag(panel,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(panel,LV_OBJ_FLAG_CLICKABLE);
    label("提示词预览",16,22);
    button("返回",376,10,88,close_review);
    lv_obj_t *info=label(summary,16,62);
    lv_obj_set_width(info,448);
    lv_label_set_long_mode(info,LV_LABEL_LONG_WRAP);
    label("画风",16,124);
    styles=NULL;
    if(model==MODEL_SOTE){
        fixed_style=label(anime_style_label(style)+strlen("画风  "),80,124);
    }else{
        char names[256]="";
        for(unsigned i=0;i<ANIMA_STYLE_COUNT;i++){
            if(i)strcat(names,"\n");
            strcat(names,anime_style_label(i)+strlen("画风  "));
        }
        styles=lv_dropdown_create(panel);
        lv_obj_set_pos(styles,80,111);lv_obj_set_size(styles,238,43);
        lv_dropdown_set_options(styles,names);
        lv_dropdown_set_symbol(styles,"v");
        lv_obj_set_style_text_font(lv_dropdown_get_list(styles),&lv_font_chat_sc_16,0);
        lv_dropdown_set_selected(styles,style);
        lv_obj_add_event_cb(styles,style_change,LV_EVENT_VALUE_CHANGED,NULL);
    }
    label("排除项",16,171);
    for(unsigned i=0;i<sizeof(options)/sizeof(options[0]);i++){
        lv_obj_t *box=lv_checkbox_create(panel);
        lv_obj_set_pos(box,16+(i%4)*115,202+(i/4)*40);
        lv_checkbox_set_text(box,options[i].name);
        lv_obj_add_event_cb(box,exclude_change,LV_EVENT_VALUE_CHANGED,(void *)(uintptr_t)options[i].bit);
    }
    label("送入模型的英文",16,299);
    button("更新英文",352,284,112,refresh);
    editor=lv_textarea_create(panel);
    lv_obj_set_pos(editor,16,335);lv_obj_set_size(editor,448,200);
    lv_obj_set_style_text_color(editor,lv_color_hex(0x26313b),0);
    lv_textarea_set_max_length(editor,ANIME_REVIEW_BYTES-1);
    lv_textarea_set_accepted_chars(editor,"\n\r\t !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~");
    lv_obj_add_event_cb(editor,show_keypad,LV_EVENT_CLICKED,NULL);
    lv_obj_add_event_cb(editor,text_change,LV_EVENT_VALUE_CHANGED,NULL);
    hint=label("",16,553);
    lv_obj_set_width(hint,308);
    lv_label_set_long_mode(hint,LV_LABEL_LONG_WRAP);
    confirm=button("开始画",352,547,112,draw);
    lv_obj_set_style_bg_color(confirm,lv_color_hex(0x935727),0);
    lv_obj_add_state(confirm,LV_STATE_DISABLED);
    label(model==MODEL_ANIMA?"Qwen / T5  各 256 token":"CLIP  77 token",16,602);
    keypad=lv_keyboard_create(panel);
    lv_obj_set_size(keypad,LV_PCT(100),250);
    lv_obj_align(keypad,LV_ALIGN_BOTTOM_MID,0,0);
    lv_keyboard_set_textarea(keypad,editor);
    lv_obj_add_event_cb(keypad,hide_keypad,LV_EVENT_READY,NULL);
    lv_obj_add_event_cb(keypad,hide_keypad,LV_EVENT_CANCEL,NULL);
    lv_obj_add_flag(keypad,LV_OBJ_FLAG_HIDDEN);
    refresh(NULL);
}
