/* Indexed guardian portraits, automata, chrome balls and their flame wakes. */
#include "npd_scene_priv.h"
#include "npd_sim.h"

static void health(uint16_t *fb, uint32_t stride, const npd_enemy_t *e, int x, int y, int n)
{
    if (!e || e->max_hp <= 0) return;
    int lit = (int)(n * e->hp/e->max_hp + .99f);
    x -= 4*n;
    npd_draw_fill(fb,stride,x-2,y-2,x+8*n,y+6,COL_DARK);
    for (int i = 0; i < n; ++i) {
        uint16_t c = i < lit ? (lit*3 < n ? COL_BLOOD : COL_AMBER) : COL_IRON;
        npd_draw_fill(fb,stride,x+8*i,y,x+8*i+6,y+4,c);
    }
}

void pixel_guardian(uint16_t *fb, uint32_t stride, int stage, int x, int y, const npd_sim_t *s)
{
    const npd_boss_art_t *a = &npd_boss_art[stage];
    int l = x-a->w, t = y-2*a->core_y;
    const npd_enemy_t *parts[3] = {0};
    if (s) {
        parts[0] = npd_sim_boss_shoulder(s,0);
        parts[1] = npd_sim_boss_core(s);
        parts[2] = npd_sim_boss_shoulder(s,1);
    }
    /* Tint the three sections independently. Broken armour keeps a
     * ragged silhouette, with animated embers inside the fracture. */
    uint16_t lut[3][128];
    for (int p = 0; p < 3; ++p) {
        const npd_enemy_t *e = parts[p];
        int flash = e ? (int)(npd_saturate((npd_maxf(e->flash,e->shield_flash)-.65f)*3)*25) : 0;
        for (int j = 1; j < 128; ++j) {
            uint16_t c = a->palette[j];
            if (s && !e) c = npd_over(c,npd_expand(COL_DARK),20);
            else if (e && e->hp < .5f*e->max_hp) c = npd_over(c,npd_expand(COL_RUST),8);
            lut[p][j] = flash ? npd_over(c,npd_expand(0xffff),flash) : c;
        }
    }
    for (int j = 0; j < a->h; ++j) {
        for (int i = 0; i < a->w; ++i) {
            int k = a->pixels[j*a->w+i];
            if (!k) continue;
            int p = i < a->w/2-18 ? 0 : i > a->w/2+18 ? 2 : 1;
            int px = l+2*i, py = t+2*j;
            uint16_t c = lut[p][k];
            if (s && !parts[p]) {
                int cut = npd_clampi((i < a->w/2 ? i : a->w-1-i) + (j*7+i*5)%9,0,30);
                if (p != 1 && cut < 19) continue;
                if ((i*17+j*31+(int)(s->frame/6))%53 == 0) c = COL_EMBER;
            }
            dot(fb,stride,px+4,py+8,COL_DARK);
            dot(fb,stride,px,py,c);
        }
    }
}

void npd_scene_boss(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    const npd_enemy_t *core = npd_sim_boss_core(s);
    if (!core && s->boss_death_t <= 0) return;
    int x = core ? snap(core->x) : 242, y = core ? snap(core->y) : 232;
    pixel_guardian(fb,stride,s->stage,x,y,s);
    if (!core) return;
    for (int side = 0; side < 2; ++side) {
        const npd_enemy_t *e = npd_sim_boss_shoulder(s,side);
        if (e) {
            health(fb,stride,e,snap(e->x),snap(e->y+40),7);
            if (e->shield_flash > .25f)
                pixel_arc(fb,stride,snap(e->x)-30,snap(e->y),snap(e->x)+30,snap(e->y),s->frame,COL_BONE);
        }
        if (e && e->hp > .35f*e->max_hp) continue;
        int u = x+(side ? 72 : -72);
        for (int i = 0; i < 6; ++i) {
            int age = (s->frame/2+5*i+side*13)%30;
            int p = u+snap(7*npd_sin(i*8.f+age*.25f)), q = y-14-2*age;
            pixel_disc(fb,stride,p,q,age < 15 ? 8 : 4,age > 14 ? COL_IRON : COL_DARK);
            if (age < 14) dot(fb,stride,p+4,q,age < 7 ? COL_AMBER : COL_EMBER);
        }
    }
    if (s->boss_eye_open_t > 0) {
        uint16_t heat = enamel(s->stage);
        int r = 16+snap(4*npd_sin(12*s->fx_time));
        for (int i = 0; i < 6; ++i) {
            float a = i*1.0472f + s->fx_time*2;
            pixel_arc(fb,stride,x,y,x+snap(42*npd_cos(a)),y+snap(36*npd_sin(a)),s->frame/3+i,heat);
        }
        pixel_disc(fb,stride,x,y,r+4,COL_DARK);
        pixel_disc(fb,stride,x,y,r+2,heat);
        pixel_disc(fb,stride,x,y,r-2,COL_BONE);
        if (s->stage == 0) {
            for (int i = -8; i <= 8; i += 8) pixel_line(fb,stride,x+i,y-10,x+i,y+10,2,COL_EMBER);
        } else {
            pixel_line(fb,stride,x,y-r+4,x,y+r-4,4,COL_DARK);
            dot(fb,stride,x-2,y-4,0xffff);
        }
    }
}

void npd_scene_enemies(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    for (int i = 0; i < NPD_MAX_ENEMIES; ++i) {
        const npd_enemy_t *e = &s->enemies[i];
        if (!e->active || (e->kind >= NPD_EK_BOSS_SHOULDER_L && e->kind != NPD_EK_REPAIR)) continue;
        int x = snap(e->x), y = snap(e->y);
        int id = e->kind == NPD_EK_REPAIR ? ART_REPAIR : ART_DRONE+e->kind-NPD_EK_DRONE;
        if (id < ART_DRONE || id > ART_REPAIR) continue;
        pixel_disc(fb,stride,x+2,y+6,(int)e->r-2,COL_DARK);
        pixel_part(fb,stride,id,x,y,(int)(e->flash*25));
        if (e->kind == NPD_EK_TURRET || e->kind == NPD_EK_ELITE) {
            int px = 0, py = 0;
            for (int k = -5; k <= 5; ++k) {
                float a = e->angle + k*.19f;
                int u = x+snap((e->r+6)*npd_cos(a)), v = y+snap((e->r+6)*npd_sin(a));
                if (k > -5) {
                    pixel_line(fb,stride,px,py,u,v,3,COL_DARK);
                    pixel_line(fb,stride,px,py,u,v,2,e->shield_flash > 0 ? COL_BONE : enamel(s->stage));
                }
                px = u; py = v;
            }
        }
        if (e->hp < e->max_hp) health(fb,stride,e,x,snap(e->y+e->r+6),4);
    }
}

static void trail(uint16_t *fb, uint32_t stride, const npd_ball_t *b, int x, int y, int frame)
{
    uint16_t rim = b->elec_t > 0 ? 0x2250 : COL_BLOOD;
    uint16_t c = b->elec_t > 0 ? COL_FROST : b->crit_t > 0 || b->perfect_t > 0 ? COL_BONE : COL_AMBER;
    int count = b->trail_n;
    for (int k = count-1; k >= 0; --k) {
        int j = (b->trail_head+NPD_TRAIL-k)%NPD_TRAIL;
        int next = (j+1)%NPD_TRAIL;
        int u = snap(b->trail_x[j]), v = snap(b->trail_y[j]);
        int p = k ? snap(b->trail_x[next]) : x, q = k ? snap(b->trail_y[next]) : y;
        if ((p-u)*(p-u)+(q-v)*(q-v) > 48*48 || (p == u && q == v)) continue;
        int w = 1+(count-k)*5/count;
        int jitter = (frame/3+k*7)%9-4;
        pixel_line(fb,stride,u,v,p,q,w,rim);
        pixel_line(fb,stride,u+jitter,v-jitter,p,q,w/2,k > 6 ? rim : c);
        if (k < 4) pixel_line(fb,stride,u,v,p,q,2,COL_BONE);
        if (k > 0 && k < count-2 && b->elec_t <= 0) {
            int side = k%2 ? -1 : 1;
            int dx = (q-v)*side/2, dy = (u-p)*side/2;
            pixel_line(fb,stride,p,q,u+dx,v+dy,2,COL_EMBER);
            dot(fb,stride,u+dx,v+dy,COL_AMBER);
        }
        dot(fb,stride,u+2*jitter,v+3*jitter,c);
    }
}

void npd_scene_balls(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    for (int i = 0; i < NPD_MAX_BALLS; ++i) {
        const npd_ball_t *b = &s->balls[i];
        if (!b->active) continue;
        int x = snap(b->x), y = snap(b->y+(b->held ? NPD_LANE_PULL*s->launch_charge : 0));
        int id = b->perfect_t > 0 || b->crit_t > 0 ? NPD_SPR_CRIT :
                 b->flame_t > 0 ? NPD_SPR_FIRE : b->elec_t > 0 ? NPD_SPR_LIGHTNING : NPD_SPR_NORMAL;
        if (b->r > 9) id = b->r > 10.5f ? NPD_SPR_TITAN : NPD_SPR_TITAN_SMALL;
        if (!b->held) {
            trail(fb,stride,b,x,y,s->frame);
            pixel_disc(fb,stride,x+4,y+6,(int)b->r,COL_DARK);
        }
        const npd_ball_sprite_t *spr = &npd_ball_sprites[id];
        int offset = (spr->w / 2) & 1;
        npd_draw_sprite(fb,stride,spr,x+offset,y+offset,1,b->ghost ? 25 : 32,0);
    }
}
