/* HMAC-SHA256 (RFC 2104, FIPS 180-4), for signing requests to a controller.
 * Portable, so the host tests check the same code the remote runs. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define RC_SHA256_LEN 32

typedef struct {
    uint32_t h[8];
    uint64_t len;
    uint8_t buf[64];
} rc_sha256_t;

void rc_sha256_init(rc_sha256_t *s);
void rc_sha256_update(rc_sha256_t *s, const void *data, size_t len);
void rc_sha256_final(rc_sha256_t *s, uint8_t out[RC_SHA256_LEN]);

typedef struct {
    rc_sha256_t inner, outer;
} rc_hmac_t;

void rc_hmac_init(rc_hmac_t *m, const uint8_t *key, size_t key_len);
void rc_hmac_update(rc_hmac_t *m, const void *data, size_t len);
void rc_hmac_final(rc_hmac_t *m, uint8_t out[RC_SHA256_LEN]);
