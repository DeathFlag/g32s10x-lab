typedef unsigned int u32;
static void putc_raw(char c)
{
    volatile u32 *uart=(volatile u32 *)0x100c8000;
    while (!(uart[5]&0x20)) { }
    uart[0]=(unsigned char)c;
}
static void puts_raw(const char *s) { while(*s) putc_raw(*s++); }
static void hex(u32 x) { for(int i=28;i>=0;i-=4) { unsigned n=(x>>i)&15;putc_raw(n<10?'0'+n:'a'+n-10); } }
static void field(const char *name,u32 x) { puts_raw(name);putc_raw('=');hex(x);putc_raw('|'); }
static void dump(const char *name,u32 address,unsigned count,int physical)
{
    address&=~3U;
    if(address<0x80000000 || address+count*4>0x82000000) return;
    for(unsigned i=0;i<count;i+=4) {
        volatile u32 *q=(volatile u32 *)(address+i*4);
        puts_raw("\r\nRAW|");puts_raw(name);putc_raw('|');hex((u32)q);putc_raw('|');
        for(unsigned k=0;k<4;k++) { hex(q[k]);putc_raw(','); }
        if(physical) {
            puts_raw("physical=");q=(volatile u32 *)((u32)q&0x7fffffffU);
            for(unsigned k=0;k<4;k++) { hex(q[k]);putc_raw(','); }
        }
    }
}
__attribute__((section(".text.entry"),noreturn))
void root_trap(const char *reason,const u32 *context)
{
    u32 misa,mimpid;
    __asm__ volatile("csrr %0,misa":"=r"(misa));
    __asm__ volatile("csrr %0,mimpid":"=r"(mimpid));
    puts_raw("\r\nRAW|trap|");field("cause",context[34]);field("pc",context[33]);
    field("val",context[0]);field("ra",context[16]);field("sp",context[1]);
    field("misa",misa);field("mimpid",mimpid);
    field("cfcr",*(volatile u32 *)0x12200fe0);field("mscr",*(volatile u32 *)0x12200060);
    field("dll",*(volatile u32 *)0x133a101c);
    dump("printf_table",0x80217f80,64,1);
    dump("format",context[5],16,1);
    dump("base_a4",context[24],16,1);
    dump("frame",(u32)context,36,0);
    dump("pc",context[33]-32,32,1);
    dump("ra",context[16]-32,32,1);
    dump("stack",context[1],48,0);
    puts_raw("\r\nRAW|done|");puts_raw(reason);puts_raw("\r\n");
    for(;;) __asm__ volatile("wfi");
}
