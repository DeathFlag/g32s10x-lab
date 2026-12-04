#ifndef ANIMA_PANEL_WORKER_H
#define ANIMA_PANEL_WORKER_H

#include "anime_generate.h"
#include "anime_model.h"

typedef struct AnimaPanelWorker AnimaPanelWorker;

#ifdef ANIMA_PANEL_WORKER
AnimaPanelWorker *anima_panel_worker_open(AnimaPanelIoStats *stats);
void anima_panel_worker_start(AnimaPanelWorker *worker, AnPanelRead *request);
void anima_panel_worker_wait(AnimaPanelWorker *worker);
void anima_panel_worker_close(AnimaPanelWorker **worker);
#else
static inline AnimaPanelWorker *anima_panel_worker_open(AnimaPanelIoStats *stats)
{ (void)stats; return NULL; }
static inline void anima_panel_worker_start(AnimaPanelWorker *worker, AnPanelRead *request)
{ (void)worker; (void)request; }
static inline void anima_panel_worker_wait(AnimaPanelWorker *worker) { (void)worker; }
static inline void anima_panel_worker_close(AnimaPanelWorker **worker) { (void)worker; }
#endif

#endif
