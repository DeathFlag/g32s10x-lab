/* Particle animation, arcade callouts and the amber matrix. */
#include "npd_scene_priv.h"
#include "npd_sim.h"
#include "npd_ui.h"
#include "npd_font.h"

void pixel_arc(uint16_t *fb, uint32_t stride, int x, int y, int u, int v, unsigned seed, uint16_t c)
{
    int px = x, py = y;
    for (int i = 1; i <= 7; ++i) {
        seed = seed*1664525u + 1013904223u;
        int q = x+(u-x)*i/7, r = y+(v-y)*i/7;
        if (i < 7) {
            q += (int)((seed>>21)&15)-7;
            r += (int)((seed>>16)&15)-7;
        }
        pixel_line(fb,stride,px,py,q,r,2,c);
        pixel_line(fb,stride,px,py,q,r,1,COL_BONE);
        if (i == 3) {
            int dx = (seed&1) ? 12 : -12;
            pixel_line(fb,stride,q,r,q+dx,r-10,1,c);
            pixel_line(fb,stride,q+dx,r-10,q+dx+6,r-16,1,c);
        }
        px = q; py = r;
    }
}

void npd_cannon(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    int w = 4+snap(24*s->cannon_beam_t);
    uint16_t col = enamel(s->stage);
    npd_draw_fill(fb,stride,242-w,100,242+w,762,col);
    npd_draw_fill(fb,stride,246-w,100,238+w,762,COL_BONE);
    for (int side = -1; side <= 1; side += 2) {
        for (int j = 0; j < 8; ++j) {
            int y = 756-80*j;
            int x = 242+side*(w+6+(j+(int)s->frame)%6);
            pixel_arc(fb,stride,x,y,x+side*8,y-80,j+s->frame,col);
            pixel_line(fb,stride,x+side*10,y,x+side*10,y-30,1,COL_BONE);
        }
    }
}

/* Ten staggered lobes expand together and peel upward into cinders. */
static void fire_cloud(uint16_t *fb, uint32_t stride, const npd_shock_t *a, float age)
{
    float size = npd_clampf(a->r1*.33f,14,42);
    for (int i = 0; i < 10; ++i) {
        float t = age*1.18f - (i%4)*.06f;
        if (t < 0 || t > 1) continue;
        float angle = 2.4f*i;
        float reach = size * (.2f+1.23f*t) * (i < 7 ? 1 : .4f);
        int x = snap(a->x+npd_cos(angle)*reach);
        int y = snap(a->y+npd_sin(angle)*reach-36*t*t);
        int r = snap(size*(.48f+.32f*npd_sin(t*5.f))*(1-.55f*t));
        pixel_disc(fb,stride,x,y,r+2,COL_DARK);
        pixel_disc(fb,stride,x,y-2,r,COL_IRON);
        pixel_disc(fb,stride,x-2,y-4,r/2,0x62ca);
        if (t > .8f) continue;
        int hot = snap(r*(1-.74f*t));
        pixel_disc(fb,stride,x+2,y+2,hot+2,COL_BLOOD);
        pixel_disc(fb,stride,x,y,hot,COL_EMBER);
        pixel_disc(fb,stride,x-2,y-2,hot*2/3,COL_AMBER);
        if (t < .53f) pixel_disc(fb,stride,x-2,y-2,hot/3,COL_BONE);
    }
}

static void callouts(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    struct box { int x, y, w, h; } used[NPD_MAX_FLOATERS];
    int n = 0;
    /* Reserve space for the most recent impacts first. */
    for (int k = 0; k < NPD_MAX_FLOATERS; ++k) {
        int idx = (s->floater_cursor+NPD_MAX_FLOATERS-1-k)%NPD_MAX_FLOATERS;
        const npd_floater_t *a = &s->floaters[idx];
        if (!a->active) continue;
        int tier = a->tier >= 3 ? 2 : 0;
        int w = npd_font_measure(tier,a->text), h = tier ? 22 : 14;
        int x = npd_clampi(snap(a->x-w*.5f),6,474-w)&~1;
        int y = npd_clampi(snap(a->y),92,820);
        /* Keep the rollover lamps readable even in a busy boss fight.
         * Reserve the crown for the newest hit, then use the side bays. */
        if (s->boss_alive && y < 300) y = 94+snap(10*a->life);
        if (!strcmp(a->text,"CANNON READY!") && s->cannon_charge < s->cannon_need) continue;
        int pos = y, found = 0;
        for (int attempt = 0; attempt < 12; ++attempt) {
            int dy = ((attempt+1)/2)*28;
            pos = y+(attempt%2 ? -dy : dy);
            if (pos < 90 || pos+h > 850) continue;
            if (pos < 168 && pos+h > 130 && x < 304 && x+w > 180) {
                if (w>150) continue;
                x = (a->x < 242 ? 16 : 464-w)&~1;
            }
            if (s->boss_alive && pos < 300 && pos+h > 156 && x < 380 && x+w > 100) continue;
            int clear = 1;
            for (int i = 0; i < n; ++i) {
                const struct box *r = &used[i];
                if (x < r->x+r->w+6 && x+w+6 > r->x && pos < r->y+r->h+6 && pos+h+6 > r->y)
                    clear = 0;
            }
            if (clear) { found = 1; break; }
        }
        if (!found) continue;
        used[n++] = (struct box){x,pos,w,h};
        for (int j = -2; j <= 2; j += 2)
            for (int i = -2; i <= 2; i += 2)
                if (i || j) npd_text_draw(fb,stride,tier,x+i,pos+j,a->text,COL_DARK,32);
        uint16_t col = tier ? COL_AMBER : a->tier == 1 ? 0xfac6 : COL_BONE;
        npd_text_draw(fb,stride,tier,x,pos,a->text,col,32);
    }
}

void npd_scene_fx(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    for (int i = 0; i < NPD_MAX_SHOCKS; ++i) {
        const npd_shock_t *a = &s->shocks[i];
        if (!a->active || a->max_life <= 0) continue;
        float age = 1-a->life/a->max_life;
        if (a->kind == 3 || a->kind == 1) fire_cloud(fb,stride,a,age);
        if (age > .78f) continue;
        for (int j = 0; j < 20; ++j) {
            float angle = j*.314159f+i;
            int x = snap(a->x+a->r*npd_cos(angle)), y = snap(a->y+a->r*npd_sin(angle));
            int u = x+snap(6*npd_sin(angle)), v = y-snap(6*npd_cos(angle));
            pixel_line(fb,stride,x,y,u,v,age < .25f ? 2 : 1,age < .2f ? COL_BONE : enamel(s->stage));
        }
    }
    for (int i = 0; i < NPD_MAX_CHAINS; ++i) {
        const npd_chain_t *a = &s->chains[i];
        if (!a->active) continue;
        for (int j = 1; j < a->n; ++j)
            pixel_arc(fb,stride,snap(a->x[j-1]),snap(a->y[j-1]),snap(a->x[j]),snap(a->y[j]),
                      a->seed+s->frame/3+j,COL_FROST);
    }
    for (int i = 0; i < NPD_MAX_PARTICLES; ++i) {
        const npd_particle_t *a = &s->particles[i];
        if (!a->active) continue;
        int x = snap(a->x), y = snap(a->y);
        if (a->kind == 2) {
            pixel_disc(fb,stride,x,y,4,COL_DARK);
            pixel_line(fb,stride,x-2,y-2,x+2,y,2,COL_STEEL);
        } else {
            uint16_t c = a->life > a->max_life*.5f ? COL_AMBER : COL_EMBER;
            pixel_line(fb,stride,x,y,x-snap(.017f*a->vx),y-snap(.017f*a->vy),1,c);
            if (a->life > a->max_life*.6f) dot(fb,stride,x,y,COL_BONE);
        }
    }
    callouts(fb,stride,s);
}

void npd_scene_touch_dots(uint16_t *fb, uint32_t stride, const npd_ui_t *ui)
{
    for (int i = 0; i < NPD_MAX_TOUCH; ++i) {
        if (ui->touch_a[i] < .2f) continue;
        int x = snap(ui->touch_x[i]), y = snap(ui->touch_y[i]);
        for (int k = 0; k < 8; ++k)
            dot(fb,stride,x+snap(12*npd_cos(k*.7854f)),y+snap(12*npd_sin(k*.7854f)),COL_AMBER);
    }
}

/* Every LED has a 2x2 bright face, one pixel of copper spill and a dark gap. */
void pixel_dmd(uint16_t *fb, uint32_t stride, int x, int y, const char *text, int pitch)
{
    for (; *text; ++text, x += 6*pitch) {
        const npd_glyph_t *g = npd_font_find(0,(unsigned char)*text);
        if (!g || g->w != 10 || g->h != 14) continue;
        for (int j = 0; j < 7; ++j) for (int i = 0; i < 5; ++i) {
            if (!npd_font_bits_get(g->data_off+20*j+2*i)) continue;
            int l = x+i*pitch, t = y+j*pitch;
            npd_draw_fill(fb,stride,l,t,l+3,t+3,0x8940);
            npd_draw_fill(fb,stride,l,t,l+2,t+2,0xfd24);
        }
    }
}

void npd_scene_hud(uint16_t *fb, uint32_t stride, const npd_sim_t *s, const npd_ui_t *ui)
{
    char score[16], combo[16] = "x", world[] = "S1";
    int len = npd_fmt_u32_commas(s->score,score);
    if (s->score < 100000) {
        char tmp[16];
        npd_fmt_u32_commas(s->score+1000000,tmp);
        for (int j = 0; j < 8; ++j) score[j] = tmp[j+2];
    }
    npd_fmt_u32_commas(s->combo,combo+1);
    world[1] += s->stage;
    npd_draw_fill(fb,stride,0,0,480,64,COL_IRON);
    npd_draw_fill(fb,stride,0,0,480,2,COL_STEEL);
    npd_draw_fill(fb,stride,0,60,480,64,COL_DARK);
    npd_draw_fill(fb,stride,12,4,384,60,0x1001);
    for (int y = 8; y <= 54; y += 3)
        for (int x = 18; x < 380; x += 3) {
            uint16_t *p = fb+y*stride+x;
            p[0] = p[1] = p[stride] = p[stride+1] = 0x3061;
        }
    pixel_dmd(fb,stride,18,8,score,3);
    pixel_dmd(fb,stride,len > 9 ? 258 : 198,8,combo,3);
    if (len <= 9 && s->combo < 1000 && s->mult >= 1.05f) {
        int tenths = (int)(s->mult*10+.5f);
        char mult[] = "00.0x";
        mult[0] += (tenths/100)%10;
        mult[1] += (tenths/10)%10;
        mult[3] += tenths%10;
        pixel_dmd(fb,stride,tenths<100 ? 297 : 282,8,mult+(tenths<100),3);
    }
    pixel_dmd(fb,stride,18,35,world,3);
    const char *label = s->boss_alive ? (s->boss_eye_open_t > 0 ? "OPEN" : "BOSS") : "WAVE";
    pixel_dmd(fb,stride,66,35,label,3);
    const npd_enemy_t *core = npd_sim_boss_core(s);
    int pct = npd_sim_progress(s);
    for (int j = 0; j < 2; ++j) {
        int level = !j ? pct : core ? (int)(100*core->hp/core->max_hp) : (int)(25*s->combo_t);
        for (int i = 0; i < 72; ++i) {
            uint16_t c = 100*i >= level*72 ? 0x4821 : j ? 0xfa21 : 0xfd24;
            int x = 153+3*i, y = 35+12*j;
            for (int k = 0; k <= 6; k += 3) npd_draw_fill(fb,stride,x,y+k,x+2,y+k+2,c);
        }
    }
    for (int i = 0; i < 4; ++i) pixel_bolt(fb,stride,i&1 ? 390 : 6,i < 2 ? 8 : 54);
    for (int i = 0; i < s->lives && i < 5; ++i)
        pixel_part(fb,stride,ART_LIFE,404+(i%2)*20,12+18*(i/2),0);
    npd_draw_fill(fb,stride,438,8,474,38,COL_DARK);
    uint16_t c = ui->hover_button == 3 ? COL_BONE : COL_AMBER;
    for (int x = 448; x <= 460; x += 12) npd_draw_fill(fb,stride,x,14,x+6,32,c);
    if (s->state == NPD_ST_PLAY) {
        static const char *const names[] = {"熔炉巨像", "寒渊星瞳", "黑铁主宰"};
        static const char *const title[] = {"FORGE GOLEM", "ABYSSAL EYE", "IRON OVERLORD"};
        npd_text_draw_shadow(fb,stride,0,14,70,npd_stage_name(s->stage),COL_BONE,32,COL_DARK);
        if (s->boss_alive) {
            npd_text_draw_centered_shadow(fb,stride,0,242,70,title[s->stage],COL_AMBER,32,COL_DARK);
            npd_text_draw_shadow(fb,stride,0,410,70,names[s->stage],COL_BONE,32,COL_DARK);
        } else if (s->loop) {
            char lap[16];
            npd_fmt_u32_commas(s->loop+1,lap);
            npd_text_draw_shadow(fb,stride,0,360,70,"LOOP",COL_AMBER,32,COL_DARK);
            npd_text_draw_shadow(fb,stride,0,422,70,lap,COL_BONE,32,COL_DARK);
        }
    }
    if (s->ball_save_t > 0) {
        int x = 424;
        uint16_t shield = COL_BONE;
        pixel_line(fb,stride,x-4,44,x+4,44,2,shield);
        pixel_line(fb,stride,x-4,46,x,54,1,shield);
        pixel_line(fb,stride,x,54,x+4,46,1,shield);
    }
    for (int i = 0; i < s->shield_max; ++i)
        npd_draw_fill(fb,stride,434+14*i,40,444+14*i,44,i < s->shield_charges ? COL_FROST : COL_DARK);
    for (int i = 0; i < s->cannon_need && s->mods[NPD_MOD_CANNON]; ++i)
        npd_draw_fill(fb,stride,434+4*i,46,436+4*i,54,i < s->cannon_charge ? COL_AMBER : COL_DARK);
}
