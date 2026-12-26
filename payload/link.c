/* See link.h. The names follow the Noise specification. */
#include "link.h"

#include <errno.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

#include "bearssl.h"

#define TAG 16
#define HANDSHAKE (32 + TAG)
#define MAX_PLAIN 4096

static const char NAME[] = "Noise_NNpsk0_25519_ChaChaPoly_SHA256";
static const char PROLOGUE[] = "ProsperoPresence link v1";
/* No I, O, 0 or 1: they look alike on a TV. */
static const char ALPHABET[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";

/* memset that the compiler can't leave out. */
static void wipe(void *p, size_t len) {
    volatile uint8_t *b = p;
    while (len--) {
        *b++ = 0;
    }
}

/* --- Pairing code --------------------------------------------------------------- */

int pairing_code_new(char *code) {
    uint8_t r[PAIRING_CODE_LEN];
    if (link_random(r, sizeof(r)) != 0) {
        return -1;
    }
    for (int i = 0; i < PAIRING_CODE_LEN; i++) {
        code[i] = ALPHABET[r[i] & 31];
    }
    code[PAIRING_CODE_LEN] = '\0';
    wipe(r, sizeof(r));
    return 0;
}

int pairing_code_valid(const char *code) {
    return strlen(code) == PAIRING_CODE_LEN && strspn(code, ALPHABET) == PAIRING_CODE_LEN;
}

void pairing_key(const char *code, uint8_t key[32]) {
    static const char label[] = "ProsperoPresence pairing v1:";
    br_sha256_context c;
    br_sha256_init(&c);
    br_sha256_update(&c, label, sizeof(label) - 1);
    br_sha256_update(&c, code, PAIRING_CODE_LEN);
    br_sha256_out(&c, key);
    wipe(&c, sizeof(c));
}

/* --- Socket, with one deadline for the whole message ------------------------------ */

static int64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int read_all(int fd, uint8_t *buf, size_t len, int64_t deadline) {
    while (len > 0) {
        int64_t left = deadline - now_ms();
        if (left <= 0) {
            return -1;
        }
        struct pollfd p = {.fd = fd, .events = POLLIN};
        int ready = poll(&p, 1, (int)left);
        if (ready < 0 && errno == EINTR) {
            continue;
        }
        if (ready <= 0) {
            return -1;
        }
        ssize_t n = recv(fd, buf, len, 0);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return -1;
        }
        buf += n;
        len -= (size_t)n;
    }
    return 0;
}

static int write_all(int fd, const uint8_t *buf, size_t len) {
    while (len > 0) {
        ssize_t n = send(fd, buf, len, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return -1;
        }
        buf += n;
        len -= (size_t)n;
    }
    return 0;
}

/* --- ChaCha20-Poly1305 ------------------------------------------------------------ */

static void nonce(uint8_t iv[12], uint64_t n) {
    memset(iv, 0, 4);
    for (int i = 0; i < 8; i++) {
        iv[4 + i] = (uint8_t)(n >> (8 * i));
    }
}

/* data becomes len encrypted bytes and the tag after them. */
static void seal(const uint8_t key[32], uint64_t n, const void *ad, size_t ad_len, uint8_t *data, size_t len) {
    uint8_t iv[12];
    nonce(iv, n);
    br_poly1305_ctmul_run(key, iv, data, len, ad, ad_len, data + len, &br_chacha20_ct_run, 1);
}

/* The other way round. -1 when it was changed on the way or the key is wrong;
 * data must not be used then. */
static int unseal(const uint8_t key[32], uint64_t n, const void *ad, size_t ad_len, uint8_t *data, size_t len) {
    uint8_t iv[12], tag[TAG], diff = 0;
    nonce(iv, n);
    br_poly1305_ctmul_run(key, iv, data, len, ad, ad_len, tag, &br_chacha20_ct_run, 0);
    for (int i = 0; i < TAG; i++) {
        diff |= tag[i] ^ data[len + i];
    }
    if (diff != 0) {
        wipe(data, len);
        return -1;
    }
    return 0;
}

/* --- Noise handshake --------------------------------------------------------------- */

typedef struct {
    uint8_t ck[32], h[32], k[32];
} noise_t;

static void hmac(const uint8_t key[32], const void *a, size_t a_len, const void *b, size_t b_len, uint8_t out[32]) {
    br_hmac_key_context kc;
    br_hmac_context c;
    br_hmac_key_init(&kc, &br_sha256_vtable, key, 32);
    br_hmac_init(&c, &kc, 0);
    br_hmac_update(&c, a, a_len);
    br_hmac_update(&c, b, b_len);
    br_hmac_out(&c, out);
    wipe(&kc, sizeof(kc));
    wipe(&c, sizeof(c));
}

/* Two or three new keys (c may be NULL) from the chaining key and more input. */
static void hkdf(const uint8_t ck[32], const void *in, size_t in_len, uint8_t a[32], uint8_t b[32], uint8_t *c) {
    uint8_t temp[32], t1[32], t2[32];
    hmac(ck, in, in_len, NULL, 0, temp);
    hmac(temp, "\x01", 1, NULL, 0, t1);
    hmac(temp, t1, 32, "\x02", 1, t2);
    if (c != NULL) {
        hmac(temp, t2, 32, "\x03", 1, c);
    }
    memcpy(a, t1, 32);
    memcpy(b, t2, 32);
    wipe(temp, sizeof(temp));
    wipe(t1, sizeof(t1));
    wipe(t2, sizeof(t2));
}

static void mix_hash(noise_t *s, const void *data, size_t len) {
    br_sha256_context c;
    br_sha256_init(&c);
    br_sha256_update(&c, s->h, 32);
    br_sha256_update(&c, data, len);
    br_sha256_out(&c, s->h);
}

static void mix_key(noise_t *s, const uint8_t in[32]) {
    hkdf(s->ck, in, 32, s->ck, s->k, NULL);
}

/* The start both sides share, up to and including the pairing key ("psk"). */
static void noise_start(noise_t *s, const uint8_t psk[32]) {
    br_sha256_context c;
    uint8_t mid[32];
    br_sha256_init(&c);
    br_sha256_update(&c, NAME, sizeof(NAME) - 1);
    br_sha256_out(&c, s->h);
    memcpy(s->ck, s->h, 32);
    mix_hash(s, PROLOGUE, sizeof(PROLOGUE) - 1);
    hkdf(s->ck, psk, 32, s->ck, mid, s->k);
    mix_hash(s, mid, 32);
    wipe(mid, sizeof(mid));
}

/* This connection's own key pair. BearSSL reads the private key back to front;
 * it is random, and both uses here read it the same way. */
static int new_keys(uint8_t priv[32], uint8_t pub[32]) {
    if (link_random(priv, 32) != 0) {
        return -1;
    }
    return br_ec_c25519_m31.mulgen(pub, priv, 32, BR_EC_curve25519) == 32 ? 0 : -1;
}

/* "ee": the secret only these two sides can work out. */
static int mix_shared(noise_t *s, const uint8_t priv[32], const uint8_t theirs[32]) {
    uint8_t secret[32], any = 0;
    memcpy(secret, theirs, 32);
    uint32_t ok = br_ec_c25519_m31.mul(secret, 32, priv, 32, BR_EC_curve25519);
    for (int i = 0; i < 32; i++) {
        any |= secret[i];
    }
    mix_key(s, secret);
    wipe(secret, sizeof(secret));
    return ok && any ? 0 : -1;
}

static void write_step(noise_t *s, uint8_t msg[HANDSHAKE]) {
    seal(s->k, 0, s->h, 32, msg + 32, 0);
    mix_hash(s, msg + 32, TAG);
}

static int read_step(noise_t *s, uint8_t msg[HANDSHAKE]) {
    if (unseal(s->k, 0, s->h, 32, msg + 32, 0) != 0) {
        return -1;
    }
    mix_hash(s, msg + 32, TAG);
    return 0;
}

int link_accept(link_t *l, int fd, const uint8_t key[32], int timeout_ms) {
    noise_t s;
    uint8_t in[HANDSHAKE], out[HANDSHAKE], priv[32];
    int result = -1;
    if (read_all(fd, in, sizeof(in), now_ms() + timeout_ms) != 0) {
        return -1;
    }
    noise_start(&s, key);
    mix_hash(&s, in, 32);
    mix_key(&s, in);
    /* A caller without the code gets no further than this. */
    if (read_step(&s, in) == 0 && new_keys(priv, out) == 0) {
        mix_hash(&s, out, 32);
        mix_key(&s, out);
        if (mix_shared(&s, priv, in) == 0) {
            write_step(&s, out);
            memset(l, 0, sizeof(*l));
            l->fd = fd;
            hkdf(s.ck, "", 0, l->recv_key, l->send_key, NULL);
            result = write_all(fd, out, sizeof(out));
        }
    }
    wipe(priv, sizeof(priv));
    wipe(&s, sizeof(s));
    return result;
}

int link_connect(link_t *l, int fd, const uint8_t key[32], int timeout_ms) {
    noise_t s;
    uint8_t in[HANDSHAKE], out[HANDSHAKE], priv[32];
    int result = -1;
    if (new_keys(priv, out) != 0) {
        return -1;
    }
    noise_start(&s, key);
    mix_hash(&s, out, 32);
    mix_key(&s, out);
    write_step(&s, out);
    if (write_all(fd, out, sizeof(out)) == 0 && read_all(fd, in, sizeof(in), now_ms() + timeout_ms) == 0) {
        mix_hash(&s, in, 32);
        mix_key(&s, in);
        if (mix_shared(&s, priv, in) == 0 && read_step(&s, in) == 0) {
            memset(l, 0, sizeof(*l));
            l->fd = fd;
            hkdf(s.ck, "", 0, l->send_key, l->recv_key, NULL);
            result = 0;
        }
    }
    wipe(priv, sizeof(priv));
    wipe(&s, sizeof(s));
    return result;
}

/* --- Records ------------------------------------------------------------------------- */

static int send_record(link_t *l, const void *data, size_t len) {
    static uint8_t rec[2 + MAX_PLAIN + TAG];
    size_t sealed = len + TAG;
    rec[0] = (uint8_t)(sealed >> 8);
    rec[1] = (uint8_t)sealed;
    if (len > 0) {
        memcpy(rec + 2, data, len);
    }
    seal(l->send_key, l->send_n++, NULL, 0, rec + 2, len);
    return write_all(l->fd, rec, 2 + sealed);
}

int link_send(link_t *l, const void *data, size_t len) {
    const uint8_t *p = data;
    while (len > 0) {
        size_t n = len < MAX_PLAIN ? len : MAX_PLAIN;
        if (send_record(l, p, n) != 0) {
            return -1;
        }
        p += n;
        len -= n;
    }
    return 0;
}

int link_end(link_t *l) {
    return send_record(l, NULL, 0);
}

int link_recv(link_t *l, void *buf, size_t cap, int timeout_ms) {
    static uint8_t rec[MAX_PLAIN + TAG];
    uint8_t head[2];
    int64_t deadline = now_ms() + timeout_ms;
    if (read_all(l->fd, head, 2, deadline) != 0) {
        return -1;
    }
    size_t sealed = (size_t)head[0] << 8 | head[1];
    if (sealed < TAG || sealed > sizeof(rec) || sealed - TAG > cap) {
        return -1;
    }
    if (read_all(l->fd, rec, sealed, deadline) != 0 || unseal(l->recv_key, l->recv_n, NULL, 0, rec, sealed - TAG) != 0) {
        return -1;
    }
    l->recv_n++;
    memcpy(buf, rec, sealed - TAG);
    return (int)(sealed - TAG);
}
