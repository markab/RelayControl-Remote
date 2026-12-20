// Runs the remote's real screens (src/ui.cpp, src/door_view.cpp) on a computer with made-up
// doors and a made-up finger: checks the press-and-hold and tap rules, and saves pictures.
// `make -C tools/preview`. Time here is simulated, so it runs as fast as it can.
#include <lvgl.h>
#include <stdlib.h>
#include <vector>

#include "board.h"
#include "display.h"
#include "settings.h"
#include "sound.h"
#include "ui.h"
#include "update.h"

// ---- what ui.cpp uses from the rest of the firmware
static uint32_t now_ms = 1000;
static lv_point_t finger;
static bool finger_down;
static int stall_ms;                 // the next reading comes this much later, as if the loop had hung
static DoorInfo door[DOOR_COUNT];
static std::vector<std::pair<int, rc_door_cmd_t>> sent;

EspShim ESP;
Settings settings = {"GMT0", {{128, 51, 15, 1}, {128, 51, 30, 15}}, true, 50, "Colin's"}   /* as src/settings.cpp starts */;
uint32_t millis() { return now_ms; }
extern "C" uint32_t preview_tick(void) { return now_ms; }
static void (*during)(void);          // called once, part-way through an animation
void delay(uint32_t ms) {
    static uint32_t waited;
    now_ms += ms;
    waited = during ? waited + ms : 0;
    if (waited < 700) return;
    auto f = during;
    during = nullptr;
    f();
}
void settings_save() {}
static int panel;                     // its brightness, as last set
void display_set_brightness(uint8_t level) { panel = level; }
void sound_play(Sound) {}
DoorInfo doors_get(int i) { return door[i]; }
static UpdateStatus upd = {UPDATE_IDLE, "0.2.0", 0, ""};
static int updChecks, updInstalls;
UpdateStatus update_status() { return upd; }
void update_check() { updChecks++; upd.state = UPDATE_CHECKING; }
void update_install() { updInstalls++; }
void doors_command(int i, rc_door_cmd_t c) { sent.push_back({i, c}); }
std::vector<String> net_saved_ssids() { return {"HomeWiFi", "Garage"}; }
uint32_t net_saved_version() { return 1; }
void net_forget(const String &) {}

// ---- a display that is just memory
static lv_color_t screen[LCD_WIDTH * LCD_HEIGHT];
static void flush(lv_disp_drv_t *d, const lv_area_t *a, lv_color_t *px) {
    for (int y = a->y1; y <= a->y2; y++)
        for (int x = a->x1; x <= a->x2; x++) screen[y * LCD_WIDTH + x] = *px++;
    lv_disp_flush_ready(d);
}
static void read_finger(lv_indev_drv_t *, lv_indev_data_t *data) {
    data->point = finger;
    data->state = finger_down ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
}

static BatteryInfo battery = {true, false, false, false, 78, 3981, 0, 3962, 36.5f, "Not charging"};
static NetStatus net;

static void run(uint32_t ms) {
    for (uint32_t end = now_ms + ms; (int32_t)(end - now_ms) > 0;) {
        now_ms += 5 + stall_ms;
        stall_ms = 0;
        ui_update(battery, net);
        lv_timer_handler();
    }
}

static std::string outDir;
static void save(const char *name) {
    lv_obj_invalidate(lv_scr_act());
    run(60);
    FILE *f = fopen((outDir + "/" + name + ".ppm").c_str(), "wb");
    if (!f) { perror(name); exit(1); }
    fprintf(f, "P6 %d %d 255\n", LCD_WIDTH, LCD_HEIGHT);
    for (lv_color_t c : screen) {
        uint32_t v = lv_color_to32(c);
        fputc(v >> 16 & 255, f); fputc(v >> 8 & 255, f); fputc(v & 255, f);
    }
    fclose(f);
}

static int failures;
#define CHECK(x) ((x) ? (void)0 : (void)(failures++, printf("FAIL line %d: %s\n", __LINE__, #x)))

static void set(int i, DoorLink link, rc_door_state_t st, int pos, bool known = true, uint32_t age = 0) {
    DoorInfo &d = door[i];
    d.snap.link = link;
    d.snap.known = known;
    d.snap.ageMs = age;
    d.snap.status.enabled = true;
    d.snap.status.state = st;
    d.snap.status.position = pos;
    d.snap.status.obstruction = false;
}
static void press(int x, int y) { finger = {(lv_coord_t)x, (lv_coord_t)y}; finger_down = true; }
static void lift() { finger_down = false; run(60); }
static void tap(int x, int y) { press(x, y); run(80); lift(); }

static const int BX = 233, BY = 233 + 92;   // the middle of the button

static const int BOTH = DOOR_COUNT, SETTINGS = DOOR_COUNT + 1;
static int page() { return lv_obj_get_x(lv_tileview_get_tile_act(lv_obj_get_child(lv_scr_act(), 0))) / LCD_WIDTH; }
// To the next page (dir 1) or the one before (dir -1), clear of buttons and sliders.
static void swipe(int dir) {
    int x = dir > 0 ? 350 : 116;
    press(x, 229); run(40);
    for (int i = 0; i < 25; i++) { finger.x = (lv_coord_t)(x -= dir * 11); run(10); }
    lift(); run(800);
}

static void test_pages() {
    ui_show_last_door(); run(100);
    CHECK(page() == 0 && !ui_in_settings());
    swipe(1); CHECK(page() == 1);
    swipe(1); CHECK(page() == BOTH);
    for (int i = 0; i < 3; i++) { swipe(1); CHECK(page() == BOTH); }   // settings can't be nudged open
    ui_show_settings(); run(100);
    CHECK(ui_in_settings() && page() == SETTINGS);
    swipe(-1); CHECK(page() == SETTINGS);                         // nor a door from settings
    Settings before = settings;
    swipe(1); CHECK(page() == SETTINGS + 1);
    CHECK(!memcmp(settings.display, before.display, sizeof(before.display)));
    swipe(-1); CHECK(page() == SETTINGS);
    ui_show_last_door(); run(100);
    CHECK(page() == BOTH);                                          // the page it came from
    swipe(-1); CHECK(page() == 1);
    swipe(-1); CHECK(page() == 0);
    CHECK(sent.empty());
}

// Four sliders on each of two pages. Each changes only its own setting, for its own power source.
static void test_display_settings() {
    const Settings before = settings;
    const int Y[] = {130, 196, 262, 328};
    ui_show_settings(); run(100);
    for (int source = 0; source < POWER_SOURCES; source++) {
        if (source) swipe(1);
        CHECK(page() == SETTINGS + source);
        const DisplaySettings &d = settings.display[source], was = before.display[source], other = before.display[!source];
        for (int i = 0; i < 4; i++) {
            panel = settings.now().brightness;
            press(300, Y[i]); run(60);
            if (i < 2) CHECK(panel == (i ? d.dimBrightness : d.brightness));   // shown while held
            lift();
            CHECK(panel == settings.now().brightness);                                       // then back to the one in use
            CHECK((d.brightness != was.brightness) == (i >= 0) && (d.dimBrightness != was.dimBrightness) == (i >= 1));
            CHECK((d.dimSecs != was.dimSecs) == (i >= 2) && (d.offMins != was.offMins) == (i >= 3));
            CHECK(!memcmp(&settings.display[!source], &other, sizeof(other)));
        }
        settings = before;
    }
    ui_show_last_door(); run(100);
}

static int sent_to(rc_door_cmd_t c) {   // which doors got exactly this, as bits; -1 if anything else was sent
    int to = 0;
    for (auto &s : sent) {
        if (s.second != c || to & 1 << s.first) return -1;
        to |= 1 << s.first;
    }
    sent.clear();
    return to;
}
static void hold(int x) { press(x, BY); run(1300); lift(); run(100); }

static void test_both() {
    lv_obj_set_tile_id(lv_obj_get_child(lv_scr_act(), 0), BOTH, 0, LV_ANIM_OFF);
    set(0, LINK_OK, RC_DOOR_CLOSED, 0); set(1, LINK_OK, RC_DOOR_CLOSED, 0); run(1000); save("both-closed");
    tap(BX, BY);
    CHECK(sent.empty());
    press(BX, BY); run(600); save("both-holding"); run(700); lift(); run(100);
    CHECK(sent_to(RC_CMD_OPEN) == 3);
    // The first to say it is moving brings up Stop, which must stop the other as well.
    set(0, LINK_OK, RC_DOOR_OPENING, 5); run(1000);
    tap(BX, BY);
    CHECK(sent_to(RC_CMD_STOP) == 3);
    run(6000);
    tap(BX, BY);
    CHECK(sent_to(RC_CMD_STOP) == 1);          // long after, only the one that is moving
    set(0, LINK_OK, RC_DOOR_OPENING, 40); set(1, LINK_OK, RC_DOOR_OPENING, 55); run(1000); save("both-opening");
    tap(BX, BY);
    CHECK(sent_to(RC_CMD_STOP) == 3);
    set(0, LINK_OK, RC_DOOR_OPEN, 100); set(1, LINK_OK, RC_DOOR_OPEN, 100); run(1000);
    hold(BX);
    CHECK(sent_to(RC_CMD_CLOSE) == 3);
    set(0, LINK_OK, RC_DOOR_OPEN, 100); set(1, LINK_OK, RC_DOOR_CLOSED, 0); run(6000); save("both-mixed");
    hold(BX - 88);
    CHECK(sent_to(RC_CMD_OPEN) == 2);          // only the closed one
    hold(BX + 88);
    CHECK(sent_to(RC_CMD_CLOSE) == 1);         // only the open one
    set(1, LINK_UNREACHABLE, RC_DOOR_CLOSED, 0, true, 60000); run(1000); save("both-one-unreachable");
    hold(BX);
    CHECK(sent.empty());                       // not "both" if one can't be reached
    door[0].result = door[1].result = RC_NO_REPLY; door[0].resultSeq++; door[1].resultSeq++;
    run(200); save("both-failed"); run(3000);
    set(1, LINK_NOT_SET_UP, RC_DOOR_CLOSED, 0, false); run(1000); save("both-one-set-up");
    set(1, LINK_OK, RC_DOOR_OPENING, 42);
    lv_obj_set_tile_id(lv_obj_get_child(lv_scr_act(), 0), 0, 0, LV_ANIM_OFF); run(1000);
}

// The ring at 27 points from its left end round to its right, as the panel shows it without
// a full redraw: '#' filled, '-' not.
static std::string ring() {
    std::string r;
    for (int i = 0; i < 27; i++) {
        double a = (140 + i * 10) * 3.14159265 / 180;
        uint32_t v = lv_color_to32(screen[(int)(233 + 216 * sin(a)) * LCD_WIDTH + (int)(233 + 216 * cos(a))]);
        r += (v >> 8 & 255) > 100 ? '#' : '-';
    }
    return r;
}

// Held, the ring starts empty and fills from one end: the left (clockwise) or the right.
static void check_ring(bool fromLeft) {
    for (int again = 0; again < 2; again++) {
        size_t before = 0;
        press(BX, BY);
        for (int tenth = 1; tenth <= 9; tenth++) {
            run(100);
            std::string r = ring();
            size_t n = (size_t)std::count(r.begin(), r.end(), '#');
            std::string want = fromLeft ? std::string(n, '#') + std::string(27 - n, '-') : std::string(27 - n, '-') + std::string(n, '#');
            CHECK(r == want && n > before && n <= (size_t)(3 * tenth + 2));
            before = n;
        }
        lift(); run(500);
        CHECK(sent.empty());
    }
}

static void test_update() {
    const int UY = 233 + 76;
    set(0, LINK_OK, RC_DOOR_CLOSED, 0); set(1, LINK_OK, RC_DOOR_CLOSED, 0);
    upd.state = UPDATE_IDLE; updChecks = 0;
    ui_show_settings(); run(100);
    for (int i = 0; i < 5; i++) swipe(1);
    CHECK(page() == SETTINGS + 5 && updChecks == 1);   // looks by itself on arriving
    upd.state = UPDATE_UP_TO_DATE; run(100);
    tap(BX, UY);
    CHECK(updChecks == 2 && !updInstalls);
    upd.state = UPDATE_AVAILABLE;                      // on battery, with plenty left
    run(100); save("update-available");
    tap(BX, UY);
    CHECK(updChecks == 2 && !updInstalls);             // a tap neither installs nor checks
    battery.percent = 30; run(100); save("update-low-battery");
    press(BX, UY); run(1500); lift();
    CHECK(!updInstalls);                               // not without the power to finish
    battery.vbus = true; run(100);
    set(1, LINK_OK, RC_DOOR_OPENING, 10); run(100);
    press(BX, UY); run(1500); lift(); run(3000);
    CHECK(!updInstalls);                               // nor with a door moving
    set(1, LINK_OK, RC_DOOR_CLOSED, 0); run(100);
    press(BX, UY); run(1500); lift();
    CHECK(updInstalls == 1);
    battery.vbus = false; battery.percent = 78;
    upd.state = UPDATE_INSTALLING; upd.percent = 42; run(200); save("update-installing");
    ui_show_last_door(); run(100);
    sent.clear(); press(BX, BY); run(1500); lift();
    CHECK(sent.empty());                               // no doors while installing
    upd.state = UPDATE_FAILED; strcpy(upd.error, "The download was cut short"); run(200);
    lv_obj_set_tile_id(lv_obj_get_child(lv_scr_act(), 0), SETTINGS + 5, 0, LV_ANIM_OFF); run(200); save("update-failed");
    upd.state = UPDATE_IDLE;
    lv_obj_set_tile_id(lv_obj_get_child(lv_scr_act(), 0), 0, 0, LV_ANIM_OFF); run(1000);
    CHECK(sent.empty());
}

static void test_reset() {
    const int RY = 233 + 40;
    lv_obj_t *tv = lv_obj_get_child(lv_scr_act(), 0);
    upd.state = UPDATE_UP_TO_DATE;
    set(0, LINK_OK, RC_DOOR_CLOSED, 0); set(1, LINK_OK, RC_DOOR_CLOSED, 0);
    ui_show_settings(); run(100);
    for (int i = 0; i < 6; i++) swipe(1);
    CHECK(page() == SETTINGS + 6);
    swipe(1); CHECK(page() == SETTINGS + 6);           // the last page
    tap(BX, RY);
    press(BX, RY); run(4500); save("reset-holding"); lift();
    CHECK(!ui_take_reset());                           // let go before the 5 seconds
    press(BX, RY); run(3000);
    for (int x = BX; x < 420; x += 8) { finger.x = (lv_coord_t)x; run(10); }
    run(4000); lift(); run(800);
    CHECK(!ui_take_reset());                           // nor a swipe that began on it
    lv_obj_set_tile_id(tv, SETTINGS + 6, 0, LV_ANIM_OFF); run(800);
    set(1, LINK_OK, RC_DOOR_OPENING, 10); run(100);
    press(BX, RY); run(5500); lift(); run(3000);
    CHECK(!ui_take_reset());                           // nor with a door moving
    set(1, LINK_OK, RC_DOOR_CLOSED, 0); run(100);
    press(BX, RY); run(9000); lift();
    CHECK(ui_take_reset() && !ui_take_reset());        // once, however long
    CHECK(sent.empty());
    upd.state = UPDATE_IDLE;
    lv_obj_set_tile_id(tv, 0, 0, LV_ANIM_OFF); run(1000);
}

static lv_obj_t *find_toast() {   // the only label straight on the top layer
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(lv_layer_top()); i++) {
        lv_obj_t *c = lv_obj_get_child(lv_layer_top(), i);
        if (lv_obj_check_type(c, &lv_label_class)) return c;
    }
    return nullptr;
}

static void test_messages() {
    lv_obj_t *toast = find_toast(), *tv = lv_obj_get_child(lv_scr_act(), 0);
    auto up = [&] { return !lv_obj_has_flag(toast, LV_OBJ_FLAG_HIDDEN); };
    auto result = [&](int which, rc_result_t r0, rc_result_t r1) {
        if (which & 1) { door[0].result = r0; door[0].resultSeq++; }
        if (which & 2) { door[1].result = r1; door[1].resultSeq++; }
        run(150);
        std::string s = up() ? lv_label_get_text(toast) : "";
        run(7000);
        CHECK(!up());
        return s;
    };
    strcpy(door[0].name, "Left Garage"); strcpy(door[1].name, "Right Garage");
    set(0, LINK_OK, RC_DOOR_CLOSED, 0); set(1, LINK_OK, RC_DOOR_CLOSED, 0);
    lv_obj_set_tile_id(tv, 0, 0, LV_ANIM_OFF); run(1000);
    CHECK(result(1, RC_NO_REPLY, RC_OK) == "No reply: check the door");                  // named by the page
    CHECK(result(2, RC_OK, RC_NO_REPLY) == "Right Garage\nNo reply: check the door");    // not this page's
    CHECK(result(3, RC_OK, RC_OK) == "");
    lv_obj_set_tile_id(tv, BOTH, 0, LV_ANIM_OFF); run(1000);
    CHECK(result(3, RC_NO_REPLY, RC_NO_REPLY) == "Both doors\nNo reply: check the door");
    CHECK(result(3, RC_NO_REPLY, RC_OK) == "Left Garage\nNo reply: check the door");
    CHECK(result(3, RC_NO_REPLY, RC_KEY_REJECTED) ==
          "Left Garage\nNo reply: check the door\nRight Garage\nAccess code not accepted");
    lv_obj_set_tile_id(tv, 0, 0, LV_ANIM_OFF); run(1000);
    strcpy(door[0].error, "The relay refused (interlock or dead time). Try again in a moment.");
    for (const char *m : {(const char *)door[0].error, "Forgot AnUnbrokenNetworkName_32_Characters", "Saved"}) {
        ui_flash_message(m); run(100);
        lv_area_t a; lv_obj_get_coords(toast, &a);
        CHECK(a.x1 >= 33 && a.x2 <= LCD_WIDTH - 33 && a.y1 >= 90 && a.y2 < BY - 32);     // on the screen, clear of the buttons
        run(2300); CHECK(up());
        run(7000); CHECK(!up());
    }
    door[0].error[0] = 0;
    tap(BX, BY);
    ui_flash_message("Saved"); run(100);
    tap(BX, 210); CHECK(!up());                             // a tap on it dismisses it
    // Stop works, at full brightness, while a message is up.
    set(0, LINK_OK, RC_DOOR_OPENING, 42); run(1000);
    auto pixel = [](int x, int y) { return lv_color_to32(screen[y * LCD_WIDTH + x]); };
    auto brightness = [&](int y1, int y2) {                 // of a strip down the middle
        uint32_t sum = 0;
        for (int y = y1; y < y2; y++) sum += pixel(BX, y) >> 8 & 255;
        return sum;
    };
    uint32_t stop = pixel(BX - 90, BY), picture = brightness(90, 155);
    ui_flash_message("Right Garage\nNo reply: check the door"); run(100);
    CHECK(pixel(BX - 90, BY) == stop);
    CHECK(picture > 0 && brightness(90, 155) < picture / 2);
    sent.clear(); tap(BX, BY);
    CHECK(sent.size() == 1 && sent[0].second == RC_CMD_STOP && up());
    sent.clear();
    swipe(1); CHECK(page() == 0 && !up());                  // a swipe on it only dismisses it
    ui_flash_message("Saved"); run(100);
    swipe(1); CHECK(page() == 1 && up());                   // one beside it turns the page
    lv_obj_set_tile_id(tv, 0, 0, LV_ANIM_OFF); run(7000);
    set(0, LINK_OK, RC_DOOR_CLOSED, 0); run(1000);
    ui_flash_message("Saved"); run(100);
    press(BX, BY); run(300); CHECK(!up()); lift(); run(300);   // holding a button clears it
    CHECK(sent.empty());
}

static void test_checking() {
    lv_obj_t *page0 = lv_obj_get_child(lv_obj_get_child(lv_scr_act(), 0), 0);
    auto says = [&] {   // is "Checking" anywhere on the page
        for (uint32_t i = 0; i < lv_obj_get_child_cnt(page0); i++) {
            lv_obj_t *c = lv_obj_get_child(page0, i);
            if (lv_obj_check_type(c, &lv_label_class) && strstr(lv_label_get_text(c), "Checking")) return true;
        }
        return false;
    };
    set(0, LINK_OK, RC_DOOR_CLOSED, 0); run(1000);
    CHECK(!says());
    ui_show_checking(); CHECK(says());
    run(300); save("checking");
    door[0].checkSeq++; run(1500);
    CHECK(says());                             // the other hasn't answered
    door[1].checkSeq++; run(100);
    CHECK(!says());
    ui_show_checking(); door[0].checkSeq++; door[1].checkSeq++; run(400);
    CHECK(says());                             // answered at once: still readable
    run(600);
    CHECK(!says());
    ui_show_checking(); run(13000);
    CHECK(!says());                            // not for good
}

static void test_gestures() {
    set(0, LINK_OK, RC_DOOR_CLOSED, 0); run(1000);
    check_ring(true);
    set(0, LINK_OK, RC_DOOR_OPEN, 100); run(1000);
    check_ring(false);
    set(0, LINK_OK, RC_DOOR_CLOSED, 0);
    run(1000);
    tap(BX, BY);
    CHECK(sent.empty());                       // a tap doesn't open
    press(BX, BY); run(800); lift(); run(500);
    CHECK(sent.empty());                       // nor does letting go early
    press(BX, BY); run(700);
    finger.y = 120; run(800); lift();
    CHECK(sent.empty());                       // nor sliding off
    press(BX, BY); run(500);
    for (int x = BX; x > 60; x -= 8) { finger.x = (lv_coord_t)x; run(10); }
    run(800); lift(); run(800);
    CHECK(sent.empty());                       // nor a swipe that began on the button
    ui_show_last_door(); run(300);
    lv_obj_set_tile_id(lv_obj_get_child(lv_scr_act(), 0), 0, 0, LV_ANIM_OFF); run(700);
    press(BX, BY); run(300);
    stall_ms = 3000; run(20); lift();
    CHECK(sent.empty());                       // nor the loop hanging part-way
    press(BX, BY); run(400);
    set(0, LINK_UNREACHABLE, RC_DOOR_CLOSED, 0); run(900); lift();
    CHECK(sent.empty());                       // nor losing the controller part-way
    set(0, LINK_OK, RC_DOOR_CLOSED, 0); run(1000);
    press(BX, BY); run(600); save("holding"); run(2500); lift();
    CHECK(sent.size() == 1 && sent[0].first == 0 && sent[0].second == RC_CMD_OPEN);   // once, however long
    sent.clear();

    set(0, LINK_OK, RC_DOOR_OPENING, 60); run(1000);
    tap(BX, BY);
    CHECK(sent.size() == 1 && sent[0].second == RC_CMD_STOP);
    sent.clear();
    set(0, LINK_OK, RC_DOOR_OPEN, 100); run(100);
    tap(BX, BY);
    CHECK(sent.empty());                       // meant for the Stop that was just there
    press(BX, BY); run(40);
    lift();
    run(700);
    tap(BX, BY);
    press(BX, BY); run(800); lift(); run(500);
    CHECK(sent.empty());                       // a tap, or letting go early, doesn't close either
    press(BX, BY); run(600); save("holding-close"); run(2500); lift();
    CHECK(sent.size() == 1 && sent[0].second == RC_CMD_CLOSE);
    sent.clear();

    set(0, LINK_OK, RC_DOOR_STOPPED, 50); run(1000);   // both offered, side by side
    press(BX - 88, BY); run(700);
    finger.x = BX + 88; run(700); lift(); run(500);
    CHECK(sent.empty());                       // sliding from one to the other starts again
    press(BX + 88, BY); run(1300); lift();
    CHECK(sent.size() == 1 && sent[0].second == RC_CMD_CLOSE);
    sent.clear();
    press(BX - 88, BY); run(1300); lift();
    CHECK(sent.size() == 1 && sent[0].second == RC_CMD_OPEN);
    sent.clear();
    set(0, LINK_OK, RC_DOOR_OPENING, 98); run(1000);
    press(BX, BY); run(40);
    set(0, LINK_OK, RC_DOOR_OPEN, 100); run(40); lift(); run(700);
    CHECK(sent.empty());                       // Stop pressed as it finished: not a Close
}

int main(int argc, char **argv) {
    outDir = argc > 1 ? argv[1] : ".";
    net.mode = NET_CONNECTED;
    net.ssid = "HomeWiFi"; net.ip = "192.168.1.42"; net.rssi = -58; net.saved = 2;
    net.apName = "Door-Remote-1A2B"; net.apPassword = "k7mq2xw9pd"; net.apIp = "172.31.71.1";
    strcpy(door[0].name, "Left Garage"); strcpy(door[1].name, "Right Garage");

    lv_init();
    static lv_color_t buf[LCD_WIDTH * 80];
    static lv_disp_draw_buf_t db;
    lv_disp_draw_buf_init(&db, buf, nullptr, LCD_WIDTH * 80);
    static lv_disp_drv_t dd;
    lv_disp_drv_init(&dd);
    dd.hor_res = LCD_WIDTH; dd.ver_res = LCD_HEIGHT; dd.flush_cb = flush; dd.draw_buf = &db;
    lv_disp_drv_register(&dd);
    static lv_indev_drv_t id;
    lv_indev_drv_init(&id);
    id.type = LV_INDEV_TYPE_POINTER; id.read_cb = read_finger;
    lv_indev_drv_register(&id);

    set(0, LINK_OK, RC_DOOR_CLOSED, 0);
    set(1, LINK_OK, RC_DOOR_OPENING, 42);
    ui_init();
    CHECK(!ui_in_settings());   // just started: no page chosen or swiped to yet
    test_pages();
    test_both();
    test_checking();
    test_gestures();
    test_update();
    test_reset();
    test_messages();

    set(0, LINK_OK, RC_DOOR_CLOSED, 0); run(1000); save("closed");
    door[0].busy = true; run(200); save("sending"); door[0].busy = false;
    set(0, LINK_OK, RC_DOOR_OPENING, 42); run(1000); save("opening");
    set(0, LINK_OK, RC_DOOR_OPEN, 100); run(1000); save("open");
    set(0, LINK_OK, RC_DOOR_STOPPED, 65); run(1000); save("stopped");
    set(0, LINK_OK, RC_DOOR_OPENING, 30); door[0].snap.status.obstruction = true; run(1000); save("obstruction");
    set(0, LINK_OK, RC_DOOR_OPEN, 100); run(1000);
    set(0, LINK_UNREACHABLE, RC_DOOR_OPEN, 100, true, 60000); run(1000); save("unreachable");
    set(0, LINK_KEY_REJECTED, RC_DOOR_OPEN, 100, true, 60000); run(1000); save("rejected");
    set(0, LINK_UNSUPPORTED, RC_DOOR_OPEN, 100, false); run(1000); save("unsupported");
    set(0, LINK_NOT_SET_UP, RC_DOOR_CLOSED, 0, false); strcpy(door[0].name, "Door 1"); run(1000); save("not-set-up");
    set(0, LINK_OK, RC_DOOR_CLOSED, 0); strcpy(door[0].name, "The Extremely Long Garage Name"); run(1000); save("long-name");
    for (const char *n : {"Right Garage Door", "Workshop Roller Shutter", "Back Garden Workshop Door"}) {
        strcpy(door[0].name, n); run(200);
        lv_obj_t *l = lv_obj_get_child(lv_obj_get_child(lv_obj_get_child(lv_scr_act(), 0), 0), 1);
        CHECK(!strcmp(lv_label_get_text(l), n));
        CHECK(lv_obj_get_height(l) == lv_font_get_line_height(lv_obj_get_style_text_font(l, 0)));   // on one line
    }
    save("one-line-name");
    set(0, LINK_OK, RC_DOOR_STOPPED, 50); door[0].snap.status.obstruction = true; run(1000);
    press(BX - 88, BY); run(900); save("one-line-raised"); lift(); run(100);
    set(0, LINK_OK, RC_DOOR_CLOSED, 0); strcpy(door[0].name, "The Extremely Long Garage Name");
    strcpy(door[1].name, "Workshop Roller Shutter");
    set(1, LINK_OK, RC_DOOR_OPENING, 42); run(100);
    lv_obj_set_tile_id(lv_obj_get_child(lv_scr_act(), 0), BOTH, 0, LV_ANIM_OFF); run(1000); save("both-long-names");
    lv_obj_set_tile_id(lv_obj_get_child(lv_scr_act(), 0), 0, 0, LV_ANIM_OFF); run(1000);
    ui_flash_message("No reply: check the door"); save("message");
    run(3000);
    ui_flash_message("Door 1: invalid address\nDoor 2: invalid access code"); save("message-long");
    run(3000);
    lv_obj_t *tv = lv_obj_get_child(lv_scr_act(), 0);
    const char *names[] = {"on-battery", "plugged-in", "sound", "wifi", "battery", "device", "reset"};
    for (int i = 0; i < 7; i++) { lv_obj_set_tile_id(tv, SETTINGS + i, 0, LV_ANIM_OFF); run(1100); save(names[i]); }
    net.mode = NET_AP_PORTAL; run(1000); save("setup");
    net.mode = NET_CONNECTED; run(1000);
    test_display_settings();   // last: it moves the sliders
    during = [] { save("start"); };
    ui_play_boot();
    CHECK(!during);
    settings.name = "Grandmother Margaret"; during = [] { save("start-long-name"); }; ui_play_boot();
    during = [] { save("goodbye-closing"); };
    ui_play_shutdown(); save("goodbye");
    ui_play_notice("Erased. Restarting", 100); save("reset-done");
    ui_play_notice("Not everything could be erased. Reinstall over USB with Erase device ticked", 100); save("reset-failed");

    printf("preview: %d failed\n", failures);
    return failures != 0;
}
