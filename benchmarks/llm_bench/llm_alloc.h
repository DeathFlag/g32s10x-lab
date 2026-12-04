/* Model allocations are isolated from long-lived UI allocations in chat builds.
 * Calls must be serialized by the engine owner; switch only after quiescence. */
#ifndef LLM_ALLOC_H
#define LLM_ALLOC_H
#include <stddef.h>
#include <stdlib.h>
#ifdef LLM_MODEL_ARENA
int llm_arena_init(size_t capacity);
int llm_arena_destroy(void);
size_t llm_arena_used(void);
size_t llm_arena_peak(void);
void *llm_malloc(size_t bytes);
void llm_free(void *ptr);
#else
#define llm_malloc malloc
#define llm_free free
#endif
#endif
