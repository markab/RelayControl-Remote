/* A RelayControl controller, as a remote sees it: RelayControl docs/API.md "Remotes", and
 * a port of its tools/remote_client.py.
 *
 * Each request is signed with the access key's secret over the controller's nonce and a
 * rising sequence number. One client per controller, used from one task at a time: the
 * controller accepts a key's numbers only in order. Nothing here knows about the screen. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "rc_http.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RC_HOST_MAX 63
#define RC_NAME_MAX 64
#define RC_CODE_LEN 77 /* rc1-<8 hex>-<64 hex> */

typedef enum {
    RC_OK = 0,
    RC_UNREACHABLE,  /* the controller didn't answer; nothing was sent to it */
    RC_NO_REPLY,     /* sent, but no answer: a door command may have been acted on */
    RC_TOO_LATE,     /* a door command not sent in time, so not sent at all */
    RC_KEY_REJECTED, /* unknown or removed key */
    RC_UNSUPPORTED,  /* it has no remote access: not a RelayControl, or older than 0.1.3 */
    RC_REFUSED,      /* understood and refused: see rc_client_t.error */
    RC_BAD_REPLY,    /* answered with something that makes no sense */
} rc_result_t;

typedef enum { RC_DOOR_CLOSED = 0, RC_DOOR_OPENING, RC_DOOR_OPEN, RC_DOOR_CLOSING, RC_DOOR_STOPPED } rc_door_state_t;
typedef enum { RC_CMD_OPEN = 0, RC_CMD_CLOSE, RC_CMD_STOP } rc_door_cmd_t;

typedef struct {
    char name[RC_NAME_MAX + 1];
    char version[24];
    bool enabled; /* the controller has a door set up */
    rc_door_state_t state;
    int position; /* percent open */
    bool obstruction;
} rc_status_t;

typedef struct {
    char id[9];
    uint8_t secret[32];
} rc_key_t;

typedef rc_http_result_t (*rc_transport_t)(void *ctx, const rc_http_request_t *req, rc_http_response_t *resp);

typedef struct {
    char host[RC_HOST_MAX + 1];
    uint16_t port;
    uint32_t addr; /* where host was last found, 0 if it needs looking up */
    rc_key_t key;
    rc_transport_t transport;
    void *transport_ctx;
    char nonce[65]; /* empty: say hello first */
    uint32_t seq;   /* the last number used */
    char error[96]; /* the controller's words for the last refusal */
    rc_http_response_t resp;
} rc_client_t;

/* An access code, spaces around it ignored. False if it isn't one. */
bool rc_parse_code(const char *code, rc_key_t *key);
/* "192.168.1.50", "garage.lan:8081", or the same pasted as "http://.../". */
bool rc_parse_host(const char *text, char host[RC_HOST_MAX + 1], uint16_t *port);

/* transport NULL: rc_http_request. */
void rc_client_init(rc_client_t *c, const char *host, uint16_t port, const rc_key_t *key, rc_transport_t transport,
                    void *ctx);
rc_result_t rc_client_status(rc_client_t *c, rc_status_t *out);
/* send_by_ms (rc_http_now_ms): past this the command isn't sent, so a door can't start
 * moving long after the button was let go. A command is repeated only after a 401, when
 * the controller has certainly not acted on it; never after RC_NO_REPLY. */
rc_result_t rc_client_door(rc_client_t *c, rc_door_cmd_t cmd, int64_t send_by_ms);

const char *rc_door_state_name(rc_door_state_t s);

#ifdef __cplusplus
}
#endif
