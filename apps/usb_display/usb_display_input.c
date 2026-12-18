/* A single MI_04 request. Only a successful completion retires a report.
 * All producers use short critical sections and never wait for USB. */
#include "usb_display_input.h"
#include "usb_display_uac_compat.h"
#include USB_DISPLAY_UAC_HEADER
#include "im_time.h"
#include "im_shell.h"
#include "os/os.h"
#include <errno.h>
#include <string.h>

#define POINTERS (HUB_MOUSE | HUB_DIGITIZER)
#define LEASE_MS 1500u
#define LEGACY_MS 3500u
#define CAPACITY 32u
enum kind { PRESS, MOVE, LIFT, TAP, KEEP };
typedef struct { uint8_t data[9], kind, attempts; } event_t;
static const uint8_t lengths[] = {0,3,9,6,8};
static struct {
    uint32_t generation, suspends, lease, legacy_at, touch_at, sample_at, errors;
    unsigned owner, held, release, target, desired;
    uint32_t submitted, merged, rejected, retries, failed, cancelled;
    event_t fifo[CAPACITY], flight;
    unsigned count;
    uint8_t last[5][9], legacy[CAPACITY][6], legacy_count, legacy_pos[6];
    uint8_t pointer, rotation, contact_rotation;
    bool legacy_known, legacy_enabled, panel_down, manual, active;
} route;

static void remove_at(unsigned i)
{
    --route.count;
    memmove(route.fifo+i,route.fifo+i+1,(route.count-i)*sizeof(event_t));
}

static void drop(unsigned mask)
{
    if (!mask) return;
    for (unsigned i=0;i<route.count;) {
        if (mask & (1u<<route.fifo[i].data[0])) {
            remove_at(i);
            route.cancelled++;
        } else ++i;
    }
    route.release |= route.held & mask;
    route.desired &= ~mask;
    route.owner &= ~mask;
    if (route.pointer>=3 && (mask & (1u<<route.pointer))) route.pointer=0;
}

static void choose(void)
{
    unsigned want=route.active ? route.target : 0;
    if (route.legacy_enabled) want &= ~POINTERS;
    drop(route.owner & ~want);
    /* Do not splice an in-progress legacy stroke onto a new pointer. */
    if ((route.legacy_count || (route.panel_down && route.pointer<3)) &&
        !(route.owner & POINTERS)) want &= ~POINTERS;
    route.owner=want;
}

static void update(struct std_hid_status s,uint32_t now)
{
    route.active=s.enabled && !s.suspended;
    if (s.generation!=route.generation) {
        drop(30);
        route.generation=s.generation;
        route.manual=route.legacy_known=route.legacy_enabled=false;
        route.target=0;
        route.legacy_count=route.flight.data[0]=0;
        /* Host state survives suspend, but not SET_CONFIGURATION. */
        if (!s.enabled || (s.suspends==route.suspends && !s.suspended))
            route.held=route.release=0;
        route.suspends=s.suspends;
        route.errors=s.errors;
    }
    if (route.legacy_known && now-route.legacy_at>=LEGACY_MS)
        route.legacy_enabled=route.legacy_known=false;
    if (route.target && now-route.lease>=LEASE_MS) {
        route.target=0;
        route.manual=false;
    }
    if (route.panel_down && route.pointer && now-route.sample_at>=LEASE_MS) {
        drop(POINTERS);
        if (route.pointer==1) {
            uint8_t *up=route.legacy[route.legacy_count++];
            memcpy(up,route.legacy_pos,6);
            up[0]=0;
            route.pointer=0;
        }
    }
    unsigned id=route.flight.data[0];
    if (id && !s.busy) {
        unsigned bit=1u<<id;
        if (s.errors!=route.errors) {
            /* Failed completion is ambiguous. Release first, never replay
             * a possibly delivered click, and keep other channels queued. */
            route.failed++;
            route.release |= bit;
            if (id>=3) drop(bit);
        } else if (route.flight.kind==LIFT) {
            route.held &= ~bit;
            route.release &= ~bit;
        }
        route.flight.data[0]=0;
    }
    route.errors=s.errors;
    choose();
}

static bool enqueue(unsigned id,enum kind kind,unsigned x,unsigned y)
{
    unsigned bit=1u<<id;
    event_t e={.data={id},.kind=kind};
    uint8_t *p=e.data;
    if (kind==LIFT) {
        if (!(route.desired & bit)) return false;
    } else if (id==1) {
        if (!x || x>1023) return false;
        p[1]=x; p[2]=x>>8;
    } else if (id==2) {
        if (x<4 || x>0x73 || y>255) return false;
        p[1]=y; p[3]=x;
    } else {
        if (x>32767 || y>32767) return false;
        unsigned pos=id==3?2:3;
        p[1]=1;
        if (id==4) p[2]=p[7]=1;
        p[pos]=x; p[pos+1]=x>>8;
        p[pos+2]=y; p[pos+3]=y>>8;
    }
    if (kind==MOVE) {
        for (unsigned i=route.count;i;--i) {
            event_t *old=&route.fifo[i-1];
            if (old->data[0]!=id) continue;
            if (old->kind==MOVE) { *old=e; route.merged++; return true; }
            break;
        }
    }
    /* Reserve a final move plus a lift for each possible held channel. */
    unsigned limit=kind==LIFT?CAPACITY:kind==MOVE?CAPACITY-3:CAPACITY-4;
    if (route.count>=limit) { route.rejected++; return false; }
    route.fifo[route.count++]=e;
    if (kind==PRESS) route.desired |= bit;
    if (kind==LIFT) route.desired &= ~bit;
    return true;
}

static void pump(struct std_hid_status s,uint32_t now)
{
    if (!route.active) return;
    if (route.legacy_count) {
        int rc=gadget_hid_write(route.legacy[0],6,0,0);
        if (rc==6) {
            --route.legacy_count;
            memmove(route.legacy,route.legacy+1,6u*route.legacy_count);
        } else route.retries++;
    }
    if (s.busy) return;
    event_t e={0};
    bool queued=false;
    if (route.release) {
        unsigned i=1;
        while (!(route.release & (1u<<i))) ++i;
        e.data[0]=i; e.kind=LIFT;
    } else if (route.count) {
        e=route.fifo[0]; queued=true;
    } else if ((route.owner & route.held & HUB_DIGITIZER) && now-route.touch_at>=32u) {
        memcpy(e.data,route.last[4],9); e.kind=KEEP;
    } else {
        if (route.held) gadget_std_hid_idle(now,route.owner & route.held);
        return;
    }
    unsigned id=e.data[0],bit=1u<<id;
    if (e.kind==LIFT && id>=3) memcpy(e.data+2,route.last[id]+2,7);
    int rc=gadget_std_hid_write(e.data,lengths[id],route.generation);
    if (rc!=lengths[id]) {
        route.retries++;
        if (queued && rc!=-EAGAIN && ++route.fifo[0].attempts>=3) {
            route.failed++;
            remove_at(0);
            if (id>=3 || e.kind!=TAP) drop(bit);
        }
        return;
    }
    if (queued) remove_at(0);
    route.flight=e;
    route.submitted++;
    memcpy(route.last[id],e.data,9);
    if (id==4) route.touch_at=now;
    if (e.kind!=LIFT) route.held |= bit;
    if (e.kind==LIFT || e.kind==TAP) route.release |= bit;
}

void hub_input_legacy_consumer(bool enabled)
{
    os_enter_critical();
    update(gadget_std_hid_status(),sys_time_get_ms());
    route.legacy_known=true;
    route.legacy_enabled=enabled;
    route.legacy_at=sys_time_get_ms();
    choose();
    os_exit_critical();
}

bool hub_input_select(unsigned mask)
{
    if ((mask & ~30u) || (mask & POINTERS)==POINTERS) return false;
    os_enter_critical();
    uint32_t now=sys_time_get_ms();
    update(gadget_std_hid_status(),now);
    bool ok=route.active;
    if (ok && (mask & POINTERS) && (route.legacy_enabled ||
        (route.panel_down && route.pointer<3) || route.legacy_count)) ok=false;
    if (ok) {
        route.target=mask; route.manual=true; route.lease=now;
        choose();
        ok=route.owner==mask && !route.release;
    }
    os_exit_critical();
    return ok;
}

/* The display worker owns policy. Only fresh raw panel samples can extend
 * a contact. A bench selection has its own short, non-renewable override. */
uint32_t hub_input_policy(unsigned mask,unsigned rotation)
{
    os_enter_critical();
    uint32_t now=sys_time_get_ms();
    update(gadget_std_hid_status(),now);
    if (route.manual && now-route.lease>=LEASE_MS) route.manual=false;
    if (!route.manual && route.active) {
        route.target=mask;
        route.lease=now;
        route.rotation=rotation&3;
        choose();
    }
    uint32_t generation=route.generation;
    os_exit_critical();
    return generation;
}

bool hub_input_event(unsigned id,bool down,unsigned x,unsigned y)
{
    if (!id || id>4) return false;
    os_enter_critical();
    struct std_hid_status s=gadget_std_hid_status();
    uint32_t now=sys_time_get_ms();
    update(s,now);
    unsigned bit=1u<<id;
    bool held=(route.desired & bit)!=0;
    bool ok=(route.owner & bit) && !(down && held && id<3) &&
        enqueue(id,!down?LIFT:held?MOVE:PRESS,x,y);
    pump(s,now);
    os_exit_critical();
    return ok;
}

int hub_input_tap(unsigned id,unsigned usage,unsigned mods)
{
    if ((id!=1 && id!=2) || !usage || usage>1023 ||
        (id==2 && (usage<4 || usage>0x73 || mods>255))) return -1;
    os_enter_critical();
    struct std_hid_status s=gadget_std_hid_status();
    uint32_t now=sys_time_get_ms();
    update(s,now);
    int result=0;
    if (!route.active) result=-1;
    else if (route.owner & (1u<<id)) {
        if (route.desired & (1u<<id)) result=-2;
        else result=enqueue(id,TAP,usage,mods)?1:-2;
        pump(s,now);
    }
    os_exit_critical();
    return result;
}

int hub_input_media(unsigned action)
{
    static const uint16_t usage[]={0xea,0xe9,0xcd,0xb6,0xb5,0xe2,0x194,0x185,0x192};
    return action>=5 && action<=13 ? hub_input_tap(1,usage[action-5],0) : 0;
}

static void legacy_point(const uint8_t *p,bool first)
{
    unsigned n=route.legacy_count;
    if (p[0]) memcpy(route.legacy_pos,p,6);
    if (p[0] && !first && n>=2 && route.legacy[n-1][0] && route.legacy[n-2][0]) {
        memcpy(route.legacy[n-1],p,6);
        route.merged++;
    } else if (n<CAPACITY-(first?2u:p[0]?1u:0u)) {
        memcpy(route.legacy[route.legacy_count++],p,6);
    } else {
        route.rejected++;
        if (first) route.pointer=0;
    }
}

void hub_input_panel(const uint8_t p[6])
{
    os_enter_critical();
    struct std_hid_status s=gadget_std_hid_status();
    uint32_t now=sys_time_get_ms();
    update(s,now);
    bool first=p[0] && !route.panel_down;
    if (first) {
        route.contact_rotation=route.rotation;
        route.pointer=!route.active?0:
            (route.owner & HUB_DIGITIZER)?4:(route.owner & HUB_MOUSE)?3:
            (route.target & POINTERS) && !route.legacy_enabled?0:1;
    }
    route.panel_down=p[0]!=0;
    route.sample_at=now;
    unsigned id=route.pointer;
    if (id==1) legacy_point(p,first);
    else if (id>=3) {
        unsigned x=p[2]+256u*p[3],y=p[4]+256u*p[5];
        unsigned u=x,v=y;
        switch (route.contact_rotation) {
        case 1: u=y; v=32767-x; break;
        case 2: u=32767-x; v=32767-y; break;
        case 3: u=32767-y; v=x; break;
        }
        if (!enqueue(id,!p[0]?LIFT:first?PRESS:MOVE,u,v)) {
            if (first) route.pointer=0;
            else if (!p[0]) drop(1u<<id);
        }
    }
    if (!p[0]) route.pointer=0;
    pump(s,now);
    os_exit_critical();
}

void hub_input_tick(void)
{
    os_enter_critical();
    struct std_hid_status s=gadget_std_hid_status();
    uint32_t now=sys_time_get_ms();
    update(s,now);
    pump(s,now);
    os_exit_critical();
}

void hub_input_status(void)
{
    os_enter_critical();
    struct std_hid_status s=gadget_std_hid_status();
    update(s,sys_time_get_ms());
    unsigned owner=route.owner,held=route.held,release=route.release;
    unsigned consumer=route.legacy_known?route.legacy_enabled:2;
    unsigned rejected=route.rejected,submitted=route.submitted,merged=route.merged;
    unsigned retries=route.retries,failed=route.failed,cancelled=route.cancelled;
    unsigned pending=route.count+route.legacy_count;
    os_exit_critical();
    im_shell_printf("INPUT configured=%u suspended=%u generation=%lu legacy_consumer=%u std_mask=%u held=%u release=%u busy=%u completed=%lu errors=%lu rejected=%u leds=%u led_updates=%lu suspends=%lu resumes=%lu\r\n",
        s.enabled,s.suspended,(unsigned long)s.generation,consumer,owner,held,release,
        s.busy,(unsigned long)s.completed,(unsigned long)s.errors,rejected,s.leds,
        (unsigned long)s.led_updates,(unsigned long)s.suspends,(unsigned long)s.resumes);
    im_shell_printf("ROUTE submitted=%u merged=%u retries=%u failed=%u cancelled=%u pending=%u\r\n",
                    submitted,merged,retries,failed,cancelled,pending);
}
