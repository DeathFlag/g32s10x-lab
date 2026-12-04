/* Checked read-only model storage. One owner, no allocation and no writes.
 * Backends may return short reads; a zero read before the requested end is EOF.
 * The destination is invalid after any failure (it may contain a prefix).
 * A backend must report its true readable extent, not a guessed model size. */
#ifndef LLM_STORAGE_H
#define LLM_STORAGE_H
#include <stdint.h>
#include <stddef.h>
#define LLM_STORE_OK 0
#define LLM_STORE_RANGE (-1)
#define LLM_STORE_IO (-2)
#define LLM_STORE_EOF (-3)
#define LLM_STORE_CANCEL (-4)
#define LLM_STORE_STATE (-5)
#define LLM_STORE_CHUNK 65536U
typedef int (*llm_store_read_fn)(void *,uint64_t,uint8_t *,uint32_t,uint32_t *);
typedef struct {
    llm_store_read_fn read;
    void *context;
    uint64_t size;
    uint32_t chunk_bytes; /* Backend transfer bound; zero uses the default. */
} llm_store;
static inline int llm_store_bind(llm_store *s,llm_store_read_fn read,void *context,uint64_t size)
{
    if(!s || !read || !size)return LLM_STORE_RANGE;
    *s=(llm_store){read,context,size,LLM_STORE_CHUNK};return 0;
}
static inline int llm_store_limit(llm_store *s,uint64_t size)
{
    if(!s || !s->read || !size || size>s->size)return LLM_STORE_RANGE;
    s->size=size;return 0;
}
static inline int llm_store_read(llm_store *s,uint64_t off,uint8_t *dst,uint32_t bytes,
                                  int (*cancel)(void))
{
    if(!s || !s->read)return LLM_STORE_STATE;
    if((!dst && bytes) || off>s->size || bytes>s->size-off)return LLM_STORE_RANGE;
    while(bytes) {
        if(cancel && cancel())return LLM_STORE_CANCEL;
        uint32_t cap=s->chunk_bytes?s->chunk_bytes:LLM_STORE_CHUNK;
        uint32_t n=bytes<cap?bytes:cap,got=0;
        int ret=s->read(s->context,off,dst,n,&got);
        if(ret)return LLM_STORE_IO;
        if(got>n)return LLM_STORE_IO;
        if(!got)return LLM_STORE_EOF;
        off+=got;dst+=got;bytes-=got;
    }
    return 0;
}
#endif
