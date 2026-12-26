#include "npd_scene_priv.h"
#include "npd_ui.h"
#include "npd_sim.h"
#include "npd_game.h"

static void fmt_time(char *out, float sec)
{
    int t = (int)sec;
    if (t < 0) t = 0;
    if (t > 5999) t = 5999;
    const int mm = t / 60, ss = t % 60;
    out[0] = (char)('0' + mm / 10); out[1] = (char)('0' + mm % 10);
    out[2] = ':'; out[3] = (char)('0' + ss / 10); out[4] = (char)('0' + ss % 10); out[5] = 0;
}


static void draw_cards(uint16_t *fb, uint32_t stride, const npd_sim_t *s, const npd_ui_t *ui)
{
    npd_draw_blend(fb,stride,0,0,480,854,COL_DARK,24);
    npd_draw_fill(fb,stride,0,0,480,64,COL_DARK);
    pixel_heading(fb,stride,32,"选择遗物","CHOOSE A RELIC");
    for (int i = 0; i < s->card_count && i < 3; ++i) {
        int mod = s->cards[i];
        if ((unsigned)mod >= NPD_MOD_COUNT) continue;
        float l,t,r,b;
        npd_ui_card_rect(i,&l,&t,&r,&b);
        int y = (int)t;
        int hot = ui->hover_card == i || ui->press_card == i;
        int level = npd_clampi(s->mods[mod]+1,1,3);
        pixel_plate(fb,stride,l,t,r,b,hot);
        pixel_disc(fb,stride,102,y+80,48,COL_DARK);
        pixel_disc(fb,stride,102,y+80,44,hot ? COL_AMBER : COL_BRASS);
        pixel_disc(fb,stride,102,y+80,42,COL_IRON);
        pixel_disc(fb,stride,102,y+80,36,COL_DARK);
        pixel_part(fb,stride,ART_MOD0+mod,102,y+80,0);
        npd_text_draw_shadow(fb,stride,3,166,y+28,npd_mod_name(mod),hot ? COL_AMBER : COL_BONE,32,COL_DARK);
        for (int k = 0; k < 3; ++k) {
            int x = 370+k*14;
            pixel_disc(fb,stride,x,y+44,6,COL_DARK);
            pixel_disc(fb,stride,x,y+44,4,k < level ? npd_mod_color(mod) : COL_IRON);
        }
        npd_draw_fill(fb,stride,166,y+72,408,y+74,COL_RUST);
        npd_ui_text_wrap(fb,stride,1,166,y+88,250,24,npd_mod_desc(mod,level),0xe6d7,32,2);
    }
    npd_text_draw_centered_shadow(fb,stride,1,240,710,"点击铁牌或按 1 / 2 / 3 选择",COL_BONE,32,COL_DARK);
    npd_text_draw_centered(fb,stride,1,240,778,"下一关",COL_BRASS,32);
    npd_text_draw_centered(fb,stride,2,240,808,npd_stage_name(s->stage+1),COL_AMBER,32);
}

static void stat_row(uint16_t *fb, uint32_t stride, int y, const char *label, const char *value)
{
    npd_text_draw(fb,stride,1,94,y,label,0xe6d7,32);
    npd_text_draw_right(fb,stride,2,386,y-2,value,COL_BONE,32);
    npd_draw_fill(fb,stride,94,y+26,386,y+28,COL_IRON);
}

static void draw_result(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    npd_draw_blend(fb,stride,0,0,480,854,COL_DARK,23);
    npd_draw_fill(fb,stride,0,0,480,64,COL_DARK);
    pixel_heading(fb,stride,40,s->win ? "胜利" : "战败",s->win ? "VICTORY" : "DEFEATED");
    pixel_guardian(fb,stride,s->stage,240,206,NULL);
    if (s->loop) {
        char lap[16];
        npd_fmt_u32_commas(s->loop+1,lap);
        npd_text_draw_centered(fb,stride,0,60,164,"LOOP",COL_BRASS,32);
        npd_text_draw_centered(fb,stride,1,60,188,lap,COL_AMBER,32);
    }
    pixel_plate(fb,stride,48,266,432,668,0);
    char buf[24];
    npd_text_draw_centered(fb,stride,1,240,298,"最终得分",COL_BONE,32);
    int n = npd_fmt_u32_commas(s->score,buf);
    npd_draw_fill(fb,stride,86,326,394,366,COL_DARK);
    int pitch = n > 12 ? 3 : 4;
    pixel_dmd(fb,stride,240-n*3*pitch,334,buf,pitch);
    npd_fmt_u32_commas(s->max_combo,buf);
    stat_row(fb,stride,384,"最高连击",buf);
    npd_fmt_u32_commas(s->kills,buf);
    stat_row(fb,stride,424,"击毁敌数",buf);
    fmt_time(buf,s->run_time);
    stat_row(fb,stride,464,"本局用时",buf);
    npd_fmt_u32_commas(s->damage_dealt,buf);
    stat_row(fb,stride,504,"造成伤害",buf);
    int count = 0;
    for (int m = 0; m < NPD_MOD_COUNT; ++m) count += s->mods[m] > 0;
    if (!count) npd_text_draw_centered(fb,stride,1,240,582,"暂无遗物",COL_STEEL,32);
    int step = count > 4 ? 80 : 84, cols = count > 4 ? 4 : count;
    int i = 0;
    for (int m = 0; m < NPD_MOD_COUNT; ++m) {
        if (!s->mods[m]) continue;
        int x = 240-(cols-1)*step/2+(i%cols)*step;
        int y = count > 4 ? 566+(i/cols)*48 : 586;
        if (count <= 4) pixel_part(fb,stride,ART_MOD0+m,x,y,0);
        npd_text_draw_centered(fb,stride,0,x,y+(count <= 4 ? 34 : 0),npd_mod_tag(m),npd_mod_color(m),32);
        for (int k = 0; k < s->mods[m]; ++k)
            dot(fb,stride,x+6*k-3*(s->mods[m]-1),y+(count <= 4 ? 54 : 20),COL_AMBER);
        ++i;
    }
    if (s->win) pixel_button(fb,stride,8,"继续无尽挑战",1);
    pixel_button(fb,stride,6,"再来一局",!s->win);
    pixel_button(fb,stride,7,"返回标题",0);
}

void npd_ui_draw_page(uint16_t *fb, uint32_t stride, const npd_sim_t *s, const npd_ui_t *ui)
{
    if (!s || !ui) return;
    switch (s->state) {
    case NPD_ST_TITLE: npd_ui_draw_title(fb,stride,s,ui); break;
    case NPD_ST_CARD: draw_cards(fb,stride,s,ui); break;
    case NPD_ST_CLEAR: npd_ui_draw_clear(fb,stride,s,ui); break;
    case NPD_ST_PAUSE: npd_ui_draw_pause(fb,stride,s,ui); break;
    case NPD_ST_RESULT: draw_result(fb,stride,s); break;
    default: break;
    }
}
