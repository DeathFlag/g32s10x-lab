/* A bounded first-fit allocator for the <= 16 live model buffers. Metadata
 * lives outside the arena; freeing every buffer restores one contiguous span.
 * UI/fonts/tasks use the normal heap and cannot fragment this reservation. */
#include "llm_alloc.h"
#include <stdint.h>
#include <string.h>
#ifdef LLM_MODEL_ARENA
#define SLOTS 32U
#define ALIGN 64U
static struct { size_t offset, size; } slots[SLOTS];
static void *raw;
static unsigned char *base;
static size_t capacity, used, peak;

int llm_arena_init(size_t bytes)
{
    if (raw) return bytes == capacity ? 0 : -1;
    if (!bytes || bytes % ALIGN || bytes > SIZE_MAX - (ALIGN - 1)) return -1;
    raw = malloc(bytes + ALIGN - 1);
    if (!raw) return -1;
    base = (unsigned char *)(((uintptr_t)raw + ALIGN - 1) & ~(uintptr_t)(ALIGN - 1));
    capacity = bytes; used = peak = 0;
    memset(slots, 0, sizeof(slots));
    return 0;
}
int llm_arena_destroy(void)
{
    if (used) return -1;
    free(raw); raw = NULL; base = NULL; capacity = peak = 0;
    return 0;
}
size_t llm_arena_used(void) { return used; }
size_t llm_arena_peak(void) { return peak; }
void *llm_malloc(size_t bytes)
{
    unsigned slot, i;
    size_t offset = 0;
    if (!base || !bytes || bytes > SIZE_MAX - (ALIGN - 1)) return NULL;
    bytes = (bytes + ALIGN - 1) & ~(size_t)(ALIGN - 1);
    for (slot = 0; slot < SLOTS && slots[slot].size; ++slot) {}
    if (slot == SLOTS || bytes > capacity - used) return NULL;
    for (;;) {
        size_t nearest = capacity, next = capacity;
        for (i = 0; i < SLOTS; ++i) {
            if (slots[i].size && slots[i].offset >= offset && slots[i].offset < nearest) {
                nearest = slots[i].offset; next = nearest + slots[i].size;
            }
        }
        if (bytes <= nearest - offset) {
            slots[slot].offset = offset; slots[slot].size = bytes;
            used += bytes; if (used > peak) peak = used;
            return base + offset;
        }
        if (nearest == capacity) return NULL;
        offset = next;
    }
}
void llm_free(void *ptr)
{
    unsigned i;
    if (!ptr) return;
    for (i = 0; i < SLOTS; ++i) {
        if (slots[i].size && base + slots[i].offset == ptr) {
            used -= slots[i].size; slots[i].size = 0; return;
        }
    }
    /* Engine callers own these pointers; never forward an arena pointer to
     * libc free, even if a corrupt or repeated release is encountered. */
    abort();
}
#endif
