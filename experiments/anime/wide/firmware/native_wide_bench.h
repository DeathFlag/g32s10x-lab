/* Included only in the isolated board benchmark. All device jobs still go through
 * the stock SDK kernel and dispatcher. The normal studio image is built separately. */
enum { WIDE_DEPTH=2048, WIDE_TILE_BYTES=32768, WIDE_TILE_PITCH=64*2048 };

static void wide_retile(const uint8_t *panel,uint8_t *tiles,unsigned rows,unsigned depth)
{
    const uint8_t *src=panel+64*sizeof(int32_t);
    unsigned index=0;
    for(unsigned row=0;row<64;row+=rows){
        for(unsigned col=0;col<WIDE_DEPTH;col+=depth){
            uint8_t *dst=tiles+index++*WIDE_TILE_PITCH;
            for(unsigned r=row;r<row+rows;r+=8){
                for(unsigned k=col;k<col+depth;k+=512){
                    const uint8_t *block=src+(k/512)*64*512+r*512;
                    for(unsigned i=0;i<8*512;i+=16){
                        uint32_t words[4];
                        __builtin_memcpy(words,__builtin_assume_aligned(block+i,4),16);
                        __builtin_memcpy(__builtin_assume_aligned(dst+i,4),words,16);
                    }
                    dst+=8*512;
                }
            }
        }
    }
}

static int wide_dot(const uint8_t *input,const uint8_t *tiles,const int32_t *correction,
                    int32_t *out,unsigned n,unsigned rows,unsigned depth,unsigned width,
                    uint64_t *kernel_us)
{
    unsigned pp=(n+7)&~7U,index=0;
    Slice slices[4];
    for(unsigned row=0;row<64;row+=rows){
        for(unsigned col=0;col<WIDE_DEPTH;col+=depth){
            const uint8_t *w=depth==512?(const uint8_t *)correction+64*sizeof(*correction)+(size_t)index*64*512:
                                         tiles+(size_t)index*WIDE_TILE_PITCH;
            slices[index]=(Slice){input+(size_t)col*pp,w,rows,depth};
            index++;
        }
    }
    wide_test_width=width;
    uint64_t start=an_conv_clock();
    int error;
    if(index==1)error=submit_buffers(pp,width,rows,depth,slices[0].input,slices[0].weight,0,0);
    else if(index==2)error=run_pair(pp,slices,NULL,NULL);
    else error=run_batch(pp,slices,4,1,NULL,NULL);
    *kernel_us=an_conv_clock()-start;
    wide_test_width=0;
    if(error)return -1;
    unsigned parts=WIDE_DEPTH/depth;
    if(rows==64){
        store_depth_dots(slot_output(0),parts==2?slot_output(1):NULL,(const uint8_t *)correction,
                         out,n,pp,64,64,parts==4);
        return 0;
    }
    for(unsigned row=0;row<64;row+=rows){
        unsigned first=(row/rows)*parts;
        const int32_t *a=slot_output(first),*b=parts==2?slot_output(first+1):NULL;
        for(unsigned g=0;g<rows;g+=8){
            for(unsigned p=0;p<n;p++){
                unsigned at=g*pp+p*8;
                for(unsigned c=0;c<8;c++)out[p*64+row+g+c]=a[at+c]+(b?b[at+c]:0)-correction[row+g+c];
            }
        }
    }
    return 0;
}

static int wide_compare(const int32_t *got,const int32_t *gold,unsigned count,const char *stage)
{
    for(unsigned i=0;i<count;i++)if(got[i]!=gold[i]){
        IM_LOGI("ANIMA wide mismatch stage=%s at=%u got=%ld expected=%ld",stage,i,(long)got[i],(long)gold[i]);
        return -1;
    }
    return 0;
}

static unsigned wide_read_real(int8_t *weights)
{
    AnimeModel model={.fd=-1};
    if(anime_model_open(&model,"/mscblk1p0/anima/dit0.anq"))return 0;
    const AnimeWeight *e=anime_weight(&model,"blocks.0.cross_attn.output_proj.weight");
    int ok=e && e->type==ANIME_Q8 && e->ndim==2 && e->dim[0]>=64 && e->dim[1]==WIDE_DEPTH && e->convolution!=2 &&
        !anime_read(&model,e->offset,weights,64*WIDE_DEPTH);
    anime_model_close(&model);
    return ok;
}

/* Return 1 for a numerical/guard rejection, -1 for a device error. A wrong
 * shape never becomes a production setting. The SDK owns completion and reset. */
static int wide_case(const uint8_t *input,const uint8_t *standard,const uint8_t *native,
                     const int32_t *gold,int32_t *out,unsigned n,unsigned rows,unsigned depth,
                     unsigned width,unsigned repeats)
{
    uint64_t totals[3]={0},kernels[3]={0};
    reset_batch_results(4);
    for(unsigned trial=0;trial<repeats;trial++){
        uint64_t start=an_conv_clock(),kernel=0;
        if(wide_dot(input,native,(const int32_t *)(const void *)standard,out,n,rows,depth,width,&kernel))return -1;
        totals[trial]=an_conv_clock()-start;kernels[trial]=kernel;
        if(wide_compare(out,gold,n*64,"native"))return 1;
        for(unsigned i=0;i<4;i++)if(batch_guards(i,((n+7)&~7U)*rows)){
            IM_LOGI("ANIMA wide guard slot=%u",i);return 1;
        }
    }
    IM_LOGI("ANIMA wide pass n=%u rows=%u k=%u width=%u total_us=%lu kernel_us=%lu values=%u",
            n,rows,depth,width,(unsigned long)(repeats==1?totals[0]:median3(totals)),
            (unsigned long)(repeats==1?kernels[0]:median3(kernels)),n*64);
    return 0;
}

int an_benchmark_native_wide(unsigned depth,unsigned rows)
{
    if((depth!=512 && depth!=1024 && depth!=2048) || (rows!=16 && rows!=32 && rows!=64) ||
       rows*depth<WIDE_TILE_BYTES || backend_init() || !batch_entry || prepare_host_tiles())return -1;
    unsigned jobs=64*WIDE_DEPTH/(rows*depth);
    int8_t *x=malloc(WIDE_PT*WIDE_DEPTH),*w=malloc(64*WIDE_DEPTH);
    uint8_t *input=memalign(64,WIDE_PT*WIDE_DEPTH),*standard=memalign(64,an_panel_bytes(64,WIDE_DEPTH));
    uint8_t *native=memalign(64,4*WIDE_TILE_PITCH);
    int32_t *gold=malloc(WIDE_PT*64*sizeof(*gold)),*out=malloc(WIDE_PT*64*sizeof(*out));
    int result=-1,missing=0;
    if(!x || !w || !input || !standard || !native || !gold || !out || !wide_read_real(w))goto finish;
    memset(input,128,WIDE_PT*WIDE_DEPTH);memset(native,0,4*WIDE_TILE_PITCH);
    uint32_t seed=0x14427fedU;
    for(unsigned fixture=0;fixture<2;fixture++){
        if(fixture)for(unsigned r=0;r<64;r++)for(unsigned k=0;k<WIDE_DEPTH;k++)
            w[r*WIDE_DEPTH+k]=r%3==0?127:r%3==1?-128:(k&1)?127:-128;
        IM_LOGI("ANIMA wide fixture=%s k=%u",fixture?"limits":"real",depth);
        an_pack_weights(standard,w,64,WIDE_DEPTH);
        uint64_t first=an_conv_clock();
        if(depth>512){
            wide_retile(standard,native,rows,depth);
            for(unsigned i=0;i<jobs;i++)an_panel_clean(native+i*WIDE_TILE_PITCH,rows*depth);
        }
        IM_LOGI("ANIMA wide retile_clean_us=%lu",(unsigned long)(depth>512?an_conv_clock()-first:0));
        an_panel_clean(standard,an_panel_bytes(64,WIDE_DEPTH));
        unsigned positions[]={8,196,256};
        for(unsigned shape=0;shape<3;shape++){
            unsigned n=positions[shape],pp=(n+7)&~7U;
            for(unsigned p=0;p<n;p++)for(unsigned k=0;k<WIDE_DEPTH;k++){
                int val=p==0?-128:p==1?127:p==2?(k&1?127:-128):p==3?(w[k]<0?-128:127):(int)(pattern(&seed)>>24)-128;
                x[p*WIDE_DEPTH+k]=val;
            }
            for(unsigned p=0;p<n;p++)for(unsigned r=0;r<64;r++){
                int32_t sum=0;
                for(unsigned k=0;k<WIDE_DEPTH;k++)sum+=(int)x[p*WIDE_DEPTH+k]*w[r*WIDE_DEPTH+k];
                gold[p*64+r]=sum;
            }
            an_pack_input_strip(input,x,0,n,n,WIDE_DEPTH);an_panel_clean(input,pp*WIDE_DEPTH);
            uint64_t baseline[3];
            for(unsigned i=0;i<3;i++){
                first=an_conv_clock();
                if(an_panel_dot(input,standard,out,n,64,WIDE_DEPTH,64))goto finish;
                baseline[i]=an_conv_clock()-first;
                if(wide_compare(out,gold,n*64,"stock")){result=2;goto finish;}
            }
            IM_LOGI("ANIMA wide stock n=%u total_us=%lu values=%u",n,(unsigned long)median3(baseline),n*64);
            unsigned widths[]={pp,pp/2,1,2,4,5,8,10,16,20,25,32,40,50,64};
            int passed=0;
            for(unsigned i=0;i<(shape?sizeof(widths)/sizeof(*widths):1U);i++){
                unsigned width=widths[i];int duplicate=0;
                for(unsigned j=0;j<i;j++)if(widths[j]==width)duplicate=1;
                if(duplicate || pp%width)continue;
                IM_LOGI("ANIMA wide try n=%u rows=%u k=%u width=%u",n,rows,depth,width);
                int rc=wide_case(input,standard,native,gold,out,n,rows,depth,width,shape?3:1);
                if(rc<0)goto finish;
                if(!rc)passed=1;
            }
            if(!passed)missing=1;
        }
    }
    result=missing?1:0;
finish:
    free(out);free(gold);free(native);free(standard);free(input);free(w);free(x);
    return result;
}
