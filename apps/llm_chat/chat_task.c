/* Inference worker. Shared state uses s_lock; UI owns submissions and snapshots. */
#include "chat_task.h"
#include "llm_profile.h"
#include "chat_detok.h"
#include "chat_tables.h"
#include "chat_bpe.h"
#include "chat_context.h"
#include "im_log.h"
#include "im_time.h"
#include "os/os.h"
#include <stdio.h>
#include <string.h>
#define CHAT_TASK_STACK 16384U
#define CHAT_TEXT_MAX 1024U
static struct mutex s_lock;
static int s_initialized, s_started, s_busy, s_stop;
static uint32_t s_ctx;
static const chat_engine_t *s_engine;
static chat_detok_vocab_t s_vocab;
static chat_status_t s_status;
static chat_context_t s_history; /* worker owns while busy */
static uint32_t s_cached[CHAT_CONTEXT_TOKENS], s_cached_n;
static char s_text[CHAT_TEXT_MAX];
static uint32_t s_text_len;
static struct {
    uint32_t ids[CHAT_MAX_PROMPT * 2U], n, limit;
    char text[CHAT_INPUT_BYTES + 1];
    int pending, is_chat;
} s_req;
static void detok_select(const chat_engine_t *e)
{
    memset(&s_vocab, 0, sizeof(s_vocab));
    if (e && e->vocab == 49152U) {
        s_vocab.bytes = chat_tokens_smollm2_bytes;
        s_vocab.off = chat_tokens_smollm2_off;
        s_vocab.len = chat_tokens_smollm2_len;
        s_vocab.count = 49152U;
    } else if (e) {
        s_vocab.bytes = chat_tokens_minimind_bytes;
        s_vocab.off = chat_tokens_minimind_off;
        s_vocab.len = chat_tokens_minimind_len;
        s_vocab.count = 6400U;
    }
    chat_detok_init(&s_vocab);
}
static int stopped(void)
{
    int stop;
    os_mutex_lock(&s_lock); stop = s_stop; os_mutex_unlock(&s_lock);
    return stop;
}
int chat_task_cancel_requested(void) {return s_initialized ? stopped() : 0;}
static void publish(const chat_status_t *st)
{
    os_mutex_lock(&s_lock); s_status = *st; os_mutex_unlock(&s_lock);
}
static int emit_token(uint32_t tok)
{
    const char *delta;
    uint32_t n;
    (void)chat_detok_feed(tok);
    delta = chat_detok_take(); n = (uint32_t)strlen(delta);
    os_mutex_lock(&s_lock);
    if (n >= CHAT_TEXT_MAX - s_text_len) {
        os_mutex_unlock(&s_lock); return -1;
    }
    memcpy(s_text + s_text_len, delta, n + 1U); s_text_len += n;
    os_mutex_unlock(&s_lock);
    return 0;
}
static void chat_thread(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t ids[CHAT_CONTEXT_TOKENS], reply[CHAT_GEN_LIMIT];
        uint32_t n, limit, pos = 0U, next = 0U;
        char text[CHAT_INPUT_BYTES + 1];
        int is_chat;
        chat_context_t draft;
        const chat_engine_t *e;
        const chat_bpe_t *b;
        chat_status_t st;
        uint64_t perf_begin=sys_time_get_us(),perf_first=0;
        os_mutex_lock(&s_lock);
        if (!s_req.pending) {
            os_mutex_unlock(&s_lock); os_msleep(10U); continue;
        }
        s_busy = 1; s_req.pending = 0;
        n = s_req.n; limit = s_req.limit; e = s_engine; is_chat = s_req.is_chat;
        if (is_chat) memcpy(text, s_req.text, sizeof(text));
        else memcpy(ids, s_req.ids, n * sizeof(*ids));
        st = s_status;
        os_mutex_unlock(&s_lock);
        llm_profile_reset();
        perf_begin=sys_time_get_us();
        b = chat_bpe_for_vocab(e->vocab);
        draft = s_history;
        chat_detok_reset();
        if (is_chat && chat_context_prepare(&draft,b,text,limit,ids,&n) != 0) {
            st.state = CHAT_ERROR;
            snprintf(st.err,sizeof(st.err),"Input too long or unsupported UTF-8");
            goto finished;
        }
        if (!is_chat) { chat_context_clear(&s_history); s_cached_n=0; }
        /* Reuse only a verified, identical token prefix at identical positions.
         * Evicting old turns changes positions and must invalidate the cache. */
        if (s_cached_n < n && !memcmp(s_cached,ids,s_cached_n*sizeof(*ids))) pos=s_cached_n;
        else s_cached_n=0;
        if (!s_cached_n) e->reset();
        st.reused = pos; st.prompt_tokens = n; st.turns = draft.turns; st.dropped = draft.dropped;
        if(is_chat) IM_LOGI("CHAT|prompt n=%u reused=%u turns=%u dropped=%u",(unsigned)n,(unsigned)pos,(unsigned)draft.turns,(unsigned)draft.dropped);
        while (pos < n) {
            uint32_t count = n - pos;
            if (stopped()) { st.state = CHAT_STOPPED; break; }
            if (e->feed_batch && count > 1U) {
                uint32_t cap=e->batch_capacity?e->batch_capacity:64U;
                if (count > cap) count = cap;
                if (e->feed_batch(ids + pos, count, pos, pos + count == n, &next) != 0) st.state = stopped() ? CHAT_STOPPED : CHAT_ERROR;
                else { memcpy(s_cached+pos,ids+pos,count*sizeof(*ids)); pos += count; }
            } else {
                if (e->feed(ids[pos], pos, pos + 1U == n, &next) != 0) st.state = stopped() ? CHAT_STOPPED : CHAT_ERROR;
                else { s_cached[pos]=ids[pos]; ++pos; }
            }
            st.pos = pos; s_cached_n=pos;
            if (st.state == CHAT_STOPPED) break;
            if (st.state == CHAT_ERROR) {
                snprintf(st.err, sizeof(st.err), "prefill failed at %u", (unsigned)pos); break;
            }
            publish(&st);
        }
        perf_first=sys_time_get_us();
        llm_profile_report(e->name,"prefill",perf_first-perf_begin);
        llm_profile_reset();
        perf_first=sys_time_get_us();
        if (st.state == CHAT_PREFILL) st.state = CHAT_GENERATING;
        while (st.state == CHAT_GENERATING) {
            if (stopped()) { st.state = CHAT_STOPPED; break; }
            if (next == e->eos_id || (is_chat && next <= 1U)) { st.state = CHAT_DONE; break; }
            if (next >= e->vocab || emit_token(next) != 0) {
                snprintf(st.err, sizeof(st.err), "invalid token or output buffer full");
                st.state = CHAT_ERROR; break;
            }
            reply[st.tokens_out++] = next; publish(&st);
            if (st.tokens_out >= limit) { st.state = CHAT_DONE; break; }
            if (pos >= s_ctx) {
                snprintf(st.err, sizeof(st.err), "context full (%u)", (unsigned)s_ctx);
                st.state = CHAT_STOPPED; break;
            }
            if (stopped()) { st.state = CHAT_STOPPED; break; }
            s_cached[pos]=next;
            if (e->feed(next, pos, 1U, &next) != 0) {
                if(stopped()) st.state=CHAT_STOPPED;
                else {snprintf(st.err, sizeof(st.err), "feed failed at %u", (unsigned)pos);st.state=CHAT_ERROR;}
                break;
            }
            st.pos = ++pos; s_cached_n=pos;
        }
        if(is_chat && (st.state==CHAT_DONE || (st.state==CHAT_STOPPED && st.tokens_out))) {
            if(chat_context_finish(&draft,b,ids,n,reply,st.tokens_out)==0) {
                s_history=draft; st.turns=draft.turns;
            } else { st.state=CHAT_ERROR; snprintf(st.err,sizeof(st.err),"history overflow"); }
        }
finished:
        if(perf_first)llm_profile_report(e->name,"decode",sys_time_get_us()-perf_first);
#ifdef LLM_PROFILE
        {extern unsigned long uxTaskGetStackHighWaterMark(void *);
        IM_LOGI("PROFILE_STACK|headroom_bytes=%lu",uxTaskGetStackHighWaterMark(NULL)*4UL);}
#endif
        if(perf_first) IM_LOGI("PERF|chat|engine=%s|prompt=%u|reused=%u|first_ms=%u|decode_ms=%u|tokens=%u",
            e->name,(unsigned)n,(unsigned)st.reused,(unsigned)((perf_first-perf_begin)/1000),
            (unsigned)((sys_time_get_us()-perf_first)/1000),(unsigned)st.tokens_out);
        if(st.state==CHAT_ERROR) s_cached_n=0;
        os_mutex_lock(&s_lock); s_status = st; s_busy = 0; os_mutex_unlock(&s_lock);
        IM_LOGI("CHAT|gen done tokens=%lu state=%d", (unsigned long)st.tokens_out, (int)st.state);
    }
}
int chat_task_start(const chat_engine_t *engine, uint32_t ctx)
{
    thread_ptr_t thread;
    if (ctx != CHAT_CONTEXT_TOKENS || s_started) return -1;
    if (!s_initialized) { os_mutex_init(&s_lock); s_initialized = 1; }
    s_ctx = ctx;
    if (chat_task_set_engine(engine) != 0) return -1;
    thread = os_thread_create("chat", CHAT_TASK_STACK, chat_thread, NULL);
    if (!thread) return -1;
    s_started = 1; os_thread_set_priority(thread, OS_priority_low);
    return 0;
}
int chat_task_submit(const uint32_t *ids, uint32_t n, uint32_t limit,
                     const uint32_t *tail, uint32_t n_tail)
{
    uint32_t i;
    if (!s_started || !ids || !n || n > CHAT_MAX_PROMPT ||
        n_tail > CHAT_MAX_PROMPT || (n_tail && !tail) || !limit ||
        limit > CHAT_GEN_LIMIT || n + n_tail > s_ctx) return -1;
    os_mutex_lock(&s_lock);
    if (!s_engine || s_busy || s_req.pending || s_text_len) goto reject;
    for (i = 0; i < n; ++i) if (ids[i] >= s_engine->vocab) goto reject;
    for (i = 0; i < n_tail; ++i) if (tail[i] >= s_engine->vocab) goto reject;
    memcpy(s_req.ids, ids, n * sizeof(*ids));
    if (n_tail) memcpy(s_req.ids + n, tail, n_tail * sizeof(*tail));
    s_req.n = n + n_tail; s_req.limit = limit; s_req.is_chat = 0; s_stop = 0;
    s_text_len = 0; s_text[0] = '\0';
    s_status.state = CHAT_PREFILL; s_status.tokens_out = 0;
    s_status.prompt_tokens = s_status.reused = s_status.turns = s_status.dropped = 0;
    s_status.pos = 0; s_status.limit = limit; s_status.err[0] = '\0';
    s_req.pending = 1; os_mutex_unlock(&s_lock); return 0;
reject:
    os_mutex_unlock(&s_lock); return -1;
}
uint32_t chat_task_encode_probe(const char *text, uint32_t *out, uint32_t cap)
{
    const chat_bpe_t *b;
    int n;
    if (!s_initialized || !text || !out || !cap) return 0;
    os_mutex_lock(&s_lock); b = s_engine ? chat_bpe_for_vocab(s_engine->vocab) : NULL; os_mutex_unlock(&s_lock);
    n=chat_bpe_encode(b,text,out,cap);
    return n>0 ? (uint32_t)n : 0;
}
int chat_task_submit_text(const char *text, uint32_t limit,
                          const uint32_t *tail, uint32_t n_tail)
{
    size_t n=0;
    (void)tail;
    if(!s_started || !text || !*text || !limit || limit>CHAT_GEN_LIMIT || n_tail) return -1;
    while(n<=CHAT_INPUT_BYTES && text[n]) ++n;
    if(n>CHAT_INPUT_BYTES) return -1;
    os_mutex_lock(&s_lock);
    if(!s_engine || s_busy || s_req.pending || s_text_len) { os_mutex_unlock(&s_lock); return -1; }
    memcpy(s_req.text,text,n+1); s_req.is_chat=1; s_req.limit=limit; s_req.n=0;
    s_stop=0; s_text_len=0; s_text[0]='\0';
    s_status.state=CHAT_PREFILL; s_status.tokens_out=0; s_status.pos=0;
    s_status.prompt_tokens=0; s_status.reused=0; s_status.limit=limit; s_status.err[0]='\0';
    s_req.pending=1; os_mutex_unlock(&s_lock); return 0;
}
int chat_task_set_engine(const chat_engine_t *engine)
{
    if (!s_initialized) return -1;
    if (engine && (!engine->feed || !engine->reset || !engine->name)) return -1;
    os_mutex_lock(&s_lock);
    if (s_busy || s_req.pending) { os_mutex_unlock(&s_lock); return -1; }
    s_engine = engine; memset(&s_status, 0, sizeof(s_status));
    snprintf(s_status.engine, sizeof(s_status.engine), "%s", engine ? engine->name : "no engine");
    chat_context_clear(&s_history); s_cached_n=0;
    detok_select(engine); s_text_len = 0; s_text[0] = '\0';
    os_mutex_unlock(&s_lock); return 0;
}
void chat_task_stop(void)
{
    if (!s_initialized) return;
    os_mutex_lock(&s_lock); s_stop = 1;
    if (s_req.pending) { s_req.pending = 0; s_status.state = CHAT_STOPPED; }
    os_mutex_unlock(&s_lock);
}
int chat_task_quiesce(uint32_t timeout_ms)
{
    uint32_t waited = 0;
    if (!s_initialized) return 0;
    chat_task_stop();
    for (;;) {
        int busy;
        os_mutex_lock(&s_lock); busy = s_busy; os_mutex_unlock(&s_lock);
        if (!busy) return 0;
        if (waited >= timeout_ms) return -1;
        { uint32_t delay = timeout_ms - waited;
          if (delay > 10U) delay = 10U;
          os_msleep(delay); waited += delay; }
    }
}
int chat_task_new_conversation(void)
{
    if (!s_initialized || chat_task_quiesce(30000U) != 0) return -1;
    os_mutex_lock(&s_lock);
    if (s_engine) s_engine->reset();
    chat_context_clear(&s_history); s_cached_n=0;
    chat_detok_reset(); s_text_len = 0; s_text[0] = '\0';
    s_status.state = CHAT_IDLE; s_status.pos = 0; s_status.tokens_out = 0;
    s_status.turns=s_status.dropped=s_status.reused=s_status.prompt_tokens=0;
    s_status.err[0] = '\0'; os_mutex_unlock(&s_lock); return 0;
}
const chat_status_t *chat_task_status(void)
{
    static chat_status_t snapshot; /* UI thread only */
    if (!s_initialized) return &snapshot;
    os_mutex_lock(&s_lock); snapshot = s_status; os_mutex_unlock(&s_lock);
    return &snapshot;
}
const char *chat_task_take_text(void)
{
    static char snapshot[CHAT_TEXT_MAX]; /* UI thread only */
    if (!s_initialized) return "";
    os_mutex_lock(&s_lock); memcpy(snapshot, s_text, s_text_len + 1U);
    s_text_len = 0; s_text[0] = '\0'; os_mutex_unlock(&s_lock);
    return snapshot;
}
