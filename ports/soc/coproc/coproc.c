#include "coproc.h"
#include "ipc.h"
#include "ipc_msg.h"
#include "im_time.h"
#include <string.h>

static void barrier(void)
{
#ifdef CP_HOST
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#else
    __asm__ volatile("fence iorw,iorw" ::: "memory");
#endif
}
static uint32_t now(void) {return (uint32_t)sys_time_get_us();}
static bool span(uint32_t p,uint32_t n,uint32_t align)
{
    return align && !(p%align) && n && n<=0x10000u &&
           p>=0x12000000u && p<=0x12010000u-n;
}
/* Decode the existing versioned HELLO layouts without touching app payloads. */
static error_code_t reply(uint32_t id,const void *data,uint32_t size,void *arg)
{
    cp_channel_t *c=arg;
    uint32_t words[4]={0};
    bool shared=c->service.shared_completion;
    if (!data || id!=c->service.ready || size!=(shared?12u:16u)) return IM_ERR_INVALID_PARAM;
    memcpy(words,data,size);
    uint32_t addr=words[shared?1:2],ticket=shared?0:words[1];
    if (words[0]!=c->service.abi || (shared && words[2]!=c->service.bytes) ||
        !span(addr,c->service.bytes,c->service.alignment) ||
        (c->address && addr!=c->address)) return IM_ERR_INVALID_PARAM;
    if (!ticket) c->address=addr;
    else if (addr==c->address && ticket==c->active && !c->reply) {
        c->cycles=words[3]; c->received=now();
        barrier(); c->reply=ticket;
    }
    return IM_OK;
}
bool cp_ready(cp_channel_t *c)
{
    if (!c || !c->service.abi) return false;
    if (c->address) return true;
    if (!c->registered)
        c->registered=ipc_msg_register_handler(c->service.ready,reply,c)==IM_OK;
    if (!c->registered || ipc_init()!=IM_OK) return false;
    uint32_t tick=sys_time_get_ms();
    if (!c->greeting || (int32_t)(tick-c->next_hello)>=0) {
        c->greeting=true;
        c->next_hello=tick+120;
        (void)ipc_msg_send_to_core(c->service.hello,NULL,0);
    }
    return c->address!=0;
}
int cp_submit(cp_channel_t *c,void *request,size_t n)
{
    if (!c || !request || n<4 || n>IPC_MSG_MAX_PAYLOAD) return CP_INVALID;
    if (c->active) return CP_BUSY;
    /* The frozen ABI has no generation field. Exhaustion fails closed until
     * both cores reboot, so a delayed reply can never match a recycled id. */
    if (c->next==UINT32_MAX || !cp_ready(c)) return CP_OFFLINE;
    ++c->next;
    memcpy(request,&c->next,4);
    c->cancelled=false;
    c->reply=0;
    c->active=c->next;
    c->sent=c->last_try=now();
    barrier();
    error_code_t rc=ipc_msg_send_to_core(c->service.job,request,n);
    c->cost=now()-c->sent;
    if (rc!=IM_OK) {
        c->active=0;
        return rc==IM_ERR_BUSY?CP_BUSY:CP_OFFLINE;
    }
    return 0;
}
int cp_poll(cp_channel_t *c,uint32_t ticket,const volatile uint32_t *done,uint32_t limit)
{
    if (!c || !ticket || c->active!=ticket || (done!=NULL)!=c->service.shared_completion)
        return CP_INVALID;
    if ((done?*done:c->reply)!=ticket)
        return limit && now()-c->sent>=limit?CP_TIMEOUT:CP_PENDING;
    barrier();
    if (done) { c->reply=ticket; c->received=now(); }
    return 0;
}
int cp_release(cp_channel_t *c,uint32_t ticket)
{
    if (!c || !ticket || c->active!=ticket || c->reply!=ticket) return CP_INVALID;
    barrier(); c->active=0;
    return 0;
}
int cp_cancel(cp_channel_t *c,uint32_t ticket,const volatile uint32_t *done)
{
    int rc=cp_poll(c,ticket,done,0);
    if (rc==CP_INVALID) return rc;
    c->cancelled=true;
    return rc?rc:cp_release(c,ticket);
}
bool cp_retry(cp_channel_t *c,const void *request,size_t n,uint32_t delay)
{
    uint32_t t;
    if (!c || !c->service.shared_completion || !c->active || c->cancelled ||
        !request || n<4 || n>IPC_MSG_MAX_PAYLOAD || now()-c->last_try<delay) return false;
    memcpy(&t,request,4);
    if (c->active!=t) return false;
    c->last_try=now();
    barrier();
    return ipc_msg_send_to_core(c->service.job,request,n)==IM_OK;
}
