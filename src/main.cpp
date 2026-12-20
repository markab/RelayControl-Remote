// RelayControl-Remote: opens, closes and stops two RelayControl garage doors over Wi-Fi.
// Waveshare ESP32-S3-Touch-AMOLED-1.75C. Grown from claude-gadget.
//
// Controls
//   PWR tap        screen on/off
//   PWR hold 2s    power off (press PWR again to power on; PMU forces off at 6s)
//   BOOT tap       ask the controllers again now; in settings, back to the doors
//   BOOT twice     settings
//   BOOT hold 3s   open the setup hotspot (Wi-Fi, doors)
//   Screen tap     wake (when off); swipe between pages

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <lvgl.h>
#include <esp_sleep.h>
#include <driver/gpio.h>
#include "board.h"
#include "settings.h"
#include "auto_off.h"
#include "clicks.h"
#include "power.h"
#include "display.h"
#include "net.h"
#include "doors.h"
#include "ui.h"
#include "sound.h"
#include "update.h"
#include "factory_reset.h"

static const uint16_t LOW_BATT_OFF_MV = 3300;      // auto power-off threshold
static const uint32_t BOOT_HOLD_MS = 3000;
static const uint16_t SETUP_OFF_MINS = 5;          // at least, with the setup hotspot open

static bool dimmed = false;
static uint32_t lastButton = 0;   // either button, or USB plugged in or out
static uint32_t lowBattSince = 0;
static AutoOff autoOff;

// PWR hold-to-power-off animation state
static const uint32_t PWR_LONG_MS = 2000;   // matches the PMU IRQ level time
static const uint32_t HOLD_SHOW_MS = 350;   // quick taps never show the overlay
static uint32_t keyDownAt = 0;
static bool holdShown = false;

static void screen_off() {
    display_sleep();
    setCpuFrequencyMhz(80);
    doors_set_pace(PACE_OFF);
    ui_show_last_door();
    // On battery, Wi-Fi goes off until the screen comes back. On USB it stays up.
    // (Plugging/unplugging USB wakes the screen, so this is re-evaluated then.)
    // New firmware needs Wi-Fi to show that it works.
    if (!power_battery().vbus && !update_on_trial()) net_suspend();
}

static void undim();

static void screen_on() {
    setCpuFrequencyMhz(240);
    net_resume();    // rejoins in ~1-3 s; the doors are asked as soon as it's connected
    display_wake();
    undim();
}

// Light-sleep for up to 150 ms with the screen off and Wi-Fi down. The PMU
// latches PWR presses, so they're still seen on the next poll. A tap or BOOT
// press wakes immediately. Returns true if a tap woke us.
static bool nap() {
    esp_sleep_enable_timer_wakeup(150 * 1000);
    gpio_wakeup_enable((gpio_num_t)TP_INT, GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable((gpio_num_t)BTN_BOOT, GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();
    esp_light_sleep_start();
    bool tap = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_GPIO && digitalRead(TP_INT) == LOW;
    gpio_wakeup_disable((gpio_num_t)TP_INT);
    gpio_wakeup_disable((gpio_num_t)BTN_BOOT);
    gpio_set_intr_type((gpio_num_t)TP_INT, GPIO_INTR_NEGEDGE);  // restore the touch ISR's edge trigger
    return tap;
}

static void undim() {
    setCpuFrequencyMhz(240);
    display_set_brightness(settings.now().brightness);
    display_set_dimmed(false);
    doors_set_pace(PACE_ACTIVE);
    dimmed = false;
}

static void shutdown_now() {
    undim();
    display_wake();   // says goodbye even if the screen was off
    sound_play(SND_SHUTDOWN);
    ui_play_shutdown();
    sound_wait(1500);
    power_off();
}

static void handle_power_events() {
    uint8_t ev = power_poll_events();
    if (ev) autoOff.used(lastButton = millis());
    bool abortedHold = false;
    if ((ev & PWR_EVT_KEY_DOWN) && !(ev & PWR_EVT_KEY_UP)) keyDownAt = millis();
    if (ev & PWR_EVT_KEY_UP) {
        abortedHold = holdShown;   // let go before 2 s: cancel, don't also toggle the screen
        if (holdShown) ui_hide_hold_to_off();
        holdShown = false;
        keyDownAt = 0;
    }
    if (update_installing()) {   // leave it alone until it has restarted
        keyDownAt = 0;
        return;
    }
    if (keyDownAt && !holdShown && display_is_awake() && millis() - keyDownAt >= HOLD_SHOW_MS) {
        holdShown = true;
        ui_show_hold_to_off(millis() - keyDownAt, PWR_LONG_MS);
    }

    if (ev & PWR_EVT_LONG_PRESS) {
        shutdown_now();
    } else if ((ev & PWR_EVT_SHORT_PRESS) && !abortedHold) {
        if (display_is_awake()) screen_off();
        else screen_on();
    }
    // Plug/unplug wakes the screen; the battery icon shows the charge state.
    if ((ev & (PWR_EVT_VBUS_IN | PWR_EVT_VBUS_OUT)) && !display_is_awake()) screen_on();
}

// Each power source has its own display settings.
static void follow_power_source() {
    PowerSource source = power_battery().vbus ? PLUGGED_IN : ON_BATTERY;
    if (source == settings.source) return;
    settings.source = source;
    autoOff.used(lastButton = millis());   // its time without use starts now
    display_set_brightness(dimmed ? settings.now().dimBrightness : settings.now().brightness);
}

static void handle_boot_button() {
    static uint32_t downAt = 0;
    static bool holdFired = false, wakeOnly = false;
    static Clicks clicks;
    bool down = digitalRead(BTN_BOOT) == LOW;
    uint32_t now = millis();
    if (down) autoOff.used(lastButton = now);
    if (update_installing()) return;

    if (down && !downAt) {
        downAt = now;
        holdFired = false;
        wakeOnly = dimmed;   // like a touch, the press that brightens the screen does only that
    } else if (down && !holdFired && now - downAt >= BOOT_HOLD_MS) {
        holdFired = true;
        clicks.cancel();
        if (!display_is_awake()) screen_on();
        net_start_setup_portal();
    } else if (!down && downAt) {
        if (!holdFired && now - downAt > 40) {
            if (!display_is_awake()) screen_on();
            else if (!wakeOnly) clicks.click(now);
        }
        downAt = 0;
    }

    int n = clicks.take(now, down);
    if (!n || !display_is_awake()) return;
    if (ui_in_settings()) {
        ui_show_last_door();
    } else if (n == 2 && net_status().mode != NET_AP_PORTAL) {   // not behind the setup screen
        ui_show_settings();
    } else {
        ui_show_checking();
        doors_refresh();
    }
}

// Dims the screen when idle. Only PWR, or powering off, turns it off.
static void handle_idle() {
    if (!display_is_awake()) return;
    // Keep the screen on while the setup screens are up.
    if (net_status().mode == NET_AP_PORTAL || update_installing()) return;

    // Watching a door move counts as using the remote.
    static uint32_t lastMoving = 0;
    for (int i = 0; i < DOOR_COUNT; i++)
        if (door_is_moving(doors_get(i).snap)) lastMoving = millis();
    if (lastMoving) autoOff.used(lastMoving);
    if (settings.now().dimSecs == 0) {
        if (dimmed) undim();   // plugged in, or not, since it dimmed
        return;
    }
    uint32_t now = millis();
    uint32_t idle = min(min(now - display_last_touch_ms(), now - lastMoving), now - lastButton);
    uint32_t limit = settings.now().dimSecs * 1000UL;
    if (idle >= limit && !dimmed) {
        // The doors stay live, so they can be seen at a glance.
        display_set_brightness(settings.now().dimBrightness);
        display_set_dimmed(true);
        ui_show_last_door();
        doors_set_pace(PACE_DIMMED);
        setCpuFrequencyMhz(80);   // saves battery; little is being drawn
        dimmed = true;
    } else if (idle < limit && dimmed) {
        undim();
    }
}

// Runs with the screen on or off.
static void handle_auto_off() {
    uint32_t now = millis();
    // Someone on the setup page is using the remote.
    if (WiFi.softAPgetStationNum() > 0 || update_installing()) autoOff.used(now);
    autoOff.used(display_last_touch_ms());
    uint16_t mins = settings.now().offMins;
    // Time to find the hotspot and join it: a new remote would be off again after a minute.
    if (mins && mins < SETUP_OFF_MINS && net_status().mode == NET_AP_PORTAL) mins = SETUP_OFF_MINS;
    if (!autoOff.due(now, mins)) return;
    Serial.println("[power] not used for a while: off");
    shutdown_now();
}

static void handle_reset() {
    if (!ui_take_reset()) return;
    ui_play_notice("Erasing everything", 600);
    net_suspend();   // so nothing is using what is about to go
    bool ok = factory_reset_erase();
    ui_play_notice(ok ? "Erased. Restarting" : "Not everything could be erased. Reinstall over USB with Erase device ticked",
                   ok ? 1000 : 8000);
    ESP.restart();
}

static void handle_low_battery(const BatteryInfo &b) {
    if (!b.present || b.vbus || b.battMv == 0 || b.battMv >= LOW_BATT_OFF_MV) {
        lowBattSince = 0;
        return;
    }
    if (!lowBattSince) {
        lowBattSince = millis();
        ui_flash_message(LV_SYMBOL_BATTERY_EMPTY " Battery low");
    } else if (millis() - lowBattSince > 30000) {
        shutdown_now();
    }
}

void setup() {
    Serial.begin(115200);
    delay(200);
    Serial.println("\n[boot] RelayControl-Remote " FW_VERSION);   // tools/package_release.py looks for this

    pinMode(BTN_BOOT, INPUT_PULLUP);
    Wire.begin(I2C_SDA, I2C_SCL, 400000);

    settings_load();
    // Apply the timezone now: the RTC keeps time across resets, so the clock is
    // valid before Wi-Fi/NTP and would otherwise show UTC until then.
    setenv("TZ", settings.tz.c_str(), 1);
    tzset();
    power_init();
    settings.source = power_battery().vbus ? PLUGGED_IN : ON_BATTERY;
    sound_begin();
    display_init();
    display_set_brightness(settings.now().brightness);
    update_begin();
    ui_init();
    sound_play(SND_STARTUP);
    ui_play_boot();
    doors_begin();
    Serial.printf("[boot] free internal %u KB, PSRAM %u/%u KB\n", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024,
                  (unsigned)ESP.getFreePsram() / 1024, (unsigned)ESP.getPsramSize() / 1024);
    net_begin();   // blocks up to ~15 s while it tries saved Wi-Fi
}

void loop() {
    static uint32_t lastUi = 0;
    static uint32_t lastBatt = 0;

    net_loop();
    if (update_loop(WiFi.status() == WL_CONNECTED)) ui_flash_message("Updated to " FW_VERSION);
    handle_power_events();
    follow_power_source();
    handle_boot_button();
    handle_auto_off();

    uint32_t now = millis();
    if (now - lastBatt >= 5000) {
        lastBatt = now;
        handle_low_battery(power_battery());  // also runs with the screen off
    }

    if (!display_is_awake()) {
        if (display_take_wake_tap()) {
            screen_on();
            return;
        }
        // The setup hotspot was open when the screen went off: Wi-Fi goes once it has closed.
        if (!net_is_suspended() && !power_battery().vbus && !update_on_trial()) net_suspend();
        // Light sleep kills USB serial, so only nap on battery.
        if (net_is_suspended() && !power_battery().vbus) {
            if (nap()) screen_on();
        } else {
            delay(20);
        }
        return;
    }

    if (now - lastUi >= 100) {
        lastUi = now;
        BatteryInfo b = power_battery();
        ui_update(b, net_status());
        String result = net_take_setup_result();
        if (!result.isEmpty()) ui_flash_message(result.c_str());
        handle_idle();
    }

    lv_timer_handler();
    handle_reset();
    delay(5);
}
