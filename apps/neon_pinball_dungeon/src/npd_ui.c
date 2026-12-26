/* Shared arcade controls and fixed cabinet hit regions. */
#include "npd_ui.h"
#include "npd_render.h"
#include "npd_sim.h"
#include "npd_font.h"
#include "npd_math.h"
#include "npd_pixels.h"
#include "npd_scene_priv.h"

extern npd_sim_t npd_g_sim;
extern npd_ui_t npd_g_ui;
extern int npd_g_demo;

int npd_ui_text_wrap(uint16_t *fb, uint32_t stride, int tier, int x, int y, int maxw, int line_h,
                     const char *text, uint16_t color, int alpha, int max_lines)
{
    char line[192];
    int lines = 0;
    int pos = 0;
    int n = 0;
    line[0] = '\0';
    for (;;) {
        const int start = pos;
        const uint32_t cp = npd_utf8_next(text, &pos);
        if (cp == 0) break;
        const int clen = pos - start;
        if (n + clen >= (int)sizeof(line) - 1) break;
        for (int k = 0; k < clen; ++k) line[n + k] = text[start + k];
        line[n + clen] = '\0';
        if (cp==0xff0c && lines==0 && npd_font_measure(tier,text)>maxw &&
            npd_font_measure(tier,line)<=maxw && npd_font_measure(tier,text+pos)<=maxw) {
            npd_text_draw(fb,stride,tier,x,y,line,color,alpha);
            y+=line_h;
            ++lines;
            n=0;
        } else if (n > 0 && npd_font_measure(tier, line) > (uint16_t)maxw) {
            line[n] = '\0';
            npd_text_draw(fb, stride, tier, x, y, line, color, alpha);
            y += line_h;
            lines++;
            if (lines >= max_lines) return y;
            n = 0;
            for (int k = 0; k < clen; ++k) line[n + k] = text[start + k];
            line[n + clen] = '\0';
            n += clen;
        } else {
            n += clen;
        }
    }
    if (n > 0 && lines < max_lines) {
        npd_text_draw(fb, stride, tier, x, y, line, color, alpha);
        y += line_h;
    }
    return y;
}

/* ------------------------------------------------------------------ */
/* layout rectangles (shared by draw + hit test)                       */
/* ------------------------------------------------------------------ */
#define RECT_TITLE_PRIMARY_X0 90
#define RECT_TITLE_PRIMARY_Y0 580
#define RECT_TITLE_PRIMARY_X1 390
#define RECT_TITLE_PRIMARY_Y1 656
#define RECT_TITLE_SECONDARY_X0 140
#define RECT_TITLE_SECONDARY_Y0 668
#define RECT_TITLE_SECONDARY_X1 340
#define RECT_TITLE_SECONDARY_Y1 722

#define RECT_HUD_PAUSE_X0 438
#define RECT_HUD_PAUSE_Y0 8
#define RECT_HUD_PAUSE_X1 474
#define RECT_HUD_PAUSE_Y1 38

#define RECT_PAUSE_RESUME_X0 110
#define RECT_PAUSE_RESUME_Y0 372
#define RECT_PAUSE_RESUME_X1 370
#define RECT_PAUSE_RESUME_Y1 432
#define RECT_PAUSE_RESTART_X0 110
#define RECT_PAUSE_RESTART_Y0 446
#define RECT_PAUSE_RESTART_X1 370
#define RECT_PAUSE_RESTART_Y1 500
#define RECT_PAUSE_TITLE_X0 110
#define RECT_PAUSE_TITLE_Y0 514
#define RECT_PAUSE_TITLE_X1 370
#define RECT_PAUSE_TITLE_Y1 560

#define RECT_RESULT_RESTART_X0 56
#define RECT_RESULT_RESTART_Y0 760
#define RECT_RESULT_RESTART_X1 232
#define RECT_RESULT_RESTART_Y1 814
#define RECT_RESULT_TITLE_X0 248
#define RECT_RESULT_TITLE_Y0 760
#define RECT_RESULT_TITLE_X1 424
#define RECT_RESULT_TITLE_Y1 814
#define RECT_RESULT_ENDLESS_X0 140
#define RECT_RESULT_ENDLESS_Y0 696
#define RECT_RESULT_ENDLESS_X1 340
#define RECT_RESULT_ENDLESS_Y1 742

void npd_ui_card_rect(int index, float *x0, float *y0, float *x1, float *y1)
{
    if (index < 0 || index > 2) index = 0;
    const float y = 140.f + (float)index * 180.f;
    if (x0) *x0 = 30.f;
    if (y0) *y0 = y;
    if (x1) *x1 = 450.f;
    if (y1) *y1 = y + 164.f;
}

int npd_ui_button_rect(int id, float *x0, float *y0, float *x1, float *y1)
{
    float a = 0, b = 0, c = 0, d = 0;
    switch (id) {
    case 1: a = RECT_TITLE_PRIMARY_X0; b = RECT_TITLE_PRIMARY_Y0; c = RECT_TITLE_PRIMARY_X1; d = RECT_TITLE_PRIMARY_Y1; break;
    case 2: a = RECT_TITLE_SECONDARY_X0; b = RECT_TITLE_SECONDARY_Y0; c = RECT_TITLE_SECONDARY_X1; d = RECT_TITLE_SECONDARY_Y1; break;
    case 3: a = RECT_HUD_PAUSE_X0; b = RECT_HUD_PAUSE_Y0; c = RECT_HUD_PAUSE_X1; d = RECT_HUD_PAUSE_Y1; break;
    case 4: a = RECT_PAUSE_RESUME_X0; b = RECT_PAUSE_RESUME_Y0; c = RECT_PAUSE_RESUME_X1; d = RECT_PAUSE_RESUME_Y1; break;
    case 5: a = RECT_PAUSE_RESTART_X0; b = RECT_PAUSE_RESTART_Y0; c = RECT_PAUSE_RESTART_X1; d = RECT_PAUSE_RESTART_Y1; break;
    case 6: a = RECT_RESULT_RESTART_X0; b = RECT_RESULT_RESTART_Y0; c = RECT_RESULT_RESTART_X1; d = RECT_RESULT_RESTART_Y1; break;
    case 7:
        if (npd_g_sim.state == NPD_ST_PAUSE) { a = RECT_PAUSE_TITLE_X0; b = RECT_PAUSE_TITLE_Y0; c = RECT_PAUSE_TITLE_X1; d = RECT_PAUSE_TITLE_Y1; }
        else { a = RECT_RESULT_TITLE_X0; b = RECT_RESULT_TITLE_Y0; c = RECT_RESULT_TITLE_X1; d = RECT_RESULT_TITLE_Y1; }
        break;
    case 8: a = RECT_RESULT_ENDLESS_X0; b = RECT_RESULT_ENDLESS_Y0; c = RECT_RESULT_ENDLESS_X1; d = RECT_RESULT_ENDLESS_Y1; break;
    default:
        if (id >= 16 && id <= 18) {
            float cx0, cy0, cx1, cy1;
            npd_ui_card_rect(id - 16, &cx0, &cy0, &cx1, &cy1);
            if (x0) *x0 = cx0; if (y0) *y0 = cy0; if (x1) *x1 = cx1; if (y1) *y1 = cy1;
            return 0;
        }
        return -1;
    }
    if (x0) *x0 = a; if (y0) *y0 = b; if (x1) *x1 = c; if (y1) *y1 = d;
    return 0;
}

int npd_ui_hit_test(const npd_sim_t *s, int x, int y)
{
    if (!s) return 0;
    const float fx = (float)x, fy = (float)y;
    switch (s->state) {
    case NPD_ST_TITLE: {
        float x0, y0, x1, y1;
        npd_ui_button_rect(1, &x0, &y0, &x1, &y1);
        if (fx >= x0 && fx < x1 && fy >= y0 && fy < y1) return 1;
        npd_ui_button_rect(2, &x0, &y0, &x1, &y1);
        if (fx >= x0 && fx < x1 && fy >= y0 && fy < y1) return 2;
        return 0;
    }
    case NPD_ST_PLAY: {
        if (fx >= RECT_HUD_PAUSE_X0 && fx < RECT_HUD_PAUSE_X1 && fy >= RECT_HUD_PAUSE_Y0 && fy < RECT_HUD_PAUSE_Y1) return 3;
        return 0;
    }
    case NPD_ST_PAUSE: {
        if (fx >= RECT_PAUSE_RESUME_X0 && fx < RECT_PAUSE_RESUME_X1 && fy >= RECT_PAUSE_RESUME_Y0 && fy < RECT_PAUSE_RESUME_Y1) return 4;
        if (fx >= RECT_PAUSE_RESTART_X0 && fx < RECT_PAUSE_RESTART_X1 && fy >= RECT_PAUSE_RESTART_Y0 && fy < RECT_PAUSE_RESTART_Y1) return 5;
        if (fx >= RECT_PAUSE_TITLE_X0 && fx < RECT_PAUSE_TITLE_X1 && fy >= RECT_PAUSE_TITLE_Y0 && fy < RECT_PAUSE_TITLE_Y1) return 7;
        return 0;
    }
    case NPD_ST_CARD: {
        for (int i = 0; i < 3 && i < (int)s->card_count; ++i) {
            float x0, y0, x1, y1;
            npd_ui_card_rect(i, &x0, &y0, &x1, &y1);
            if (fx >= x0 && fx < x1 && fy >= y0 && fy < y1) return 16 + i;
        }
        return 0;
    }
    case NPD_ST_RESULT: {
        if (fx >= RECT_RESULT_RESTART_X0 && fx < RECT_RESULT_RESTART_X1 && fy >= RECT_RESULT_RESTART_Y0 && fy < RECT_RESULT_RESTART_Y1) return 6;
        if (fx >= RECT_RESULT_TITLE_X0 && fx < RECT_RESULT_TITLE_X1 && fy >= RECT_RESULT_TITLE_Y0 && fy < RECT_RESULT_TITLE_Y1) return 7;
        if (s->win && fx >= RECT_RESULT_ENDLESS_X0 && fx < RECT_RESULT_ENDLESS_X1 && fy >= RECT_RESULT_ENDLESS_Y0 && fy < RECT_RESULT_ENDLESS_Y1) return 8;
        return 0;
    }
    default: return 0;
    }
}

uint16_t npd_mod_color(int mod)
{
    return mod == NPD_MOD_CHAIN || mod == NPD_MOD_PRISM || mod == NPD_MOD_SHIELD ?
           COL_FROST : mod == NPD_MOD_FIRE || mod == NPD_MOD_CRIT ? 0xfc46 : COL_AMBER;
}

void pixel_bolt(uint16_t *fb, uint32_t stride, int x, int y)
{
    pixel_disc(fb,stride,x,y,4,COL_DARK);
    npd_draw_fill(fb,stride,x-2,y-2,x+4,y+4,COL_STEEL);
    npd_draw_fill(fb,stride,x-2,y-2,x+2,y,COL_BONE);
    pixel_line(fb,stride,x-2,y+2,x+2,y-2,1,COL_IRON);
}

static void slab(uint16_t *fb, uint32_t stride, int l, int t, int r, int b, int cut, uint16_t c)
{
    npd_draw_fill(fb,stride,l,t+cut,r,b-cut,c);
    for (int j = 0; j < cut; j += 2) {
        int d = cut-j;
        npd_draw_fill(fb,stride,l+d,t+j,r-d,t+j+2,c);
        npd_draw_fill(fb,stride,l+d,b-2-j,r-d,b-j,c);
    }
}

/* Mirrored cast-bronze acanthus inlays. Each character is one 2px cell. */
static void filigree(uint16_t *fb, uint32_t stride, int x, int y, int dx, int dy)
{
    static const char leaf[][19] = {
        "    aabbba     b  ",
        "  abccbbbabbbbbba ",
        " abba   ba   aa   ",
        " bba   ab  b      ",
        "ac   abb abba     ",
        "ac  abb abc  a    ",
        "bb ab  aba        ",
        "bbab  aba         ",
        "baa  aba          ",
        "ab  ab            ",
        "ba  b             ",
        " b bba            ",
        " b  a             ",
        " ba               ",
        " b                ",
        "bb                ",
        " a                "
    };
    for (int j = 0; j < (int)(sizeof(leaf)/sizeof(leaf[0])); ++j) {
        for (int i = 0; leaf[j][i]; ++i) {
            char c = leaf[j][i];
            if (c != ' ') dot(fb,stride,x+2*i*dx,y+2*j*dy,
                              c == 'c' ? COL_AMBER : c == 'b' ? COL_BRASS : COL_RUST);
        }
    }
}

void pixel_plate(uint16_t *fb, uint32_t stride, int l, int t, int r, int b, int selected)
{
    uint16_t edge = selected ? COL_AMBER : COL_BRASS;
    slab(fb,stride,l,t+4,r,b+6,12,COL_DARK);
    slab(fb,stride,l,t,r,b,12,COL_DARK);
    slab(fb,stride,l+2,t+2,r-2,b-2,10,selected ? COL_BRASS : COL_STEEL);
    slab(fb,stride,l+4,t+4,r-4,b-2,10,COL_IRON);
    slab(fb,stride,l+8,t+8,r-8,b-8,6,COL_DARK);
    slab(fb,stride,l+10,t+10,r-10,b-10,6,selected ? 0x38c3 : 0x18c4);
    /* Hammer marks in the iron face and bronze corner straps. */
    for (int y = t+14; y < b-14; y += 6) {
        for (int x = l+14+(y*17)%24; x < r-20; x += 32) {
            int n = (x*37+y*13)%7;
            if (n < 4) npd_draw_fill(fb,stride,x,y,x+2*n,y+2,selected ? 0x48e3 : 0x2125);
        }
    }
    for (int i = 0; i < 4; ++i) {
        int dx = i&1 ? -1 : 1, dy = i&2 ? -1 : 1;
        int x = dx > 0 ? l+6 : r-8, y = dy > 0 ? t+6 : b-8;
        pixel_line(fb,stride,x,y+12*dy,x+12*dx,y,4,COL_RUST);
        pixel_line(fb,stride,x,y+10*dy,x+10*dx,y,2,edge);
        pixel_line(fb,stride,x+10*dx,y,x+32*dx,y,1,edge);
        pixel_bolt(fb,stride,x+6*dx,y+6*dy);
        if (b-t >= 76) {
            pixel_line(fb,stride,x,y+10*dy,x,y+30*dy,1,edge);
            if (b-t >= 120) filigree(fb,stride,x+10*dx,y+10*dy,dx,dy);
        }
    }
}

static void jewel(uint16_t *fb, uint32_t stride, int x, int y, int r)
{
    for (int k = -r; k <= r; k += 2) {
        int w = r-(k < 0 ? -k : k);
        npd_draw_fill(fb,stride,x-w,y+k,x+w+2,y+k+2,COL_DARK);
        if (w >= 2) npd_draw_fill(fb,stride,x-w+2,y+k,x+w,y+k+2,COL_BRASS);
        if (w >= 4) npd_draw_fill(fb,stride,x-w+4,y+k,x+w-2,y+k+2,k <= 0 ? COL_BLOOD : 0x6802);
    }
    dot(fb,stride,x-2,y-2,COL_BONE);
}

void pixel_button(uint16_t *fb, uint32_t stride, int id, const char *title, int primary)
{
    float a,b,c,d;
    if (npd_ui_button_rect(id,&a,&b,&c,&d)) return;
    int hot = npd_g_ui.hover_button == id;
    int x = (int)(a+c)/2, y = (int)(b+d)/2;
    int tier = id == 1 ? 3 : 2;
    pixel_plate(fb,stride,a,b,c,d,hot || primary);
    if (c-a >= 236 || id == 2) {
        jewel(fb,stride,(int)a+30,y,10);
        jewel(fb,stride,(int)c-32,y,10);
    }
    npd_text_draw_centered_shadow(fb,stride,tier,x,y-(tier == 3 ? 15 : 11),title,
                                  hot ? COL_BONE : primary ? COL_AMBER : 0xe6d7,32,COL_DARK);
}

void pixel_heading(uint16_t *fb, uint32_t stride, int y, const char *title, const char *subtitle)
{
    npd_text_draw_centered(fb,stride,4,240,y+4,title,0x6802,32);
    npd_text_draw_centered(fb,stride,4,240,y,title,COL_BONE,32);
    npd_text_draw_centered_shadow(fb,stride,0,240,y+56,subtitle,COL_AMBER,32,COL_DARK);
    for (int side = -1; side <= 1; side += 2) {
        int x = 240+side*126;
        pixel_line(fb,stride,x,y+22,x+side*40,y+22,2,COL_RUST);
        pixel_line(fb,stride,x,y+20,x+side*34,y+20,1,COL_BRASS);
        jewel(fb,stride,x,y+22,12);
    }
}

void npd_ui_draw_title(uint16_t *fb, uint32_t stride, const npd_sim_t *s, const npd_ui_t *ui)
{
    (void)s;
    npd_draw_blend(fb,stride,0,0,480,854,COL_DARK,19);
    npd_draw_fill(fb,stride,0,0,480,64,COL_DARK);
    pixel_dmd(fb,stride,80,22,"3 STAGES  3 BOSSES",3);
    pixel_plate(fb,stride,30,234,450,442,0);
    pixel_guardian(fb,stride,2,240,200,NULL);
    for (int i = 0; i < 28; ++i) {
        int x = (i*151)%440+20, y = 540-((int)(ui->time*52)+i*97)%450;
        if (y < 240 || x < 40 || x > 440 || y > 444)
            pixel_line(fb,stride,x,y,x+2,y-4,1,i%3 ? COL_EMBER : COL_AMBER);
    }
    /* Stepped shadow and highlights on the stamped title. */
    for (int k = 8; k >= 0; k -= 2)
        npd_text_draw_centered(fb,stride,4,240,282+k,"霓虹弹球地牢",
                               k == 0 ? COL_BONE : k == 2 ? COL_BRASS : 0x7802,32);
    npd_text_draw_centered(fb,stride,0,240,354,"NEON PINBALL DUNGEON",COL_AMBER,32);
    for (int side = -1; side <= 1; side += 2) {
        pixel_line(fb,stride,240+side*18,398,240+side*124,398,1,COL_BRASS);
        jewel(fb,stride,240+side*140,398,8);
    }
    jewel(fb,stride,240,398,14);
    npd_text_draw_centered_shadow(fb,stride,1,240,492,"炽铁熔炉   极寒晶渊   血月王座",COL_BONE,32,COL_DARK);
    pixel_button(fb,stride,1,"开始挑战",1);
    pixel_button(fb,stride,2,"自动演示",0);
    npd_text_draw_centered_shadow(fb,stride,1,240,762,"左右半屏控制挡板   下拉发球",COL_BONE,32,COL_DARK);
    npd_text_draw_centered_shadow(fb,stride,0,240,798,"A / D 挡板   SPACE 发射   P 暂停",COL_AMBER,32,COL_DARK);
}

void npd_ui_draw_clear(uint16_t *fb, uint32_t stride, const npd_sim_t *s, const npd_ui_t *ui)
{
    (void)ui;
    pixel_plate(fb,stride,20,330,460,488,0);
    pixel_heading(fb,stride,370,npd_stage_name(s->stage),"STAGE CLEAR");
}

void npd_ui_draw_pause(uint16_t *fb, uint32_t stride, const npd_sim_t *s, const npd_ui_t *ui)
{
    (void)ui;
    npd_draw_blend(fb,stride,0,64,480,854,COL_DARK,21);
    pixel_plate(fb,stride,50,178,430,634,0);
    pixel_heading(fb,stride,224,"暂停","PAUSED");
    npd_text_draw_centered(fb,stride,1,240,322,npd_stage_name(s->stage),COL_BONE,32);
    pixel_button(fb,stride,4,"继续战斗",1);
    pixel_button(fb,stride,5,"重新开始",0);
    pixel_button(fb,stride,7,"返回标题",0);
}
