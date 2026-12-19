#include "rc_update.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"

static int hex_digit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

size_t rc_update_unhex(const char *hex, uint8_t *out, size_t size)
{
    size_t n = strlen(hex);
    if (n % 2 || n / 2 > size) {
        return 0;
    }
    for (size_t i = 0; i < n / 2; i++) {
        int hi = hex_digit(hex[2 * i]), lo = hex_digit(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return 0;
        }
        out[i] = (uint8_t)(hi << 4 | lo);
    }
    return n / 2;
}

/* Three numbers of up to 5 digits, then (if suffix) nothing or "-anything". */
static bool parse_version(const char *v, unsigned n[3], const char **suffix)
{
    for (int i = 0; i < 3; i++) {
        size_t d = strspn(v, "0123456789");
        if (d == 0 || d > 5) {
            return false;
        }
        n[i] = (unsigned)strtoul(v, NULL, 10);
        v += d;
        if (i < 2 && *v++ != '.') {
            return false;
        }
    }
    *suffix = v;
    return *v == '\0' || *v == '-';
}

bool rc_update_is_newer(const char *a, const char *b)
{
    unsigned x[3], y[3];
    const char *xs, *ys;
    if (!parse_version(a, x, &xs)) {
        return false;
    }
    if (!parse_version(b, y, &ys)) {
        return true; /* running something without a version of ours: any release is an update */
    }
    for (int i = 0; i < 3; i++) {
        if (x[i] != y[i]) {
            return x[i] > y[i];
        }
    }
    return !*xs && *ys;
}

static bool file_name(const char *p)
{
    size_t n = strspn(p, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-");
    return n > 0 && p[n] == '\0' && p[0] != '.';
}

bool rc_update_parse(const char *json, rc_update_manifest_t *m, char *err, size_t err_size)
{
    memset(m, 0, sizeof(*m));
    cJSON *o = cJSON_Parse(json);
    const cJSON *ota = cJSON_GetObjectItemCaseSensitive(o, "ota");
    const char *version = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, "version"));
    const char *board = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, "board"));
    const char *path = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(ota, "path"));
    const char *sha = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(ota, "sha256"));
    const char *sig = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(ota, "signature"));
    const cJSON *size = cJSON_GetObjectItemCaseSensitive(ota, "size");
    unsigned n[3];
    const char *suffix;
    uint8_t digest[32];
    const char *wrong = NULL;
    if (!cJSON_IsObject(o)) {
        wrong = "Unexpected reply from the update site";
    } else if (!board || strcmp(board, RC_UPDATE_BOARD) != 0) {
        wrong = "The update is for another device";
    } else if (!version || strlen(version) >= sizeof(m->version) || !parse_version(version, n, &suffix) || *suffix ||
               !path || strlen(path) >= sizeof(m->path) || !file_name(path) || !cJSON_IsNumber(size) ||
               size->valuedouble < 1 || size->valuedouble > 64 * 1024 * 1024 ||
               size->valuedouble != (double)(uint32_t)size->valuedouble || !sha ||
               rc_update_unhex(sha, digest, sizeof(digest)) != sizeof(digest)) {
        wrong = "The update's details are incomplete";
    } else if (!sig || (m->sig_len = rc_update_unhex(sig, m->sig, sizeof(m->sig))) == 0) {
        wrong = "The update isn't signed";
    } else {
        strcpy(m->version, version);
        strcpy(m->path, path);
        strcpy(m->sha256, sha);
        m->size = (uint32_t)size->valuedouble;
    }
    cJSON_Delete(o);
    if (wrong) {
        snprintf(err, err_size, "%s", wrong);
    }
    return !wrong;
}

size_t rc_update_message(const rc_update_manifest_t *m, char *out, size_t size)
{
    int n = snprintf(out, size, "relaycontrol-remote update 1\n%s\n%s\n%" PRIu32 "\n%s\n", RC_UPDATE_BOARD, m->version,
                     m->size, m->sha256);
    return n > 0 && (size_t)n < size ? (size_t)n : 0;
}
