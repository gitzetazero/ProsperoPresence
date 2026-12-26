/* Runs the payload's side of the encrypted connection on a PC, for the app's
 * tests (rust/tests/payload_link.rs) to talk to.
 *
 *   link_server serve <code>        listens on a free port, which it prints
 *   link_server quit <port> <code>  asks a running one to quit, the way a new
 *                                   payload replaces the one already there
 *   link_server page <port> <code>  serves the tile's page there
 *   link_server code                prints a new pairing code */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../link.h"
#include "../page.h"

static void page_is_up(void) {
    puts("up");
    fflush(stdout);
}

int link_random(void *buf, size_t len) {
    return getrandom(buf, len, 0) == (ssize_t)len ? 0 : -1;
}

static int serve(const char *code) {
    uint8_t key[32];
    pairing_key(code, key);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof(addr);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 4) != 0) {
        return 1;
    }
    getsockname(fd, (struct sockaddr *)&addr, &len);
    printf("%d\n", ntohs(addr.sin_port));
    fflush(stdout);
    for (;;) {
        int client = accept(fd, NULL, NULL);
        link_t l;
        char cmd[192];
        int n;
        if (link_accept(&l, client, key, 500) == 0 && (n = link_recv(&l, cmd, sizeof(cmd) - 1, 500)) >= 0) {
            cmd[n] = '\0';
            if (strcmp(cmd, "QUIT") == 0) {
                puts("QUIT");
                return 0;
            }
            link_send(&l, "GAME PPSA01444 77\n", 18);
            if (strcmp(cmd, "FW") == 0) {
                link_send(&l, "FW 14.42\n", 9);
            } else if (strcmp(cmd, "ICON PPSA01444") == 0) {
                static char png[300000];
                for (size_t i = 0; i < sizeof(png); i++) {
                    png[i] = (char)(i * 7);
                }
                memcpy(png, "\x89PNG", 4);
                link_send(&l, "ICON 300000 5\n", 14);
                link_send(&l, png, sizeof(png));
            }
            if (strcmp(cmd, "EDEN") != 0) { /* EDEN: stands for an answer that is cut off */
                link_end(&l);
            }
        }
        close(client);
    }
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "code") == 0) {
        char code[PAIRING_CODE_LEN + 1];
        return pairing_code_new(code) == 0 && pairing_code_valid(code) ? puts(code) < 0 : 1;
    }
    if (argc == 3 && strcmp(argv[1], "serve") == 0 && pairing_code_valid(argv[2])) {
        return serve(argv[2]);
    }
    if (argc == 4 && strcmp(argv[1], "page") == 0 && pairing_code_valid(argv[3])) {
        if (page_start(argv[3], "test", atoi(argv[2]), page_is_up) != 0) {
            return 1;
        }
        getchar(); /* a line in: a PC has connected */
        page_seen();
        for (;;) {
            pause();
        }
    }
    if (argc == 4 && strcmp(argv[1], "quit") == 0 && pairing_code_valid(argv[3])) {
        uint8_t key[32];
        link_t l;
        pairing_key(argv[3], key);
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons((uint16_t)atoi(argv[2])), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
        if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
            return 1;
        }
        return link_connect(&l, fd, key, 2000) == 0 && link_send(&l, "QUIT", 4) == 0 ? 0 : 1;
    }
    return 2;
}
