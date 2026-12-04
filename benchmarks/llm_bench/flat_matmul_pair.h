/* Included after flat_matmul's AIE helpers. Two weight rows share each input
 * load; four token vectors use eight independent accumulators. */
#ifndef FLAT_MATMUL_PAIR_H
#define FLAT_MATMUL_PAIR_H
#if defined(__riscv_xingenicaie) && !defined(LLM_DISABLE_AIE) && defined(LLM_PAIR_KERNEL)
static inline void fq_block2x4(fq_acc_t *a,fq_acc_t *b,const float *w0,const float *w1,
                               const float *x,uint32_t stride,uint32_t span)
{
    fq_acc_t a0=a[0],a1=a[1],a2=a[2],a3=a[3];
    fq_acc_t b0=b[0],b1=b[1],b2=b[2],b3=b[3];
    for(uint32_t j=0;j<span;j+=4) {
        fq_acc_t v0,v1,vx;
        __builtin_memcpy(&v0,w0+j,16);__builtin_memcpy(&v1,w1+j,16);
#define FQ_PAIR(k) do {__builtin_memcpy(&vx,x+(size_t)(k)*stride+j,16); \
    a##k=fq_macv(a##k,v0,vx);b##k=fq_macv(b##k,v1,vx);} while(0)
        FQ_PAIR(0);FQ_PAIR(1);FQ_PAIR(2);FQ_PAIR(3);
#undef FQ_PAIR
    }
    a[0]=a0;a[1]=a1;a[2]=a2;a[3]=a3;
    b[0]=b0;b[1]=b1;b[2]=b2;b[3]=b3;
}
static inline int fq_matmul_pair(uint32_t type,const uint8_t *w,const float *x,
                                 float *y,uint32_t in,uint32_t out,uint32_t count,
                                 int (*cancel)(void))
{
    uint32_t block=type?fq_block(type):32,bytes=type?fq_size(type):128;
    size_t row=(size_t)fq_bytes(type,in);
    float d0[256] __attribute__((aligned(16))),d1[256] __attribute__((aligned(16)));
    if(!block || in%block)return -1;
    for(uint32_t o=0;o<out;o+=2) {
        if((o&15)==0 && cancel && cancel())return -1;
        unsigned pair=o+1<out;
        for(uint32_t t=0;t<count;t+=64) {
            uint32_t nt=count-t<64?count-t:64;
            fq_acc_t a[64],b[64];
            for(uint32_t k=0;k<nt;++k){a[k]=fq_zero();b[k]=fq_zero();}
            for(uint32_t col=0;col<in;col+=block) {
                const uint8_t *p=w+o*row+(col/block)*bytes;
                if(type) {
                    fq_decode_block_fast(type,p,d0);
                    if(pair)fq_decode_block_fast(type,p+row,d1);
                } else {
                    __builtin_memcpy(d0,p,128);
                    if(pair)__builtin_memcpy(d1,p+row,128);
                }
                uint32_t k=0;
                if(pair)for(;k+4<=nt;k+=4)
                    fq_block2x4(a+k,b+k,d0,d1,x+(size_t)(t+k)*in+col,in,block);
                for(;k<nt;++k) {
                    const float *z=x+(size_t)(t+k)*in+col;
                    for(uint32_t j=0;j<block;j+=4) {
                        a[k]=fq_mac(a[k],d0+j,z+j);
                        if(pair)b[k]=fq_mac(b[k],d1+j,z+j);
                    }
                }
            }
            for(uint32_t k=0;k<nt;++k) {
                y[(size_t)(t+k)*out+o]=fq_sum(a[k]);
                if(pair)y[(size_t)(t+k)*out+o+1]=fq_sum(b[k]);
            }
        }
    }
    return 0;
}
#endif
#endif
