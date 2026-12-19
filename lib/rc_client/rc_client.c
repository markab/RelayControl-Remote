#include "rc_client.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "rc_sha256.h"

static const char *const STATES[] = {"closed", "opening", "open", "closing", "stopped"};
static const char *const CMDS[] = {"open", "close", "stop"};

const char *rc_door_state_name(rc_door_state_t s)
{
    return STATES[s];
}

static void copy(char *out, size_t size, const char *in)
{
    snprintf(out, size, "%s", in ? in : "");
}

static int hex_digit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

bool rc_parse_code(const char *code, rc_key_t *key)
{
    code += strspn(code, " \t\r\n");
    size_t n = strcspn(code, " \t\r\n");
    if (n != RC_CODE_LEN || code[n + strspn(code + n, " \t\r\n")] != '\0' || strncmp(code, "rc1-", 4) != 0 ||
        code[12] != '-') {
        return false;
    }
    rc_key_t k = {0};
    for (int i = 0; i < 8; i++) {
        if (hex_digit(code[4 + i]) < 0) {
            return false;
        }
        k.id[i] = code[4 + i];
    }
    for (int i = 0; i < 32; i++) {
        int hi = hex_digit(code[13 + 2 * i]), lo = hex_digit(code[14 + 2 * i]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        k.secret[i] = (uint8_t)(hi << 4 | lo);
    }
    *key = k;
    return true;
}

bool rc_parse_host(const char *text, char host[RC_HOST_MAX + 1], uint16_t *port)
{
    text += strspn(text, " \t\r\n");
    if (strncmp(text, "http://", 7) == 0) {
        text += 7;
    }
    size_t n = strspn(text, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-");
    if (n == 0 || n > RC_HOST_MAX || text[0] == '-' || text[0] == '.') {
        return false;
    }
    const char *p = text + n;
    unsigned long v = 80;
    if (*p == ':') {
        size_t d = strspn(++p, "0123456789");
        v = strtoul(p, NULL, 10);
        if (d == 0 || d > 5 || v == 0 || v > 65535) {
            return false;
        }
        p += d;
    }
    if (*p == '/') {
        p++;
    }
    if (p[strspn(p, " \t\r\n")] != '\0') {
        return false;
    }
    memcpy(host, text, n);
    host[n] = '\0';
    *port = (uint16_t)v;
    return true;
}

void rc_client_init(rc_client_t *c, const char *host, uint16_t port, const rc_key_t *key, rc_transport_t transport,
                    void *ctx)
{
    memset(c, 0, sizeof(*c));
    copy(c->host, sizeof(c->host), host);
    c->port = port;
    c->key = *key;
    c->transport = transport;
    c->transport_ctx = ctx;
}

static rc_result_t send_request(rc_client_t *c, const char *method, const char *path, const char *headers,
                                const char *body, int64_t send_by_ms)
{
    rc_http_request_t req = {.host = c->host, .port = c->port, .method = method, .path = path,
                             .headers = headers, .body = body, .send_by_ms = send_by_ms,
                             .addr = &c->addr};
    rc_http_result_t r = c->transport ? c->transport(c->transport_ctx, &req, &c->resp) : rc_http_request(&req, &c->resp);
    if (r != RC_HTTP_OK || c->resp.status != 200) {
        c->addr = 0; /* something else may have this address now: look the name up next time */
    }
    switch (r) {
    case RC_HTTP_OK:
        return RC_OK;
    case RC_HTTP_UNREACHABLE:
        return RC_UNREACHABLE;
    case RC_HTTP_TOO_LATE:
        return RC_TOO_LATE;
    default:
        return RC_NO_REPLY;
    }
}

/* What a reply other than 200 or 401 means. */
static rc_result_t refused(rc_client_t *c)
{
    cJSON *o = cJSON_Parse(c->resp.body);
    copy(c->error, sizeof(c->error), cJSON_GetStringValue(cJSON_GetObjectItem(o, "error")));
    cJSON_Delete(o);
    return c->resp.status == 404 || c->resp.status == 405 ? RC_UNSUPPORTED : RC_REFUSED;
}

/* Where to sign from: the controller's nonce (new at each start) and the last number it
 * accepted for this key. */
static rc_result_t hello(rc_client_t *c)
{
    char body[32];
    snprintf(body, sizeof(body), "{\"key\":\"%s\"}", c->key.id);
    rc_result_t r = send_request(c, "POST", "/api/remote/hello", "", body, 0);
    if (r != RC_OK) {
        /* hello moves no door, so "no reply" is the same as not reaching it. */
        return r == RC_NO_REPLY ? RC_UNREACHABLE : r;
    }
    if (c->resp.status == 401) {
        return RC_KEY_REJECTED;
    }
    if (c->resp.status != 200) {
        return refused(c);
    }
    cJSON *o = cJSON_Parse(c->resp.body);
    const char *nonce = cJSON_GetStringValue(cJSON_GetObjectItem(o, "nonce"));
    cJSON *seq = cJSON_GetObjectItem(o, "seq");
    /* Letters and digits only: a newline in it would change what the signature covers. */
    bool ok = nonce && strlen(nonce) >= 16 && strlen(nonce) < sizeof(c->nonce) &&
              nonce[strspn(nonce, "0123456789abcdefABCDEF")] == '\0' && cJSON_IsNumber(seq) && seq->valuedouble >= 0 &&
              seq->valuedouble < UINT32_MAX && floor(seq->valuedouble) == seq->valuedouble;
    if (ok) {
        copy(c->nonce, sizeof(c->nonce), nonce);
        c->seq = (uint32_t)seq->valuedouble;
    }
    cJSON_Delete(o);
    return ok ? RC_OK : RC_BAD_REPLY;
}

static rc_result_t call(rc_client_t *c, const char *method, const char *path, const char *body, int64_t send_by_ms)
{
    c->error[0] = '\0';
    for (int attempt = 0; attempt < 2; attempt++) {
        if (c->seq == UINT32_MAX) {
            c->nonce[0] = '\0';
        }
        if (!c->nonce[0]) {
            rc_result_t r = hello(c);
            if (r != RC_OK) {
                return r;
            }
        }
        char seq[12], headers[160];
        uint8_t sig[RC_SHA256_LEN];
        snprintf(seq, sizeof(seq), "%" PRIu32, ++c->seq);
        rc_hmac_t m;
        rc_hmac_init(&m, c->key.secret, sizeof(c->key.secret));
        const char *parts[] = {c->nonce, "\n", seq, "\n", method, "\n", path, "\n", body ? body : ""};
        for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
            rc_hmac_update(&m, parts[i], strlen(parts[i]));
        }
        rc_hmac_final(&m, sig);
        int n = snprintf(headers, sizeof(headers), "X-RC-Key: %s\r\nX-RC-Seq: %s\r\nX-RC-Sig: ", c->key.id, seq);
        for (int i = 0; i < RC_SHA256_LEN; i++) {
            n += snprintf(headers + n, sizeof(headers) - (size_t)n, "%02x", sig[i]);
        }
        snprintf(headers + n, sizeof(headers) - (size_t)n, "\r\n");

        rc_result_t r = send_request(c, method, path, headers, body, send_by_ms);
        if (r != RC_OK) {
            return r;
        }
        if (c->resp.status == 200) {
            return RC_OK;
        }
        if (c->resp.status != 401) {
            return refused(c);
        }
        c->nonce[0] = '\0'; /* the controller restarted, or the key is gone: hello tells which */
    }
    return RC_KEY_REJECTED;
}

rc_result_t rc_client_status(rc_client_t *c, rc_status_t *out)
{
    rc_result_t r = call(c, "GET", "/api/remote/status", NULL, 0);
    if (r != RC_OK) {
        return r == RC_NO_REPLY ? RC_UNREACHABLE : r;
    }
    cJSON *o = cJSON_Parse(c->resp.body);
    cJSON *d = cJSON_GetObjectItem(o, "door");
    const char *state = cJSON_GetStringValue(cJSON_GetObjectItem(d, "state"));
    cJSON *pos = cJSON_GetObjectItem(d, "position");
    r = RC_BAD_REPLY;
    for (int i = 0; state && i < 5; i++) {
        if (strcmp(state, STATES[i]) == 0) {
            memset(out, 0, sizeof(*out));
            copy(out->name, sizeof(out->name), cJSON_GetStringValue(cJSON_GetObjectItem(o, "name")));
            copy(out->version, sizeof(out->version), cJSON_GetStringValue(cJSON_GetObjectItem(o, "version")));
            out->enabled = cJSON_IsTrue(cJSON_GetObjectItem(d, "enabled"));
            out->state = (rc_door_state_t)i;
            double p = cJSON_IsNumber(pos) ? pos->valuedouble : 0;
            out->position = p < 0 ? 0 : p > 100 ? 100 : (int)p;
            out->obstruction = cJSON_IsTrue(cJSON_GetObjectItem(d, "obstruction"));
            r = RC_OK;
        }
    }
    cJSON_Delete(o);
    return r;
}

rc_result_t rc_client_door(rc_client_t *c, rc_door_cmd_t cmd, int64_t send_by_ms)
{
    char body[24];
    snprintf(body, sizeof(body), "{\"cmd\":\"%s\"}", CMDS[cmd]);
    return call(c, "POST", "/api/remote/door", body, send_by_ms);
}
