/* Private board benchmark; the standalone studio never submits these jobs. */
IM_INCBIN(resident_op,RESIDENT_IMAGE);

static int read_resident_weights(int8_t *w)
{
    AnimeModel model={.fd=-1};
    if(anime_model_open(&model,"/mscblk1p0/anima/dit0.anq"))return -1;
    const AnimeWeight *e=anime_weight(&model,"blocks.0.cross_attn.output_proj.weight");
    int rc=-1;
    if(e && e->type==ANIME_Q8 && e->ndim==2 && e->dim[0]>=CO && e->dim[1]==2048 && e->convolution!=2){
        rc=0;
        for(unsigned row=0;row<CO;row++)
            if(anime_read(&model,e->offset+row*2048,w+row*CI,CI)){rc=-1;break;}
    }
    anime_model_close(&model);return rc;
}

static unsigned resident_entry(void)
{
    static unsigned cached;
    if(!cached && resident_opSize>=RESIDENT_SPAN && RESIDENT_PC<RESIDENT_SPAN){
        unsigned base=tnpu_load("anime_resident_test.so",resident_opData);
        if(base){sync_buffer((void *)(uintptr_t)base,RESIDENT_SPAN);cached=base+RESIDENT_PC;}
    }
    return cached;
}

static int test_resident_job(unsigned pc,unsigned mode,unsigned p,const uint8_t *x,const uint8_t *w)
{
    unsigned width=p==200?50:32;
    if(!mode)return submit_buffers(p,width,CO,CI,x,w,0,0);
    configure_job(0,p,width,CO,CI,x,w,0,0);
    MatrixJob *job=slots;
    if(tnpu_submit(TNPU_JOB_BACKGROUND|TNPU_JOB_KEEP_CACHE,pc,(uintptr_t)&job->param,
                   (uintptr_t)&job->workspace,mode-1,(uintptr_t)job->done,&job->id))return stop_queue();
    return finish_job(0,p*CO*4,NULL);
}

int an_test_resident(void)
{
    if(backend_init())return -1;
    unsigned pc=resident_entry();
    if(!pc)return -1;
    int8_t *x=malloc(WIDE_PT*CI),*w=malloc(CO*CI);
    uint8_t *pweights=memalign(64,an_panel_bytes(CO,CI));
    int32_t *expect=malloc(WIDE_PT*CO*4);
    int rc=-1;
    if(!x || !w || !pweights || !expect || read_resident_weights(w))goto done;
    uint32_t seed=0xf73b51a9U;
    for(unsigned fixture=0;fixture<3;fixture++){
        if(fixture)for(unsigned h=0;h<CO;h++)for(unsigned k=0;k<CI;k++)
            w[h*CI+k]=fixture==1?(h%3==0?-128:h%3==1?127:(k&1)?127:-128):(int)(pattern(&seed)>>24)-128;
        an_pack_weights(pweights,w,CO,CI);an_panel_clean(pweights,an_panel_bytes(CO,CI));
        for(unsigned shape=0;shape<2;shape++){
            unsigned p=shape?256:200;
            for(unsigned t=0;t<p;t++)for(unsigned k=0;k<CI;k++)
                x[t*CI+k]=t%43==0?127:t%43==1?-128:t%43==2?((k&1)?127:-128):(int)(pattern(&seed)>>24)-128;
            an_pack_input_strip(packed_input,x,0,p,p,CI);an_panel_clean(packed_input,p*CI);
            for(unsigned t=0;t<p;t++)for(unsigned h=0;h<CO;h++){
                int32_t dot=0;
                for(unsigned k=0;k<CI;k++)dot+=(x[t*CI+k]+128)*(int)w[h*CI+k];
                expect[(h/8)*p*8+t*8+h%8]=dot;
            }
            uint64_t elapsed[3][3];
            unsigned complete[3]={0};
            for(unsigned run=0;run<4;run++)for(unsigned seq=0;seq<3;seq++){
                unsigned mode=(seq+run)%3;
                reset_batch_results(1);
                uint64_t begin=an_conv_clock();
                if(test_resident_job(pc,mode,p,packed_input,pweights+an_align64(CO*4)))goto done;
                uint64_t us=an_conv_clock()-begin;
                if(batch_guards(0,p*CO)){IM_LOGI("ANIMA resident guard fixture=%u p=%u mode=%u",fixture,p,mode);rc=1;goto done;}
                for(unsigned i=0;i<p*CO;i++)if(expect[i]!=raw[i]){
                    IM_LOGI("ANIMA resident mismatch fixture=%u p=%u mode=%u at=%u got=%ld expected=%ld",fixture,p,mode,i,(long)raw[i],(long)expect[i]);
                    rc=1;goto done;
                }
                complete[mode]++;
                if(run)elapsed[mode][run-1]=us;
            }
            IM_LOGI("ANIMA resident pass fixture=%u p=%u stock_us=%lu replay_us=%lu reuse_us=%lu values=%u runs=%u",
                    fixture,p,(unsigned long)median3(elapsed[0]),(unsigned long)median3(elapsed[1]),
                    (unsigned long)median3(elapsed[2]),p*CO,complete[0]+complete[1]+complete[2]);
        }
    }
    rc=0;
done:
    free(expect);free(pweights);free(w);free(x);return rc;
}
