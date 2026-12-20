#include "ui.h"
#include "board.h"
#include "display.h"
#include "hold.h"
#include "settings.h"
#include "sound.h"
#include "update.h"
#include <lvgl.h>
#include <time.h>
#include <vector>

// 466x466 round AMOLED: true black background (pixels off).
#define COL_BG        lv_color_hex(0x000000)
#define COL_TEXT      lv_color_hex(0xF1F3F5)
#define COL_MUTED     lv_color_hex(0x8B9299)
#define COL_TRACK     lv_color_hex(0x22262A)
#define COL_ACCENT    lv_color_hex(0x4C9BE8)
#define COL_SOFT      lv_color_hex(0xA9B7C4)
#define COL_WARN      lv_color_hex(0xE8A33D)
#define COL_CRIT      lv_color_hex(0xE5484D)
#define COL_OK        lv_color_hex(0x5DB075)
#define COL_INK       lv_color_hex(0x0E1113)   // text on a coloured button

static const int BOTH = DOOR_COUNT;             // the page after the doors' own: both at once
static const int DOOR_PAGES = DOOR_COUNT + 1;
static const int FIRST_SETTINGS_TILE = DOOR_PAGES;
static const int DEVICE_TILE = FIRST_SETTINGS_TILE + 5;
static lv_obj_t *tv;

// Battery, device, Wi-Fi, sound and settings pages
static lv_obj_t *arcBatt, *lblBattPct, *lblBattState, *lblBattDetail;
static lv_obj_t *lblInfo, *arcRam, *arcPsram;
static lv_obj_t *wifiList, *arcWifi, *lblWifiCap;
static std::vector<String> wifiSsids;   // backs the delete buttons' user_data
static uint32_t wifiListVersion = UINT32_MAX;
static String wifiListCurrent;
static lv_obj_t *armedBtn = nullptr;     // first tap arms a delete, second confirms
static lv_timer_t *disarmTimer = nullptr;
static lv_obj_t *swSound, *sldVol, *lblVol;

// Overlays
static lv_obj_t *setupLayer, *setupTitle, *setupBody, *setupQr;
static lv_obj_t *toast;
static const uint32_t TOAST_MS = 2500;         // longer for a long message
static lv_obj_t *scrim;                        // fades the page behind a message
static void hide_toast();
static void fit_scrim();
static lv_timer_t *toastTimer = nullptr;
static String lastQr;

// ---------------------------------------------------------------- helpers

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color) {
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    return l;
}

// A blank screen over everything, taking all touches.
static lv_obj_t *make_layer() {
    lv_obj_t *l = lv_obj_create(lv_layer_top());
    lv_obj_set_size(l, LCD_WIDTH, LCD_HEIGHT);
    lv_obj_set_style_bg_color(l, COL_BG, 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(l, 0, 0);
    lv_obj_set_style_radius(l, 0, 0);
    lv_obj_clear_flag(l, LV_OBJ_FLAG_SCROLLABLE);
    return l;
}

static lv_obj_t *make_arc(lv_obj_t *parent, lv_coord_t size, lv_coord_t width, lv_color_t color) {
    lv_obj_t *a = lv_arc_create(parent);
    lv_obj_set_size(a, size, size);
    lv_obj_center(a);
    lv_arc_set_bg_angles(a, 135, 45);   // 270° gauge, opening at the bottom
    lv_arc_set_range(a, 0, 1000);
    lv_arc_set_value(a, 0);
    lv_obj_remove_style(a, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(a, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(a, width, LV_PART_MAIN);
    lv_obj_set_style_arc_width(a, width, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(a, COL_TRACK, LV_PART_MAIN);
    lv_obj_set_style_arc_color(a, color, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(a, true, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(a, true, LV_PART_INDICATOR);
    return a;
}

static lv_color_t level_color(int pct, lv_color_t normal) {
    if (pct >= 90) return COL_CRIT;
    if (pct >= 75) return COL_WARN;
    return normal;
}

// Setting a label redraws it even when nothing changed, and ui_update runs ten times a second.
static void set_text(lv_obj_t *l, const char *s) {
    if (strcmp(lv_label_get_text(l), s) != 0) lv_label_set_text(l, s);
}

static void show(lv_obj_t *o, bool on) {
    if (on == !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
    if (on) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static String fmt_duration(long secs) {
    if (secs <= 0) return "now";
    long m = (secs + 59) / 60;
    char b[24];
    if (m < 60) snprintf(b, sizeof(b), "%ldm", m);
    else if (m < 24 * 60) snprintf(b, sizeof(b), "%ldh %02ldm", m / 60, m % 60);
    else snprintf(b, sizeof(b), "%ldd %ldh", m / 1440, (m % 1440) / 60);
    return b;
}

static String fmt_local(time_t t, const char *fmt) {
    struct tm tm;
    localtime_r(&t, &tm);
    char b[32];
    strftime(b, sizeof(b), fmt, &tm);
    return b;
}

static const char *battery_symbol(const BatteryInfo &b) {
    if (b.charging) return LV_SYMBOL_CHARGE;
    if (!b.present) return LV_SYMBOL_USB;
    if (b.percent >= 85) return LV_SYMBOL_BATTERY_FULL;
    if (b.percent >= 60) return LV_SYMBOL_BATTERY_3;
    if (b.percent >= 35) return LV_SYMBOL_BATTERY_2;
    if (b.percent >= 12) return LV_SYMBOL_BATTERY_1;
    return LV_SYMBOL_BATTERY_EMPTY;
}

// Auto-dim slider steps, in seconds (0 = never).
static const uint16_t DIM_STEPS[] = {0, 15, 30, 60, 120, 300, 600, 1800};
static const int N_DIM_STEPS = sizeof(DIM_STEPS) / sizeof(DIM_STEPS[0]);
// Power-off slider steps, in minutes (0 = never).
static const uint16_t OFF_STEPS[] = {0, 1, 2, 3, 5, 10, 15, 30, 60, 120, 240};
static const int N_OFF_STEPS = sizeof(OFF_STEPS) / sizeof(OFF_STEPS[0]);

static String fmt_dim(uint16_t secs) {
    if (secs == 0) return "Never";
    if (secs < 60) return String(secs) + " s";
    return String(secs / 60) + " min";
}

// ---------------------------------------------------------------- the garage picture

// A frame with a slatted door that slides up out of it: position 0 closed, 100 open.
struct Garage {
    lv_obj_t *frame, *panel;
    int height;
    int shown;
};

static Garage make_garage(lv_obj_t *parent, int w, int h) {
    Garage g;
    g.frame = lv_obj_create(parent);
    lv_obj_set_size(g.frame, w, h);
    lv_obj_set_style_bg_opa(g.frame, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(g.frame, COL_MUTED, 0);
    lv_obj_set_style_border_width(g.frame, 4, 0);
    lv_obj_set_style_border_side(g.frame, (lv_border_side_t)(LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_RIGHT), 0);
    lv_obj_set_style_radius(g.frame, 0, 0);
    lv_obj_set_style_pad_all(g.frame, 4, 0);
    lv_obj_clear_flag(g.frame, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));

    g.height = h - 12;   // inside the top border and the padding
    g.panel = lv_obj_create(g.frame);
    lv_obj_set_size(g.panel, lv_pct(100), g.height);
    lv_obj_set_style_bg_opa(g.panel, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g.panel, 0, 0);
    lv_obj_set_style_radius(g.panel, 0, 0);
    lv_obj_set_style_pad_all(g.panel, 0, 0);
    lv_obj_clear_flag(g.panel, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
    lv_obj_align(g.panel, LV_ALIGN_TOP_MID, 0, 0);
    const int SLATS = 4, gap = 4;
    int sh = (g.height - gap * (SLATS - 1)) / SLATS;
    for (int i = 0; i < SLATS; i++) {
        lv_obj_t *s = lv_obj_create(g.panel);
        lv_obj_set_size(s, lv_pct(100), sh);
        // Measured from the bottom, so the panel getting shorter hides the top slats first.
        lv_obj_align(s, LV_ALIGN_BOTTOM_MID, 0, -i * (sh + gap));
        lv_obj_set_style_bg_color(s, COL_SOFT, 0);
        lv_obj_set_style_border_width(s, 0, 0);
        lv_obj_set_style_radius(s, 2, 0);
        lv_obj_clear_flag(s, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
    }
    g.shown = 0;
    return g;
}

static void garage_set(Garage &g, int position) {
    if (position == g.shown) return;
    g.shown = position;
    lv_obj_set_height(g.panel, g.height * (100 - position) / 100);
}

static void garage_color(Garage &g, lv_color_t c) {
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(g.panel); i++)
        lv_obj_set_style_bg_color(lv_obj_get_child(g.panel, i), c, 0);
}

// ---------------------------------------------------------------- door pages

// One door as drawn: large on its own page, small beside the other on the Both page.
struct DoorFace {
    lv_obj_t *name, *title, *detail;
    Garage garage;
    bool small;
    int tone = -1;
    bool live = true;
    bool raised = true;   // to make room for the detail above the buttons
};

struct DoorPage {
    lv_obj_t *holdRing, *status;
    lv_obj_t *open, *close, *stop, *openText, *closeText;
    Hold hold;
    rc_door_cmd_t holdCmd = RC_CMD_OPEN;   // what is being held
    int buttons = -1;          // which are showing, as bits
    uint32_t buttonsAt = 0;    // since when
};
static DoorPage pages[DOOR_PAGES];
static DoorFace faces[DOOR_COUNT], smallFaces[DOOR_COUNT];
static int lastDoor = 0;
static const int BUTTON_Y = 92;   // below the centre
static const int BUTTONS_TOP = LCD_HEIGHT / 2 + BUTTON_Y - 32 - 5;   // 5: a pressed button grows a little

// A tap meant for a button that has just been replaced (Stop, as the door finishes
// opening) must not press the one now in its place.
static const uint32_t BUTTON_SETTLE_MS = 600;
// A door told to move this recently may not say it is moving yet: Stop on the Both page
// includes it.
static const uint32_t JUST_SENT_MS = 5000;
static uint32_t movedAt[DOOR_COUNT];   // when it was last told to open or close; 0: never

static void hold_show(DoorPage &p) {
    bool opening = p.holdCmd == RC_CMD_OPEN;
    show(p.holdRing, p.hold.percent() > 0);
    // Both start empty: Open fills clockwise, Close anticlockwise.
    lv_arc_set_mode(p.holdRing, opening ? LV_ARC_MODE_NORMAL : LV_ARC_MODE_REVERSE);
    lv_arc_set_value(p.holdRing, p.hold.percent());
    lv_obj_set_style_arc_color(p.holdRing, opening ? COL_WARN : COL_OK, LV_PART_INDICATOR);
    set_text(p.openText, p.hold.active && opening ? "Keep holding" : "Hold to open");
    set_text(p.closeText, p.hold.active && !opening ? "Keep holding" : "Hold to close");
}

static void send_command(int i, rc_door_cmd_t cmd) {
    DoorView v = door_view(doors_get(i).snap);   // as it is now, not as last drawn
    if (cmd == RC_CMD_OPEN ? !v.canOpen : cmd == RC_CMD_CLOSE ? !v.canClose : !v.canStop) return;
    doors_command(i, cmd);
    if (cmd != RC_CMD_STOP) movedAt[i] = millis() | 1;
}

static void page_command(int page, rc_door_cmd_t cmd);

// Open and Close: press and hold.
static void hold_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    DoorPage &p = pages[i];
    switch (lv_event_get_code(e)) {
        case LV_EVENT_PRESSED:
            if (millis() - p.buttonsAt < BUTTON_SETTLE_MS) break;
            p.holdCmd = lv_event_get_target(e) == p.open ? RC_CMD_OPEN : RC_CMD_CLOSE;
            p.hold.press(millis());
            hide_toast();   // it would fade half the ring
            break;
        case LV_EVENT_PRESSING:
            // Once a swipe begins LVGL still reports the button as pressed, so look for it here.
            if (lv_indev_get_scroll_obj(lv_indev_get_act())) p.hold.cancel();
            else if (p.hold.still_down(millis())) page_command(i, p.holdCmd);
            break;
        case LV_EVENT_RELEASED:
        case LV_EVENT_PRESS_LOST:   // slid off
            p.hold.cancel();
            break;
        default: return;
    }
    hold_show(p);
}

// From a page's button: to its door, or to both.
static void page_command(int page, rc_door_cmd_t cmd) {
    if (page != BOTH) {
        send_command(page, cmd);
        return;
    }
    BothView v = both_view(door_view(doors_get(0).snap), door_view(doors_get(1).snap));
    if (cmd == RC_CMD_OPEN ? !v.canOpen : cmd == RC_CMD_CLOSE ? !v.canClose : !v.canStop) return;
    for (int i = 0; i < DOOR_COUNT; i++) {
        if (cmd == RC_CMD_STOP && movedAt[i] && millis() - movedAt[i] < JUST_SENT_MS) doors_command(i, cmd);
        else send_command(i, cmd);
    }
}

static void stop_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    DoorPage &p = pages[i];
    if (millis() - p.buttonsAt < BUTTON_SETTLE_MS) return;
    page_command(i, RC_CMD_STOP);
}

static lv_obj_t *make_button(lv_obj_t *parent, const char *text, lv_color_t color, lv_obj_t **label = nullptr) {
    lv_obj_t *b = lv_btn_create(parent);
    lv_obj_set_size(b, 220, 64);
    lv_obj_set_style_radius(b, 32, 0);
    lv_obj_set_style_bg_color(b, color, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_PRESS_LOCK);   // sliding off lets go
    lv_obj_t *l = make_label(b, &lv_font_montserrat_20, COL_INK);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
    if (label) *label = l;
    return b;
}

static void build_face(lv_obj_t *t, DoorFace &f, bool small, int x) {
    f.small = small;
    f.name = make_label(t, &lv_font_montserrat_20, COL_TEXT);
    lv_label_set_long_mode(f.name, LV_LABEL_LONG_DOT);   // only if it doesn't fit any way
    lv_label_set_text(f.name, "");

    f.garage = small ? make_garage(t, 130, 88) : make_garage(t, 150, 100);
    lv_obj_align(f.garage.frame, LV_ALIGN_CENTER, x, small ? -47 : -70);

    f.title = make_label(t, small ? &lv_font_montserrat_28 : &lv_font_montserrat_40, COL_TEXT);
    lv_obj_align(f.title, LV_ALIGN_CENTER, x, small ? 17 : 4);
    f.detail = make_label(t, small ? &lv_font_montserrat_16 : &lv_font_montserrat_20, COL_MUTED);
    if (small) lv_obj_set_width(f.detail, 168);   // wraps
    lv_obj_align(f.detail, LV_ALIGN_TOP_MID, x, 233 + (small ? 34 : 31));
}

// Down against the buttons, or up a little when there is a detail to fit in between.
static void set_raised(DoorFace &f, bool raised) {
    if (raised == f.raised) return;
    f.raised = raised;
    const lv_coord_t by = (f.small ? 20 : 24) * (raised ? -1 : 1);
    for (lv_obj_t *o : {f.garage.frame, f.title, f.name}) lv_obj_set_y(o, lv_obj_get_style_y(o, 0) + by);
}

// The door's name, just above its picture. On the door's own page it is kept to one line if
// any size allows; otherwise it wraps to show every word, smaller if that is what it takes.
static void set_name(DoorFace &f, const char *name) {
    if (strcmp(lv_label_get_text(f.name), name) == 0) return;
    static const lv_font_t *const LARGE[] = {&lv_font_montserrat_28, &lv_font_montserrat_24, &lv_font_montserrat_20};
    static const lv_font_t *const SMALL[] = {&lv_font_montserrat_22, &lv_font_montserrat_18, &lv_font_montserrat_16};
    lv_coord_t width = 0, height = 0;
    lv_point_t size;
    auto fits = [&](lv_coord_t w, int lines, lv_coord_t h) {
        width = w;
        for (const lv_font_t *font : f.small ? SMALL : LARGE) {
            height = lines == 1 ? lv_font_get_line_height(font) : h;
            lv_obj_set_style_text_font(f.name, font, 0);
            lv_txt_get_size(&size, name, font, 0, 0, w, LV_TEXT_FLAG_NONE);
            if (size.y <= height) return true;
        }
        return false;
    };
    // 310 is what the round screen has inside the hold ring at one line's height, less for two.
    if (f.small) fits(152, 2, 56);
    else if (!fits(310, 1, 0)) fits(236, 2, 68);
    lv_obj_set_size(f.name, width, min<lv_coord_t>(size.y, height));
    lv_label_set_text(f.name, name);
    lv_obj_align_to(f.name, f.garage.frame, LV_ALIGN_OUT_TOP_MID, 0, -6);
}

static void build_door_page(lv_obj_t *t, int i) {
    DoorPage &p = pages[i];
    void *id = (void *)(intptr_t)i;
    // Only there while a button is held: the picture shows how far open the door is.
    p.holdRing = make_arc(t, 452, 20, COL_WARN);
    lv_arc_set_range(p.holdRing, 0, 100);
    lv_obj_add_flag(p.holdRing, LV_OBJ_FLAG_HIDDEN);

    if (i != BOTH) build_face(t, faces[i], false, 0);
    else
        for (int d = 0; d < DOOR_COUNT; d++) build_face(t, smallFaces[d], true, d ? 86 : -86);

    p.open = make_button(t, "Hold to open", COL_WARN, &p.openText);
    p.close = make_button(t, "Hold to close", COL_OK, &p.closeText);
    for (lv_obj_t *b : {p.open, p.close})
        for (lv_event_code_t c : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST})
            lv_obj_add_event_cb(b, hold_cb, c, id);
    p.stop = make_button(t, i == BOTH ? "STOP BOTH" : "STOP", COL_CRIT);
    lv_obj_add_event_cb(p.stop, stop_cb, LV_EVENT_CLICKED, id);

    p.status = make_label(t, &lv_font_montserrat_20, COL_MUTED);
    lv_obj_align(p.status, LV_ALIGN_BOTTOM_MID, 0, -42);
}

static void update_face(DoorFace &f, const DoorInfo &d, const DoorView &v, bool raised) {
    set_raised(f, raised);
    set_name(f, d.name);
    set_text(f.title, v.title);
    set_text(f.detail, v.detail);
    if (f.tone != v.tone) {
        f.tone = v.tone;
        lv_obj_set_style_text_color(f.title, v.tone == TONE_GREY ? COL_MUTED : COL_TEXT, 0);
        lv_obj_set_style_text_color(f.detail, v.tone == TONE_PROBLEM ? COL_CRIT : COL_MUTED, 0);
    }
    if (f.live != (v.position >= 0)) {
        f.live = v.position >= 0;
        garage_color(f.garage, f.live ? COL_SOFT : COL_TRACK);   // greyed when only a memory
    }
    if (v.position >= 0) garage_set(f.garage, v.position);
}

static bool checking = false;

static const char *const SENDING = LV_SYMBOL_UPLOAD " Sending...";

static void set_status(DoorPage &p, const char *text) {
    if (strcmp(lv_label_get_text(p.status), text) == 0) return;
    lv_obj_set_style_text_font(p.status, checking || text == SENDING ? &lv_font_montserrat_16 : &lv_font_montserrat_20, 0);
    lv_label_set_text(p.status, text);
}

static void update_buttons(DoorPage &p, const BothView &v, const char *status) {
    set_status(p, status);
    int buttons = (v.canOpen ? 1 : 0) | (v.canClose ? 2 : 0) | (v.canStop ? 4 : 0);
    if (buttons == p.buttons) return;
    p.buttons = buttons;
    p.buttonsAt = millis();
    p.hold.cancel();
    bool both = v.canOpen && v.canClose;
    lv_obj_set_width(p.open, both ? 166 : 220);
    lv_obj_set_width(p.close, both ? 166 : 220);
    lv_obj_align(p.open, LV_ALIGN_CENTER, both ? -88 : 0, BUTTON_Y);
    lv_obj_align(p.close, LV_ALIGN_CENTER, both ? 88 : 0, BUTTON_Y);
    lv_obj_align(p.stop, LV_ALIGN_CENTER, 0, BUTTON_Y);
    show(p.open, v.canOpen);
    show(p.close, v.canClose);
    show(p.stop, v.canStop);
    hold_show(p);
}

// Says what became of each command. Both doors can fail together, so neither message may
// hide the other, and each says which door it means.
static void report_results(const DoorInfo *d) {
    static uint32_t seen[DOOR_COUNT], wrongAt[DOOR_COUNT];
    static String wrong[DOOR_COUNT];
    bool failed = false, sentOk = false;
    for (int i = 0; i < DOOR_COUNT; i++) {
        if (d[i].resultSeq == seen[i]) continue;
        seen[i] = d[i].resultSeq;
        const char *w = door_result_text(d[i].result, d[i].error);
        wrong[i] = w ? w : "";
        wrongAt[i] = millis();
        (w ? failed : sentOk) = true;
    }
    if (failed) {
        int page = lv_obj_get_x(lv_tileview_get_tile_act(tv)) / LCD_WIDTH, n = 0, last = 0;
        String all;
        bool same = true;
        for (int i = 0; i < DOOR_COUNT; i++) {
            if (wrong[i].isEmpty() || millis() - wrongAt[i] >= TOAST_MS) continue;
            if (n++) same = same && wrong[i] == wrong[last];
            last = i;
            all += String(n > 1 ? "\n" : "") + d[i].name + "\n" + wrong[i];
        }
        if (n == DOOR_COUNT && same) all = "Both doors\n" + wrong[last];
        else if (n == 1 && page == last) all = wrong[last];   // its name is already on the page
        ui_flash_message(all.c_str());
    }
    if (failed || sentOk) sound_play(failed ? SND_ALERT : SND_SENT);
}

// BOOT was tapped: the status line says "Checking..." until each door has been asked. Long
// enough to be read, as the answers usually come at once; never for good.
static uint32_t checkingSince = 0, checkingSeq[DOOR_COUNT];

void ui_show_checking() {
    checking = true;
    checkingSince = millis();
    for (int i = 0; i < DOOR_COUNT; i++) checkingSeq[i] = doors_get(i).checkSeq;
    for (DoorPage &p : pages) set_status(p, LV_SYMBOL_REFRESH " Checking...");   // now, not at the next update
}

static void update_doors(const String &usualStatus) {
    DoorInfo d[DOOR_COUNT];
    DoorView v[DOOR_COUNT];
    bool asked = true;
    for (int i = 0; i < DOOR_COUNT; i++) {
        d[i] = doors_get(i);
        asked = asked && d[i].checkSeq != checkingSeq[i];
    }
    uint32_t shown = millis() - checkingSince;
    if ((asked && shown >= 800) || shown > 12000) checking = false;
    String statusBar = checking ? String(LV_SYMBOL_REFRESH " Checking...") : usualStatus;
    for (int i = 0; i < DOOR_COUNT; i++) {
        v[i] = door_view(d[i].snap);
        update_face(faces[i], d[i], v[i], *v[i].detail);
        update_buttons(pages[i], {v[i].canOpen, v[i].canClose, v[i].canStop}, d[i].busy ? SENDING : statusBar.c_str());
    }
    // Side by side, they stay level.
    for (int i = 0; i < DOOR_COUNT; i++) update_face(smallFaces[i], d[i], v[i], *v[0].detail || *v[1].detail);
    update_buttons(pages[BOTH], both_view(v[0], v[1]), d[0].busy || d[1].busy ? SENDING : statusBar.c_str());
    report_results(d);
}

// ---------------------------------------------------------------- other pages

static void build_battery(lv_obj_t *t) {
    arcBatt = make_arc(t, 452, 20, COL_OK);
    lv_arc_set_range(arcBatt, 0, 100);

    lv_obj_t *cap = make_label(t, &lv_font_montserrat_16, COL_MUTED);
    lv_label_set_text(cap, "BATTERY");
    lv_obj_align(cap, LV_ALIGN_CENTER, 0, -120);

    lblBattPct = make_label(t, &lv_font_montserrat_48, COL_TEXT);
    lv_obj_align(lblBattPct, LV_ALIGN_CENTER, 0, -72);

    lblBattState = make_label(t, &lv_font_montserrat_20, COL_TEXT);
    lv_obj_align(lblBattState, LV_ALIGN_CENTER, 0, -24);

    lblBattDetail = make_label(t, &lv_font_montserrat_20, COL_MUTED);
    lv_obj_set_style_text_line_space(lblBattDetail, 6, 0);
    lv_obj_align(lblBattDetail, LV_ALIGN_CENTER, 0, 60);

    lv_obj_t *hint = make_label(t, &lv_font_montserrat_14, COL_MUTED);
    lv_label_set_text(hint, "PWR: tap = screen  \xE2\x80\xA2  hold 2s = off");
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -46);
}

// ---- firmware updates, on the Device page

static lv_obj_t *updButton, *updButtonText, *updNote, *updRing;
static lv_obj_t *installLayer = nullptr, *installRing, *installText;
static Hold updHold;
static bool updPowerOk = false;

// Enough power to finish, so it can't go flat half-way.
static bool update_power_ok(const BatteryInfo &b) { return b.vbus || b.percent >= 50; }

// Before anything that ends in a restart, with no Stop button meanwhile.
static bool doors_at_rest() {
    for (int i = 0; i < DOOR_COUNT; i++) {
        DoorInfo d = doors_get(i);
        if (d.busy || door_is_moving(d.snap)) {
            ui_flash_message("Wait for the door to stop");
            return false;
        }
    }
    return true;
}

static void update_cb(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    bool offered = update_status().state == UPDATE_AVAILABLE && updPowerOk;
    if (code == LV_EVENT_CLICKED) {
        if (!offered) update_check();
        return;
    }
    if (code == LV_EVENT_PRESSED && offered) updHold.press(millis());
    else if (code == LV_EVENT_PRESSING) {
        if (lv_indev_get_scroll_obj(lv_indev_get_act())) updHold.cancel();
        else if (updHold.still_down(millis()) && doors_at_rest()) update_install();
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) updHold.cancel();
    show(updRing, updHold.percent() > 0);
    lv_arc_set_value(updRing, updHold.percent());
}

static void update_update(const BatteryInfo &b) {
    UpdateStatus s = update_status();
    if (updPowerOk != update_power_ok(b)) {
        updPowerOk = !updPowerOk;
        updHold.cancel();
        show(updRing, false);
    }
    const char *button = "Check for update";
    String note;
    switch (s.state) {
        case UPDATE_NOT_SET_UP:  button = nullptr; note = "Updates over Wi-Fi aren't set up yet"; break;
        case UPDATE_CHECKING:    button = nullptr; note = LV_SYMBOL_REFRESH " Checking..."; break;
        case UPDATE_UP_TO_DATE:  note = "Up to date"; break;
        case UPDATE_FAILED:      note = s.error; break;
        case UPDATE_AVAILABLE:
            note = String("Version ") + s.latest + (updPowerOk ? "" : "\nConnect USB to install it");
            button = !updPowerOk ? nullptr : updHold.active ? "Keep holding" : "Hold to install";
            break;
        default: button = nullptr;
    }
    show(updButton, button != nullptr);
    if (button) set_text(updButtonText, button);
    set_text(updNote, note.c_str());

    bool installing = s.state == UPDATE_INSTALLING || s.state == UPDATE_INSTALLED;
    if (!installing) {
        if (installLayer) lv_obj_del(installLayer);
        installLayer = nullptr;
        return;
    }
    if (!installLayer) {   // over everything: no door buttons while this is going on
        installLayer = make_layer();
        installRing = make_arc(installLayer, 452, 20, COL_ACCENT);
        lv_arc_set_range(installRing, 0, 100);
        installText = make_label(installLayer, &lv_font_montserrat_40, COL_TEXT);
        lv_obj_align(installText, LV_ALIGN_CENTER, 0, -30);
        lv_obj_t *l = make_label(installLayer, &lv_font_montserrat_20, COL_MUTED);
        lv_label_set_text(l, (String("Installing ") + s.latest + "\nDon't switch off").c_str());
        lv_obj_align(l, LV_ALIGN_CENTER, 0, 40);
    }
    lv_arc_set_value(installRing, s.percent);
    set_text(installText, s.state == UPDATE_INSTALLED ? "Restarting" : (String(s.percent) + "%").c_str());
}

static void build_info(lv_obj_t *t) {
    arcRam = make_arc(t, 452, 20, COL_ACCENT);   // internal RAM (heap) in use
    arcPsram = make_arc(t, 396, 12, COL_SOFT);   // PSRAM in use
    lv_arc_set_range(arcRam, 0, 100);
    lv_arc_set_range(arcPsram, 0, 100);

    lv_obj_t *cap = make_label(t, &lv_font_montserrat_16, COL_MUTED);
    lv_label_set_text(cap, "DEVICE");
    lv_obj_align(cap, LV_ALIGN_TOP_MID, 0, 62);

    lblInfo = make_label(t, &lv_font_montserrat_20, COL_TEXT);
    lv_obj_set_style_text_line_space(lblInfo, 4, 0);
    lv_obj_align(lblInfo, LV_ALIGN_CENTER, 0, -90);

    lv_obj_t *line = lv_obj_create(t);
    lv_obj_set_size(line, 180, 2);
    lv_obj_set_style_bg_color(line, COL_TRACK, 0);
    lv_obj_set_style_border_width(line, 0, 0);
    lv_obj_align(line, LV_ALIGN_CENTER, 0, -36);

    lv_obj_t *fwCap = make_label(t, &lv_font_montserrat_16, COL_MUTED);
    lv_label_set_text(fwCap, "FIRMWARE");
    lv_obj_align(fwCap, LV_ALIGN_CENTER, 0, -14);

    lv_obj_t *fw = make_label(t, &lv_font_montserrat_28, COL_TEXT);
    lv_label_set_long_mode(fw, LV_LABEL_LONG_DOT);   // development builds have long versions
    lv_obj_set_size(fw, 300, 34);
    lv_label_set_text(fw, FW_VERSION);
    lv_obj_align(fw, LV_ALIGN_CENTER, 0, 16);

    updRing = make_arc(t, 452, 20, COL_OK);
    lv_arc_set_range(updRing, 0, 100);
    lv_obj_add_flag(updRing, LV_OBJ_FLAG_HIDDEN);
    updButton = make_button(t, "Check for update", COL_ACCENT, &updButtonText);
    lv_obj_align(updButton, LV_ALIGN_CENTER, 0, 76);
    for (lv_event_code_t c : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST, LV_EVENT_CLICKED})
        lv_obj_add_event_cb(updButton, update_cb, c, NULL);
    updNote = make_label(t, &lv_font_montserrat_16, COL_MUTED);
    lv_label_set_long_mode(updNote, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(updNote, 230);
    lv_obj_align(updNote, LV_ALIGN_TOP_MID, 0, 233 + 118);
}

// ---- factory reset, on a page of its own after the Device page

static const uint32_t RESET_HOLD_MS = 5000;
static lv_obj_t *resetRing, *resetText;
static Hold resetHold;
static bool resetAsked = false;

static void reset_cb(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) resetHold.press(millis());
    else if (code == LV_EVENT_PRESSING) {
        if (lv_indev_get_scroll_obj(lv_indev_get_act())) resetHold.cancel();
        else if (resetHold.still_down(millis()) && doors_at_rest()) resetAsked = true;
    } else resetHold.cancel();
    show(resetRing, resetHold.percent() > 0);
    lv_arc_set_value(resetRing, resetHold.percent());
    set_text(resetText, resetHold.active ? "Keep holding" : "Hold to reset");
}

static void build_reset(lv_obj_t *t) {
    resetHold.need = RESET_HOLD_MS;
    resetRing = make_arc(t, 452, 20, COL_CRIT);
    lv_arc_set_range(resetRing, 0, 100);
    lv_obj_add_flag(resetRing, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *cap = make_label(t, &lv_font_montserrat_16, COL_MUTED);
    lv_label_set_text(cap, "FACTORY RESET");
    lv_obj_align(cap, LV_ALIGN_TOP_MID, 0, 62);

    lv_obj_t *what = make_label(t, &lv_font_montserrat_20, COL_TEXT);
    lv_label_set_long_mode(what, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(what, 340);
    lv_label_set_text(what, "Erases the Wi-Fi networks, doors, access codes, name and settings.");
    lv_obj_align(what, LV_ALIGN_CENTER, 0, -70);

    lv_obj_t *b = make_button(t, "Hold to reset", COL_CRIT, &resetText);
    show(b, true);
    lv_obj_align(b, LV_ALIGN_CENTER, 0, 40);
    for (lv_event_code_t c : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST})
        lv_obj_add_event_cb(b, reset_cb, c, NULL);

    lv_obj_t *note = make_label(t, &lv_font_montserrat_16, COL_MUTED);
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(note, 270);
    lv_label_set_text(note, "Hold for 5 seconds. The firmware stays at this version.");
    lv_obj_align(note, LV_ALIGN_TOP_MID, 0, 233 + 92);
}

bool ui_take_reset() {
    bool asked = resetAsked;
    resetAsked = false;
    return asked;
}

// Brightness sliders move in 5% steps (slider value = step, 1..20); settings keep the 0-255 level.
static const int BRIGHT_STEP_PCT = 5, BRIGHT_STEPS = 100 / BRIGHT_STEP_PCT;
static uint8_t step_to_level(int step) { return (step * BRIGHT_STEP_PCT * 255 + 50) / 100; }
static int level_to_step(uint8_t level) {
    int step = (level * 100 / 255 + BRIGHT_STEP_PCT / 2) / BRIGHT_STEP_PCT;
    return constrain(step, 1, BRIGHT_STEPS);
}

// Two pages alike: the settings used on battery, and those used when plugged in.
struct DisplayPage {
    DisplaySettings *set;
    lv_obj_t *sldBright, *lblBright, *sldDimLevel, *lblDimLevel, *sldDim, *lblDim, *sldOff, *lblOff;
};
static DisplayPage displayPages[POWER_SOURCES];

static bool let_go(lv_event_code_t code) { return code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST; }

// Either brightness shows on the panel while its slider is held, then the panel goes back to
// what is in use: this may be the page for the other power source.
static void preview_level(lv_event_t *e, uint8_t level) {
    lv_event_code_t code = lv_event_get_code(e);
    if (let_go(code)) {
        display_set_brightness(settings.now().brightness);
        settings_save();   // only write flash on release
    } else if (lv_slider_is_dragged(lv_event_get_target(e)) || code == LV_EVENT_PRESSED) {
        display_set_brightness(level);
    }
}

static void bright_cb(lv_event_t *e) {
    DisplayPage &p = *(DisplayPage *)lv_event_get_user_data(e);
    int step = lv_slider_get_value(p.sldBright);
    lv_label_set_text_fmt(p.lblBright, "Brightness  %d%%", step * BRIGHT_STEP_PCT);
    p.set->brightness = step_to_level(step);
    preview_level(e, p.set->brightness);
}

static void dim_level_cb(lv_event_t *e) {
    DisplayPage &p = *(DisplayPage *)lv_event_get_user_data(e);
    int step = lv_slider_get_value(p.sldDimLevel);
    lv_label_set_text_fmt(p.lblDimLevel, "Dimmed  %d%%", step * BRIGHT_STEP_PCT);
    p.set->dimBrightness = step_to_level(step);
    preview_level(e, p.set->dimBrightness);
}

static void dim_cb(lv_event_t *e) {
    DisplayPage &p = *(DisplayPage *)lv_event_get_user_data(e);
    uint16_t secs = DIM_STEPS[lv_slider_get_value(p.sldDim)];
    lv_label_set_text_fmt(p.lblDim, "Auto-dim  %s", fmt_dim(secs).c_str());
    p.set->dimSecs = secs;
    if (let_go(lv_event_get_code(e))) settings_save();
}

static void off_cb(lv_event_t *e) {
    DisplayPage &p = *(DisplayPage *)lv_event_get_user_data(e);
    uint16_t mins = OFF_STEPS[lv_slider_get_value(p.sldOff)];
    if (mins == 0) lv_label_set_text(p.lblOff, "Power off  never");
    else if (mins < 60) lv_label_set_text_fmt(p.lblOff, "Power off  %d min", mins);
    else lv_label_set_text_fmt(p.lblOff, "Power off  %d h", mins / 60);
    p.set->offMins = mins;
    if (let_go(lv_event_get_code(e))) settings_save();
}

static lv_obj_t *make_slider(lv_obj_t *parent, lv_coord_t y, lv_color_t color) {
    lv_obj_t *s = lv_slider_create(parent);
    lv_obj_set_size(s, 300, 14);
    lv_obj_align(s, LV_ALIGN_CENTER, 0, y);
    lv_obj_set_ext_click_area(s, 14);   // leaves room between sliders to swipe the page
    lv_obj_set_style_bg_color(s, COL_TRACK, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, color, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, COL_TEXT, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, 8, LV_PART_KNOB);
    return s;
}

static void make_setting(lv_obj_t *t, lv_coord_t y, lv_color_t color, int lo, int hi, int value,
                              lv_event_cb_t cb, DisplayPage &p, lv_obj_t *&label, lv_obj_t *&slider) {
    label = make_label(t, &lv_font_montserrat_20, COL_TEXT);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, y);
    slider = make_slider(t, y + 30, color);
    lv_slider_set_range(slider, lo, hi);
    lv_slider_set_value(slider, value, LV_ANIM_OFF);
    for (lv_event_code_t c : {LV_EVENT_VALUE_CHANGED, LV_EVENT_PRESSED, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST})
        lv_obj_add_event_cb(slider, cb, c, &p);
    lv_event_send(slider, LV_EVENT_VALUE_CHANGED, NULL);   // writes the label
}

static int step_at(const uint16_t *steps, int n, uint16_t value) {   // the last one not above it
    int at = 0;
    for (int i = 0; i < n; i++)
        if (steps[i] <= value) at = i;
    return at;
}

static void build_display(lv_obj_t *t, PowerSource source) {
    DisplayPage &p = displayPages[source];
    p.set = &settings.display[source];
    const DisplaySettings d = *p.set;

    lv_obj_t *cap = make_label(t, &lv_font_montserrat_16, COL_MUTED);
    lv_label_set_text(cap, source == ON_BATTERY ? LV_SYMBOL_BATTERY_3 " ON BATTERY" : LV_SYMBOL_CHARGE " PLUGGED IN");
    lv_obj_align(cap, LV_ALIGN_TOP_MID, 0, 46);

    make_setting(t, -133, COL_ACCENT, 1, BRIGHT_STEPS, level_to_step(d.brightness), bright_cb, p, p.lblBright, p.sldBright);
    make_setting(t, -67, COL_MUTED, 1, BRIGHT_STEPS, level_to_step(d.dimBrightness), dim_level_cb, p, p.lblDimLevel, p.sldDimLevel);
    make_setting(t, -1, COL_SOFT, 0, N_DIM_STEPS - 1, step_at(DIM_STEPS, N_DIM_STEPS, d.dimSecs), dim_cb, p, p.lblDim, p.sldDim);
    make_setting(t, 65, COL_SOFT, 0, N_OFF_STEPS - 1, step_at(OFF_STEPS, N_OFF_STEPS, d.offMins), off_cb, p, p.lblOff, p.sldOff);

    lv_obj_t *hint = make_label(t, &lv_font_montserrat_14, COL_MUTED);
    lv_label_set_text(hint, "Swipe for more pages\nPress BOOT to go back");
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -50);
}

static void build_on_battery(lv_obj_t *t) { build_display(t, ON_BATTERY); }
static void build_plugged_in(lv_obj_t *t) { build_display(t, PLUGGED_IN); }

static void set_trash_label(lv_obj_t *btn, bool armed) {
    lv_obj_t *l = lv_obj_get_child(btn, 0);
    lv_label_set_text(l, armed ? "Delete?" : LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_font(l, armed ? &lv_font_montserrat_16 : &lv_font_montserrat_28, 0);
    lv_obj_set_style_bg_color(btn, armed ? COL_CRIT : COL_TRACK, 0);
}

static void disarm() {
    if (armedBtn) set_trash_label(armedBtn, false);
    armedBtn = nullptr;
    if (disarmTimer) {
        lv_timer_del(disarmTimer);
        disarmTimer = nullptr;
    }
}

static void disarm_timer_cb(lv_timer_t *) {
    disarmTimer = nullptr;  // one-shot: LVGL deletes it after this returns
    if (armedBtn) set_trash_label(armedBtn, false);
    armedBtn = nullptr;
}

static void forget_cb(lv_event_t *e) {
    lv_obj_t *btn = lv_event_get_target(e);
    if (armedBtn != btn) {
        disarm();
        armedBtn = btn;
        set_trash_label(btn, true);
        disarmTimer = lv_timer_create(disarm_timer_cb, 3000, NULL);
        lv_timer_set_repeat_count(disarmTimer, 1);
        return;
    }
    size_t idx = (size_t)(uintptr_t)lv_event_get_user_data(e);
    String ssid = idx < wifiSsids.size() ? wifiSsids[idx] : String();
    disarm();
    if (ssid.isEmpty()) return;
    net_forget(ssid);
    ui_flash_message((String("Forgot ") + ssid).c_str());
}

static void rebuild_wifi_list(const NetStatus &n) {
    disarm();
    lv_obj_clean(wifiList);
    wifiSsids = net_saved_ssids();
    if (wifiSsids.empty()) {
        lv_obj_t *l = make_label(wifiList, &lv_font_montserrat_20, COL_MUTED);
        lv_label_set_text(l, "No saved networks");
        return;
    }
    for (size_t i = 0; i < wifiSsids.size(); i++) {
        bool current = n.mode == NET_CONNECTED && wifiSsids[i] == n.ssid;
        lv_obj_t *row = lv_obj_create(wifiList);
        lv_obj_set_size(row, lv_pct(100), 52);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *name = make_label(row, &lv_font_montserrat_20, current ? COL_ACCENT : COL_TEXT);
        lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_LEFT, 0);
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        lv_obj_set_width(name, 200);
        lv_label_set_text(name, ((current ? LV_SYMBOL_WIFI " " : "") + wifiSsids[i]).c_str());
        lv_obj_align(name, LV_ALIGN_LEFT_MID, 4, 0);

        lv_obj_t *btn = lv_btn_create(row);
        lv_obj_set_size(btn, 96, 42);
        lv_obj_align(btn, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_set_style_radius(btn, 21, 0);
        lv_obj_set_style_shadow_width(btn, 0, 0);
        lv_obj_t *bl = make_label(btn, &lv_font_montserrat_16, COL_TEXT);
        lv_obj_center(bl);
        set_trash_label(btn, false);
        lv_obj_add_event_cb(btn, forget_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
    }
}

static void build_wifi(lv_obj_t *t) {
    arcWifi = make_arc(t, 452, 20, COL_OK);
    lv_arc_set_range(arcWifi, 0, 100);

    lblWifiCap = make_label(t, &lv_font_montserrat_16, COL_MUTED);
    lv_label_set_text(lblWifiCap, "SAVED WI-FI");
    lv_obj_set_style_text_line_space(lblWifiCap, 4, 0);
    lv_obj_align(lblWifiCap, LV_ALIGN_TOP_MID, 0, 66);

    wifiList = lv_obj_create(t);
    lv_obj_set_size(wifiList, 320, 270);
    lv_obj_align(wifiList, LV_ALIGN_CENTER, 0, 24);
    lv_obj_set_style_bg_opa(wifiList, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(wifiList, 0, 0);
    lv_obj_set_style_pad_all(wifiList, 0, 0);
    lv_obj_set_style_pad_row(wifiList, 4, 0);
    lv_obj_set_flex_flow(wifiList, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(wifiList, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scroll_dir(wifiList, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(wifiList, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *hint = make_label(t, &lv_font_montserrat_14, COL_MUTED);
    lv_label_set_text(hint, "Tap " LV_SYMBOL_CLOSE " twice to forget\nHold BOOT 3s to add a network");
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -52);
}

// ---- Sound page
static void sound_toggle_cb(lv_event_t *) {
    settings.soundOn = lv_obj_has_state(swSound, LV_STATE_CHECKED);
    settings_save();
    if (settings.soundOn) sound_play(SND_PREVIEW);
}

static void vol_cb(lv_event_t *e) {
    int step = lv_slider_get_value(sldVol);
    settings.volume = step * 5;
    lv_label_set_text_fmt(lblVol, "Volume  %d%%", settings.volume);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        settings_save();
        sound_play(SND_PREVIEW);
    }
}

static lv_obj_t *make_switch(lv_obj_t *parent, const char *text, lv_coord_t x, lv_coord_t y, bool on,
                             lv_event_cb_t cb) {
    lv_obj_t *lbl = make_label(parent, &lv_font_montserrat_16, COL_TEXT);
    lv_label_set_text(lbl, text);
    lv_obj_align(lbl, LV_ALIGN_CENTER, x, y - 30);
    lv_obj_t *sw = lv_switch_create(parent);
    lv_obj_set_size(sw, 64, 32);
    lv_obj_align(sw, LV_ALIGN_CENTER, x, y);
    lv_obj_set_style_bg_color(sw, COL_TRACK, LV_PART_MAIN);
    lv_obj_set_style_bg_color(sw, COL_ACCENT, (lv_style_selector_t)LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(sw, COL_TEXT, LV_PART_KNOB);
    lv_obj_set_ext_click_area(sw, 16);
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return sw;
}

static void build_sound(lv_obj_t *t) {
    lv_obj_t *cap = make_label(t, &lv_font_montserrat_16, COL_MUTED);
    lv_label_set_text(cap, "SOUND");
    lv_obj_align(cap, LV_ALIGN_TOP_MID, 0, 58);

    swSound = make_switch(t, "Sound", 0, -50, settings.soundOn, sound_toggle_cb);

    lblVol = make_label(t, &lv_font_montserrat_20, COL_TEXT);
    lv_obj_align(lblVol, LV_ALIGN_CENTER, 0, 30);
    sldVol = make_slider(t, 64, COL_ACCENT);
    lv_slider_set_range(sldVol, 1, 20);   // 5..100%
    lv_slider_set_value(sldVol, constrain(settings.volume / 5, 1, 20), LV_ANIM_OFF);
    lv_obj_add_event_cb(sldVol, vol_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(sldVol, vol_cb, LV_EVENT_RELEASED, NULL);
    lv_event_send(sldVol, LV_EVENT_VALUE_CHANGED, NULL);
}

static void build_setup_layer() {
    setupLayer = make_layer();

    setupTitle = make_label(setupLayer, &lv_font_montserrat_20, COL_ACCENT);
    lv_obj_align(setupTitle, LV_ALIGN_TOP_MID, 0, 36);

    setupQr = lv_qrcode_create(setupLayer, 190, lv_color_hex(0x000000), lv_color_hex(0xFFFFFF));
    lv_obj_set_style_border_color(setupQr, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(setupQr, 8, 0);
    lv_obj_align(setupQr, LV_ALIGN_CENTER, 0, -46);

    setupBody = make_label(setupLayer, &lv_font_montserrat_16, COL_TEXT);
    lv_label_set_long_mode(setupBody, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(setupBody, 330);
    lv_obj_align(setupBody, LV_ALIGN_CENTER, 0, 118);

    lv_obj_add_flag(setupLayer, LV_OBJ_FLAG_HIDDEN);
}

void ui_init() {
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, COL_BG, 0);
    lv_obj_set_style_text_color(scr, COL_TEXT, 0);

    tv = lv_tileview_create(scr);
    lv_obj_set_style_bg_color(tv, COL_BG, 0);
    lv_obj_set_scrollbar_mode(tv, LV_SCROLLBAR_MODE_OFF);
    void (*const build[])(lv_obj_t *) = {build_on_battery, build_plugged_in, build_sound, build_wifi, build_battery, build_info, build_reset};
    const int n = FIRST_SETTINGS_TILE + sizeof(build) / sizeof(build[0]);
    for (int i = 0; i < n; i++) {
        // Doors and settings are separate runs of pages: no swipe crosses between them.
        bool first = i == 0 || i == FIRST_SETTINGS_TILE, last = i == FIRST_SETTINGS_TILE - 1 || i == n - 1;
        lv_obj_t *t = lv_tileview_add_tile(tv, i, 0, (lv_dir_t)((first ? 0 : LV_DIR_LEFT) | (last ? 0 : LV_DIR_RIGHT)));
        if (i < FIRST_SETTINGS_TILE) build_door_page(t, i);
        else build[i - FIRST_SETTINGS_TILE](t);
    }
    lv_obj_add_event_cb(tv, [](lv_event_t *) {
        lv_coord_t x = lv_obj_get_x(lv_tileview_get_tile_act(tv)) / LCD_WIDTH;
        if (x < DOOR_PAGES) lastDoor = x;
        // The Device page looks for an update by itself, once each time the remote starts.
        if (x == DEVICE_TILE && update_status().state == UPDATE_IDLE) update_check();
    }, LV_EVENT_VALUE_CHANGED, NULL);

    ui_show_last_door();   // LVGL has no current page, and no swipe limits, until one is set

    build_setup_layer();

    scrim = make_layer();
    lv_obj_set_style_bg_color(scrim, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scrim, LV_OPA_60, 0);
    lv_obj_clear_flag(scrim, LV_OBJ_FLAG_CLICKABLE);   // the page still works through it
    lv_obj_add_flag(scrim, LV_OBJ_FLAG_HIDDEN);

    toast = make_label(lv_layer_top(), &lv_font_montserrat_24, COL_TEXT);
    lv_obj_set_style_bg_color(toast, lv_color_hex(0x3A424B), 0);
    lv_obj_set_style_bg_opa(toast, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(toast, lv_color_hex(0x7C8794), 0);
    lv_obj_set_style_radius(toast, 22, 0);
    lv_obj_add_flag(toast, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(toast, [](lv_event_t *) { hide_toast(); }, LV_EVENT_PRESSED, NULL);
    lv_obj_add_flag(toast, LV_OBJ_FLAG_HIDDEN);
}

void ui_show_last_door() { lv_obj_set_tile_id(tv, lastDoor, 0, LV_ANIM_OFF); }
void ui_show_settings() { lv_obj_set_tile_id(tv, FIRST_SETTINGS_TILE, 0, LV_ANIM_OFF); }
bool ui_in_settings() { return lv_obj_get_x(lv_tileview_get_tile_act(tv)) / LCD_WIDTH >= FIRST_SETTINGS_TILE; }

// ---------------------------------------------------------------- update

static void update_setup(const NetStatus &n) {
    if (n.mode != NET_AP_PORTAL) {
        show(setupLayer, false);
        return;
    }
    set_text(setupTitle, "SETUP");
    String qr = "WIFI:T:WPA;S:" + n.apName + ";P:" + n.apPassword + ";;";
    if (qr != lastQr) {
        lastQr = qr;
        lv_qrcode_update(setupQr, qr.c_str(), qr.length());
    }
    lv_label_set_recolor(setupBody, true);
    String body = "Scan, or join Wi-Fi #4C9BE8 " + n.apName + "#\npassword #4C9BE8 " + n.apPassword +
                  "#\nthen open #4C9BE8 http://" + n.apIp + "#";
    set_text(setupBody, body.c_str());
    show(setupLayer, true);
}

static void update_battery(const BatteryInfo &b) {
    if (!b.present) {
        lv_arc_set_value(arcBatt, 0);
        lv_label_set_text(lblBattPct, "--");
        lv_label_set_text(lblBattState, b.vbus ? "USB powered, no battery" : "No battery");
    } else {
        lv_arc_set_value(arcBatt, b.percent);
        lv_color_t c = b.charging ? COL_ACCENT : b.percent <= 15 ? COL_CRIT : b.percent <= 30 ? COL_WARN : COL_OK;
        lv_obj_set_style_arc_color(arcBatt, c, LV_PART_INDICATOR);
        lv_label_set_text_fmt(lblBattPct, "%d%%", b.percent);
        String st = b.charging ? String(LV_SYMBOL_CHARGE " Charging \xE2\x80\xA2 ") + b.chargeState
                  : b.full && b.vbus ? String("Full \xE2\x80\xA2 on USB")
                  : b.vbus ? String("On USB \xE2\x80\xA2 ") + b.chargeState
                  : String("On battery");
        lv_label_set_text(lblBattState, st.c_str());
    }
    char d[160];
    snprintf(d, sizeof(d), "Battery   %.2f V\nUSB   %s\nSystem   %.2f V\nPMU   %.0f °C",
             b.battMv / 1000.0f, b.vbus ? String(b.vbusMv / 1000.0f, 2).c_str() : "--",
             b.sysMv / 1000.0f, b.pmuTempC);
    // String temporaries above live until the end of the full expression, so %s is safe.
    lv_label_set_text(lblBattDetail, d);
}

static void update_info() {
    uint32_t up = millis() / 1000;
    String s = "Up " + fmt_duration(up) + "\n";
    size_t ramTotal = heap_caps_get_total_size(MALLOC_CAP_INTERNAL);
    size_t ramFree = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    size_t psTotal = ESP.getPsramSize(), psFree = ESP.getFreePsram();
    int ramPct = ramTotal ? 100 - (int)(ramFree * 100 / ramTotal) : 0;
    int psPct = psTotal ? 100 - (int)(psFree * 100 / psTotal) : 0;
    lv_arc_set_value(arcRam, ramPct);
    lv_arc_set_value(arcPsram, psPct);
    lv_obj_set_style_arc_color(arcRam, level_color(ramPct, COL_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arcPsram, level_color(psPct, COL_SOFT), LV_PART_INDICATOR);
    s += "RAM " + String(ramPct) + "%\nPSRAM " + String(psPct) + "%";
    set_text(lblInfo, s.c_str());
}

void ui_update(const BatteryInfo &b, const NetStatus &n) {
    update_setup(n);

    time_t now = time(nullptr);
    String bar;
    if (now > 1700000000) bar += fmt_local(now, "%H:%M") + "   ";   // once the clock is set
    if (n.mode == NET_CONNECTED) bar += LV_SYMBOL_WIFI "   ";
    bar += battery_symbol(b);
    if (b.percent >= 0) bar += " " + String(b.percent) + "%";
    update_doors(bar);
    if (toastTimer) fit_scrim();   // the page may have changed
    update_update(b);

    static uint32_t lastSlow = 0;
    if (lastSlow && millis() - lastSlow < 1000) return;
    lastSlow = millis() | 1;
    update_battery(b);
    update_info();

    // Wi-Fi page ring: signal strength, -90 dBm (empty) .. -50 dBm (full).
    if (n.mode == NET_CONNECTED) {
        int pct = constrain((n.rssi + 90) * 100 / 40, 0, 100);
        lv_arc_set_value(arcWifi, pct);
        lv_obj_set_style_arc_color(arcWifi, n.rssi > -67 ? COL_OK : n.rssi > -78 ? COL_WARN : COL_CRIT, LV_PART_INDICATOR);
        String cap = String(n.rssi) + " dBm\n" + n.ip;
        lv_label_set_text(lblWifiCap, cap.c_str());
    } else {
        lv_arc_set_value(arcWifi, 0);
        lv_label_set_text(lblWifiCap, "NOT CONNECTED");
    }

    String current = n.mode == NET_CONNECTED ? n.ssid : String();
    if (net_saved_version() != wifiListVersion || current != wifiListCurrent) {
        wifiListVersion = net_saved_version();
        wifiListCurrent = current;
        rebuild_wifi_list(n);
    }
}

static void hide_toast() {
    show(toast, false);
    show(scrim, false);
    if (toastTimer) lv_timer_del(toastTimer);
    toastTimer = nullptr;
}

// On a door page the fade stops short of the buttons: they work while a message is up, and
// a faded Stop would look as if it didn't.
static void fit_scrim() {
    bool buttons = !ui_in_settings() && !installLayer && lv_obj_has_flag(setupLayer, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_height(scrim, buttons ? BUTTONS_TOP : LCD_HEIGHT);
}

// A card over the faded page, always clear of the door buttons. Touching it dismisses it.
void ui_flash_message(const char *msg) {
    const lv_coord_t pad = 26, padV = 22, border = 2, maxText = 340, middle = 210, maxHeight = 190;
    lv_point_t size;
    for (const lv_font_t *font : {&lv_font_montserrat_24, &lv_font_montserrat_20}) {
        lv_obj_set_style_text_font(toast, font, 0);
        lv_txt_get_size(&size, msg, font, 0, 0, maxText, LV_TEXT_FLAG_NONE);
        size.x += 2 * (pad + border);
        size.y += 2 * (padV + border);
        if (size.y <= maxHeight) break;
    }
    lv_obj_set_style_pad_hor(toast, pad, 0);
    lv_obj_set_style_pad_ver(toast, padV, 0);
    lv_obj_set_style_border_width(toast, border, 0);
    lv_obj_set_size(toast, size.x, size.y);
    lv_obj_align(toast, LV_ALIGN_TOP_MID, 0, min<lv_coord_t>(middle - size.y / 2, BUTTONS_TOP - size.y));
    lv_label_set_text(toast, msg);

    hide_toast();   // the one before
    fit_scrim();
    show(scrim, true);
    show(toast, true);
    lv_obj_move_foreground(scrim);
    lv_obj_move_foreground(toast);
    toastTimer = lv_timer_create([](lv_timer_t *) { hide_toast(); },
                                 constrain((uint32_t)strlen(msg) * 70, TOAST_MS, 6000), NULL);
}

// ---------------------------------------------------------------- power animations

static lv_obj_t *powerLayer = nullptr, *powerLabel = nullptr;
static Garage powerGarage;

static void anim_arc_cb(void *obj, int32_t v) { lv_arc_set_value((lv_obj_t *)obj, v); }
static void anim_garage_cb(void *, int32_t v) { garage_set(powerGarage, v); }

static void run_anim(void *obj, lv_anim_exec_xcb_t cb, int32_t from, int32_t to, uint32_t ms,
                     lv_anim_path_cb_t path = lv_anim_path_ease_in_out) {
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, cb);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_time(&a, ms);
    lv_anim_set_path_cb(&a, path);
    lv_anim_start(&a);
}

static void power_layer_delete() {
    if (!powerLayer) return;
    lv_anim_del(&powerGarage, anim_garage_cb);
    lv_obj_del(powerLayer);
    powerLayer = powerLabel = nullptr;
}

static void power_layer_create(const char *text, const lv_font_t *font = &lv_font_montserrat_20) {
    power_layer_delete();
    powerLayer = make_layer();
    powerGarage = make_garage(powerLayer, 170, 118);
    lv_obj_align(powerGarage.frame, LV_ALIGN_CENTER, 0, -40);
    powerLabel = make_label(powerLayer, font, COL_TEXT);
    lv_label_set_long_mode(powerLabel, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(powerLabel, 380);
    lv_label_set_text(powerLabel, text);
    lv_obj_align(powerLabel, LV_ALIGN_CENTER, 0, 80);
    lv_obj_move_foreground(powerLayer);
}

static void pump_ui(uint32_t ms) {
    uint32_t end = millis() + ms;
    while ((int32_t)(end - millis()) > 0) {
        lv_timer_handler();
        delay(5);
    }
}

void ui_show_hold_to_off(uint32_t heldMs, uint32_t totalMs) {
    power_layer_create("Keep holding to power off");
    lv_obj_t *ring = make_arc(powerLayer, 452, 14, COL_ACCENT);
    lv_arc_set_bg_angles(ring, 0, 360);
    lv_arc_set_rotation(ring, 270);
    lv_arc_set_range(ring, 0, 1000);
    int32_t start = min<uint32_t>(heldMs, totalMs) * 1000 / totalMs;
    run_anim(ring, anim_arc_cb, start, 1000, totalMs > heldMs ? totalMs - heldMs : 1, lv_anim_path_linear);
}

void ui_hide_hold_to_off() { power_layer_delete(); }

void ui_play_shutdown() {
    power_layer_create("Goodbye", &lv_font_montserrat_32);
    garage_set(powerGarage, 100);
    run_anim(&powerGarage, anim_garage_cb, 100, 0, 1500);
    pump_ui(2500);   // long enough to notice when it powers off by itself
}

void ui_play_notice(const char *text, uint32_t ms) {
    power_layer_create(text);
    pump_ui(ms);
}

void ui_play_boot() {
    power_layer_create(settings.name.isEmpty() ? "Door Remote" : (settings.name + " Door Remote").c_str(),
                       &lv_font_montserrat_32);
    run_anim(&powerGarage, anim_garage_cb, 0, 100, 900);
    pump_ui(1100);
    power_layer_delete();
}
