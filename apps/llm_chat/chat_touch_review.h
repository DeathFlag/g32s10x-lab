/* Included by the UI task only in board regression builds. Exercise the same
 * SDK FIFO and LVGL input timer as physical touch, with repeatable coordinates. */
static void review_one_event(lv_indev_t *i,lv_indev_data_t *data)
{
    touch_read(i,data);
    data->continue_reading=false;
}
static int review_touch_queue(void)
{
    lv_indev_t *i=lv_indev_get_next(NULL);
    im_input_handle_t *real=s_touch,*test=NULL;
    im_input_device_t *dev=NULL;
    if(!i || im_input_device_register(&dev,"chat-touch-test",64)!=IM_OK)return 0;
    test=im_input_open("chat-touch-test");
    int ok=test!=NULL;
    if(ok)s_touch=test;
    uint32_t elapsed[2]={0};
    for(unsigned pass=0;ok && pass<2;pass++) {
        chat_kb_review_open();
        lv_timer_t *timer=lv_indev_get_read_timer(i);
        lv_indev_set_read_cb(i,pass?touch_read:review_one_event);
        lv_timer_set_period(timer,pass?8:LV_DEF_REFR_PERIOD);
        lv_refr_now(NULL);
        lv_timer_reset(timer);
        uint32_t begin=sys_time_get_ms(),last=begin;
        for(const char *p="64426";ok && *p;p++) {
            lv_point_t pt;
            if(!chat_kb_review_point(*p,&pt)){ok=0;break;}
            im_input_event_t ev={0};ev.pos.x=pt.x;ev.pos.y=pt.y;
            for(int j=0;j<3;j++)if(im_input_event_report(dev,&ev)!=IM_OK)ok=0;
            ev.pos.x=ev.pos.y=-1;if(im_input_event_report(dev,&ev)!=IM_OK)ok=0;
        }
        while(ok && strcmp(chat_py_digits(),"64426") && sys_time_get_ms()-begin<2500) {
            uint32_t now=sys_time_get_ms();lv_tick_inc(now-last);last=now;
            lv_timer_handler();os_msleep(CHAT_UI_PERIOD);
        }
        lv_refr_now(NULL);elapsed[pass]=sys_time_get_ms()-begin;
        ok=ok && !strcmp(chat_py_digits(),"64426") && chat_py_candidate(0) && !strcmp(chat_py_candidate(0),"你好");
    }
    lv_indev_set_read_cb(i,touch_read);
    lv_timer_set_period(lv_indev_get_read_timer(i),8);
    s_touch=real;
    if(test)im_input_close(test);
    im_input_device_unregister(dev);
    chat_py_reset();
    IM_LOGI("REVIEW|touch_queue|%s|events=20|baseline_ms=%lu|active_ms=%lu",
            ok && elapsed[1]<elapsed[0]?"PASS":"FAIL",(unsigned long)elapsed[0],(unsigned long)elapsed[1]);
    return ok && elapsed[1]<elapsed[0];
}
