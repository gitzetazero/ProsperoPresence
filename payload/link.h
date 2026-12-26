/* The encrypted connection between the payload and the PC app.
 *
 * Noise_NNpsk0_25519_ChaChaPoly_SHA256 (noiseprotocol.org): both sides prove
 * they know the pairing code without sending it, and agree on new keys for
 * every connection, so a recorded one can't be read later even with the code.
 * After the two 48-byte handshake messages, everything travels in records:
 * a 2-byte length (big-endian), then that many encrypted bytes. An empty
 * record ends an answer, so a cut-off one is noticed.
 *
 * Plain C and POSIX with BearSSL, so it can be tested on a PC too. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define PAIRING_CODE_LEN 20 /* letters and digits, 5 bits each: 100 bits */

typedef struct {
    int fd;
    uint8_t send_key[32], recv_key[32];
    uint64_t send_n, recv_n;
} link_t;

/* Random bytes from the system; 0, or -1 when there are none to be had.
 * Provided by the program that uses this file. */
int link_random(void *buf, size_t len);

/* A new pairing code (needs PAIRING_CODE_LEN + 1 bytes), or -1. */
int pairing_code_new(char *code);
/* Whether it is one. */
int pairing_code_valid(const char *code);
/* The key both sides make from the code. */
void pairing_key(const char *code, uint8_t key[32]);

/* The handshake, as the side that answers and the side that calls. 0 when the
 * other side is there and knows the code, else -1. */
int link_accept(link_t *l, int fd, const uint8_t key[32], int timeout_ms);
int link_connect(link_t *l, int fd, const uint8_t key[32], int timeout_ms);

/* Sends all of data, encrypted. 0, or -1. */
int link_send(link_t *l, const void *data, size_t len);
/* Ends an answer. */
int link_end(link_t *l);
/* One record into buf (at most cap bytes): its length, or -1. */
int link_recv(link_t *l, void *buf, size_t cap, int timeout_ms);
