#include "garden_ui.h"
#include "garden_board.h"
#include "lvgl.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W=GARDEN_WIDTH, H=GARDEN_HEIGHT };
static uint16_t panel[2][W*H];
static unsigned front, presented, now_us;
static lv_display_t *display;
static lv_indev_t *pointer;
static int x,y,down;
static garden_ui_state_t ui;
static world_ctx_t game;
static life_sim_t *life;

uint32_t garden_board_us(void) { return now_us; }
void garden_board_note_input(void) {}

static void flush(lv_display_t *dev,const lv_area_t *area,uint8_t *pixels)
{
    assert(area->x1>=0 && area->x2<W && area->y1>=0 && area->y2<H);
    if(lv_display_flush_is_last(dev)){
        assert(pixels==(uint8_t *)panel[0] || pixels==(uint8_t *)panel[1]);
        front=pixels==(uint8_t *)panel[1];
        presented++;
    }
    lv_display_flush_ready(dev);
}

static void read_point(lv_indev_t *unused,lv_indev_data_t *data)
{
    (void)unused;
    data->point=(lv_point_t){x,y};
    data->state=down?LV_INDEV_STATE_PRESSED:LV_INDEV_STATE_RELEASED;
}

static void move(int new_x,int new_y,int pressed)
{
    x=new_x;y=new_y;down=pressed;
    lv_tick_inc(150);
    now_us+=150000;
    lv_indev_read(pointer);
}

static void render(void)
{
    world_t *w=&game.world;
    ui.day=w->day;
    ui.hour=w->hour;
    ui.coins=w->coins;
    ui.speed=w->speed;
    ui.paused=w->paused;
    ui.pot_slots=w->pot_slots;
    ui.active_pot=w->active_pot;
    ui.pot=w->pots[w->active_pot];
    ui.traits_seed=w->traits_seed[w->active_pot];
    ui.lamp_on=w->lamp_on;
    ui.shade=w->shade;
    ui.drainage_mask=w->drainage_mask;
    ui.can_rescue=world_can_rescue(w);
    ui.next_pot_price=world_pot_price(w);
    world_env(w,&ui.environment);
    memcpy(ui.orders,w->orders,sizeof(ui.orders));
    memcpy(ui.inventory,w->inventory,sizeof(ui.inventory));
    for(unsigned i=0;i<PLANT_CROP_COUNT;i++)ui.seeds[i]=w->seeds[i];
    for(unsigned i=0;i<WORLD_MAX_POTS;i++)ui.pot_crop[i]=w->pots[i].crop;
    ui.life_grid=life->grid;
    ui.life_mode=life->mode;
    ui.life_preset=life->preset;
    ui.life_steps_per_frame=life->steps_per_frame;
    ui.life_steps=life->step_count;
    garden_ui_refresh(&ui);
    garden_ui_draw_scene(life,&w->soil_field[w->active_pot]);
    lv_obj_update_layout(lv_screen_active());
    lv_refr_now(display);
}

static void click(int px,int py){move(px,py,1);move(px,py,0);render();}

static garden_action_t pop(garden_action_kind_t kind)
{
    garden_action_t a;
    if(!garden_ui_take_action(&a)){fprintf(stderr,"No action %u at %d,%d\n",kind,x,y);abort();}
    if(a.kind!=kind)fprintf(stderr,"Expected action %u, got %u at %d,%d\n",kind,a.kind,x,y);
    assert(a.kind==kind);
    return a;
}

static void save(const char *name)
{
    FILE *fp=fopen(name,"wb");assert(fp);
    fprintf(fp,"P6\n%d %d\n255\n",W,H);
    for(unsigned i=0;i<W*H;i++){
        unsigned v=panel[front][i];
        uint8_t rgb[3]={(uint8_t)((v>>11)*255/31),(uint8_t)((v>>5&63)*255/63),(uint8_t)((v&31)*255/31)};
        assert(fwrite(rgb,1,3,fp)==3);
    }
    assert(!fclose(fp));
}

static uint32_t scene_fingerprint(void)
{
    const uint16_t *image=habitat_pixels();
    uint32_t hash=2166136261U;
    for(unsigned i=0;i<HABITAT_W*HABITAT_H;i++)hash=(hash^image[i])*16777619U;
    return hash;
}

static void check_showcase_panel(void)
{
    const uint16_t *scene=habitat_pixels();
    const unsigned top=(H-HABITAT_H)/2U;
    for(unsigned row=0;row<HABITAT_H;row++)
        assert(!memcmp(panel[front]+(top+row)*W+HABITAT_X,
                       scene+row*HABITAT_W,HABITAT_W*sizeof(*scene)));
}

static void check_view(int px,garden_view_t view)
{
    click(px,80);
    assert(pop(GARDEN_ACT_SET_VIEW).arg0==view);
    ui.view=(uint8_t)view;
    render();
}

int main(void)
{
    lv_init();
    display=lv_display_create(W,H);
    lv_display_set_color_format(display,LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers_with_stride(display,panel[0],panel[1],sizeof(panel[0]),W*2,LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display,flush);
    pointer=lv_indev_create();
    lv_indev_set_type(pointer,LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(pointer,read_point);

    assert(!life_init());
    life=life_handle();
    assert(!life_resize(life,256));
    habitat_seed_life(life,20261124U);
    life_step(life,72,800,600);
    world_new_game(&game,20261124U);
    garden_ui_create(&ui);
    render();
    click(77,766);
    save("seeds.ppm");
    click(391,348);
    assert(pop(GARDEN_ACT_SOW).arg0==PLANT_CROP_BASIL);
    assert(!world_sow(&game,0,PLANT_CROP_BASIL));
    click(400,135);
    assert(!world_buy_pot(&game));
    render();
    click(184,623);
    assert(pop(GARDEN_ACT_SELECT_POT).arg0==1 && !world_select_pot(&game,1));
    click(74,623);
    assert(pop(GARDEN_ACT_SELECT_POT).arg0==0 && !world_select_pot(&game,0));
    plant_pot_t *pot=&game.world.pots[0];
    game.world.hour=11;
    assert(pot->stage==1);
    render();
    const uint32_t seed=scene_fingerprint();
    pot->growth=plant_crop_def(pot->crop)->stage_hours[2]*0.82f;
    render();
    assert(scene_fingerprint()==seed);
    now_us+=265000U;
    garden_ui_growth_tick(now_us);
    render();
    const uint32_t emerging=scene_fingerprint();
    assert(pot->stage==1 && emerging!=seed);
    now_us+=550000U;
    garden_ui_growth_tick(now_us);
    render();
    assert(scene_fingerprint()!=emerging);
    save("garden-germination.ppm");
    pot->stage=5;pot->growth=85;pot->health=0.90f;pot->harvest_units=3;
    render();
    now_us+=600000U;
    garden_ui_growth_tick(now_us);
    render();save("garden.ppm");
    const uint32_t normal=scene_fingerprint();
    click(381,565);
    const uint32_t near=scene_fingerprint();
    assert(normal!=near);
    move(177,344,1);move(235,344,1);move(235,344,0);render();
    const uint32_t rotated=scene_fingerprint();
    assert(rotated!=near);
    move(184,338,1);move(184,263,1);move(184,263,0);render();
    assert(scene_fingerprint()!=rotated);
    garden_action_t unexpected;
    assert(!garden_ui_take_action(&unexpected));
    save("inspection.ppm");
    click(381,565);
    assert(scene_fingerprint()!=normal); /* Zoom resets while the selected angle stays. */
    click(85,762);
    pop(GARDEN_ACT_HARVEST);
    assert(world_harvest(&game,0)>0);
    click(295,818);pop(GARDEN_ACT_STEP_SIX);
    click(413,79);
    save("market.ppm");
    click(370,334);pop(GARDEN_ACT_SELL);
    click(235,191);save("environment.ppm");
    click(318,191);save("storage.ppm");
    click(106,309);pop(GARDEN_ACT_SAVE);
    click(246,390);pop(GARDEN_ACT_EXPORT);
    check_view(171,GARDEN_VIEW_ROOT);
    click(237,200);  /* The visible soil surface above the cutaway accepts water. */
    assert(pop(GARDEN_ACT_WATER).arg1==1);
    click(147,270);
    garden_action_t water=pop(GARDEN_ACT_WATER);
    assert(water.arg1==1 && water.arg0<100);
    assert(world_water_at(&game,0,(unsigned)water.arg0*(SOIL_FIELD_WIDTH-1U)/255U,130));
    render();save("roots.ppm");
    check_view(285,GARDEN_VIEW_LIFE);
    click(221,255);pop(GARDEN_ACT_LIFE_PERTURB);
    click(76,765);
    click(221,255);pop(GARDEN_ACT_LIFE_ERASE);
    click(194,765);pop(GARDEN_ACT_LIFE_PAUSE);
    click(298,765);pop(GARDEN_ACT_LIFE_STEP);
    click(71,814);pop(GARDEN_ACT_LIFE_MODE);
    click(211,814);pop(GARDEN_ACT_LIFE_GRID);
    click(370,814);pop(GARDEN_ACT_LIFE_SPEED);
    save("life.ppm");

    click(413,79);
    click(235,191);
    click(241,741);
    pop(GARDEN_ACT_SHOWCASE);
    const world_t saved=game.world;
    lv_obj_t *garden_screen=lv_screen_active();
    garden_ui_showcase_open();
    assert(lv_screen_active()!=garden_screen);
    habitat_view_t exhibit={.plant=PLANT_CROP_TOMATO,.stage=PLANT_TOMATO_RIPE_PHASE,
                            .fruit=5,.fruit_progress=4.625f,.traits_seed=0x2db64519U,.canopy=100,.emergence=1.0f,.health=99,.daylight=60,.zoom=105,.yaw=-18};
    assert(garden_ui_showcase_draw(&exhibit,NULL,0));
    lv_obj_update_layout(lv_screen_active());lv_refr_now(display);
    save("showcase.ppm");
    const uint32_t still=scene_fingerprint();
    assert(!garden_ui_showcase_draw(&exhibit,NULL,0));
    exhibit.yaw+=0.45f;
    assert(garden_ui_showcase_draw(&exhibit,NULL,0) && still!=scene_fingerprint());
    lv_refr_now(display);
    check_showcase_panel();
    const uint32_t plain=scene_fingerprint();
    assert(!life_resize(life,128));
    life->mode=LIFE_MODE_GRAY_SCOTT;
    life->preset=LIFE_GS_CORAL;
    habitat_seed_life(life,20261124U);
    life_step(life,40,800,600);
    assert(garden_ui_showcase_draw(&exhibit,life,1));
    lv_refr_now(display);
    check_showcase_panel();
    assert(scene_fingerprint()!=plain);
    exhibit.yaw+=0.45f;
    assert(garden_ui_showcase_draw(&exhibit,life,0));
    lv_refr_now(display);
    check_showcase_panel();
    assert(garden_ui_showcase_draw(&exhibit,NULL,1));
    lv_refr_now(display);
    check_showcase_panel();
    move(60,800,1);move(60,800,0);
    assert(!garden_ui_take_action(&unexpected)); /* Hidden controls require a wake tap. */
    garden_ui_showcase_controls(now_us-90U,1,0,0);
    lv_obj_update_layout(lv_screen_active());lv_refr_now(display);
    save("showcase-controls.ppm");
    move(180,800,1);move(180,800,0);pop(GARDEN_ACT_SHOWCASE_TURN);
    move(287,800,1);move(287,800,0);pop(GARDEN_ACT_SHOWCASE_SPEED);
    move(398,800,1);move(398,800,0);pop(GARDEN_ACT_SHOWCASE_PATTERN);
    now_us+=5000000U;
    garden_ui_showcase_controls(now_us,0,1,0);
    move(60,800,1);move(60,800,0);
    assert(!garden_ui_take_action(&unexpected));
    lv_obj_update_layout(lv_screen_active());
    move(60,800,1);move(60,800,0);pop(GARDEN_ACT_SHOWCASE_EXIT);
    garden_ui_showcase_close();
    assert(lv_screen_active()==garden_screen && !memcmp(&saved,&game.world,sizeof(saved)));
    render();
    printf("PASS real LVGL RGB565, %u submitted frames, full view/menu pointer route\n",presented);
    life_shutdown();
    return 0;
}
