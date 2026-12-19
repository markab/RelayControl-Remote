#include "net.h"
#include "settings.h"
#include "doors.h"
#include "portal_theme.h"
#include "remote_name.h"
#include <WiFi.h>
#include <WiFiManager.h>
#include <Preferences.h>
#include <esp_random.h>
#include <vector>

static WiFiManager wm;
static NetMode mode = NET_CONNECTING;
static String apName, apPassword;
static String setupResult;             // for the screen, after the setup page is saved
static bool wasConnected = false;

// ---- Known networks: WiFiManager only remembers the last one, so we keep our
// own most-recently-used list and join whichever is strongest in range.
static const size_t MAX_KNOWN = 5;
struct Cred { String ssid, psk; };
static std::vector<Cred> known;
static uint32_t disconnectedSince = 0;
static uint32_t lastRoam = 0;
static uint32_t knownVersion = 0;

// Last connection, for a fast rejoin (skips the scan) after net_resume().
static bool suspended = false;
static String lastSsid;
static uint8_t lastBssid[6];
static int32_t lastChannel = 0;

static void load_known() {
    Preferences p;
    if (!p.begin("wifi", true)) return;
    uint8_t n = p.getUChar("n", 0);
    for (uint8_t i = 0; i < n && i < MAX_KNOWN; i++) {
        String k = String(i);
        Cred c{p.getString(("s" + k).c_str(), ""), p.getString(("p" + k).c_str(), "")};
        if (!c.ssid.isEmpty()) known.push_back(c);
    }
    p.end();
}

static void save_known() {
    Preferences p;
    p.begin("wifi", false);
    p.clear();
    p.putUChar("n", known.size());
    for (size_t i = 0; i < known.size(); i++) {
        String k = String(i);
        p.putString(("s" + k).c_str(), known[i].ssid);
        p.putString(("p" + k).c_str(), known[i].psk);
    }
    p.end();
}

// Move the current network to the front of the list (adding or updating it).
static void remember_current() {
    Cred c{WiFi.SSID(), WiFi.psk()};
    if (c.ssid.isEmpty()) return;
    if (!known.empty() && known[0].ssid == c.ssid && known[0].psk == c.psk) return;
    for (size_t i = 0; i < known.size(); i++)
        if (known[i].ssid == c.ssid) { known.erase(known.begin() + i); break; }
    known.insert(known.begin(), c);
    if (known.size() > MAX_KNOWN) known.resize(MAX_KNOWN);
    save_known();
    knownVersion++;
    Serial.printf("[net] remembered %s (%u saved)\n", c.ssid.c_str(), (unsigned)known.size());
}

// Roaming: async scan, then join the strongest known network. Non-blocking so
// the UI keeps animating; driven from net_loop().
enum RoamState : uint8_t { ROAM_IDLE, ROAM_SCAN, ROAM_JOIN };
static RoamState roam = ROAM_IDLE;
static uint32_t roamStart = 0;

static void start_roam() {
    lastRoam = millis();
    if (known.empty() || roam != ROAM_IDLE) return;
    Serial.println("[net] scanning for known networks");
    if (WiFi.scanNetworks(true) == WIFI_SCAN_FAILED) return;
    roam = ROAM_SCAN;
    roamStart = millis();
}

static void roam_failed() {
    roam = ROAM_IDLE;
    Serial.println("[net] no known network joined");
}

static void roam_step() {
    if (roam == ROAM_SCAN) {
        int n = WiFi.scanComplete();
        if (n == WIFI_SCAN_RUNNING) return;
        if (n < 0) return roam_failed();
        int best = -1, bestRssi = -1000;
        const Cred *bestCred = nullptr;
        for (int i = 0; i < n; i++)
            for (auto &c : known)
                if (WiFi.SSID(i) == c.ssid && WiFi.RSSI(i) > bestRssi) {
                    best = i;
                    bestRssi = WiFi.RSSI(i);
                    bestCred = &c;
                }
        if (best < 0) {
            WiFi.scanDelete();
            return roam_failed();
        }
        uint8_t bssid[6];
        memcpy(bssid, WiFi.BSSID(best), 6);
        int32_t ch = WiFi.channel(best);
        WiFi.scanDelete();
        Serial.printf("[net] joining %s (%d dBm)\n", bestCred->ssid.c_str(), bestRssi);
        WiFi.begin(bestCred->ssid.c_str(), bestCred->psk.c_str(), ch, bssid);
        roam = ROAM_JOIN;
        roamStart = millis();
    } else if (roam == ROAM_JOIN) {
        if (WiFi.status() == WL_CONNECTED) {
            roam = ROAM_IDLE;
        } else if (millis() - roamStart > 12000) {
            roam_failed();
        }
    }
}

// ---- The setup page. An access code is never put back into the form: anyone on the
// hotspot could read it there. A blank code keeps the saved one.
static const char *CODE_ATTR = "type='password' autocomplete='off' placeholder='rc1-...' "
                               "pattern='\\s*rc1-[0-9a-f]{8}-[0-9a-f]{64}\\s*'";
static const char *ADDR_ATTR = "autocomplete='off' autocapitalize='off' placeholder='relaycontrol-xxxx.local'";
static const int CODE_MAX = 90, ADDR_MAX = 80;
static const int NAME_FIELD = REMOTE_NAME_MAX * 6;   // room for the name with its quotes escaped
static WiFiManagerParameter pIntro("<p>To change only what's below, leave the network blank.</p>");
static WiFiManagerParameter pName("nm", "Whose remote is this? Shown before \"Door Remote\" when it starts (20 letters at most)", "",
                                  NAME_FIELD, "autocomplete='off' placeholder='Colin&#39;s' pattern='.{0,20}'");
static WiFiManagerParameter pAddr1("a1", "Door 1: controller's hostname or IP address", "", ADDR_MAX, ADDR_ATTR);
static WiFiManagerParameter pCode1("c1", "Door 1: access code (blank = keep current)", "", CODE_MAX, CODE_ATTR);
static WiFiManagerParameter pAddr2("a2", "Door 2: controller's hostname or IP address", "", ADDR_MAX, ADDR_ATTR);
static WiFiManagerParameter pCode2("c2", "Door 2: access code (blank = keep current)", "", CODE_MAX, CODE_ATTR);
static WiFiManagerParameter pHelp("<p>Make an access code for this remote on each controller: Security tab, Remotes. "
                                  "To remove a door, enter <code>none</code> as its address.</p>");
static WiFiManagerParameter pTz("tz", "Timezone (POSIX TZ string)", "", 63);
static WiFiManagerParameter *const pAddr[DOOR_COUNT] = {&pAddr1, &pAddr2};
static WiFiManagerParameter *const pCode[DOOR_COUNT] = {&pCode1, &pCode2};

static const IPAddress AP_IP(172, 31, 71, 1);   // not 192.168.4.1: some home networks use that range
static const IPAddress AP_MASK(255, 255, 255, 0);

// WiFiManager puts values into the page as they are, inside single quotes.
static String html_escape(const String &s) {
    String o;
    for (char c : s) {
        if (c == '\'' || c == '"' || c == '&' || c == '<' || c == '>') o += String("&#") + (int)c + ";";
        else o += c;
    }
    return o;
}

static void fill_form() {
    pName.setValue(html_escape(settings.name).c_str(), NAME_FIELD);
    for (int i = 0; i < DOOR_COUNT; i++) {
        pAddr[i]->setValue(doors_address(i).c_str(), ADDR_MAX);
        pCode[i]->setValue("", CODE_MAX);
    }
    pTz.setValue(settings.tz.c_str(), 63);
}

// The setup page is for someone holding the remote. While the hotspot is on the remote may
// also be on the home network, and WiFiManager would answer there too, with no password:
// refuse anyone not on the hotspot. Its firmware upload and erase pages, which exist even
// though the menu doesn't show them, are refused to everyone.
class SetupGate : public RequestHandler {
    static bool refuse(WebServer &server, const String &uri) {
        IPAddress peer = server.client().remoteIP();
        for (int i = 0; i < 3; i++)
            if (peer[i] != AP_IP[i]) return true;
        return uri.startsWith("/u") || uri.startsWith("/erase");
    }

public:
    bool canHandle(WebServer &server, HTTPMethod, const String &uri) override { return refuse(server, uri); }
    bool handle(WebServer &server, HTTPMethod, const String &) override {
        server.send(403, "text/plain", "Not available");
        return true;
    }
};

static void open_portal(uint32_t timeoutSecs) {
    fill_form();
    setupResult = "";
    wm.setConfigPortalTimeout(timeoutSecs);
    wm.startConfigPortal(apName.c_str(), apPassword.c_str());
    mode = NET_AP_PORTAL;
}

// Kept between uses, so a phone that remembers the hotspot can join it again.
static void load_ap_password() {
    Preferences p;
    p.begin("remote", false);
    apPassword = p.getString("appw", "");
    if (apPassword.length() < 10) {
        static const char SET[] = "abcdefghjkmnpqrstuvwxyz23456789";   // none that look alike
        apPassword = "";
        while (apPassword.length() < 10) {
            uint8_t b = esp_random();
            if (b < 248) apPassword += SET[b % 31];   // 248 = 8 * 31: no bias
        }
        p.putString("appw", apPassword);
    }
    p.end();
}

static void apply_time() {
    configTzTime(settings.tz.c_str(), "pool.ntp.org", "time.google.com");
}

static void on_save_params() {
    setupResult = "";
    for (int i = 0; i < DOOR_COUNT; i++) {
        String wrong = doors_configure(i, pAddr[i]->getValue(), pCode[i]->getValue());
        if (!wrong.isEmpty()) setupResult += String(setupResult.isEmpty() ? "" : "\n") + "Door " + (i + 1) + ": " + wrong;
    }
    char name[REMOTE_NAME_MAX + 1];
    remote_name_clean(pName.getValue(), name);
    settings.name = name;
    String tz = pTz.getValue();
    tz.trim();
    if (!tz.isEmpty()) settings.tz = tz;
    fill_form();   // takes the codes back out of the form
    settings_save();
    apply_time();
    if (setupResult.isEmpty()) setupResult = "Saved";
    Serial.println("[net] settings saved");
}

static void log_wifi_event(arduino_event_id_t ev, arduino_event_info_t info) {
    switch (ev) {
        case ARDUINO_EVENT_WIFI_AP_START: Serial.println("[wifi] AP started"); break;
        case ARDUINO_EVENT_WIFI_AP_STOP: Serial.println("[wifi] AP stopped"); break;
        case ARDUINO_EVENT_WIFI_AP_STACONNECTED:
            Serial.printf("[wifi] client joined AP (aid %d)\n", info.wifi_ap_staconnected.aid);
            break;
        case ARDUINO_EVENT_WIFI_AP_STADISCONNECTED:
            Serial.printf("[wifi] client left AP, reason %d\n", info.wifi_ap_stadisconnected.reason);
            break;
        case ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED: Serial.println("[wifi] client got DHCP lease"); break;
        case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
            Serial.printf("[wifi] STA disconnected, reason %d\n", info.wifi_sta_disconnected.reason);
            break;
        default: break;
    }
}

void net_begin() {
    WiFi.onEvent(log_wifi_event);
    uint32_t id = (uint32_t)(ESP.getEfuseMac() >> 24);
    char suffix[5];
    snprintf(suffix, sizeof(suffix), "%04X", (unsigned)(id & 0xFFFF));
    apName = String("Door-Remote-") + suffix;

    WiFi.mode(WIFI_STA);
    WiFi.setHostname("door-remote");

    load_ap_password();
    wm.setDebugOutput(false);              // it logs what was typed, access codes included
    wm.setAPStaticIPConfig(AP_IP, AP_IP, AP_MASK);
    wm.setWebServerCallback([] { wm.server->addHandler(new SetupGate()); });   // before its own pages
    wm.addParameter(&pIntro);
    wm.addParameter(&pName);
    for (int i = 0; i < DOOR_COUNT; i++) {
        wm.addParameter(pAddr[i]);
        wm.addParameter(pCode[i]);
    }
    wm.addParameter(&pHelp);
    wm.addParameter(&pTz);
    wm.setSaveParamsCallback(on_save_params);
    wm.setBreakAfterConfig(true);          // save params even if the Wi-Fi join fails
    wm.setConfigPortalBlocking(false);
    wm.setConnectTimeout(20);
    wm.setTitle("Door Remote");
    wm.setCustomHeadElement(PORTAL_HEAD);  // the remote's colours (replaces WiFiManager's dark mode)
    wm.setShowInfoUpdate(false);           // no OTA upload from the portal
    std::vector<const char *> menu = {"wifi", "exit"};
    wm.setMenu(menu);

    load_known();
    if (known.empty()) {
        // First run (or upgraded from single-network firmware): let WiFiManager
        // use whatever the Wi-Fi stack has saved; it's added to the list on connect.
        fill_form();
        mode = wm.autoConnect(apName.c_str(), apPassword.c_str()) ? NET_CONNECTED : NET_AP_PORTAL;
    } else {
        disconnectedSince = millis();
        start_roam();   // finishes in net_loop()
        mode = NET_CONNECTING;
    }
}

void net_loop() {
    if (suspended) return;
    wm.process();
    roam_step();

    bool connected = WiFi.status() == WL_CONNECTED;
    if (connected && !wasConnected) {
        Serial.printf("[net] connected to %s, IP %s\n", WiFi.SSID().c_str(), WiFi.localIP().toString().c_str());
        mode = NET_CONNECTED;
        disconnectedSince = 0;
        remember_current();
        lastSsid = WiFi.SSID();
        memcpy(lastBssid, WiFi.BSSID(), 6);
        lastChannel = WiFi.channel();
        if (wm.getConfigPortalActive()) wm.stopConfigPortal();  // roamed onto a known network
        apply_time();
        doors_refresh();
    } else if (!connected && wasConnected) {
        Serial.println("[net] disconnected");
        if (!wm.getConfigPortalActive()) mode = NET_CONNECTING;  // the Wi-Fi stack auto-reconnects
    }
    wasConnected = connected;

    // Roaming: if the connection is gone (e.g. moved location), look for any
    // known network. Don't scan while someone is using the hotspot, as scanning
    // hops channels and drops them.
    if (!connected) {
        uint32_t now = millis();
        if (!disconnectedSince) disconnectedSince = now;
        bool portal = wm.getConfigPortalActive();
        bool apInUse = portal && WiFi.softAPgetStationNum() > 0;
        uint32_t every = portal ? 60000 : 30000;
        if (!apInUse && roam == ROAM_IDLE && !known.empty() && now - disconnectedSince > 15000 &&
            now - lastRoam > every)
            start_roam();
        // No hotspot by itself, however long this lasts: out of range is normal for a remote,
        // and setup should need someone to hold BOOT.
    }

    if (wm.getConfigPortalActive()) mode = NET_AP_PORTAL;
    else if (mode == NET_AP_PORTAL) mode = connected ? NET_CONNECTED : NET_CONNECTING;
}

void net_start_setup_portal() {
    if (wm.getConfigPortalActive()) return;
    Serial.println("[net] starting setup hotspot");
    open_portal(300);   // closes 5 minutes after the last page was asked for
}

bool net_suspend() {
    if (suspended) return true;
    if (wm.getConfigPortalActive()) return false;  // someone may be mid-setup
    Serial.println("[net] Wi-Fi off");
    suspended = true;
    if (roam == ROAM_SCAN) WiFi.scanDelete();
    roam = ROAM_IDLE;
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    wasConnected = false;
    mode = NET_CONNECTING;
    return true;
}

void net_resume() {
    if (!suspended) return;
    suspended = false;
    Serial.println("[net] Wi-Fi on");
    WiFi.mode(WIFI_STA);
    disconnectedSince = lastRoam = millis();   // roaming kicks in if this rejoin fails
    const Cred *c = nullptr;
    for (auto &k : known)
        if (k.ssid == lastSsid) c = &k;
    if (c && lastChannel > 0) WiFi.begin(c->ssid.c_str(), c->psk.c_str(), lastChannel, lastBssid);
    else WiFi.begin();  // whatever the Wi-Fi stack has saved
}

bool net_is_suspended() { return suspended; }

NetStatus net_status() {
    NetStatus s;
    s.mode = mode;
    s.apName = apName;
    s.apPassword = apPassword;
    s.apIp = AP_IP.toString();
    bool connected = WiFi.status() == WL_CONNECTED;
    s.ssid = connected ? WiFi.SSID() : String();
    s.ip = connected ? WiFi.localIP().toString() : String();
    s.rssi = connected ? WiFi.RSSI() : 0;
    s.saved = known.size();
    return s;
}

std::vector<String> net_saved_ssids() {
    std::vector<String> v;
    for (auto &c : known) v.push_back(c.ssid);
    return v;
}

uint32_t net_saved_version() { return knownVersion; }

void net_forget(const String &ssid) {
    for (size_t i = 0; i < known.size(); i++) {
        if (known[i].ssid != ssid) continue;
        known.erase(known.begin() + i);
        save_known();
        knownVersion++;
        Serial.printf("[net] forgot %s (%u saved)\n", ssid.c_str(), (unsigned)known.size());
        break;
    }
    // The Wi-Fi stack keeps its own copy of the current network; erase that too
    // so it isn't rejoined on reboot. Roaming then looks for another saved network.
    if (WiFi.status() == WL_CONNECTED && WiFi.SSID() == ssid) WiFi.disconnect(false, true);
}

String net_take_setup_result() {
    if (wm.getConfigPortalActive()) return "";   // shown once the setup screen has gone
    String r = setupResult;
    setupResult = "";
    if (r == "Saved" && WiFi.status() != WL_CONNECTED) r = "Saved, but not on Wi-Fi yet";
    return r;
}
