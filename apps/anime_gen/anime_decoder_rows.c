#include "anime_graph.h"
#include <stdio.h>
#include <stdlib.h>

/* After their low-resolution stages both decoders use only local convolutions,
 * nearest upsampling, per-pixel normalization and pointwise residuals.
 * Each operator computes new rows once.
 * Its consumers retain just the rows needed by their next 3x3 patch or skip. */
enum { MAX_NODES=24, NO_INPUT=-1, LINEAR=-1, ADD_SKIP=-2 };
typedef struct {
    char name[64];
    float *gamma;
    int input,previous,skip,last_use,activation;
    unsigned repeat,pad,width,height,channels,begin,end,batch;
    AnImage *data;
} RowNode;

typedef struct {RowNode nodes[MAX_NODES];unsigned count;} RowGraph;

static unsigned minimum(unsigned a,unsigned b){return a<b?a:b;}
static unsigned maximum(unsigned a,unsigned b){return a>b?a:b;}

static int add_node(RowGraph *g,const char *name,int input,int previous,int skip,
                    unsigned repeat,unsigned channels,int activation)
{
    unsigned id=g->count++;
    RowNode *n=&g->nodes[id],*src=&g->nodes[input];
    snprintf(n->name,sizeof(n->name),"%s",name);
    n->input=input;n->previous=previous;n->skip=skip;n->repeat=repeat;n->pad=1;
    n->width=src->width*repeat;n->height=src->height*repeat;
    n->channels=channels;n->activation=activation;n->batch=1;
    src->last_use=(int)id;
    if(previous>=0)g->nodes[previous].last_use=(int)id;
    if(skip>=0)g->nodes[skip].last_use=(int)id;
    return (int)id;
}

static int add_block(RowGraph *g,unsigned block,int input,int previous)
{
    int value=input;
    for(unsigned i=0;i<3;i++){
        char name[24];
        snprintf(name,sizeof(name),"%u.%s.%u",block,!i && previous>=0?"time":"conv",2*i);
        value=add_node(g,name,value,i?NO_INPUT:previous,i==2?input:NO_INPUT,1,64,TINY_RELU);
    }
    return value;
}

static void root_node(RowGraph *g,AnImage *source)
{
    RowNode *root=&g->nodes[0];
    root->data=source;root->width=source->width;root->height=root->end=source->height;
    root->channels=source->channels;g->count=1;
}

static void build_taew(RowGraph *g,int full)
{
    int previous=full?add_node(g,"up2.first",0,NO_INPUT,NO_INPUT,2,64,LINEAR):NO_INPUT;
    int current=add_node(g,"up2.last",0,NO_INPUT,NO_INPUT,2,64,LINEAR);
    for(unsigned block=15;block<=17;block++){
        current=add_block(g,block,current,previous);
        if(previous>=0 && block<17)previous=add_block(g,block,previous,NO_INPUT);
    }
    current=add_node(g,"up3.last",current,NO_INPUT,NO_INPUT,2,64,TINY_RELU);
    add_node(g,"22",current,NO_INPUT,NO_INPUT,1,3,TINY_RGB);
}

static void load_gamma(AnRun *r,RowGraph *g,int id,const char *name)
{
    RowNode *n=&g->nodes[id];
    unsigned channels=g->nodes[n->input].channels;
    n->gamma=malloc(channels*sizeof(*n->gamma));
    if(!n->gamma || anime_vector(r->model,name,n->gamma,channels))an_error(r,name);
}

static void build_wan(AnRun *r,RowGraph *g,unsigned low_batch,unsigned mid_batch)
{
    int current=0;
    for(unsigned i=3;i<15 && !r->error;i++){
        char name[64];
        if(i==3 || i==7 || i==11){
            snprintf(name,sizeof(name),"decoder.upsamples.%u.resample.1",i);
            current=add_node(g,name,current,NO_INPUT,NO_INPUT,2,i==11?96:192,LINEAR);
        }else{
            unsigned channels=i<7?384:i<11?192:96;
            int skip=current;
            if(g->nodes[current].channels!=channels){
                snprintf(name,sizeof(name),"decoder.upsamples.%u.shortcut",i);
                skip=add_node(g,name,current,NO_INPUT,NO_INPUT,1,channels,LINEAR);
                g->nodes[skip].pad=0;
            }
            for(unsigned j=0;j<2;j++){
                snprintf(name,sizeof(name),"decoder.upsamples.%u.residual.%u",i,j?6:2);
                current=add_node(g,name,current,NO_INPUT,j?skip:NO_INPUT,1,channels,j?ADD_SKIP:LINEAR);
                if(j && i==6)g->nodes[current].batch=low_batch;
                if(j && i==10)g->nodes[current].batch=mid_batch;
                snprintf(name,sizeof(name),"decoder.upsamples.%u.residual.%u.gamma",i,j?3:0);
                load_gamma(r,g,current,name);
            }
        }
    }
    if(!r->error){
        current=add_node(g,"decoder.head.2",current,NO_INPUT,NO_INPUT,1,3,LINEAR);
        load_gamma(r,g,current,"decoder.head.0.gamma");
    }
}

/* Views borrow contiguous rows, including for an SD-backed source. Each
 * owner stays live until every consumer of that interval has finished. */
static int view(AnRun *r,const AnImage *source,unsigned first,unsigned count,AnImage *out)
{
    if(!source || !count || first>source->height || count>source->height-first){
        an_error(r,"decoder row range");return -1;
    }
    if(r->cached_image==source && an_release_prefix(r)){an_error(r,"decoder row cache");return -1;}
    unsigned stride=source->width*source->channels;
    *out=*source;out->height=count;out->bytes=count*stride*2;
    if(out->ram)out->ram+=(size_t)first*stride;else out->offset+=first*stride*2;
    return 0;
}

static int span(AnRun *r,const RowNode *n,unsigned lo,unsigned hi,AnImage *out)
{
    if(lo<n->begin || hi<lo || hi>n->end){an_error(r,"missing decoder input rows");return -1;}
    return view(r,n->data,lo-n->begin,hi-lo,out);
}

static int copy_rows(AnRun *r,AnImage *dest,unsigned to,const AnImage *src,unsigned from,unsigned rows)
{
    unsigned stride=src->width*src->channels,words=rows*stride;
    to*=stride;from*=stride;
    if(dest->ram)return an_read(r,src,from,words,dest->ram+to);
    if(src->ram)return an_write(r,dest,to,words,src->ram+from);
    unsigned chunk=minimum(words,16384);
    uint16_t *buf=malloc(chunk*sizeof(*buf));
    if(!buf){an_error(r,"decoder row copy");return -1;}
    for(unsigned at=0;at<words;at+=chunk){
        unsigned n=minimum(chunk,words-at);
        if(an_read(r,src,from+at,n,buf) || an_write(r,dest,to+at,n,buf))break;
    }
    free(buf);return r->error?-1:0;
}

static int retain(AnRun *r,RowNode *n,unsigned begin)
{
    if(!n->data || begin<=n->begin)return 0;
    unsigned first=minimum(begin,n->end);
    AnImage *tail=NULL;
    if(first<n->end){
        tail=an_new(r,n->end-first,n->width,n->channels);
        if(!tail || copy_rows(r,tail,0,n->data,first-n->begin,n->end-first)){
            an_free(r,tail);return -1;
        }
    }
    an_free(r,n->data);n->data=tail;n->begin=first;return 0;
}

static int produce(AnRun *r,RowGraph *g,RowNode *n,unsigned end)
{
    if(end==n->end)return 0;
    unsigned first=n->end,count=end-first;
    RowNode *parent=&g->nodes[n->input];
    unsigned lo=(first>=n->pad?first-n->pad:0)/n->repeat;
    unsigned hi=minimum(parent->height,(end-1+n->pad)/n->repeat+1);
    AnImage current,past,skip,dest;
    if(span(r,parent,lo,hi,&current))return -1;
    AnImage *input=&current,*joined=NULL;
    if(n->previous>=0){
        if(span(r,&g->nodes[n->previous],lo,hi,&past))return -1;
        input=joined=an_concat(r,&current,&past);
        if(!joined)return -1;
    }
    AnImage *data=an_new(r,end-n->begin,n->width,n->channels);
    if(!data)goto failed;
    if(n->data && copy_rows(r,data,0,n->data,0,first-n->begin)){
        an_free(r,data);goto failed;
    }
    an_free(r,n->data);n->data=data;n->end=end;
    if(view(r,data,first-n->begin,count,&dest) ||
       an_vae_conv_rows(r,n->name,input,n->pad,n->gamma,n->repeat,first-lo*n->repeat,&dest))goto failed;
    an_free(r,joined);joined=NULL;
    if(n->activation!=LINEAR){
        if(n->skip>=0 && span(r,&g->nodes[n->skip],first,end,&skip))return -1;
        if(n->activation==ADD_SKIP)an_add(r,&dest,&skip,NULL);
        else an_tiny_activate(r,&dest,(AnTinyActivation)n->activation,n->skip>=0?&skip:NULL);
    }
    return r->error?-1:0;
failed:
    an_free(r,joined);return -1;
}

static void plan(const RowGraph *g,unsigned end,unsigned *want,unsigned *keep)
{
    for(unsigned i=0;i<g->count;i++){want[i]=g->nodes[i].end;keep[i]=g->nodes[i].height;}
    want[g->count-1]=end;
    for(unsigned i=g->count-1;i>0;i--){
        const RowNode *n=&g->nodes[i];
        if(want[i]>n->end){
            /* A wider band before upsampling reuses the large low-resolution
             * weights. Consumers still evict rows at their own finer pace. */
            want[i]=minimum(n->height,(want[i]+n->batch-1)/n->batch*n->batch);
            unsigned need=minimum(g->nodes[n->input].height,(want[i]-1+n->pad)/n->repeat+1);
            want[n->input]=maximum(want[n->input],need);
            if(n->previous>=0)want[n->previous]=maximum(want[n->previous],need);
            if(n->skip>=0)want[n->skip]=maximum(want[n->skip],want[i]);
        }
        if(want[i]<n->height){
            unsigned next=(want[i]>=n->pad?want[i]-n->pad:0)/n->repeat;
            keep[n->input]=minimum(keep[n->input],next);
            if(n->previous>=0)keep[n->previous]=minimum(keep[n->previous],next);
            if(n->skip>=0)keep[n->skip]=minimum(keep[n->skip],want[i]);
        }
    }
}

static AnImage *render_rows(AnRun *r,RowGraph *g,unsigned band,int output_on_disk)
{
    RowNode *last=&g->nodes[g->count-1];
    AnImage *out=output_on_disk?an_new_disk(r,last->height,last->width,last->channels):
                                an_new(r,last->height,last->width,last->channels);
    for(unsigned first=0;first<last->height && !r->error;first+=band){
        unsigned want[MAX_NODES],keep[MAX_NODES],end=minimum(first+band,last->height);
        plan(g,end,want,keep);
        for(unsigned i=1;i<g->count && !r->error;i++){
            if(produce(r,g,&g->nodes[i],want[i]))break;
            for(unsigned j=1;j<i && !r->error;j++)
                if(g->nodes[j].last_use==(int)i)retain(r,&g->nodes[j],keep[j]);
        }
        if(!r->error && copy_rows(r,out,first,last->data,first-last->begin,end-first))break;
        if(!r->error)retain(r,last,end);
    }
    for(unsigned i=1;i<g->count;i++){an_free(r,g->nodes[i].data);free(g->nodes[i].gamma);}
    if(r->error){an_free(r,out);return NULL;}
    return out;
}

AnImage *an_taesd_rows(AnRun *r,AnImage *source,unsigned band)
{
    if(!source || !band || source->channels!=64){an_error(r,"TAESD input dimensions");return NULL;}
    RowGraph g={0};
    root_node(&g,source);
    int layer=add_node(&g,"12",0,NO_INPUT,NO_INPUT,2,64,LINEAR);
    for(unsigned block=13;block<=15;block++)layer=add_block(&g,block,layer,NO_INPUT);
    layer=add_node(&g,"17",layer,NO_INPUT,NO_INPUT,2,64,LINEAR);
    layer=add_block(&g,18,layer,NO_INPUT);
    add_node(&g,"19",layer,NO_INPUT,NO_INPUT,1,3,TINY_RGB);
    return render_rows(r,&g,band,0);
}

AnImage *an_taew_rows(AnRun *r,AnImage *source,int full,unsigned band)
{
    if(!source || !band || source->channels!=128){an_error(r,"TAEW input dimensions");return NULL;}
    RowGraph g={0};root_node(&g,source);build_taew(&g,full);
    return render_rows(r,&g,band,0);
}

AnImage *an_wan_rows(AnRun *r,AnImage *source,unsigned band)
{
    if(!source || !band || source->channels!=384){an_error(r,"Wan decoder input dimensions");return NULL;}
    unsigned width=source->width*8;
    /* Keep the wide residual windows in PSRAM. The two long-lived maps
     * need only a sequential write and a short overlapping read per band. */
    (void)an_try_spill(r,source);
    unsigned low_batch=maximum(1,14336/width),mid_batch=maximum(1,8192/width);
    RowGraph g={0};root_node(&g,source);build_wan(r,&g,low_batch,mid_batch);
    return render_rows(r,&g,band,1);
}
