#include "panel_worker.h"
#ifdef ANIMA_PANEL_WORKER
#include "anime_panel.h"
#include "os/os.h"
#include <stdlib.h>

struct AnimaPanelWorker {
    semaphore_t ready, done;
    thread_ptr_t thread;
    AnPanelRead *request;
    AnimaPanelIoStats *stats;
    uint64_t read_us;
};

/* One producer owns all packed-shard reads. Between publication and the done
 * signal only this worker accesses the request, its buffer and its file cursor. */
static void read_panels(void *arg)
{
    AnimaPanelWorker *worker = arg;
    for (;;) {
        os_semaphore_wait(&worker->ready);
        AnPanelRead *request = worker->request;
        if (!request) return;
        uint64_t start = an_conv_clock();
        if (anime_read(request->model, request->offset, request->buffer, request->length))
            request->failed = 1;
        else
            request->loaded = request->length;
        worker->read_us = an_conv_clock() - start;
        os_semaphore_post(&worker->done);
    }
}

AnimaPanelWorker *anima_panel_worker_open(AnimaPanelIoStats *stats)
{
    AnimaPanelWorker *worker = calloc(1, sizeof(*worker));
    if (!worker) return NULL;
    if (os_semaphore_init(&worker->ready, 0)) goto free_worker;
    if (os_semaphore_init(&worker->done, 0)) goto free_ready;
    worker->stats = stats;
    worker->thread = os_thread_create("anima_sd_read", 8192, read_panels, worker);
    if (worker->thread) {
        /* Start SDMA as soon as the spare buffer is published. The driver
         * sleeps on its interrupt while inference runs with the current one. */
        os_thread_set_priority(worker->thread, OS_priority_high);
        return worker;
    }
    os_semaphore_uninit(&worker->done);
free_ready:
    os_semaphore_uninit(&worker->ready);
free_worker:
    free(worker);
    return NULL;
}

void anima_panel_worker_start(AnimaPanelWorker *worker, AnPanelRead *request)
{
    worker->request = request;
    os_semaphore_post(&worker->ready);
}

void anima_panel_worker_wait(AnimaPanelWorker *worker)
{
    if (!worker || !worker->request) return;
    AnimaPanelIoStats *stats = worker->stats;
    if (os_semaphore_try_wait(&worker->done) == 0) {
        stats->ready++;
    } else {
        uint64_t start = an_conv_clock();
        os_semaphore_wait(&worker->done);
        stats->wait_us += an_conv_clock() - start;
    }
    stats->requests++;
    stats->read_us += worker->read_us;
    stats->bytes += worker->request->loaded;
    stats->errors += worker->request->failed != 0;
    worker->request = NULL;
}

void anima_panel_worker_close(AnimaPanelWorker **slot)
{
    AnimaPanelWorker *worker = *slot;
    if (!worker) return;
    anima_panel_worker_wait(worker);
    *slot = NULL;
    os_semaphore_post(&worker->ready); /* A null request ends the worker. */
    if (os_thread_join(worker->thread, NULL)) return;
    os_semaphore_uninit(&worker->done);
    os_semaphore_uninit(&worker->ready);
    free(worker);
}
#endif
