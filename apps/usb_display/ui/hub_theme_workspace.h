#ifndef HUB_THEME_WORKSPACE_H
#define HUB_THEME_WORKSPACE_H

#include "themes/steampunk/backdrop.h"
#include "themes/endfield/style.h"

/* Only the media worker accesses this PSRAM storage. Stop invalidates the
 * outgoing owner's views before the next theme builds its own backdrop. */
typedef union {
    steam_backdrop_t steampunk;
    endfield_backdrop_t endfield;
} hub_theme_workspace_t;
extern hub_theme_workspace_t hub_theme_workspace;

#endif
