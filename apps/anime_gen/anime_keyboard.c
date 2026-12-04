#include "anime_keyboard.h"
#include "anime_ime.h"
#include "anime_prompt_review.h"
#include <stdint.h>
#include <string.h>

LV_FONT_DECLARE(lv_font_chat_sc_16);
enum { T9, PINYIN, ENGLISH, SYMBOLS };
static AnimeIme ime;
static lv_obj_t *panel,*target,*editor,*keypad,*status,*composition;
static lv_obj_t *choices[ANIME_IME_PAGE],*modes[3];
static unsigned mode,language;
static int caps;
static void (*show_preview)(void);
static const char *const pinyin_keys[]={
    "q","w","e","r","t","y","u","i","o","p","\n",
    "a","s","d","f","g","h","j","k","l","\n",
    "符号","z","x","c","v","b","n","m","退格","\n",
    "，","。","空格","预览",""
};
static const char *const english_keys[]={
    "q","w","e","r","t","y","u","i","o","p","\n",
    "a","s","d","f","g","h","j","k","l","\n",
    "大写","z","x","c","v","b","n","m","退格","\n",
    "符号",",","空格",".","预览",""
};
static const char *const upper_keys[]={
    "Q","W","E","R","T","Y","U","I","O","P","\n",
    "A","S","D","F","G","H","J","K","L","\n",
    "小写","Z","X","C","V","B","N","M","退格","\n",
    "符号",",","空格",".","预览",""
};
static const char *const t9_keys[]={
    "1\n符号","2\nABC","3\nDEF","\n",
    "4\nGHI","5\nJKL","6\nMNO","\n",
    "7\nPQRS","8\nTUV","9\nWXYZ","\n",
    "，","。","空格","预览","退格",""
};
static const char *const symbol_keys[]={
    "1","2","3","4","5","6","7","8","9","0","\n",
    "!","?","@","#","(",")",":",";","-","\n",
    "、","，","。","！","？","；","退格","\n",
    "返回","空格","预览",""
};

static int append(const char *text)
{
    if(strlen(lv_textarea_get_text(editor))+strlen(text)>=ANIME_SUBJECT_BYTES){
        lv_label_set_text(status,"提示词已达长度上限");return 0;
    }
    lv_textarea_add_text(editor,text);
    lv_label_set_text(status,"");
    return 1;
}

static void refresh_candidates(void)
{
    char label[80];
    if(ime.length)
        lv_snprintf(label,sizeof(label),"%s    %u/%u",ime.input,(unsigned)ime.page+1,anime_ime_pages(&ime));
    else
        lv_snprintf(label,sizeof(label),"%s",mode==PINYIN?"连续输入全拼":mode==T9?"连续输入九键拼音":"");
    if(strcmp(lv_label_get_text(composition),label))lv_label_set_text(composition,label);
    for(unsigned i=0;i<ANIME_IME_PAGE;i++){
        unsigned used=0;
        const char *text=anime_ime_candidate(&ime,i,&used);
        lv_obj_t *button=lv_obj_get_parent(choices[i]);
        if(text){
            if(strcmp(lv_label_get_text(choices[i]),text))lv_label_set_text(choices[i],text);
            if(lv_obj_has_flag(button,LV_OBJ_FLAG_HIDDEN))lv_obj_remove_flag(button,LV_OBJ_FLAG_HIDDEN);
        }else if(!lv_obj_has_flag(button,LV_OBJ_FLAG_HIDDEN))lv_obj_add_flag(button,LV_OBJ_FLAG_HIDDEN);
    }
}

static int pick(unsigned slot)
{
    unsigned consumed=0;
    const char *text=anime_ime_candidate(&ime,slot,&consumed);
    if(!text || !append(text))return 0;
    anime_ime_accept(&ime,consumed);refresh_candidates();
    return 1;
}

static int commit(void)
{
    while(ime.length){
        if(!pick(0)){
            if(!lv_label_get_text(status)[0])lv_label_set_text(status,"请修改拼音或按退格");
            return 0;
        }
    }
    return 1;
}

static void update_layout(void)
{
    const char *const *keys=mode==PINYIN?pinyin_keys:mode==T9?t9_keys:
                            mode==ENGLISH?(caps?upper_keys:english_keys):symbol_keys;
    lv_buttonmatrix_set_map(keypad,keys);
    lv_buttonmatrix_set_button_ctrl_all(keypad,LV_BUTTONMATRIX_CTRL_NO_REPEAT);
    for(unsigned i=0,id=0;keys[i][0];i++){
        const char *key=keys[i];
        if(!strcmp(key,"\n"))continue;
        if(!strcmp(key,"空格"))lv_buttonmatrix_set_button_width(keypad,id,3);
        if(!strcmp(key,"退格"))lv_buttonmatrix_clear_button_ctrl(keypad,id,LV_BUTTONMATRIX_CTRL_NO_REPEAT);
        id++;
    }
    for(unsigned i=0;i<3;i++){
        if(i==mode)lv_obj_add_state(modes[i],LV_STATE_CHECKED);
        else lv_obj_remove_state(modes[i],LV_STATE_CHECKED);
    }
    refresh_candidates();
}

static void choose_mode(unsigned next)
{
    if(next==mode || !commit())return;
    mode=next;caps=0;
    if(next!=SYMBOLS)language=next;
    anime_ime_reset(&ime,mode==T9);
    update_layout();
}

static void close_editor(void)
{
    lv_obj_delete(panel);
    panel=NULL;
}

static void finish(int preview)
{
    if(!commit())return;
    lv_textarea_set_text(target,lv_textarea_get_text(editor));
    close_editor();
    if(preview && show_preview)show_preview();
}

static void key_press(lv_event_t *event)
{
    (void)event;
    unsigned id=lv_buttonmatrix_get_selected_button(keypad);
    const char *key=lv_buttonmatrix_get_button_text(keypad,id);
    if(!key)return;
    if(mode==PINYIN && key[0]>='a' && key[0]<='z' && !key[1]){
        anime_ime_add(&ime,key[0]);refresh_candidates();return;
    }
    if(mode==T9 && key[0]>='2' && key[0]<='9' && key[1]=='\n'){
        anime_ime_add(&ime,key[0]);refresh_candidates();return;
    }
    if(mode==T9 && !strcmp(key,"1\n符号")){choose_mode(SYMBOLS);return;}
    if(!strcmp(key,"退格")){
        lv_label_set_text(status,"");
        if(ime.length){anime_ime_back(&ime);refresh_candidates();}
        else lv_textarea_delete_char(editor);
    }else if(!strcmp(key,"符号"))choose_mode(SYMBOLS);
    else if(!strcmp(key,"返回"))choose_mode(language);
    else if(!strcmp(key,"小写") || !strcmp(key,"大写")){caps=!caps;update_layout();}
    else if(!strcmp(key,"预览"))finish(1);
    else if(!strcmp(key,"空格")){
        if(ime.length)pick(0);
        else append(" ");
    }else if(commit())append(key);
}

static void control(lv_event_t *event)
{
    unsigned id=(unsigned)(uintptr_t)lv_event_get_user_data(event);
    if(id<3){choose_mode(id);return;}
    switch(id){
    case 3: close_editor();break;
    case 4: finish(0);break;
    case 5:
        lv_textarea_set_text(editor,"");lv_label_set_text(status,"");
        anime_ime_reset(&ime,mode==T9);refresh_candidates();break;
    case 6: case 7: anime_ime_page(&ime,id==6?-1:1);refresh_candidates();break;
    default: pick(id-8);break;
    }
}

static lv_obj_t *button(const char *name,int x,int y,int w,int h,unsigned id)
{
    lv_obj_t *b=lv_button_create(panel);
    lv_obj_set_pos(b,x,y);lv_obj_set_size(b,w,h);
    lv_obj_set_style_pad_all(b,0,0);lv_obj_set_style_shadow_width(b,0,0);
    lv_obj_set_style_bg_color(b,lv_color_hex(0x36434f),0);
    lv_obj_set_style_bg_color(b,lv_color_hex(0x176d85),LV_STATE_CHECKED);
    lv_obj_add_event_cb(b,control,LV_EVENT_CLICKED,(void *)(uintptr_t)id);
    lv_obj_t *label=lv_label_create(b);lv_label_set_text(label,name);lv_obj_center(label);
    return label;
}

int anime_keyboard_active(void){return panel!=NULL;}

void anime_keyboard_open(lv_obj_t *input,void (*preview)(void))
{
    if(panel)return;
    target=input;show_preview=preview;
    mode=language;caps=0;anime_ime_reset(&ime,mode==T9);
    panel=lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel,LV_PCT(100),LV_PCT(100));
    lv_obj_set_style_bg_color(panel,lv_color_hex(0x181d22),0);
    lv_obj_set_style_bg_opa(panel,LV_OPA_COVER,0);
    lv_obj_set_style_text_font(panel,&lv_font_chat_sc_16,0);
    lv_obj_set_style_text_color(panel,lv_color_hex(0xe5e3dd),0);
    lv_obj_remove_flag(panel,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(panel,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *title=lv_label_create(panel);lv_obj_set_pos(title,16,24);
    lv_label_set_text(title,"输入提示词");
    button("清空",186,12,82,42,5);
    button("取消",276,12,82,42,3);
    button("完成",366,12,98,42,4);
    editor=lv_textarea_create(panel);
    lv_obj_set_pos(editor,16,64);lv_obj_set_size(editor,448,254);
    lv_obj_set_style_text_color(editor,lv_color_hex(0x26313b),0);
    lv_textarea_set_max_length(editor,ANIME_SUBJECT_BYTES-1);
    lv_textarea_set_text(editor,lv_textarea_get_text(target));
    status=lv_label_create(panel);lv_obj_set_pos(status,16,324);lv_label_set_text(status,"");
    static const char *const modes_text[]={"九键","全拼","英文"};
    for(unsigned i=0;i<3;i++)modes[i]=lv_obj_get_parent(button(modes_text[i],16+i*83,352,75,40,i));
    button("<",368,352,44,40,6);button(">",420,352,44,40,7);
    composition=lv_label_create(panel);
    lv_obj_set_pos(composition,16,404);lv_obj_set_width(composition,448);
    lv_label_set_long_mode(composition,LV_LABEL_LONG_DOT);lv_label_set_text(composition,"");
    for(unsigned i=0;i<ANIME_IME_PAGE;i++){
        choices[i]=button("",16+i*152,433,144,52,8+i);
        lv_obj_set_width(choices[i],132);lv_label_set_long_mode(choices[i],LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(choices[i],LV_TEXT_ALIGN_CENTER,0);
    }
    keypad=lv_buttonmatrix_create(panel);
    lv_obj_set_pos(keypad,10,499);lv_obj_set_size(keypad,460,339);
    lv_obj_set_style_text_font(keypad,&lv_font_chat_sc_16,LV_PART_ITEMS);
    lv_obj_set_style_pad_all(keypad,5,0);
    lv_obj_add_event_cb(keypad,key_press,LV_EVENT_VALUE_CHANGED,NULL);
    update_layout();
}
