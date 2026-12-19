/* The remote's own client as a command, for trying it against a simulator or a controller:
 *   rc_remote HOST[:PORT] [status|open|close|stop]...
 * The access code comes from RC_REMOTE_CODE, so it stays out of the shell history. Several
 * commands share one client, as on the remote; "pause" waits for a line on stdin. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rc_client.h"

static const char *const RESULTS[] = {"ok", "unreachable", "no-reply", "too-late", "key-rejected", "unsupported", "refused", "bad-reply"};

int main(int argc, char **argv)
{
    const char *code = getenv("RC_REMOTE_CODE");
    char host[RC_HOST_MAX + 1];
    uint16_t port;
    rc_key_t key;
    if (argc < 2 || !code) {
        fprintf(stderr, "usage: RC_REMOTE_CODE=rc1-... rc_remote HOST[:PORT] [status|open|close|stop]...\n");
        return 2;
    }
    if (!rc_parse_host(argv[1], host, &port) || !rc_parse_code(code, &key)) {
        fprintf(stderr, "That isn't an address, or RC_REMOTE_CODE isn't an access code.\n");
        return 2;
    }
    static rc_client_t c;
    rc_client_init(&c, host, port, &key, NULL, NULL);
    rc_result_t r = RC_OK;
    for (int i = 2; i < argc || i == 2; i++) {
        const char *what = i < argc ? argv[i] : "status";
        if (strcmp(what, "pause") == 0) {
            printf("paused\n");
            fflush(stdout);
            if (getchar() == EOF) {
                return 2;
            }
            continue;
        }
        if (strcmp(what, "status") == 0) {
            rc_status_t s;
            r = rc_client_status(&c, &s);
            if (r == RC_OK) {
                printf("status ok %s %d %s \"%s\"\n", rc_door_state_name(s.state), s.position, s.enabled ? "enabled" : "disabled", s.name);
            }
        } else {
            rc_door_cmd_t cmd = strcmp(what, "open") == 0 ? RC_CMD_OPEN : strcmp(what, "close") == 0 ? RC_CMD_CLOSE : RC_CMD_STOP;
            r = rc_client_door(&c, cmd, rc_http_now_ms() + 3000);
            if (r == RC_OK) {
                printf("%s ok\n", what);
            }
        }
        if (r != RC_OK) {
            printf("%s %s %s\n", what, RESULTS[r], c.error);
        }
        fflush(stdout);
    }
    return r == RC_OK ? 0 : 1;
}
