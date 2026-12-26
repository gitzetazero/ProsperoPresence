#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
#include <time.h>
#include <errno.h>
#include <sys/time.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <dirent.h>
#include <sys/stat.h>

#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/sysctl.h>

#include "disc.h"

#define PRESENCE5_VERSION "1.2.0"
#include "eden.h"
#include "link.h"
#include "page.h"
#include "tile.h"
#include "upload.h"
#include <ps5/kernel.h>

typedef struct notify_request {
    char useless1[45];
    char message[3075];
} notify_request_t;

int sceSystemServiceGetAppIdOfRunningBigApp(void);
int sceSystemServiceGetAppTitleId(int app_id, char *title_id);
int sceKernelSendNotificationRequest(int, notify_request_t*, size_t, int);

int notify(const char* message)
{
    notify_request_t req;

    bzero(&req, sizeof req);
    strncpy(req.message, message, sizeof req.message);

    return sceKernelSendNotificationRequest(0, &req, sizeof req, 0);
}

// --- Pairing ---------------------------------------------------------------------
// The console makes a code once and keeps it here. The PC app needs the same
// code to connect, and it is only ever shown on the TV: when the payload starts
// and when something tries to connect without it, until a PC has used it.
// Deleting the folder makes a new code the next time the payload is loaded.
#define PAIRING_DIR  "/data/prosperopresence"
#define PAIRING_FILE PAIRING_DIR "/pairing.txt"
#define PAIRED_FILE  PAIRING_DIR "/paired"
#define NO_TILE_FILE PAIRING_DIR "/no-tile" // make this file to have no tile
#define SHOW_CODE_EVERY 30 // seconds, at most

static char pairing_code[PAIRING_CODE_LEN + 1];
static uint8_t link_key[32];
static bool paired = false;
static time_t code_shown = 0;

// The kernel's random numbers. Without them nothing is sent, rather than
// falling back to something that could be guessed.
int link_random(void *buf, size_t len) {
    int mib[2] = {CTL_KERN, KERN_ARND};
    size_t got = len;
    return sysctl(mib, 2, buf, &got, NULL, 0) == 0 && got == len ? 0 : -1;
}

static int save_file(const char *path, const char *text) {
    char tmp[96];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        return -1;
    }
    size_t len = strlen(text);
    bool ok = write(fd, text, len) == (ssize_t)len;
    ok = close(fd) == 0 && ok;
    if (!ok || rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

static int load_pairing(void) {
    char text[64] = "";
    int fd = open(PAIRING_FILE, O_RDONLY);
    if (fd >= 0) {
        ssize_t n = read(fd, text, sizeof(text) - 1);
        text[n > 0 ? n : 0] = '\0';
        text[strcspn(text, "\r\n")] = '\0';
        close(fd);
    }
    if (pairing_code_valid(text)) {
        memcpy(pairing_code, text, sizeof(pairing_code));
        paired = access(PAIRED_FILE, F_OK) == 0;
    } else {
        if (pairing_code_new(pairing_code) != 0) {
            return -1;
        }
        mkdir(PAIRING_DIR, 0700);
        unlink(PAIRED_FILE);
        if (save_file(PAIRING_FILE, pairing_code) != 0) {
            notify("ProsperoPresence couldn't save its pairing code: it will be a new one next time");
        }
    }
    pairing_key(pairing_code, link_key);
    return 0;
}

static void show_code(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    if (paired || (code_shown != 0 && t.tv_sec - code_shown < SHOW_CODE_EVERY)) {
        return;
    }
    code_shown = t.tv_sec;
    char text[128];
    const char *c = pairing_code;
    snprintf(text, sizeof(text), "ProsperoPresence pairing code:\n%.4s-%.4s-%.4s-%.4s-%.4s", c, c + 4, c + 8, c + 12, c + 16);
    notify(text);
}

// The notification is gone in seconds; the tile's page stays.
static void add_tile(void) {
    if (access(NO_TILE_FILE, F_OK) == 0) {
        return;
    }
    int result = tile_install();
    if (result > 0) {
        notify("ProsperoPresence is in your Media section now: open it to see your pairing code");
    } else if (result < 0) {
        notify("ProsperoPresence couldn't add its tile. The page is at http://127.0.0.1:8056 in the console's browser");
    }
}

static void send_text(link_t *client, const char *text) {
    link_send(client, text, strlen(text));
}

static void send_disc_info(link_t *client, bool debug) {
    static char out[8192];
    disc_info(out, sizeof(out), debug);
    send_text(client, out);
}

static void send_icon(link_t *client, const char *title, bool with_data) {
    char path[160], out[96];
    struct stat st;
    if (icon_path(title, path, sizeof(path), &st) != 0) {
        send_text(client, "ICON NONE\n");
        return;
    }
    snprintf(out, sizeof(out), "ICON %lld %lld\n", (long long)st.st_size, (long long)st.st_mtime);
    send_text(client, out);
    if (!with_data) {
        return;
    }
    // The PNG can be a few hundred KB: give the PC more time to take it.
    struct timeval limit = {10, 0};
    setsockopt(client->fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return;
    }
    static char buf[16384];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (link_send(client, buf, n) != 0) {
            break;
        }
    }
    fclose(f);
}

// Another copy of this payload (an older one, say) may still hold the port.
// Ask it to quit, then try again.
static int bind_port(int fd, struct sockaddr_in* addr) {
    for (int attempt = 0; attempt < 6; attempt++) {
        if (bind(fd, (struct sockaddr*)addr, sizeof(*addr)) == 0) {
            return 0;
        }
        int old = socket(AF_INET, SOCK_STREAM, 0);
        struct sockaddr_in local = *addr;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (old >= 0 && connect(old, (struct sockaddr*)&local, sizeof(local)) == 0) {
            if (attempt == 0) {
                notify("Replacing the presence payload that was already running");
            }
            // Up to 1.0.4 it speaks first, unencrypted: its state line. This
            // version waits for the handshake; it has the same pairing code.
            struct pollfd p = {.fd = old, .events = POLLIN};
            if (poll(&p, 1, 1000) > 0) {
                char line[64];
                recv(old, line, sizeof(line), 0);
                send(old, "QUIT\n", 5, MSG_NOSIGNAL);
            } else {
                link_t l;
                if (link_connect(&l, old, link_key, 3000) == 0) {
                    send_text(&l, "QUIT");
                }
            }
        }
        if (old >= 0) {
            close(old);
        }
        sleep(2);  // it answers once per poll, every two seconds at most
    }
    return -1;
}

// Opens the listening socket on port 8000, or returns -1. With replace, an
// older copy of the payload holding the port is asked to quit first.
static int open_server(bool replace) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(8000);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    int bound = replace ? bind_port(fd, &addr) : bind(fd, (struct sockaddr*)&addr, sizeof(addr));
    if (bound != 0 || listen(fd, 4) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

// When the network goes away (Wi-Fi drop, cable pulled, rest mode) the
// listening socket can go bad: accept() then fails at once, every time. The
// socket is closed and reopened instead, waiting longer between tries each
// time (5 s, 10 s, 20 s, then every 30 s), with one notification when the
// connection is lost and one when it is back. Nothing here ever loops
// without waiting.
#define RETRY_FIRST 5
#define RETRY_MAX 30
#define ACCEPT_FAILS_BEFORE_REOPEN 3

int main(void) {
    // The name in the console's list of processes, instead of the ELF loader's
    // "payload.elf". At most 19 letters, so "prosperopresence.elf" doesn't fit.
    syscall(SYS_thr_set_name, -1, "prosperopresence");
    notify("ProsperoPresence " PRESENCE5_VERSION ": payload sent");
    char line[64]; // Holds finished message to send

    if (load_pairing() != 0) {
        notify("ProsperoPresence: no random numbers for a pairing code, stopping");
        return 1;
    }
    int fd = open_server(true);
    if (fd < 0) {
        notify("Could not open port 8000");
        return 1;
    }
    notify("Server initialized");
    show_code();
    page_start(pairing_code, PRESENCE5_VERSION, PAGE_PORT, add_tile);



    // Game detection part
    char current[32] = "";
    time_t start_sec = 0;
    struct timespec now;

    struct pollfd pfd = {0};
    pfd.events = POLLIN;
    int running = 1;
    int accept_fails = 0;
    int retry_wait = RETRY_FIRST;   // seconds until the next try at reopening
    bool lost_notified = false;
    bool title_fail_notified = false;
    while (running) {
        char seen[32] = "";
        int bigAppId = sceSystemServiceGetAppIdOfRunningBigApp();

        if (bigAppId >= 0) {
            if (sceSystemServiceGetAppTitleId(bigAppId, seen) != 0) {
                if (!title_fail_notified) {  // once, not every two seconds
                    notify("Failed to get title id");
                    title_fail_notified = true;
                }
                seen[0] = '\0';
            }
        }

        if (strcmp(seen, current) != 0) {
            strcpy(current, seen);
            clock_gettime(CLOCK_MONOTONIC, &now);
            start_sec = now.tv_sec;
        }

        // No listening socket: wait, then try to open one again.
        if (fd < 0) {
            sleep(retry_wait);
            fd = open_server(false);
            if (fd < 0) {
                retry_wait = retry_wait * 2 > RETRY_MAX ? RETRY_MAX : retry_wait * 2;
                continue;
            }
            retry_wait = RETRY_FIRST;
            accept_fails = 0;
            if (lost_notified) {
                notify("Presence: listening again");
                lost_notified = false;
            }
        }

        pfd.fd = fd;
        pfd.revents = 0;
        int ready = poll(&pfd, 1, 2000);
        if (ready == 0) {
            continue;
        }
        bool broken = ready < 0 || (pfd.revents & (POLLERR | POLLHUP | POLLNVAL));
        int client = -1;
        if (!broken) {
            if (!(pfd.revents & POLLIN)) {
                sleep(1);
                continue;
            }
            client = accept(fd, NULL, NULL);
            if (client < 0) {
                // A caller that gave up before we answered is not a fault.
                if (errno == ECONNABORTED || errno == EINTR || errno == EAGAIN) {
                    sleep(1);
                    continue;
                }
                if (++accept_fails < ACCEPT_FAILS_BEFORE_REOPEN) {
                    sleep(2);
                    continue;
                }
                broken = true;
            }
        }
        if (broken) {
            close(fd);
            fd = -1;
            if (!lost_notified) {
                notify("Presence: connection lost, waiting for the network");
                lost_notified = true;
            }
            continue;
        }
        accept_fails = 0;

        // A caller that stops reading must not hold the payload up.
        struct timeval limit = {3, 0};
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));

        // Nothing is answered, or done, before the caller has shown it knows the
        // pairing code. The command comes after the handshake, so sending an
        // old recording of one again does nothing.
        link_t link;
        char cmd[192];
        if (link_accept(&link, client, link_key, 3000) != 0) {
            close(client);
            show_code();
            continue;
        }
        int n = link_recv(&link, cmd, sizeof(cmd) - 1, 3000);
        if (n < 0) {
            close(client);
            continue;
        }
        cmd[n] = '\0';
        cmd[strcspn(cmd, "\r\n")] = '\0';
        page_seen();
        if (!paired) {
            paired = true;
            save_file(PAIRED_FILE, "");
            notify("ProsperoPresence: paired with your PC");
        }

        if (current[0] == '\0') {
            snprintf(line, sizeof(line), "IDLE\n");
        } else {
            clock_gettime(CLOCK_MONOTONIC, &now);
            long elapsed = (long)(now.tv_sec - start_sec);
            snprintf(line, sizeof(line), "GAME %s %ld\n", current, elapsed);
        }

        send_text(&link, line);

        // The title a command is about: "ICON PPSA01444", or the running one;
        // then anything more ("UPLOAD PPSA01444 catbox.moe,uguu.se").
        char title_buf[16] = "";
        const char *more = NULL;
        const char *arg = strchr(cmd, ' ');
        if (arg != NULL && arg[1] != '\0') {
            size_t len = strcspn(arg + 1, " ");
            if (len < sizeof(title_buf)) {
                memcpy(title_buf, arg + 1, len);
                title_buf[len] = '\0';
            }
            more = arg[1 + len] == ' ' ? arg + 2 + len : NULL;
        }
        const char *title = title_buf[0] != '\0' ? title_buf : current;
        if (strncmp(cmd, "QUIT", 4) == 0) {
            running = 0;

        } else if (strncmp(cmd, "PARAM", 5) == 0 && current[0] != '\0') {
            char path[128];
            char buf[1024];

            snprintf(path, sizeof(path), "/user/appmeta/%s/param.json", current);
            FILE* f = fopen(path, "rb");
            size_t n_file;

            if (f != NULL) {
                while ((n_file = fread(buf, 1, sizeof(buf), f)) > 0) {
                    link_send(&link, buf, n_file);
                }
                fclose(f);
            }

        } else if (strncmp(cmd, "FW", 2) == 0) {
            // The firmware: 0x13420000 is 13.42.
            uint32_t fw = kernel_get_fw_version();
            char out[32];
            snprintf(out, sizeof(out), "FW %x.%02x\n", (fw >> 24) & 0xff, (fw >> 16) & 0xff);
            send_text(&link, out);
        } else if (strncmp(cmd, "EDEN", 4) == 0) {
            static char out[1024];
            eden_info(out, sizeof(out));
            send_text(&link, out);
        } else if (strncmp(cmd, "ICONINFO", 8) == 0 || strncmp(cmd, "ICON", 4) == 0) {
            // The title's icon on the console: "ICON <size> <modified>" and
            // (for ICON) the PNG itself after that line; "ICON NONE" without one.
            send_icon(&link, title, strncmp(cmd, "ICONINFO", 8) != 0);
        } else if (strncmp(cmd, "UPLOAD", 6) == 0) {
            // Put the title's icon on a public image host: "URL <address> <seconds kept, 0 = for good>".
            // "UPLOAD <title> <hosts to skip>" leaves out hosts Discord can't load from.
            static char url[512], err[192], out[768];
            long ttl = 0;
            if (upload_icon(title, more, url, sizeof(url), &ttl, err, sizeof(err)) == 0) {
                snprintf(out, sizeof(out), "URL %s %ld\n", url, ttl);
            } else {
                snprintf(out, sizeof(out), "ERROR %s\n", err);
            }
            send_text(&link, out);
        } else if (strncmp(cmd, "DISCDEBUG", 9) == 0) {
            send_disc_info(&link, true);
        } else if (strncmp(cmd, "DISC", 4) == 0) {
            send_disc_info(&link, false);
        }
        link_end(&link);
        close(client);
    }

    if (fd >= 0) {
        close(fd);
    }
    notify("Server closed");

    return 0;
}