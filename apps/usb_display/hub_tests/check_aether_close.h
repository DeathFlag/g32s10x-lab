/* Same real-layout gestures for the bundle and standalone adapters. */
static uint8_t close_sample(hub_ui_t *s,bool down,int x,int y)
{
    int px,py;
    uint8_t action;
    hub_ui_to_panel(s,x,y,&px,&py);
    assert(hub_ui_touch(s,down,px,py,&action)); /* no PC pass-through */
    return action;
}

static void check_aether_close(hub_ui_t s,uint16_t *idle,uint16_t *draw,uint16_t *base)
{
    hub_ui_action(&s,HUB_SETTINGS,500);
    hub_ui_advance(&s,1000);
    hub_button_t keys[16];
    hub_rect_t p;
    hub_ui_settings_rect(&s,&p);
    assert(hub_ui_buttons(&s,keys)>=3&&keys[0].action==HUB_SETTINGS_CLOSE);
    int x=keys[0].x+keys[0].w/2,y=keys[0].y+keys[0].h/2;
    int gap=p.x+p.w-4,out=p.x+p.w+1,w,h;
    hub_ui_size(&s,&w,&h);
    assert(out<w&&y<h&&hub_ui_hit(&s,gap,y)==HUB_NONE);
    assert(hub_ui_hit(&s,x,y)==HUB_SETTINGS_CLOSE&&hub_ui_hit(&s,out,y)==HUB_SETTINGS_OUTSIDE);

    hub_settings_cache_t cache={.pixels=base,.capacity=HUB_SETTINGS_PIXELS};
    size_t bytes=HUB_SETTINGS_PIXELS*sizeof(*idle);
    hub_ui_render_materials(&s,idle,1000,NULL,&cache);
    assert(!close_sample(&s,true,x,y)&&s.pressed==HUB_SETTINGS_CLOSE);
    hub_ui_render_materials(&s,draw,1000,NULL,&cache);
    assert(memcmp(idle,draw,bytes));
    for(int d=-4;d<=4;d++)for(int sign=-1;sign<=1;sign+=2){
        int px,py;
        hub_ui_to_panel(&s,x+d,y+sign*d,&px,&py);
        unsigned color=draw[py*s.panel_w+px];
        assert((color>>11)>=26&&((color>>5)&63)>=52&&(color&31)>=26);
    }
    assert(!close_sample(&s,true,out,y)&&!s.pressed);
    hub_ui_render_materials(&s,draw,1000,NULL,&cache);
    assert(!memcmp(idle,draw,bytes));
    assert(!close_sample(&s,false,out,y));
    assert(!close_sample(&s,true,out,y)&&s.pressed!=HUB_SETTINGS_CLOSE);
    hub_ui_render_materials(&s,draw,1000,NULL,&cache);
    assert(!memcmp(idle,draw,bytes)&&cache.builds==1&&cache.reuses==3);
    assert(close_sample(&s,false,out,y)==HUB_SETTINGS_CLOSE);

    /* Each row ends with UP. A cancelled sequence cannot re-arm until then. */
    const int path[][5]={{x,gap,out,out},{x,out,out},{x,out},{x,out,x,x},
                         {out,x},{out,x,x},{out,gap,out,out},{out,x,out,out}};
    for(unsigned i=0;i<sizeof(path)/sizeof(path[0]);i++){
        for(int j=0;path[i][j]!=0;j++){
            bool down=path[i][j+1]!=0;
            assert(!close_sample(&s,down,path[i][j],y));
            if(j)assert(!s.pressed);
        }
        assert(!s.touching&&s.settings);
        assert(!close_sample(&s,true,x,y)&&s.pressed==HUB_SETTINGS_CLOSE);
        assert(close_sample(&s,false,x,y)==HUB_SETTINGS_CLOSE&&!s.pressed);
    }
    printf("AETHER close PASS rot=%u X=%d G=%d O=%d y=%d taps, cancellation, retry, cached RGB565\n",
           s.rotation,x,gap,out,y);
}
