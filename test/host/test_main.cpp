// Host tests: signing, the client's rules, HTTP parsing, the hold timer and the door page.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <string>
#include <vector>

#include "auto_off.h"
#include "cJSON.h"
#include "clicks.h"
#include "door_view.h"
#include "hold.h"
#include "rc_client.h"
#include "rc_update.h"
#include "remote_name.h"
extern "C" {
#include "rc_sha256.h"
}

static int checks, failures;
#define CHECK(x) (checks++, (x) ? (void)0 : (void)(failures++, printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x)))

static std::string hex(const uint8_t *p, size_t n) {
    std::string s;
    char b[3];
    for (size_t i = 0; i < n; i++) { snprintf(b, sizeof(b), "%02x", p[i]); s += b; }
    return s;
}
static std::string hmac(const std::string &key, const std::string &msg) {
    rc_hmac_t m;
    uint8_t d[32];
    rc_hmac_init(&m, (const uint8_t *)key.data(), key.size());
    rc_hmac_update(&m, msg.data(), msg.size());
    rc_hmac_final(&m, d);
    return hex(d, 32);
}

static void test_hmac() {
    // SHA-256: FIPS 180-4 examples. HMAC: RFC 4231 cases 1, 2, 3, 6 and 7.
    rc_sha256_t s;
    uint8_t d[32];
    rc_sha256_init(&s);
    rc_sha256_update(&s, "abc", 3);
    rc_sha256_final(&s, d);
    CHECK(hex(d, 32) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    rc_sha256_init(&s);
    std::string a(1000000, 'a');
    rc_sha256_update(&s, a.data(), a.size());
    rc_sha256_final(&s, d);
    CHECK(hex(d, 32) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    CHECK(hmac(std::string(20, '\x0b'), "Hi There") == "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    CHECK(hmac("Jefe", "what do ya want for nothing?") == "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    CHECK(hmac(std::string(20, '\xaa'), std::string(50, '\xdd')) == "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe");
    CHECK(hmac(std::string(131, '\xaa'), "Test Using Larger Than Block-Size Key - Hash Key First") ==
          "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
    CHECK(hmac(std::string(131, '\xaa'), "This is a test using a larger than block-size key and a larger than block-size data. "
                                         "The key needs to be hashed before being used by the HMAC algorithm.") ==
          "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2");
}

static const std::string SECRET = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";
static const std::string CODE = "rc1-0123abcd-" + SECRET;

static void test_parse() {
    rc_key_t k;
    CHECK(rc_parse_code(CODE.c_str(), &k) && !strcmp(k.id, "0123abcd") && hex(k.secret, 32) == SECRET);
    CHECK(rc_parse_code(("  " + CODE + "\r\n").c_str(), &k));
    CHECK(!rc_parse_code("", &k));
    CHECK(!rc_parse_code("rc1-", &k));
    CHECK(!rc_parse_code((CODE + "0").c_str(), &k));
    CHECK(!rc_parse_code(CODE.substr(0, 76).c_str(), &k));
    CHECK(!rc_parse_code(("rc2" + CODE.substr(3)).c_str(), &k));
    CHECK(!rc_parse_code((CODE + " x").c_str(), &k));
    std::string bad = CODE;
    bad[40] = 'g';
    CHECK(!rc_parse_code(bad.c_str(), &k));

    char h[RC_HOST_MAX + 1];
    uint16_t p;
    CHECK(rc_parse_host("192.168.1.50", h, &p) && !strcmp(h, "192.168.1.50") && p == 80);
    CHECK(rc_parse_host(" http://garage.lan:8081/ ", h, &p) && !strcmp(h, "garage.lan") && p == 8081);
    for (const char *s : {"", "http://", "a b", "host:", "host:0", "host:65536", "host:123456", "https://x", "host/path", "x\r\nY: z", "-x"})
        CHECK(!rc_parse_host(s, h, &p));
    CHECK(!rc_parse_host(std::string(64, 'a').c_str(), h, &p));
    CHECK(rc_parse_host(std::string(63, 'a').c_str(), h, &p));
}

// A controller with the rules of RelayControl's web_remote.c, and faults to order.
struct Fake {
    std::string nonce = std::string(32, 'a');
    uint32_t seq = 0;
    bool keyKnown = true;
    int hellos = 0, doors = 0, statuses = 0, requests = 0;
    std::string lastCmd;
    std::vector<rc_http_result_t> faults;   // for the next requests, in turn; RC_HTTP_OK: none
    int forceStatus = 0;
    std::string forceBody;
    int64_t sendBy = -1;
};
static std::string header(const std::string &h, const std::string &name) {
    size_t i = h.find(name + ": ");
    if (i == std::string::npos) return "";
    i += name.size() + 2;
    return h.substr(i, h.find("\r\n", i) - i);
}
static void reply(rc_http_response_t *r, int status, const std::string &body) {
    r->status = status;
    snprintf(r->body, sizeof(r->body), "%s", body.c_str());
}
static rc_http_result_t fake_transport(void *ctx, const rc_http_request_t *q, rc_http_response_t *r) {
    Fake &f = *(Fake *)ctx;
    f.requests++;
    rc_http_result_t fault = RC_HTTP_OK;
    if (!f.faults.empty()) { fault = f.faults.front(); f.faults.erase(f.faults.begin()); }
    if (fault == RC_HTTP_UNREACHABLE || fault == RC_HTTP_TOO_LATE) return fault;
    std::string path = q->path, body = q->body ? q->body : "";
    if (f.forceStatus) { reply(r, f.forceStatus, f.forceBody); return RC_HTTP_OK; }
    if (path == "/api/remote/hello") {
        f.hellos++;
        CHECK(body == "{\"key\":\"0123abcd\"}");
        if (!f.keyKnown) reply(r, 401, "{\"error\":\"Unknown remote key\"}");
        else reply(r, 200, "{\"nonce\":\"" + f.nonce + "\",\"seq\":" + std::to_string(f.seq) + ",\"name\":\"Left\"}");
        return fault;
    }
    std::string h = q->headers, seqText = header(h, "X-RC-Seq");
    std::string key(32, '\0');
    for (int i = 0; i < 32; i++) key[i] = (char)i;
    std::string want = hmac(key, f.nonce + "\n" + seqText + "\n" + q->method + "\n" + path + "\n" + body);
    unsigned long seq = strtoul(seqText.c_str(), nullptr, 10);
    if (!f.keyKnown || header(h, "X-RC-Key") != "0123abcd" || header(h, "X-RC-Sig") != want || seq <= f.seq) {
        reply(r, 401, "{\"error\":\"no\"}");
        return fault;
    }
    f.seq = (uint32_t)seq;
    if (path == "/api/remote/door") {
        f.doors++;
        f.sendBy = q->send_by_ms;
        f.lastCmd = body;
        reply(r, 200, "{}");
    } else {
        f.statuses++;
        reply(r, 200, "{\"name\":\"Left\",\"version\":\"0.1.3\",\"door\":{\"enabled\":true,\"state\":\"opening\",\"position\":42,\"obstruction\":false}}");
    }
    return fault;
}
static rc_client_t make(Fake &f) {
    rc_key_t k;
    rc_parse_code(CODE.c_str(), &k);
    rc_client_t c;
    rc_client_init(&c, "h", 80, &k, fake_transport, &f);
    return c;
}

static void test_client() {
    rc_status_t s;
    {
        Fake f;
        f.seq = 7;   // carries on from what the controller last accepted
        rc_client_t c = make(f);
        CHECK(rc_client_status(&c, &s) == RC_OK);
        CHECK(s.state == RC_DOOR_OPENING && s.position == 42 && s.enabled && !strcmp(s.name, "Left") && !strcmp(s.version, "0.1.3"));
        CHECK(f.seq == 8 && f.hellos == 1);
        CHECK(rc_client_door(&c, RC_CMD_OPEN, 123) == RC_OK && f.lastCmd == "{\"cmd\":\"open\"}" && f.sendBy == 123);
        CHECK(rc_client_door(&c, RC_CMD_CLOSE, 0) == RC_OK && f.lastCmd == "{\"cmd\":\"close\"}");
        CHECK(rc_client_door(&c, RC_CMD_STOP, 0) == RC_OK && f.lastCmd == "{\"cmd\":\"stop\"}");
        CHECK(f.seq == 11 && f.hellos == 1);
        // The controller restarts: one new hello, one retry, and the door told once.
        f.nonce = std::string(32, 'b');
        f.seq = 0;
        f.doors = 0;
        CHECK(rc_client_door(&c, RC_CMD_OPEN, 0) == RC_OK && f.doors == 1 && f.hellos == 2 && f.seq == 1);
        // The key is removed: hello says so, and nothing loops.
        f.keyKnown = false;
        f.requests = 0;
        CHECK(rc_client_status(&c, &s) == RC_KEY_REJECTED && f.requests == 2);
        f.keyKnown = true;
        CHECK(rc_client_status(&c, &s) == RC_OK);
    }
    {   // The reply to a door command is lost: it was acted on, so it must not be sent again.
        Fake f;
        rc_client_t c = make(f);
        CHECK(rc_client_status(&c, &s) == RC_OK);
        f.faults = {RC_HTTP_NO_REPLY};
        CHECK(rc_client_door(&c, RC_CMD_OPEN, 0) == RC_NO_REPLY && f.doors == 1);
        CHECK(rc_client_status(&c, &s) == RC_OK && f.doors == 1);   // and the numbers still rise
    }
    {
        Fake f;
        rc_client_t c = make(f);
        f.faults = {RC_HTTP_UNREACHABLE};
        CHECK(rc_client_door(&c, RC_CMD_OPEN, 0) == RC_UNREACHABLE && f.doors == 0);
        f.faults = {RC_HTTP_OK, RC_HTTP_TOO_LATE};
        CHECK(rc_client_door(&c, RC_CMD_OPEN, 1) == RC_TOO_LATE && f.doors == 0);
        f.faults = {RC_HTTP_NO_REPLY};
        CHECK(rc_client_status(&c, &s) == RC_UNREACHABLE);
    }
    {   // Always 401: hello, try, hello, try, stop.
        Fake f;
        rc_client_t c = make(f);
        c.key.secret[0] ^= 1;
        CHECK(rc_client_door(&c, RC_CMD_OPEN, 0) == RC_KEY_REJECTED && f.requests == 4 && f.doors == 0);
    }
    for (auto &t : std::vector<std::pair<int, std::string>>{{404, "Not found"}, {405, ""}}) {
        Fake f;
        rc_client_t c = make(f);
        f.forceStatus = t.first;
        f.forceBody = t.second;
        CHECK(rc_client_status(&c, &s) == RC_UNSUPPORTED);
    }
    {
        Fake f;
        rc_client_t c = make(f);
        CHECK(rc_client_status(&c, &s) == RC_OK);
        f.forceStatus = 409;
        f.forceBody = "{\"error\":\"No door is configured\"}";
        CHECK(rc_client_door(&c, RC_CMD_OPEN, 0) == RC_REFUSED && !strcmp(c.error, "No door is configured"));
        f.forceStatus = 200;
        for (const char *b : {"", "[]", "{", "{\"door\":{}}", "{\"door\":{\"state\":\"ajar\"}}", "{\"door\":{\"state\":5}}"}) {
            f.forceBody = b;
            CHECK(rc_client_status(&c, &s) == RC_BAD_REPLY);
        }
        f.forceBody = "{\"door\":{\"state\":\"open\",\"position\":900}}";
        CHECK(rc_client_status(&c, &s) == RC_OK && s.position == 100 && !s.enabled && s.name[0] == '\0');
        for (const char *b : {"{}", "{\"nonce\":\"short\",\"seq\":0}", "{\"nonce\":\"aaaaaaaaaaaaaaaa\\naaaa\",\"seq\":0}",
                              "{\"nonce\":\"aaaaaaaaaaaaaaaa\",\"seq\":-1}", "{\"nonce\":\"aaaaaaaaaaaaaaaa\",\"seq\":1.5}",
                              "{\"nonce\":\"aaaaaaaaaaaaaaaa\",\"seq\":4294967295}"}) {
            f.forceBody = b;
            c.nonce[0] = '\0';
            CHECK(rc_client_status(&c, &s) == RC_BAD_REPLY);
        }
    }
}

static int parse(const std::string &raw, bool eof, rc_http_response_t *r) {
    std::vector<char> b(raw.begin(), raw.end());
    b.push_back(0);
    return rc_http_parse(b.data(), raw.size(), eof, r);
}

static void test_http_parse() {
    static rc_http_response_t r;
    std::string len = "HTTP/1.1 200 OK\r\ncontent-length: 5\r\n\r\nhello";
    for (size_t i = 0; i < len.size(); i++) CHECK(parse(len.substr(0, i), false, &r) == 0 && parse(len.substr(0, i), true, &r) == -1);
    CHECK(parse(len, false, &r) == 1 && r.status == 200 && !strcmp(r.body, "hello"));
    std::string ch = "HTTP/1.1 401 Unauthorized\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nhel\r\nA;x=1\r\nlo world!!\r\n0\r\n\r\n";
    for (size_t i = 0; i < ch.size() - 2; i++) CHECK(parse(ch.substr(0, i), false, &r) == 0);
    CHECK(parse(ch, false, &r) == 1 && r.status == 401 && !strcmp(r.body, "hello world!!"));
    CHECK(parse("HTTP/1.1 200 OK\r\n\r\nto the end", false, &r) == 0);
    CHECK(parse("HTTP/1.1 200 OK\r\n\r\nto the end", true, &r) == 1 && !strcmp(r.body, "to the end"));
    CHECK(parse("HTTP/1.1 200 OK\r\nContent-Length: 99999\r\n\r\n", false, &r) == -1);
    CHECK(parse("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nFFFFFFFFFFFFFFFF\r\n", false, &r) == -1);
    CHECK(parse("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n", false, &r) == -1);
    CHECK(parse("SSH-2.0-x\r\n\r\n", false, &r) == -1);
}

// A real socket server that takes one connection, for what the fake can't show.
struct Server { int fd; uint16_t port; const char *answer; std::string got; pthread_t t; };
static void *serve(void *arg) {
    Server &s = *(Server *)arg;
    int c = accept(s.fd, nullptr, nullptr);
    char b[2048];
    ssize_t n = recv(c, b, sizeof(b), 0);
    if (n > 0) s.got.assign(b, (size_t)n);
    if (s.answer) send(c, s.answer, strlen(s.answer), 0);
    close(c);
    return nullptr;
}
static void listen_on(Server &s) {
    s.fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t n = sizeof(a);
    bind(s.fd, (sockaddr *)&a, n);
    listen(s.fd, 1);
    getsockname(s.fd, (sockaddr *)&a, &n);
    s.port = ntohs(a.sin_port);
}
static void test_http_socket() {
    static rc_http_response_t r;
    rc_http_request_t q = {"127.0.0.1", 0, "POST", "/p", "X-A: 1\r\n", "{}", 0, nullptr};
    Server s = {};
    s.answer = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok";
    listen_on(s);
    q.port = s.port;
    pthread_create(&s.t, nullptr, serve, &s);
    CHECK(rc_http_request(&q, &r) == RC_HTTP_OK && !strcmp(r.body, "ok"));
    pthread_join(s.t, nullptr);
    CHECK(s.got == "POST /p HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(s.port) +
                       "\r\nConnection: close\r\nX-A: 1\r\nContent-Type: application/json\r\nContent-Length: 2\r\n\r\n{}");
    // By name: the address found is kept and tried first; a stale one is replaced.
    uint32_t addr = 0;
    q.addr = &addr;
    q.host = "localhost";
    pthread_create(&s.t, nullptr, serve, &s);
    CHECK(rc_http_request(&q, &r) == RC_HTTP_OK && addr == htonl(INADDR_LOOPBACK));
    pthread_join(s.t, nullptr);
    q.host = "no-such-name.invalid";
    pthread_create(&s.t, nullptr, serve, &s);
    CHECK(rc_http_request(&q, &r) == RC_HTTP_OK);
    pthread_join(s.t, nullptr);
    q.host = "localhost";
    addr = htonl(0xE0000001);   // nothing can connect to a multicast address
    pthread_create(&s.t, nullptr, serve, &s);
    CHECK(rc_http_request(&q, &r) == RC_HTTP_OK && addr == htonl(INADDR_LOOPBACK));
    pthread_join(s.t, nullptr);
    q.host = "127.0.0.1";
    s.answer = nullptr;   // takes the request, then hangs up
    pthread_create(&s.t, nullptr, serve, &s);
    CHECK(rc_http_request(&q, &r) == RC_HTTP_NO_REPLY);
    pthread_join(s.t, nullptr);
    s.got = "";           // too late: it connects, but not a byte is sent
    q.send_by_ms = rc_http_now_ms() - 1;
    pthread_create(&s.t, nullptr, serve, &s);
    CHECK(rc_http_request(&q, &r) == RC_HTTP_TOO_LATE);
    pthread_join(s.t, nullptr);
    CHECK(s.got.empty());
    close(s.fd);
    q.send_by_ms = 0;
    CHECK(rc_http_request(&q, &r) == RC_HTTP_UNREACHABLE && addr == 0);
}

static void test_hold() {
    Hold h;
    uint32_t t = UINT32_MAX - 300;   // across millis() wrapping round
    h.press(t);
    int fired = 0;
    uint32_t took = 0;
    for (int i = 0; i < 100 && !fired; i++) { t += 20; took += 20; fired += h.still_down(t); }
    CHECK(fired == 1 && took == Hold::NEED_MS);
    CHECK(!h.still_down(t + 5000));  // once per press
    h.press(t);
    h.still_down(t + 20);
    CHECK(!h.still_down(t + 5000));  // the loop stalled: the gap doesn't count
    CHECK(h.percent() == 8);
    h.cancel();
    CHECK(h.percent() == 0 && !h.still_down(t + 5020));
    CHECK(!Hold().still_down(5000));
}

static void test_auto_off() {
    AutoOff a;
    uint32_t t = UINT32_MAX - 60000;   // across millis() wrapping round
    a.lastUse = t - 1000;
    a.used(t);
    a.used(t - 500);                   // an older time doesn't undo a newer one
    CHECK(!a.due(t + 5 * 60000 - 1, 5) && a.due(t + 5 * 60000, 5));
    CHECK(!a.due(t + 240 * 60000 - 1, 240) && a.due(t + 240 * 60000, 240));
    CHECK(!a.due(t + 1000 * 60000, 0));   // never
    a.used(t + 4 * 60000);
    CHECK(!a.due(t + 5 * 60000, 5));
}

static void test_remote_name() {
    auto is = [](const char *typed, const char *shown) {
        char out[REMOTE_NAME_MAX + 1];
        memset(out, 'x', sizeof(out));
        remote_name_clean(typed, out);
        return !strcmp(out, shown);
    };
    CHECK(is("Colin's", "Colin's") && is("", "") && is("   ", ""));
    CHECK(is("Colin\xE2\x80\x99s", "Colin's"));                    // a phone's apostrophe
    CHECK(is("  The \t  Smiths' ", "The Smiths'"));
    CHECK(is("Zo\xC3\xAB's", "Zoe's") && is("\xC3\x89mile's", "Emile's") && is("\xC3\xBF\xC3\x80", "yA"));
    CHECK(is("\xF0\x9F\x9A\x97 Car", "Car"));                      // no emoji in the fonts
    CHECK(is("abcdefghijklmnopqrstuvwxyz", "abcdefghijklmnopqrst"));
    CHECK(is("abcdefghijklmnopqrs tu", "abcdefghijklmnopqrs"));
    CHECK(is("a\xC3", "a") && is("a\xE2\x80", "a") && is("a\xE2", "a") && is("\x80z", "z"));   // cut short
}

static void test_update() {
    const std::string SHA(64, 'a'), SIG = "3006020101020101";
    auto manifest = [&](const std::string &version, const std::string &board, const std::string &ota) {
        return "{\"version\":" + version + ",\"board\":" + board + ",\"builds\":[],\"ota\":{" + ota + "}}";
    };
    auto ota = [&](const std::string &path, const std::string &size, const std::string &sha, const std::string &sig) {
        return "\"path\":\"" + path + "\",\"size\":" + size + ",\"sha256\":\"" + sha + "\",\"signature\":\"" + sig + "\"";
    };
    const std::string V = "\"0.2.0\"", B = "\"amoled-175c\"", GOOD = ota("firmware.bin", "1234", SHA, SIG);
    rc_update_manifest_t m;
    char err[64];
    CHECK(rc_update_parse(manifest(V, B, GOOD).c_str(), &m, err, sizeof(err)));
    CHECK(!strcmp(m.version, "0.2.0") && !strcmp(m.path, "firmware.bin") && m.size == 1234 && m.sig_len == 8 && m.sig[7] == 1);
    char text[256];
    size_t n = rc_update_message(&m, text, sizeof(text));
    CHECK(std::string(text, n) == "relaycontrol-remote update 1\namoled-175c\n0.2.0\n1234\n" + SHA + "\n");
    CHECK(rc_update_message(&m, text, 40) == 0);
    auto refused = [&](const std::string &s, const char *why) { return !rc_update_parse(s.c_str(), &m, err, sizeof(err)) && strstr(err, why); };
    CHECK(refused("", "Unexpected") && refused("<html>", "Unexpected") && refused("[]", "Unexpected"));
    CHECK(refused(manifest(V, "\"esp32s3-relay-6ch\"", GOOD), "another device") && refused("{}", "another device"));
    for (const char *v : {"null", "2", "\"\"", "\"0.2\"", "\"0.2.0-dev\"", "\"0.2.0.1\"", "\"v0.2.0\"", "\"0.2.0\\n1\"", "\"999999.0.0\""})
        CHECK(refused(manifest(v, B, GOOD), "incomplete"));
    for (const char *p : {"", "../x.bin", "/x.bin", "a/b.bin", "http://x/", ".hidden", "a b", "a?b"})
        CHECK(refused(manifest(V, B, ota(p, "1234", SHA, SIG)), "incomplete"));
    for (const char *z : {"0", "-1", "1.5", "99999999999", "\"1\"", "null"})
        CHECK(refused(manifest(V, B, ota("f.bin", z, SHA, SIG)), "incomplete"));
    CHECK(refused(manifest(V, B, ota("f.bin", "1", SHA.substr(2), SIG)), "incomplete"));
    CHECK(refused(manifest(V, B, ota("f.bin", "1", "G" + SHA.substr(1), SIG)), "incomplete"));
    for (const std::string &g : {std::string(), std::string("abc"), std::string("zz"), std::string(162, 'a')})
        CHECK(refused(manifest(V, B, ota("f.bin", "1", SHA, g)), "signed"));

    CHECK(rc_update_is_newer("0.10.0", "0.9.0") && !rc_update_is_newer("0.9.0", "0.10.0") && !rc_update_is_newer("0.2.0", "0.2.0"));
    CHECK(rc_update_is_newer("1.0.0", "0.99.99") && !rc_update_is_newer("0.1.9", "0.2.0-dev.abc"));
    CHECK(rc_update_is_newer("0.2.0", "0.2.0-dev.abc") && !rc_update_is_newer("0.2.0-dev.abc", "0.2.0"));
    CHECK(rc_update_is_newer("0.1.0", "d078d5a") && !rc_update_is_newer("junk", "0.1.0"));
}

static void test_clicks() {
    Clicks c;
    uint32_t t = UINT32_MAX - 200;
    CHECK(c.take(t, false) == 0);
    c.click(t);
    CHECK(c.take(t + 399, false) == 0 && c.take(t + 400, true) == 0);   // pressed again: wait
    CHECK(c.take(t + 400, false) == 1 && c.take(t + 900, false) == 0);
    c.click(t);
    c.click(t + 250);
    CHECK(c.take(t + 250, false) == 2 && c.take(t + 900, false) == 0);
    c.click(t);
    c.cancel();
    CHECK(c.take(t + 900, false) == 0);
}

static DoorSnapshot snap(DoorLink link, rc_door_state_t st, int pos, uint32_t age = 0) {
    DoorSnapshot s = {};
    s.link = link;
    s.known = true;
    s.status.enabled = true;
    s.status.state = st;
    s.status.position = pos;
    s.ageMs = age;
    return s;
}
static int buttons(const DoorSnapshot &s) { DoorView v = door_view(s); return v.canOpen | v.canClose << 1 | v.canStop << 2; }

static void test_view() {
    CHECK(buttons(snap(LINK_OK, RC_DOOR_CLOSED, 0)) == 1);
    CHECK(buttons(snap(LINK_OK, RC_DOOR_OPEN, 100)) == 2);
    CHECK(buttons(snap(LINK_OK, RC_DOOR_OPENING, 10)) == 4);
    CHECK(buttons(snap(LINK_OK, RC_DOOR_CLOSING, 10)) == 4);
    CHECK(buttons(snap(LINK_OK, RC_DOOR_STOPPED, 10)) == 3);
    CHECK(!strcmp(door_view(snap(LINK_OK, RC_DOOR_OPENING, 42)).detail, ""));   // the picture shows how far
    // Never offer to open or close, or show a position, on an old answer.
    for (int l = LINK_NOT_SET_UP; l <= LINK_ERROR; l++)
        for (int st = 0; st < 5; st++) {
            DoorSnapshot s = snap((DoorLink)l, (rc_door_state_t)st, 50, l == LINK_OK ? DOOR_FRESH_MS : 0);
            CHECK((buttons(s) & 3) == 0 && door_view(s).position == -1 && !door_is_moving(s));
        }
    CHECK(buttons(snap(LINK_UNREACHABLE, RC_DOOR_OPENING, 10, 5000)) == 4);
    CHECK(buttons(snap(LINK_UNREACHABLE, RC_DOOR_OPENING, 10, 31000)) == 0);
    CHECK(buttons(snap(LINK_UNREACHABLE, RC_DOOR_CLOSED, 0, 5000)) == 0);
    CHECK(buttons(snap(LINK_KEY_REJECTED, RC_DOOR_OPENING, 10, 1000)) == 0);
    CHECK(strstr(door_view(snap(LINK_UNREACHABLE, RC_DOOR_OPEN, 100, 60000)).detail, "Last seen: Open"));
    DoorSnapshot off = snap(LINK_OK, RC_DOOR_CLOSED, 0);
    off.status.enabled = false;
    CHECK(buttons(off) == 0 && !strcmp(door_view(off).title, "No door"));
    CHECK(!door_result_text(RC_OK, ""));
    CHECK(!strcmp(door_result_text(RC_REFUSED, "Busy"), "Busy"));

    auto both = [](const DoorSnapshot &a, const DoorSnapshot &b) {
        BothView v = both_view(door_view(a), door_view(b)), w = both_view(door_view(b), door_view(a));
        CHECK(v.canOpen == w.canOpen && v.canClose == w.canClose && v.canStop == w.canStop);
        return v.canOpen | v.canClose << 1 | v.canStop << 2;
    };
    DoorSnapshot closed = snap(LINK_OK, RC_DOOR_CLOSED, 0), open = snap(LINK_OK, RC_DOOR_OPEN, 100);
    CHECK(both(closed, closed) == 1 && both(open, open) == 2 && both(closed, open) == 3);
    CHECK(both(closed, snap(LINK_OK, RC_DOOR_STOPPED, 50)) == 3);
    CHECK(both(closed, snap(LINK_OK, RC_DOOR_CLOSING, 50)) == 4);   // one moving: only Stop
    for (int l = LINK_NOT_SET_UP; l <= LINK_ERROR; l++)
        if (l != LINK_OK) CHECK(both(closed, snap((DoorLink)l, RC_DOOR_CLOSED, 0)) == 0);
    CHECK(both(closed, off) == 0);
    CHECK(both(snap(LINK_UNREACHABLE, RC_DOOR_OPENING, 10, 5000), closed) == 4);

    char n[RC_NAME_MAX + 1];
    door_plain_name("Mark\xE2\x80\x99s caf\xC3\xA9 \xE2\x80\x93 Gar\xC3\xA5ge \xF0\x9F\x9A\x97", n, sizeof(n));
    CHECK(!strcmp(n, "Mark's cafe - Garage ?"));
    door_plain_name("ab\xC3", n, sizeof(n));   // cut short
    CHECK(strlen(n) == 3);
    door_plain_name("abcdef", n, 4);
    CHECK(!strcmp(n, "abc"));
}

int main() {
    test_hmac();
    test_parse();
    test_client();
    test_http_parse();
    test_http_socket();
    test_hold();
    test_auto_off();
    test_clicks();
    test_update();
    test_remote_name();
    test_view();
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
