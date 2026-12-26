/* The ProsperoPresence tile in the console's Media section, which opens the
 * page in page.h. */
#pragma once

/* Adds the tile, or updates it when it changed. 1 when it was added or
 * changed, 0 when it was already right, -1 when it couldn't be. */
int tile_install(void);
