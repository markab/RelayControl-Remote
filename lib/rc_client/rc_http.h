/* One HTTP request to a controller, over POSIX sockets: the remote's lwIP, and the Mac or
 * Linux machine running the tests. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RC_HTTP_BODY_MAX 4096

typedef enum {
    RC_HTTP_OK = 0,
    RC_HTTP_UNREACHABLE, /* not connected: the request was never sent */
    RC_HTTP_TOO_LATE,    /* connected after send_by_ms: the request was never sent */
    RC_HTTP_NO_REPLY,    /* sent, at least in part, but no whole reply: it may have been acted on */
} rc_http_result_t;

typedef struct {
    const char *host;
    uint16_t port;
    const char *method;
    const char *path;
    const char *headers; /* extra header lines, each ending in \r\n; may be "" */
    const char *body;    /* NULL: none */
    int64_t send_by_ms;  /* don't start sending after this (rc_http_now_ms); 0: no limit */
    uint32_t *addr;     /* may be NULL. The IPv4 address host was last found at, or 0: tried before
                           looking the name up, and updated, so a lookup rarely delays a request */
} rc_http_request_t;

typedef struct {
    int status;
    char body[RC_HTTP_BODY_MAX + 1];
} rc_http_response_t;

int64_t rc_http_now_ms(void); /* monotonic */
rc_http_result_t rc_http_request(const rc_http_request_t *req, rc_http_response_t *resp);

/* A whole HTTP/1.1 reply in raw[0..len), as status and body. eof: the connection has
 * closed, so no more is coming. 1: parsed; 0: more is needed; -1: not valid. Changes raw. */
int rc_http_parse(char *raw, size_t len, int eof, rc_http_response_t *resp);

#ifdef __cplusplus
}
#endif
