#include "ipc_msg.h"
#include "coproc.h"
#include <assert.h>
#include <stdio.h>
static uint32_t tick;
static ipc_msg_handler_t receive;
static void *arg;
static int refuse;
uint32_t sys_time_get_ms(void){return tick/1000;}
uint64_t sys_time_get_us(void){return tick;}
int ipc_init(void){return 0;}
int ipc_msg_register_handler(uint32_t id,ipc_msg_handler_t handler,void *c)
{(void)id;receive=handler;arg=c;return 0;}
int ipc_msg_send_to_core(uint32_t id,const void *p,uint32_t n)
{(void)id;(void)p;(void)n;return refuse;}
int main(void)
{
    cp_channel_t c={.service={7,1,2,3,256,64,false}};
    assert(!cp_ready(&c));
    uint32_t hello[]={7,0,0,0};
    for(unsigned i=0;i<4;++i) {
        hello[2]=(uint32_t[]){0x11ffffff,0x12000001,0x1200ff40,UINT32_MAX}[i];
        assert(receive(2,hello,sizeof(hello),arg)==IM_ERR_INVALID_PARAM);
    }
    hello[2]=0x12000000;
    assert(!receive(2,hello,sizeof(hello),arg) && cp_ready(&c));
    uint32_t t=0,v=0;
    refuse=IM_ERR_BUSY;
    assert(cp_submit(&c,&t,4)==CP_BUSY && !c.active);
    refuse=0;
    assert(!cp_submit(&c,&t,4));
    assert(cp_submit(&c,&v,4)==CP_BUSY);
    tick=300000;
    assert(cp_poll(&c,t,NULL,200000)==CP_TIMEOUT);
    assert(cp_cancel(&c,t,NULL)==CP_PENDING && cp_release(&c,t)==CP_INVALID);
    assert(cp_submit(&c,&v,4)==CP_BUSY);
    hello[1]=t-1;
    assert(!receive(2,hello,16,arg) && cp_cancel(&c,t,NULL)==CP_PENDING);
    hello[1]=t;
    assert(!receive(2,hello,16,arg) && !cp_cancel(&c,t,NULL));
    assert(!cp_submit(&c,&v,4) && v!=t);
    assert(!receive(2,hello,16,arg) && cp_poll(&c,v,NULL,0)==CP_PENDING);
    hello[1]=v;
    assert(!receive(2,hello,16,arg) && !cp_poll(&c,v,NULL,0) && !cp_release(&c,v));
    c.next=UINT32_MAX;
    assert(cp_submit(&c,&t,4)==CP_OFFLINE && !c.active);
    c=(cp_channel_t){.service={8,4,5,6,128,64,true}};
    assert(!cp_ready(&c));
    uint32_t desc[]={8,0x12000000,128};
    assert(!receive(5,desc,12,arg) && !cp_submit(&c,&t,4));
    tick+=300001;
    uint32_t done=0;
    assert(cp_poll(&c,t,&done,300000)==CP_TIMEOUT && cp_retry(&c,&t,4,300000));
    assert(!cp_retry(&c,&t,4,300000));
    done=t;
    assert(!cp_poll(&c,t,&done,300000) && !cp_release(&c,t));
    puts("coproc spans, refuse, timeout ownership, cancellation, reorder, stale, wrap, retry OK");
}
