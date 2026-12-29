#ifndef G32S10_PANEL_STATE_H
#define G32S10_PANEL_STATE_H

#include "fb.h"
#include "im_error.h"

bool gfx_panel_suspended(void);
int gfx_panel_suspend(void);
int gfx_panel_resume(void);

/* A cleanup error does not tell us whether the controller is still on.
 * Keep the producer parked until page zero has actually been selected. */
static inline int gfx_panel_recover(fb_handle_t *device)
{
    bool enabled;
    int rc = fb_is_enabled(device, &enabled);
    if (rc != IM_OK) return rc;
    if (!enabled && (rc = fb_enable(device)) != IM_OK) return rc;
    rc = gfx_panel_resume();
    if (rc) (void)gfx_panel_suspend();
    return rc;
}

#endif
