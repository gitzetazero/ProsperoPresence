/* The page behind the ProsperoPresence tile: the pairing code, the console's
 * address and whether a PC is connected.
 *
 * It shows a secret, so it is for this console's own screen only: it listens
 * on 127.0.0.1, which nothing else on the network can reach, and answers only
 * when asked for by that address, so a website open in the console's browser
 * can't get at it under a name of its own. It has nothing to click or change. */
#pragma once

#define PAGE_PORT 8056

/* code: the pairing code, which must stay as it is. Runs on its own thread;
 * ready (may be NULL) is called there once. 0, or -1. */
int page_start(const char *code, const char *version, int port, void (*ready)(void));
/* A PC with the right code just asked for something. */
void page_seen(void);
