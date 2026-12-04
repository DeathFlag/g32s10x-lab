/* Standard staggered QWERTY and bounded T9 keypad, all LVGL on the UI thread. */
#include "chat_kb.h"
#include "chat_py.h"
#include "im_log.h"
#include "im_time.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define KB_W 480
#define KB_H 400
#define CAND_MAX CHAT_PY_PAGE_SIZE
LV_FONT_DECLARE(lv_font_chat_sc_16);
#define KB_FONT (&lv_font_chat_sc_16)
#if LV_FONT_MONTSERRAT_24
#define LATIN_FONT (&lv_font_montserrat_24)
#else
#define LATIN_FONT KB_FONT
#endif
static lv_obj_t *s_box,*s_target,*s_digits_lbl,*s_strip;
static lv_obj_t *s_cand_btn[CAND_MAX],*s_letters[26],*s_shift_btn;
static int s_mode_k9=1,s_symbols,s_shift;
static void (*s_send_hook)(void);
static const char LETTERS[26][2]={"q","w","e","r","t","y","u","i","o","p","a","s","d","f","g","h","j","k","l","z","x","c","v","b","n","m"};
static void set_label(lv_obj_t *label,const char *text)
{if(label && strcmp(lv_label_get_text(label),text))lv_label_set_text(label,text);}
static void strip_refresh(void)
{
    char line[96];
    if(!s_digits_lbl)return;
    if(!chat_py_digits()[0])snprintf(line,sizeof(line),"九键拼音  64426 = 你好");
    else if(!chat_py_candidate_count())snprintf(line,sizeof(line),"%s  无匹配，请退格",chat_py_digits());
    else snprintf(line,sizeof(line),"%s   %u/%u",chat_py_digits(),(unsigned)chat_py_page()+1,(unsigned)chat_py_page_count());
    set_label(s_digits_lbl,line);
    for(unsigned i=0;i<CAND_MAX;++i) {
        const char *c=chat_py_candidate(i);
        if(!s_cand_btn[i])continue;
        if(!c) {lv_obj_add_flag(s_cand_btn[i],LV_OBJ_FLAG_HIDDEN);continue;}
        set_label(lv_obj_get_child(s_cand_btn[i],0),c);
        set_label(lv_obj_get_child(s_cand_btn[i],1),chat_py_spelling(i));
        lv_obj_remove_flag(s_cand_btn[i],LV_OBJ_FLAG_HIDDEN);
    }
}
static void commit(unsigned i)
{
    const char *c=chat_py_candidate(i);
    if(c && s_target) {lv_textarea_add_text(s_target,c);chat_py_select(i);strip_refresh();}
}
int chat_kb_commit_pending(void)
{
    if(!chat_py_digits()[0])return 0;
    if(!chat_py_candidate_count())return -1;
    commit(0);return 0;
}
static void on_candidate(lv_event_t *e) {commit((unsigned)(uintptr_t)lv_event_get_user_data(e));}
static void shift_refresh(void)
{
    for(unsigned i=0;i<26;++i) if(s_letters[i]) {
        char text[2]={(char)(LETTERS[i][0]-(s_shift?32:0)),0};set_label(s_letters[i],text);
    }
    if(s_shift_btn)lv_obj_set_style_bg_color(s_shift_btn,lv_color_hex(s_shift?0x3D7EFF:0x242A33),0);
}
static void on_key(lv_event_t *e)
{
    const char *txt=(const char *)lv_event_get_user_data(e);
    if(!txt || !s_target)return;
    if(lv_event_get_code(e)==LV_EVENT_LONG_PRESSED_REPEAT && strcmp(txt,"退格"))return;
    if(!strcmp(txt,"中/EN")) {chat_kb_toggle_mode();return;}
    if(!strcmp(txt,"发送")) {if(s_send_hook)s_send_hook();return;}
    if(!strcmp(txt,"123") || !strcmp(txt,"ABC") || !strcmp(txt,"返回")) {s_symbols=!s_symbols;chat_kb_rebuild();return;}
    if(!strcmp(txt,"大写")) {s_shift=!s_shift;shift_refresh();return;}
    if(!strcmp(txt,">") || !strcmp(txt,"选字")) {chat_py_next_page();strip_refresh();return;}
    if(!strcmp(txt,"<")) {chat_py_prev_page();strip_refresh();return;}
    if(!strcmp(txt,"退格")) {
        if(chat_py_digits()[0]) {chat_py_backspace();strip_refresh();}
        else lv_textarea_delete_char(s_target);
        return;
    }
    if(!strcmp(txt,"清空")) {lv_textarea_set_text(s_target,"");chat_py_reset();strip_refresh();return;}
    if(s_mode_k9 && !s_symbols && txt[0]>='2' && txt[0]<='9' && !txt[1]) {
        (void)chat_py_push_digit(txt[0]);strip_refresh();return;
    }
    if(!strcmp(txt,"空格")) {
        if(chat_py_digits()[0]) {chat_kb_commit_pending();return;}
        lv_textarea_add_text(s_target," ");return;
    }
    if(chat_kb_commit_pending()!=0)return;
    if(!s_mode_k9 && !s_symbols && !txt[1] && txt[0]>='a' && txt[0]<='z') {
        char t[2]={(char)(txt[0]-(s_shift?32:0)),0};lv_textarea_add_text(s_target,t);
        if(s_shift) {s_shift=0;shift_refresh();}
    } else lv_textarea_add_text(s_target,txt);
}
static lv_obj_t *add_key(lv_obj_t *parent,const char *text,const char *sub,int x,int y,int w,int h)
{
    lv_obj_t *btn=lv_button_create(parent),*lbl;
    lv_obj_set_pos(btn,x,y);lv_obj_set_size(btn,w,h);
    lv_obj_set_style_radius(btn,7,0);lv_obj_set_style_bg_color(btn,lv_color_hex(0x242A33),0);
    lv_obj_set_style_bg_color(btn,lv_color_hex(0x466080),LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(btn,0,0);lv_obj_set_style_pad_all(btn,0,0);
    lv_obj_remove_flag(btn,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(btn,on_key,LV_EVENT_CLICKED,(void *)text);
    if(!strcmp(text,"退格"))lv_obj_add_event_cb(btn,on_key,LV_EVENT_LONG_PRESSED_REPEAT,(void *)text);
    lbl=lv_label_create(btn);lv_label_set_text(lbl,text);
    lv_obj_set_style_text_font(lbl,strlen(text)==1?LATIN_FONT:KB_FONT,0);
    lv_obj_set_style_text_color(lbl,lv_color_hex(0xE8EDF2),0);
    if(sub && *sub) {
        lv_obj_align(lbl,LV_ALIGN_TOP_MID,0,8);
        lbl=lv_label_create(btn);lv_label_set_text(lbl,sub);
        lv_obj_set_style_text_font(lbl,KB_FONT,0);lv_obj_set_style_text_color(lbl,lv_color_hex(0xB6C1CF),0);
        lv_obj_align(lbl,LV_ALIGN_BOTTOM_MID,0,-8);
    } else lv_obj_center(lbl);
    return btn;
}
static void build_strip(void)
{
    s_strip=lv_obj_create(s_box);lv_obj_set_pos(s_strip,6,4);lv_obj_set_size(s_strip,468,100);
    lv_obj_set_style_bg_opa(s_strip,LV_OPA_TRANSP,0);lv_obj_set_style_border_width(s_strip,0,0);
    lv_obj_set_style_pad_all(s_strip,0,0);lv_obj_remove_flag(s_strip,LV_OBJ_FLAG_SCROLLABLE);
    s_digits_lbl=lv_label_create(s_strip);lv_obj_set_pos(s_digits_lbl,2,6);lv_obj_set_width(s_digits_lbl,356);
    lv_obj_set_style_text_font(s_digits_lbl,KB_FONT,0);lv_label_set_long_mode(s_digits_lbl,LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_color(s_digits_lbl,lv_color_hex(0xB6C1CF),0);lv_label_set_text(s_digits_lbl,"");
    add_key(s_strip,"<","",368,0,44,30);add_key(s_strip,">","",418,0,44,30);
    for(unsigned i=0;i<CAND_MAX;++i) {
        lv_obj_t *b=lv_button_create(s_strip),*l; s_cand_btn[i]=b;
        lv_obj_set_pos(b,2+(int)i*93,36);lv_obj_set_size(b,88,58);
        lv_obj_set_style_bg_color(b,lv_color_hex(0x2A3644),0);lv_obj_set_style_shadow_width(b,0,0);
        lv_obj_set_style_pad_all(b,0,0);lv_obj_set_style_radius(b,6,0);
        lv_obj_add_event_cb(b,on_candidate,LV_EVENT_CLICKED,(void *)(uintptr_t)i);
        l=lv_label_create(b);lv_obj_set_style_text_font(l,KB_FONT,0);lv_obj_align(l,LV_ALIGN_TOP_MID,0,8);lv_label_set_text(l,"");
        l=lv_label_create(b);lv_obj_set_width(l,82);lv_label_set_long_mode(l,LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(l,KB_FONT,0);lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
        lv_obj_set_style_text_color(l,lv_color_hex(0xA9B9CB),0);lv_obj_align(l,LV_ALIGN_BOTTOM_MID,0,-6);lv_label_set_text(l,"");
    }
}
void chat_kb_rebuild(void)
{
    static const char *const tops[16]={"123","2","3","退格","4","5","6","清空","7","8","9","选字","中/EN","。","空格","发送"};
    static const char *const subs[16]={"符号","abc","def","","ghi","jkl","mno","","pqrs","tuv","wxyz","","","","",""};
    static const char *const symbols[29]={"1","2","3","4","5","6","7","8","9","0","@","#","$","%","&","-","+","(",")","/","!","?",":",";","\"","'","=","_","*"};
    if(!s_box)return;
    lv_obj_clean(s_box);s_digits_lbl=s_strip=s_shift_btn=NULL;
    memset(s_cand_btn,0,sizeof(s_cand_btn));memset(s_letters,0,sizeof(s_letters));
    if(s_mode_k9 && !s_symbols) {
        build_strip();
        for(unsigned i=0;i<16;++i)add_key(s_box,tops[i],subs[i],8+(int)(i%4)*117,112+(int)(i/4)*71,111,65);
        strip_refresh();
        IM_LOGI("KB|mode=k9 candidates=5 phrases=110");
    } else {
        lv_obj_t *hint=lv_label_create(s_box);lv_label_set_text(hint,s_symbols?"数字 / 符号":"English / QWERTY");
        lv_obj_set_style_text_font(hint,KB_FONT,0);lv_obj_set_style_text_color(hint,lv_color_hex(0xA9B9CB),0);lv_obj_set_pos(hint,12,10);
        if(s_symbols) {
            for(unsigned i=0;i<29;++i)add_key(s_box,symbols[i],"",7+(int)(i%10)*47,40+(int)(i/10)*86,43,80);
            add_key(s_box,"退格","",430,212,43,80);
        } else {
            for(unsigned i=0;i<26;++i) {
                int x=i<10?7+(int)i*47:i<19?30+(int)(i-10)*47:68+(int)(i-19)*47;
                int y=i<10?40:i<19?126:212;
                lv_obj_t *key=add_key(s_box,LETTERS[i],"",x,y,43,80);s_letters[i]=lv_obj_get_child(key,0);
            }
            s_shift_btn=add_key(s_box,"大写","",7,212,54,80);add_key(s_box,"退格","",401,212,72,80);shift_refresh();
        }
        add_key(s_box,"中/EN","",6,300,66,86);
        add_key(s_box,s_symbols?(s_mode_k9?"返回":"ABC"):"123","",78,300,62,86);
        add_key(s_box,",","",146,300,40,86);add_key(s_box,"空格","",192,300,140,86);
        add_key(s_box,".","",338,300,40,86);add_key(s_box,"发送","",384,300,90,86);
        IM_LOGI("KB|mode=%s layout=QWERTY-10/9/7 key=43x80",s_symbols?"symbols":"k26");
    }
}
void chat_kb_toggle_mode(void)
{
    if(chat_kb_commit_pending()!=0)return;
    s_mode_k9=!s_mode_k9;s_symbols=0;s_shift=0;chat_kb_rebuild();
}
int chat_kb_is_k9(void) {return s_mode_k9;}
lv_obj_t *chat_kb_create(lv_obj_t *parent,lv_obj_t *target,void (*on_send)(void))
{
    s_send_hook=on_send;s_target=target;s_box=lv_obj_create(parent);
    lv_obj_set_size(s_box,KB_W,KB_H);lv_obj_align(s_box,LV_ALIGN_BOTTOM_MID,0,0);
    lv_obj_set_style_bg_color(s_box,lv_color_hex(0x121519),0);lv_obj_set_style_border_width(s_box,0,0);
    lv_obj_set_style_radius(s_box,0,0);lv_obj_set_style_pad_all(s_box,0,0);lv_obj_remove_flag(s_box,LV_OBJ_FLAG_SCROLLABLE);
    chat_kb_rebuild();lv_obj_add_flag(s_box,LV_OBJ_FLAG_HIDDEN);return s_box;
}
#ifdef CHAT_REVIEW_SELFTEST
#include "chat_ui.h"
void chat_kb_review_open(void)
{
    chat_py_reset();
    if(!s_mode_k9)chat_kb_toggle_mode();
    strip_refresh();
    lv_obj_send_event(s_target,LV_EVENT_CLICKED,NULL);
    lv_obj_update_layout(s_box);
}
int chat_kb_review_point(char digit,lv_point_t *point)
{
    for(unsigned i=0;i<lv_obj_get_child_count(s_box);i++) {
        lv_obj_t *b=lv_obj_get_child(s_box,i);
        if(!lv_obj_check_type(b,&lv_button_class))continue;
        const char *label=lv_label_get_text(lv_obj_get_child(b,0));
        if(label[0]==digit && !label[1]) {
            lv_area_t a;lv_obj_get_coords(b,&a);
            point->x=(a.x1+a.x2)/2;point->y=(a.y1+a.y2)/2;return 1;
        }
    }
    return 0;
}
static int review_click(const char *label)
{
    for(unsigned i=0;i<lv_obj_get_child_count(s_box);++i) {
        lv_obj_t *b=lv_obj_get_child(s_box,i);if(!lv_obj_check_type(b,&lv_button_class))continue;
        lv_obj_t *t=lv_obj_get_child(b,0);
        if(t && !strcmp(lv_label_get_text(t),label)) {lv_obj_send_event(b,LV_EVENT_CLICKED,NULL);return 0;}
    }
    return -1;
}
int chat_kb_review_test(void)
{
    int pass=1;uint32_t start=sys_time_get_ms();
    if(!s_target||!s_box)return 0;
    chat_py_reset();if(!s_mode_k9)chat_kb_toggle_mode();
    lv_textarea_set_text(s_target,"");
    for(const char *p="64426";*p;++p) {char t[2]={*p,0};pass&=review_click(t)==0;}
    pass&=chat_py_candidate(0) && !strcmp(chat_py_candidate(0),"你好");
    lv_obj_send_event(s_cand_btn[0],LV_EVENT_CLICKED,NULL);
    pass&=!strcmp(lv_textarea_get_text(s_target),"你好");
    pass&=review_click("退格")==0 && !strcmp(lv_textarea_get_text(s_target),"你");
    pass&=review_click("清空")==0;
    pass&=review_click("中/EN")==0 && !s_mode_k9;
    lv_obj_update_layout(s_box);
    pass&=lv_obj_get_x(lv_obj_get_parent(s_letters[0]))<lv_obj_get_x(lv_obj_get_parent(s_letters[9]));
    pass&=lv_obj_get_y(lv_obj_get_parent(s_letters[0]))==lv_obj_get_y(lv_obj_get_parent(s_letters[9]));
    pass&=review_click("大写")==0 && review_click("H")==0 && review_click("i")==0;
    pass&=review_click("空格")==0 && review_click("123")==0 && review_click("2")==0 && review_click("!")==0;
    pass&=!strcmp(lv_textarea_get_text(s_target),"Hi 2!");
    pass&=review_click("退格")==0 && !strcmp(lv_textarea_get_text(s_target),"Hi 2");
    chat_ui_review_toggle_ime();pass&=s_mode_k9;
    pass&=review_click("清空")==0 && !*lv_textarea_get_text(s_target);
    IM_LOGI("REVIEW|keyboard|%s|phrase/QWERTY/shift/symbol/space/backspace/toggle|ms=%lu",pass?"PASS":"FAIL",(unsigned long)(sys_time_get_ms()-start));
    return pass;
}
#endif
