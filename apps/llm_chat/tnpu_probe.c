/* Transport/ABI smoke test only. This is NOT an accelerated LLM matrix kernel. */
#include "tnpu_base.h"
#include "libarry_add.h"
#include "libtnpu_c.h"
#include "im_log.h"
#include "im_time.h"
#include <malloc.h>
#include <stdint.h>
#include <stdlib.h>
int chat_tnpu_probe(void)
{
    unsigned int libc_base=0,op_base=0,job=0;
    int *buf=NULL,pass=0;
    uint64_t elapsed=0;
    if(tnpu_init())goto done;
    buf=memalign(64,3*64);
    if(!buf)goto done;
    libc_base=tnpu_load("libtnpu_c.so",libtnpu_c_so);
    if(!libc_base)goto done;
    op_base=tnpu_load("libarry_add.so",libarry_add_so);
    if(!op_base)goto done;
    for(unsigned r=0;r<20;++r) {
        int *a=buf,*b=buf+16,*c=buf+32;
        for(unsigned i=0;i<3;++i){a[i]=(int)(r*13+i);b[i]=-(int)(r*7+i*3);c[i]=0x12345678;}
        uint64_t start=sys_time_get_us();
        if(tnpu_submit(TNPU_JOB_BACKGROUND,op_base+LIBARRY_ADD_ADD_ARRAYS_OFFSET,
            (unsigned int)(uintptr_t)a,(unsigned int)(uintptr_t)b,
            (unsigned int)(uintptr_t)c,3,&job) || tnpu_wait(job,1000))goto done;
        elapsed+=sys_time_get_us()-start;
        for(unsigned i=0;i<3;++i)if(c[i]!=a[i]+b[i])goto done;
    }
    pass=1;
done:
    /* Stop the device before freeing any memory that a failed job may use. */
    tnpu_deinit();
    free(buf);
    IM_LOGI("REVIEW|tnpu_transport|%s|jobs=20|total_us=%lu|matrix_acceleration=not_tested",
        pass?"PASS":"FAIL",(unsigned long)elapsed);
    return pass?0:-1;
}
