#ifndef MOCK_OS_H
#define MOCK_OS_H

#include <stdbool.h>
#include <stddef.h>

extern bool mock_thread_fail;
extern _Thread_local bool mock_presenter_thread;

void os_msleep(unsigned ms);

#ifdef _WIN32
#include <windows.h>

typedef SRWLOCK os_mutex_t;
#define DEFINE_MUTEX(name) os_mutex_t name = SRWLOCK_INIT

static inline void os_mutex_init(os_mutex_t *m)
{
    InitializeSRWLock(m);
}

static inline void os_mutex_lock(os_mutex_t *m)
{
    AcquireSRWLockExclusive(m);
}

static inline void os_mutex_unlock(os_mutex_t *m)
{
    ReleaseSRWLockExclusive(m);
}

typedef struct {
    void (*entry)(void *);
    void *arg;
} mock_thread_ctx_t;

static inline DWORD WINAPI mock_thread_trampoline(LPVOID raw)
{
    mock_thread_ctx_t *ctx = (mock_thread_ctx_t *)raw;
    void (*entry)(void *) = ctx->entry;
    void *arg = ctx->arg;
    HeapFree(GetProcessHeap(), 0, ctx);
    mock_presenter_thread = true;
    entry(arg);
    return 0;
}

static inline bool os_thread_create(const char *name, size_t stack_size,
                                    void (*entry)(void *), void *arg)
{
    (void)name;
    (void)stack_size;
    if (mock_thread_fail)
        return false;
    mock_thread_ctx_t *ctx = (mock_thread_ctx_t *)HeapAlloc(GetProcessHeap(), 0, sizeof(*ctx));
    if (!ctx)
        return false;
    ctx->entry = entry;
    ctx->arg = arg;
    HANDLE thread = CreateThread(NULL, 0, mock_thread_trampoline, ctx, 0, NULL);
    if (!thread) {
        HeapFree(GetProcessHeap(), 0, ctx);
        return false;
    }
    CloseHandle(thread);
    return true;
}
#else
#include <pthread.h>
#include <stdlib.h>

typedef pthread_mutex_t os_mutex_t;
#define DEFINE_MUTEX(name) os_mutex_t name = PTHREAD_MUTEX_INITIALIZER

static inline void os_mutex_init(os_mutex_t *m)
{
    pthread_mutex_init(m, NULL);
}

static inline void os_mutex_lock(os_mutex_t *m)
{
    pthread_mutex_lock(m);
}

static inline void os_mutex_unlock(os_mutex_t *m)
{
    pthread_mutex_unlock(m);
}

typedef struct {
    void (*entry)(void *);
    void *arg;
} mock_thread_ctx_t;

static inline void *mock_thread_trampoline(void *raw)
{
    mock_thread_ctx_t *ctx = (mock_thread_ctx_t *)raw;
    void (*entry)(void *) = ctx->entry;
    void *arg = ctx->arg;
    free(ctx);
    mock_presenter_thread = true;
    entry(arg);
    return NULL;
}

static inline bool os_thread_create(const char *name, size_t stack_size,
                                    void (*entry)(void *), void *arg)
{
    (void)name;
    (void)stack_size;
    if (mock_thread_fail)
        return false;
    mock_thread_ctx_t *ctx = (mock_thread_ctx_t *)malloc(sizeof(*ctx));
    if (!ctx)
        return false;
    ctx->entry = entry;
    ctx->arg = arg;
    pthread_t thread;
    if (pthread_create(&thread, NULL, mock_thread_trampoline, ctx)) {
        free(ctx);
        return false;
    }
    pthread_detach(thread);
    return true;
}
#endif

#endif
