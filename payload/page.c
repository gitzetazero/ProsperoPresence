/* See page.h. */
#include "page.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define CONNECTED_FOR 75 /* seconds; the app asks at least once a minute */

static const char *page_code, *page_version;
static int page_port;
static void (*page_ready)(void);
static atomic_llong last_seen; /* 0: not yet */

static const char HTML[] =
    "<!DOCTYPE html><html lang=en><head><meta charset=utf-8><meta http-equiv=refresh content=3>"
    "<meta name=viewport content='width=device-width'><title>ProsperoPresence</title><style>"
    "*{margin:0;box-sizing:border-box}body{background:#2f4bff;color:#fff;font-family:sans-serif;padding:5vh 6vw}"
    "h1{font-size:4.2vw}h2{font-size:1.9vw;font-weight:normal;margin:5vh 0 1.5vh}"
    ".c{display:inline-block;background:#fff;color:#14182a;border-radius:1.4vw;padding:1.4vw 2.4vw;"
    "font:bold 4.6vw monospace;white-space:nowrap}"
    ".s{font-size:2.3vw;margin-top:5vh}.s i{display:inline-block;width:1.6vw;height:1.6vw;border-radius:50%%;margin-right:1vw}"
    "p{font-size:1.5vw;margin-top:5vh;color:#dfe4ff}</style></head><body><h1>ProsperoPresence</h1>"
    "<h2>PS5 IP address</h2><div class=c>%s</div>"
    "<h2>Pairing code</h2><div class=c>%.4s-%.4s-%.4s-%.4s-%.4s</div>"
    "<div class=s><i style='background:%s'></i>%s</div>"
    "<p>Type both into the ProsperoPresence app on your PC and press Start. Keep the code to yourself.<br>Version %s</p>"
    "</body></html>";

static long long now_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec + 1;
}

void page_seen(void) {
    atomic_store(&last_seen, now_s());
}

/* This console's address on the network. Connecting a UDP socket sends
 * nothing; it only makes the system pick the address it would use. */
static void own_address(char *out, size_t cap) {
    struct sockaddr_in a = {0};
    socklen_t len = sizeof(a);
    a.sin_family = AF_INET;
    a.sin_port = htons(9);
    a.sin_addr.s_addr = htonl(0xC0000201); /* 192.0.2.1, reserved for examples */
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    snprintf(out, cap, "Not connected");
    if (fd < 0) {
        return;
    }
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0 && getsockname(fd, (struct sockaddr *)&a, &len) == 0) {
        inet_ntop(AF_INET, &a.sin_addr, out, (socklen_t)cap);
    }
    close(fd);
}

static void send_all(int fd, const char *data, size_t len) {
    while (len > 0) {
        ssize_t n = send(fd, data, len, MSG_NOSIGNAL);
        if (n <= 0) {
            return;
        }
        data += n;
        len -= (size_t)n;
    }
}

static void answer(int fd) {
    char req[4096], want[48], body[3072], head[400];
    size_t have = 0;
    long long deadline = now_s() + 3;
    req[0] = '\0';
    while (strstr(req, "\r\n\r\n") == NULL) {
        struct pollfd p = {.fd = fd, .events = POLLIN};
        if (have >= sizeof(req) - 1 || now_s() > deadline || poll(&p, 1, 1000) <= 0) {
            return;
        }
        ssize_t n = recv(fd, req + have, sizeof(req) - 1 - have, 0);
        if (n <= 0) {
            return;
        }
        have += (size_t)n;
        req[have] = '\0';
    }
    snprintf(want, sizeof(want), "\r\nHost: 127.0.0.1:%d\r\n", page_port);
    const char *status = "200 OK";
    if (strstr(req, want) == NULL) {
        status = "403 Forbidden";
        snprintf(body, sizeof(body), "Only on this console");
    } else if (strncmp(req, "GET / ", 6) != 0) {
        status = "404 Not Found";
        snprintf(body, sizeof(body), "Nothing here");
    } else {
        char ip[INET_ADDRSTRLEN];
        const char *c = page_code;
        long long seen = atomic_load(&last_seen);
        int connected = seen != 0 && now_s() - seen <= CONNECTED_FOR;
        own_address(ip, sizeof(ip));
        snprintf(body, sizeof(body), HTML, ip, c, c + 4, c + 8, c + 12, c + 16, connected ? "#35f2a1" : "#ffc24b",
                 connected ? "Your PC is connected" : "Waiting for your PC", page_version);
    }
    int n = snprintf(head, sizeof(head),
                     "HTTP/1.1 %s\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %zu\r\n"
                     "Cache-Control: no-store\r\nX-Frame-Options: DENY\r\nX-Content-Type-Options: nosniff\r\n"
                     "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; frame-ancestors 'none'\r\n"
                     "Connection: close\r\n\r\n",
                     status, strlen(body));
    send_all(fd, head, (size_t)n);
    send_all(fd, body, strlen(body));
}

static int listen_here(void) {
    int opt = 1, fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)page_port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (fd < 0) {
        return -1;
    }
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(fd, 4) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void *serve(void *unused) {
    (void)unused;
    int fd = listen_here();
    if (page_ready != NULL) {
        page_ready();
    }
    for (;;) {
        int client = fd < 0 ? -1 : accept(fd, NULL, NULL);
        if (client < 0) { /* the port is taken, or the socket went bad: open it again, unhurried */
            if (fd >= 0) {
                close(fd);
            }
            sleep(3);
            fd = listen_here();
            continue;
        }
        struct timeval limit = {3, 0};
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
        answer(client);
        close(client);
    }
    return NULL;
}

int page_start(const char *code, const char *version, int port, void (*ready)(void)) {
    pthread_t t;
    page_code = code;
    page_version = version;
    page_port = port;
    page_ready = ready;
    if (pthread_create(&t, NULL, serve, NULL) != 0) {
        return -1;
    }
    pthread_detach(t);
    return 0;
}
