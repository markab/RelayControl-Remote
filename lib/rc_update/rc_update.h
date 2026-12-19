/* What the remote makes of a release manifest (docs/RELEASING.md): which version it offers,
 * and exactly what its signature must cover. No network, flash or crypto, for the host tests;
 * src/update.cpp does those. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RC_UPDATE_BOARD "amoled-175c" /* tools/package_release.py's slug */
#define RC_UPDATE_KEY_MAX 128         /* bytes of a public key */

typedef struct {
    char version[32];
    char path[64]; /* a plain file name beside the manifest */
    uint32_t size;
    char sha256[65]; /* lower-case hex */
    uint8_t sig[80]; /* ECDSA P-256, DER */
    size_t sig_len;
} rc_update_manifest_t;

/* False if it isn't a usable manifest for this board; err says why, for the screen. */
bool rc_update_parse(const char *json, rc_update_manifest_t *m, char *err, size_t err_size);

/* The text the signature covers: board, version, size and checksum, so none can be changed
 * or mixed with another release's. Its length, or 0 if out is too small. */
size_t rc_update_message(const rc_update_manifest_t *m, char *out, size_t size);

/* "0.10.0" is newer than "0.9.0", and a release is newer than its own development builds
 * ("0.2.0" than "0.2.0-dev.1a2b3c4"). */
bool rc_update_is_newer(const char *a, const char *b);

/* Hex to bytes: the number of bytes, or 0 if it isn't hex or doesn't fit. */
size_t rc_update_unhex(const char *hex, uint8_t *out, size_t size);

#ifdef __cplusplus
}
#endif
