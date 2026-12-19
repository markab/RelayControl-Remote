#include "doors.h"
#include <Preferences.h>
#include <WiFi.h>

static const uint32_t SEND_WITHIN_MS = 3000;

struct DoorConfig {
    bool set;
    char host[RC_HOST_MAX + 1];
    uint16_t port;
    rc_key_t key;
};

struct Door {
    DoorConfig cfg;           // guarded by mux, as is everything down to error
    uint32_t cfgVersion;
    DoorLink link;
    bool known;
    rc_status_t status;
    uint32_t statusAt;
    bool cmdWaiting, cmdSending;
    rc_door_cmd_t cmd;
    int64_t cmdSendBy;
    uint32_t checkSeq;
    uint32_t resultSeq;
    rc_result_t result;
    char error[96];
    TaskHandle_t task;
    rc_client_t client;       // the task's own
};

static Door doors[DOOR_COUNT];
static SemaphoreHandle_t mux;
static volatile DoorsPace pace = PACE_ACTIVE;
static volatile uint32_t activeSince = 0;   // started up, or woke
static const uint32_t JOIN_MS = 10000;       // Wi-Fi may take this long then, without being a problem

struct Lock {
    Lock() { xSemaphoreTake(mux, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(mux); }
};

// ---------------------------------------------------------------- settings

static void load(int i) {
    Preferences p;
    DoorConfig c = {};
    if (p.begin("doors", true)) {
        char k[4] = {'d', (char)('0' + i), 0, 0};
        c.set = p.getBytesLength(k) == sizeof(c) && p.getBytes(k, &c, sizeof(c)) == sizeof(c) && c.set;
        p.end();
    }
    if (!c.set) c = {};
    c.host[RC_HOST_MAX] = '\0';
    c.key.id[8] = '\0';
    doors[i].cfg = c;
}

static bool store(int i, const DoorConfig &c) {
    Preferences p;
    if (!p.begin("doors", false)) return false;
    char k[4] = {'d', (char)('0' + i), 0, 0};
    bool ok = p.putBytes(k, &c, sizeof(c)) == sizeof(c);
    p.end();
    return ok;
}

String doors_address(int i) {
    Lock l;
    const DoorConfig &c = doors[i].cfg;
    if (!c.set) return "";
    return c.port == 80 ? String(c.host) : String(c.host) + ":" + c.port;
}

String doors_configure(int i, const String &address, const String &code) {
    String a = address, k = code;
    a.trim();
    // "relaycontrol-1a2b" as its own page shows it: on the network that is a .local name.
    if (!a.isEmpty() && a.indexOf('.') < 0 && a.indexOf(':') < 0 && !a.equalsIgnoreCase("none")) a += ".local";
    k.trim();
    DoorConfig c;
    {
        Lock l;
        c = doors[i].cfg;
    }
    if (a.equalsIgnoreCase("none")) {
        c = {};
    } else {
        if (a.isEmpty() && k.isEmpty()) return "";
        if (!a.isEmpty() && !rc_parse_host(a.c_str(), c.host, &c.port)) return "that address isn't valid";
        if (!k.isEmpty() && !rc_parse_code(k.c_str(), &c.key)) return "that isn't an access code";
        if (!c.host[0]) return "needs an address";
        if (!c.key.id[0]) return "needs an access code";
        c.set = true;
    }
    if (!store(i, c)) return "couldn't be saved";
    Lock l;
    Door &d = doors[i];
    d.cfg = c;
    d.cfgVersion++;
    d.known = false;
    d.cmdWaiting = false;
    d.link = c.set ? LINK_WAITING : LINK_NOT_SET_UP;
    if (d.task) xTaskNotifyGive(d.task);
    return "";
}

// ---------------------------------------------------------------- tasks

static DoorLink link_of(rc_result_t r) {
    switch (r) {
        case RC_OK:           return LINK_OK;
        case RC_KEY_REJECTED: return LINK_KEY_REJECTED;
        case RC_UNSUPPORTED:  return LINK_UNSUPPORTED;
        case RC_REFUSED:
        case RC_BAD_REPLY:    return LINK_ERROR;
        default:              return LINK_UNREACHABLE;
    }
}

static uint32_t wait_ms(const Door &d) {
    if (d.link == LINK_KEY_REJECTED || d.link == LINK_UNSUPPORTED) return 15000;
    if (pace == PACE_OFF) return 15000;
    if (d.link == LINK_OK && (d.status.state == RC_DOOR_OPENING || d.status.state == RC_DOOR_CLOSING)) return 700;
    if (pace == PACE_DIMMED) return 5000;
    return 2000;
}

static void door_task(void *arg) {
    Door &d = doors[(intptr_t)arg];
    uint32_t version = UINT32_MAX;
    for (;;) {
        DoorConfig cfg;
        bool haveCmd, changed;
        rc_door_cmd_t cmd;
        int64_t sendBy;
        {
            Lock l;
            changed = version != d.cfgVersion;
            version = d.cfgVersion;
            cfg = d.cfg;
            haveCmd = d.cmdWaiting;
            cmd = d.cmd;
            sendBy = d.cmdSendBy;
            d.cmdWaiting = false;
            d.cmdSending = haveCmd;
        }
        if (changed && cfg.set) rc_client_init(&d.client, cfg.host, cfg.port, &cfg.key, nullptr, nullptr);
        bool wifi = WiFi.status() == WL_CONNECTED;

        if (haveCmd) {
            rc_result_t r = cfg.set && wifi ? rc_client_door(&d.client, cmd, sendBy) : RC_UNREACHABLE;
            Lock l;
            d.cmdSending = false;
            d.result = r;
            strlcpy(d.error, r == RC_REFUSED ? d.client.error : "", sizeof(d.error));
            d.resultSeq++;
        }

        uint32_t wait = 15000;
        if (cfg.set && wifi) {
            rc_status_t st = {};
            rc_result_t r = rc_client_status(&d.client, &st);
            Lock l;
            d.checkSeq++;
            if (version == d.cfgVersion) {
                d.link = link_of(r);
                if (r == RC_OK) {
                    d.status = st;
                    d.statusAt = millis();
                    d.known = true;
                }
            }
            wait = d.cmdWaiting ? 0 : wait_ms(d);
        } else {
            Lock l;
            d.checkSeq++;
            if (version == d.cfgVersion) d.link = !cfg.set ? LINK_NOT_SET_UP : millis() - activeSince < JOIN_MS ? LINK_WAITING : LINK_NO_WIFI;
            wait = cfg.set && pace != PACE_OFF ? 250 : 15000;
        }
        if (wait) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait));   // a command or refresh ends it early
    }
}

// ---------------------------------------------------------------- for the UI

void doors_begin() {
    mux = xSemaphoreCreateMutex();
    activeSince = millis();
    for (int i = 0; i < DOOR_COUNT; i++) {
        load(i);
        doors[i].link = doors[i].cfg.set ? LINK_WAITING : LINK_NOT_SET_UP;
        xTaskCreatePinnedToCore(door_task, i ? "door2" : "door1", 6144, (void *)(intptr_t)i, 1, &doors[i].task, 0);
    }
}

DoorInfo doors_get(int i) {
    Lock l;
    const Door &d = doors[i];
    DoorInfo o = {};
    o.snap = {d.link, d.known, d.status, millis() - d.statusAt};
    if (d.known && d.status.name[0]) door_plain_name(d.status.name, o.name, sizeof(o.name));
    else snprintf(o.name, sizeof(o.name), "Door %d", i + 1);
    o.busy = d.cmdWaiting || d.cmdSending;
    o.checkSeq = d.checkSeq;
    o.resultSeq = d.resultSeq;
    o.result = d.result;
    strlcpy(o.error, d.error, sizeof(o.error));
    return o;
}

void doors_command(int i, rc_door_cmd_t cmd) {
    Lock l;
    Door &d = doors[i];
    d.cmd = cmd;
    d.cmdSendBy = rc_http_now_ms() + SEND_WITHIN_MS;
    d.cmdWaiting = true;
    xTaskNotifyGive(d.task);
}

void doors_refresh() {
    for (Door &d : doors)
        if (d.task) xTaskNotifyGive(d.task);
}

void doors_set_pace(DoorsPace p) {
    DoorsPace was = pace;
    if (was == PACE_OFF && p != PACE_OFF) activeSince = millis();
    pace = p;
    if (p == PACE_OFF) {
        Lock l;
        for (Door &d : doors)
            if (d.link != LINK_NOT_SET_UP) d.link = LINK_WAITING;
    } else if (p == PACE_ACTIVE && was != PACE_ACTIVE) {
        doors_refresh();
    }
}
