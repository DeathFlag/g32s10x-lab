/* Cabinet mechanics. Coordinates track the collision primitives in npd_sim.c. */
#include "npd_scene_priv.h"

void npd_scene_background(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    const uint16_t *bg = npd_table_art_load_stage(s->stage);
    if (stride == NPD_W) npd_copy_pixels(fb, bg, NPD_W*NPD_H);
    else for (int y = 0; y < NPD_H; ++y)
        npd_copy_pixels(fb+y*stride, bg+y*NPD_W, NPD_W);
}

void npd_scene_lights(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    /* Short radial glints, leaving the table texture visible. */
    for (int i = 0; i < NPD_MAX_LIGHTS; ++i) {
        const npd_light_t *l = &s->lights[i];
        if (!l->active || l->max_life <= 0) continue;
        float u = l->life/l->max_life;
        for (int k = 0; k < 8; ++k) {
            float a = .7854f*k + i, r = l->radius*(.65f-.42f*u);
            float dx = npd_cos(a), dy = npd_sin(a);
            int x = snap(l->x+r*dx), y = snap(l->y+r*dy);
            pixel_line(fb,stride,x,y,x+snap(10*u*dx),y+snap(10*u*dy),1,
                       u > .6f ? COL_BONE : COL_BRASS);
        }
    }
}

void npd_scene_slingshots(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    for (int i = 0; i < 2; ++i) {
        const npd_slingshot_t *a = &s->slings[i];
        pixel_part(fb,stride,ART_SLING_L0 + 3*s->stage + i, i ? 350 : 98,664,(int)(a->flash*20));
    }
}

void npd_scene_bumpers(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    for (int i = 0; i < 3; ++i) {
        const npd_bumper_t *a = &s->bumpers[i];
        if (a->active) pixel_part(fb,stride,ART_CAP0+3*s->stage,snap(a->x),
                                  snap(a->y-4*a->pulse), (int)(a->flash*22));
    }
}

static void switch_lamps(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    uint16_t hot = enamel(s->stage);
    for (int i = 0; i < 3; ++i) {
        int x = NPD_ROLL_X+(i-1)*NPD_ROLL_PITCH, y = NPD_ROLL_Y;
        int on = s->lanes & (1<<i);
        uint16_t c = on ? COL_BONE : COL_BRASS;
        pixel_disc(fb,stride,x,y,10,on ? hot : COL_DARK);
        if (on) pixel_disc(fb,stride,x,y,8,s->stage == 1 ? 0x2250 : COL_BLOOD);
        for (int j = -i; j <= i; j += 2)
            pixel_line(fb,stride,x+2*j,y-6,x+2*j,y+6,1,c);
        for (int k = -6; k <= 6; k += 12)
            pixel_line(fb,stride,x-2*i-2,y+k,x+2*i+2,y+k,1,c);
        if (on) {
            dot(fb,stride,x-6,y-10,COL_BONE);
            dot(fb,stride,x,y+16,hot);
        }
    }

    /* Engraved spear, hourglass and diamond. The switch stays upright. */
    static const uint8_t runes[3][7] = {
        {4,14,21,4,4,4,4}, {17,17,10,4,10,17,17}, {4,10,17,21,17,10,4}
    };
    for (int i = 0; i < 3; ++i) {
        int x = NPD_STAND_X, y = NPD_STAND_Y+52*i;
        int on = s->standups & (1<<i);
        npd_draw_fill(fb,stride,x-8,y-14,x+8,y+16,on ? hot : COL_STEEL);
        npd_draw_fill(fb,stride,x-6,y-12,x+8,y+14,on ? COL_RUST : COL_IRON);
        npd_draw_fill(fb,stride,x-6,y-10,x+6,y+10,COL_DARK);
        pixel_line(fb,stride,x-8,y-12,x-8,y+6,1,on ? COL_BONE : COL_BRASS);
        for (int row = 0; row < 7; ++row)
            for (int col = 0; col < 5; ++col)
                if (runes[i][row] & (16>>col))
                    dot(fb,stride,x-4+2*col,y-6+2*row,on ? COL_BONE : hot);
        pixel_disc(fb,stride,x-16,y,4,COL_DARK);
        pixel_disc(fb,stride,x-16,y,2,on ? hot : COL_IRON);
    }
    int armed = s->standups == 7;
    if (s->kick_flash > 0) {
        pixel_line(fb,stride,28,766,28,766-snap(100*s->kick_flash),6,COL_BONE);
        pixel_line(fb,stride,16,590,46,560,5,COL_DARK);
        pixel_line(fb,stride,16,590,46,560,3,COL_BRASS);
        pixel_line(fb,stride,16,590,46,560,1,COL_BONE);
        pixel_bolt(fb,stride,16,590);
    }
    for (int i = 0; i < 3; ++i) {
        int y = 732+10*i;
        uint16_t c = armed ? ((s->frame/5+i)%3 ? COL_EMBER : COL_BONE) : COL_RUST;
        for (int dir = -1; dir <= 1; dir += 2) {
            pixel_line(fb,stride,28,y,28+dir*6,y+6,3,COL_DARK);
            pixel_line(fb,stride,28,y,28+dir*6,y+6,2,c);
            if (armed) pixel_line(fb,stride,28,y-2,28+dir*6,y+4,1,COL_AMBER);
        }
    }
}

static void spinner(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    int x = NPD_SPINNER_X, y = NPD_SPINNER_Y;
    float tilt = npd_cos(NPD_PI*s->spinner_phase);
    int h = snap(10*npd_absf(tilt));
    uint16_t face = tilt < 0 ? COL_BRASS : COL_STEEL;
    pixel_line(fb,stride,x-16,y,x+16,y,4,COL_DARK);
    pixel_line(fb,stride,x-16,y,x+16,y,2,COL_BRASS);
    npd_draw_fill(fb,stride,x-12,y-h-2,x+14,y+h+4,COL_DARK);
    npd_draw_fill(fb,stride,x-10,y-h,x+12,y+h+2,face);
    pixel_line(fb,stride,x-10,y-h,x+10,y-h,1,COL_BONE);
    if (h >= 4) {
        for (int k = -8; k <= 4; k += 6)
            pixel_line(fb,stride,x+k,y+h-2,x+k+4,y-h+2,2,COL_IRON);
    }
    pixel_line(fb,stride,x-10,y,x+10,y,1,s->spinner_rate ? enamel(s->stage) : COL_BRASS);
    for (int i = 0; i < 8; ++i)
        npd_draw_fill(fb,stride,x-16+4*i,y-18,x-14+4*i,y-14,
                      i < s->spinner_charge ? COL_AMBER : COL_IRON);
}

static void saucer(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    int x = snap(s->saucer_x), y = snap(s->saucer_y);
    uint16_t hot = enamel(s->stage);
    float hold = 0;
    for (int i = 0; i < NPD_MAX_BALLS; ++i)
        if (s->balls[i].active) hold = npd_maxf(hold,s->balls[i].lock_t);
    for (int i = 0; i < 3; ++i) {
        int u = x+10*(i-1), v = y+(i == 1 ? 24 : 22);
        pixel_disc(fb,stride,u,v,4,COL_DARK);
        pixel_disc(fb,stride,u,v,2,i<s->lock_count ? hot : COL_STEEL);
        if (i<s->lock_count) dot(fb,stride,u,v-2,COL_BONE);
    }
    for (int i = 0; i < 16; ++i) {
        float a = i*NPD_PI/8 + (hold ? s->fx_time*6 : 0);
        float cs = npd_cos(a), sn = npd_sin(a);
        int lit = hold && i*NPD_SAUCER_HOLD/16 < NPD_SAUCER_HOLD-hold;
        int r = hold ? 24 : 20;
        pixel_line(fb,stride,x+snap(16*cs),y+snap(16*sn),x+snap(r*cs),y+snap(r*sn),
                   1,lit ? COL_BONE : (i%4 && !hold) ? COL_BRASS : hot);
        if (hold && (s->frame/2+i)%3 == 0) {
            int reach = 30+2*((s->frame+i)%6);
            pixel_line(fb,stride,x+snap(26*cs),y+snap(26*sn),x+snap(reach*cs),y+snap(reach*sn),1,hot);
            dot(fb,stride,x+snap(reach*cs),y+snap(reach*sn),COL_BONE);
        }
    }
    if (!hold) for (int dir = -1; dir <= 1; dir += 2)
        pixel_line(fb,stride,x,y-6,x+6*dir,y,1,hot);
}

void npd_scene_targets(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    switch_lamps(fb,stride,s);
    spinner(fb,stride,s);
    saucer(fb,stride,s);
    for (int i = 0; i < 3; ++i) {
        const npd_target_t *a = &s->targets[i];
        int x = snap(a->x), y = snap(a->y);
        if (!a->up) {
            npd_draw_fill(fb,stride,x-8,y+10,x+10,y+14,COL_STEEL);
            continue;
        }
        npd_draw_fill(fb,stride,x-10,y-14,x+10,y+14,COL_IRON);
        npd_draw_fill(fb,stride,x-10,y-14,x+10,y-10,COL_BONE);
        npd_draw_fill(fb,stride,x-10,y-10,x-6,y+12,COL_STEEL);
        npd_draw_fill(fb,stride,x+6,y-10,x+10,y+12,COL_RUST);
        for (int k = -6; k <= 6; k += 6) {
            uint16_t col = a->flash > 0 ? COL_BONE : enamel(s->stage);
            pixel_line(fb,stride,x-4,y+k-2,x,y+k+2,1,col);
            pixel_line(fb,stride,x,y+k+2,x+4,y+k-2,1,col);
        }
    }
}

void npd_scene_pads(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    for (int i = 0; i < 3; ++i) {
        const npd_pad_t *a = &s->pads[i];
        float angle = (i-1)*.663f, cs = npd_cos(angle), sn = npd_sin(angle);
        for (int k = -1; k <= 1; ++k) {
            int x = snap(a->x+10*k*cs), y = snap(a->y+10*k*sn);
            for (int side = -1; side <= 1; side += 2) {
                int u = x+snap(8*cs-10*side*sn), v = y+snap(8*sn+10*side*cs);
                pixel_line(fb,stride,x,y,u,v,3,COL_DARK);
                pixel_line(fb,stride,x,y,u,v,2,a->flash > 0 ? COL_BONE : enamel(s->stage));
            }
        }
    }
}

void npd_scene_gate_plunger(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    int top = 806+snap(NPD_LANE_PULL*s->launch_charge);
    int open = s->lane_gate_t > 0;
    pixel_line(fb,stride,434,342,434,322,3,COL_IRON);
    pixel_line(fb,stride,434,322,open ? 434 : 464,open ? 292 : 322,3,COL_DARK);
    pixel_line(fb,stride,434,322,open ? 434 : 464,open ? 292 : 322,1,COL_BONE);
    pixel_bolt(fb,stride,434,322);
    for (int i = 0; i < 5; ++i) {
        int y = top + (854-top)*i/5;
        pixel_line(fb,stride,444,y+6,460,y,3,COL_DARK);
        pixel_line(fb,stride,444,y+6,460,y,2,COL_STEEL);
        pixel_line(fb,stride,446,y+4,452,y+2,1,COL_BONE);
    }
    npd_draw_fill(fb,stride,438,top,466,top+10,COL_DARK);
    npd_draw_fill(fb,stride,440,top,464,top+6,COL_BRASS);
    npd_draw_fill(fb,stride,440,top,464,top+2,COL_BONE);
    int level = (int)(s->launch_charge*16);
    for (int i = 0; i < 16; ++i) {
        int y = 762-i*10;
        npd_draw_fill(fb,stride,440,y,464,y+6,COL_DARK);
        npd_draw_fill(fb,stride,442,y,462,y+4,i < level ? (i < 12 ? COL_AMBER : COL_EMBER) : COL_IRON);
    }
}

void npd_scene_vortex(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    const npd_vortex_t *v = &s->vortex;
    int x = snap(v->x), y = snap(v->y);
    pixel_disc(fb,stride,x,y,18,0x2129);
    pixel_disc(fb,stride,x,y,14,COL_DARK);
    for (int arm = 0; arm < 5; ++arm) {
        float a = v->angle+arm*1.25664f;
        int u = x, w = y;
        for (int j = 0; j < 23; ++j) {
            float r = 15 + j*(s->boss_alive ? 4.f : 3.f);
            int p = x+snap(r*npd_cos(a)), q = y+snap(r*npd_sin(a));
            if (j && j < 16) pixel_line(fb,stride,u,w,p,q,j < 10 ? 2 : 1,0x324f);
            if (j > 1 && j < 13) pixel_line(fb,stride,u,w-2,p,q-2,1,j < 8 ? COL_FROST : 0x44b9);
            if (j%4 == 0) dot(fb,stride,p,q,COL_BONE);
            u = p; w = q; a += .155f;
        }
    }
}

void npd_scene_emps(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    for (int i = 0; i < NPD_MAX_EMPS; ++i) {
        const npd_emp_t *a = &s->emps[i];
        if (!a->active) continue;
        int x = snap(a->x), y = snap(a->y);
        uint16_t col = enamel(s->stage);
        if (s->stage == 0) {
            for (int j = -1; j <= 1; ++j) {
                int tip = y-16-((s->frame/2+5*j+5)%8)*2;
                pixel_line(fb,stride,x+6*j,y,x+4*j,tip,3,COL_BLOOD);
                pixel_line(fb,stride,x+6*j,y,x+4*j,tip+4,1,COL_EMBER);
            }
        } else pixel_arc(fb,stride,x,y,x-8,y-34,s->frame/4+i,col);
        pixel_disc(fb,stride,x,y,12,COL_DARK);
        pixel_disc(fb,stride,x,y,10,col);
        pixel_disc(fb,stride,x,y,8,s->stage == 0 ? COL_EMBER : COL_IRON);
        pixel_line(fb,stride,x+2,y-6,x-4,y,2,col);
        pixel_line(fb,stride,x+4,y,x-2,y+6,2,COL_BONE);
    }
}

void npd_scene_shield(uint16_t *fb, uint32_t stride, const npd_sim_t *s)
{
    if (!s->mods[NPD_MOD_SHIELD]) return;
    for (int x = 170; x < 322; x += 8) {
        npd_draw_fill(fb,stride,x,820,x+6,824,s->shield_charges ? COL_FROST : COL_IRON);
        if (s->shield_flash > .2f) npd_draw_fill(fb,stride,x,818,x+6,820,COL_BONE);
    }
}

void npd_scene_flippers(uint16_t *fb, uint32_t stride, const npd_sim_t *s, const npd_ui_t *ui)
{
    for (int side = 0; side < 2; ++side) {
        const npd_flipper_t *f = &s->flip[side];
        int x = snap(f->px), y = snap(f->py);
        float cs = npd_cos(f->angle), sn = npd_sin(f->angle);
        int u = x+snap(f->len*cs), v = y+snap(f->len*sn);
        if (npd_absf(f->omega) > 1) {
            for (int i = 2; i >= 1; --i) {
                float a = f->angle-f->omega*.008f*i;
                pixel_line(fb,stride,x,y,x+snap(f->len*npd_cos(a)),y+snap(f->len*npd_sin(a)),
                           2,COL_RUST);
            }
        }
        pixel_line(fb,stride,x,y+4,u,v+4,9,COL_DARK);
        pixel_line(fb,stride,x,y,u,v,8,COL_RUST);
        pixel_line(fb,stride,x,y-2,u,v-2,7,COL_BRASS);
        pixel_line(fb,stride,x,y-2,u,v-2,5,COL_IRON);
        pixel_line(fb,stride,x,y-4,u,v-4,2,COL_STEEL);
        pixel_line(fb,stride,x,y-8,u,v-8,1,COL_BONE);
        uint16_t trim = ui->flip_glow[side] > .4f || f->pressed ? COL_BONE : enamel(s->stage);
        pixel_line(fb,stride,x,y+2,u,v+2,1,trim);
        for (int k = 22; k < 74; k += 14) {
            int p = x+snap(k*cs), q = y+snap(k*sn);
            pixel_line(fb,stride,p-2,q,p+2,q-4,1,COL_DARK);
        }
        pixel_disc(fb,stride,u,v,6,COL_BRASS);
        pixel_disc(fb,stride,u,v,4,trim);
        pixel_disc(fb,stride,x,y,12,COL_DARK);
        pixel_disc(fb,stride,x,y,10,COL_BRASS);
        pixel_disc(fb,stride,x,y,8,COL_IRON);
        pixel_bolt(fb,stride,x,y);
        if (s->flip_jam_t[side] > 0) {
            uint16_t c = enamel(s->stage);
            pixel_arc(fb,stride,x,y-6,u,v-6,s->frame/2,c);
            for (int j = 0; j < 5; ++j) {
                int p = x+snap((12+14*j)*cs), q = y+snap((12+14*j)*sn)-6;
                int h = 6+2*((s->frame/3+3*j)%6);
                pixel_line(fb,stride,p,q,p-4,q-h,2,c);
                pixel_line(fb,stride,p,q,p-2,q-h+4,1,COL_BONE);
                dot(fb,stride,p-4,q-h-4,COL_BONE);
            }
        }
    }
}
