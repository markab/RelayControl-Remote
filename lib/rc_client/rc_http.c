#include "rc_http.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define CONNECT_MS 3000
#define REPLY_MS 5000
#define RAW_MAX (RC_HTTP_BODY_MAX + 2048)

int64_t rc_http_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int wait_for(int fd, short events, int64_t until)
{
    for (;;) {
        int64_t left = until - rc_http_now_ms();
        if (left <= 0) {
            return 0;
        }
        struct pollfd p = {.fd = fd, .events = events};
        int n = poll(&p, 1, (int)left);
        if (n > 0) {
            return 1;
        }
        if (n < 0 && errno != EINTR) {
            return 0;
        }
    }
}

static int connect_to(const struct sockaddr_in *to)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    int err = 0;
    socklen_t n = sizeof(err);
    if (connect(fd, (const struct sockaddr *)to, sizeof(*to)) != 0 &&
        (errno != EINPROGRESS || !wait_for(fd, POLLOUT, rc_http_now_ms() + CONNECT_MS) ||
         getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &n) != 0 || err != 0)) {
        close(fd);
        return -1;
    }
    return fd;
}

static int dial(const rc_http_request_t *req)
{
    struct sockaddr_in to;
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = htons(req->port);
    uint32_t tried = req->addr ? *req->addr : 0;
    if (tried) {
        to.sin_addr.s_addr = tried;
        int fd = connect_to(&to);
        if (fd >= 0) {
            return fd;
        }
        *req->addr = 0;
    }
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *ai = NULL;
    if (getaddrinfo(req->host, NULL, &hints, &ai) != 0 || !ai) {
        return -1;
    }
    to.sin_addr = ((const struct sockaddr_in *)ai->ai_addr)->sin_addr;
    freeaddrinfo(ai);
    if (to.sin_addr.s_addr == tried) {
        return -1; /* it hasn't moved: it just isn't answering */
    }
    int fd = connect_to(&to);
    if (fd >= 0 && req->addr) {
        *req->addr = to.sin_addr.s_addr;
    }
    return fd;
}

static int send_all(int fd, const char *p, size_t n, int64_t until)
{
    int flags = 0;
#ifdef MSG_NOSIGNAL
    flags = MSG_NOSIGNAL;
#endif
    while (n) {
        ssize_t w = send(fd, p, n, flags);
        if (w > 0) {
            p += w;
            n -= (size_t)w;
        } else if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            if (!wait_for(fd, POLLOUT, until)) {
                return 0;
            }
        } else {
            return 0;
        }
    }
    return 1;
}

/* Undoes chunked encoding in place. Length, -1 if invalid, -2 if more is needed. */
static long unchunk(char *p, size_t len)
{
    size_t in = 0, out = 0;
    for (;;) {
        size_t size = 0, digits = 0;
        for (; in < len; in++, digits++) {
            char c = p[in];
            int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (v < 0) {
                break;
            }
            size = size * 16 + (size_t)v;
            if (size > RC_HTTP_BODY_MAX) {
                return -1;
            }
        }
        while (in < len && p[in] != '\n') { /* chunk extensions, and the \r */
            in++;
        }
        if (in >= len) {
            return -2;
        }
        if (!digits) {
            return -1;
        }
        in++;
        if (size == 0) {
            return (long)out;
        }
        if (len - in < size + 2) {
            return -2;
        }
        memmove(p + out, p + in, size);
        out += size;
        in += size;
        if (p[in] != '\r' || p[in + 1] != '\n') {
            return -1;
        }
        in += 2;
    }
}

static const char *header(const char *head, const char *end, const char *name)
{
    size_t n = strlen(name);
    for (const char *p = head; p < end;) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        if (!nl) {
            break;
        }
        if ((size_t)(nl - p) > n && strncasecmp(p, name, n) == 0 && p[n] == ':') {
            p += n + 1;
            return p + strspn(p, " \t");
        }
        p = nl + 1;
    }
    return NULL;
}

int rc_http_parse(char *raw, size_t len, int eof, rc_http_response_t *resp)
{
    raw[len] = '\0';
    char *end = strstr(raw, "\r\n\r\n");
    if (!end) {
        return eof ? -1 : 0;
    }
    int status;
    if (sscanf(raw, "HTTP/1.%*1[01] %3d", &status) != 1 || status < 100) {
        return -1;
    }
    char *body = end + 4;
    size_t have = len - (size_t)(body - raw);
    const char *te = header(raw, end + 2, "Transfer-Encoding");
    const char *cl = header(raw, end + 2, "Content-Length");
    if (te) {
        if (strncasecmp(te, "chunked", 7) != 0) {
            return -1;
        }
        long n = unchunk(body, have);
        if (n < 0) {
            return n == -2 && !eof ? 0 : -1;
        }
        have = (size_t)n;
    } else if (cl) {
        unsigned long n = strtoul(cl, NULL, 10);
        if (n > RC_HTTP_BODY_MAX) {
            return -1;
        }
        if (have < n) {
            return eof ? -1 : 0;
        }
        have = n;
    } else if (!eof) {
        return 0;
    }
    if (have > RC_HTTP_BODY_MAX) {
        return -1;
    }
    resp->status = status;
    memcpy(resp->body, body, have);
    resp->body[have] = '\0';
    return 1;
}

rc_http_result_t rc_http_request(const rc_http_request_t *req, rc_http_response_t *resp)
{
    resp->status = 0;
    resp->body[0] = '\0';
    size_t body_len = req->body ? strlen(req->body) : 0;
    char out[1024];
    int n = snprintf(out, sizeof(out), "%s %s HTTP/1.1\r\nHost: %s:%u\r\nConnection: close\r\n%s", req->method,
                     req->path, req->host, req->port, req->headers);
    if (n > 0 && (size_t)n < sizeof(out)) {
        n += req->body ? snprintf(out + n, sizeof(out) - (size_t)n,
                                  "Content-Type: application/json\r\nContent-Length: %u\r\n\r\n%s",
                                  (unsigned)body_len, req->body)
                       : snprintf(out + n, sizeof(out) - (size_t)n, "\r\n");
    }
    if (n <= 0 || (size_t)n >= sizeof(out)) {
        return RC_HTTP_UNREACHABLE;
    }
    char *raw = malloc(RAW_MAX + 1);
    if (!raw) {
        return RC_HTTP_UNREACHABLE;
    }
    int fd = dial(req);
    if (fd < 0) {
        free(raw);
        return RC_HTTP_UNREACHABLE;
    }
    rc_http_result_t result = RC_HTTP_NO_REPLY;
    int64_t until = rc_http_now_ms() + REPLY_MS;
    if (req->send_by_ms && rc_http_now_ms() > req->send_by_ms) {
        result = RC_HTTP_TOO_LATE;
    } else if (send_all(fd, out, (size_t)n, until)) {
        size_t len = 0;
        int parsed = 0;
        while (!parsed && len < RAW_MAX && wait_for(fd, POLLIN, until)) {
            ssize_t r = recv(fd, raw + len, RAW_MAX - len, 0);
            if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                continue;
            }
            if (r > 0) {
                len += (size_t)r;
            }
            /* Parsing undoes chunks in place, so only parse a chunked reply once it's whole:
             * rc_http_parse is given a copy until then. */
            char *copy = malloc(len + 1);
            if (!copy) {
                break;
            }
            memcpy(copy, raw, len);
            parsed = rc_http_parse(copy, len, r <= 0, resp);
            free(copy);
            if (r <= 0) {
                break;
            }
        }
        if (parsed == 1) {
            result = RC_HTTP_OK;
        }
    }
    close(fd);
    free(raw);
    return result;
}
