#include "chat_context.h"
#include <string.h>

void chat_context_clear(chat_context_t *c) { memset(c,0,sizeof(*c)); }
static int append(const chat_bpe_t *b, const char *s, uint32_t *ids, uint32_t *n)
{
    int k=chat_bpe_encode(b,s,ids+*n,CHAT_CONTEXT_TOKENS-*n);
    if(k<0) return -1;
    *n+=(uint32_t)k; return 0;
}
static int marker(uint32_t id,uint32_t *ids,uint32_t *n)
{ if(*n>=CHAT_CONTEXT_TOKENS) return -1; ids[(*n)++]=id; return 0; }
static int message(const chat_bpe_t *b,const char *role,const char *text,uint32_t *ids,uint32_t *n)
{
    char content[CHAT_INPUT_BYTES+1];
    size_t rn=strlen(role),tn=strlen(text);
    if(rn+tn>CHAT_INPUT_BYTES) return -1;
    memcpy(content,role,rn);memcpy(content+rn,text,tn+1);
    return marker(1,ids,n) || append(b,content,ids,n) ||
           marker(2,ids,n) || append(b,"\n",ids,n) ? -1 : 0;
}
int chat_context_prepare(chat_context_t *c, const chat_bpe_t *b, const char *text,
                         uint32_t limit, uint32_t *prompt, uint32_t *out_n)
{
    chat_context_t next=*c;
    uint32_t turn[CHAT_CONTEXT_TOKENS], tn=0,n,i,remove;
    if(!b || !text || !*text || !limit || limit>=CHAT_CONTEXT_TOKENS) return -1;
    if(!next.n) {
        const char *system=b->qwen ? "You are a helpful assistant" :
            "You are a helpful AI assistant named SmolLM, trained by Hugging Face";
        if(message(b,"system\n",system,next.ids,&next.n)) return -1;
        next.system_n=next.n;
    }
    if(message(b,"user\n",text,turn,&tn) || marker(1,turn,&tn) ||
       append(b,"assistant\n",turn,&tn)) return -1;
    if(next.system_n+tn+limit+2>CHAT_CONTEXT_TOKENS) return -1;
    while(next.n+tn+limit+2>CHAT_CONTEXT_TOKENS || next.turns==CHAT_CONTEXT_TURNS) {
        if(!next.turns) return -1;
        remove=next.ends[0]-next.system_n;
        memmove(next.ids+next.system_n,next.ids+next.ends[0],(next.n-next.ends[0])*sizeof(*next.ids));
        next.n-=remove; --next.turns; ++next.dropped;
        for(i=0;i<next.turns;++i) next.ends[i]=next.ends[i+1]-remove;
    }
    n=next.n; memcpy(prompt,next.ids,n*sizeof(*prompt));
    memcpy(prompt+n,turn,tn*sizeof(*prompt)); *out_n=n+tn;
    *c=next; return 0;
}
int chat_context_finish(chat_context_t *c, const chat_bpe_t *b,
                        const uint32_t *prompt, uint32_t n,
                        const uint32_t *reply, uint32_t reply_n)
{
    if(n+reply_n+2>CHAT_CONTEXT_TOKENS || c->turns>=CHAT_CONTEXT_TURNS) return -1;
    memcpy(c->ids,prompt,n*sizeof(*prompt));
    memcpy(c->ids+n,reply,reply_n*sizeof(*reply)); n+=reply_n;
    c->ids[n++]=2; /* EOS or a user-stopped/length-limited assistant turn */
    if(append(b,"\n",c->ids,&n)) return -1;
    c->n=n; c->ends[c->turns++]=n; return 0;
}
