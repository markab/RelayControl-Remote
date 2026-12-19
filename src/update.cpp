#include "update.h"
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_ota_ops.h>
#include <mbedtls/pk.h>
#include "rc_update.h"
#include "update_key.h"
extern "C" {
#include "rc_sha256.h"
}

#ifndef UPDATE_URL
#define UPDATE_URL "https://markab.github.io/RelayControl-Remote/" RC_UPDATE_BOARD "/manifest.json"
#endif

static const size_t MANIFEST_MAX = 4096, CHUNK = 4096;
static const uint32_t TRIAL_MS = 120000;      // new firmware has this long to join Wi-Fi
static const uint32_t GOOD_AFTER_MS = 5000;   // and must then stay on it this long

static SemaphoreHandle_t mux;
static UpdateStatus st;                       // guarded by mux
static rc_update_manifest_t offer;            // the one st.latest names; only changed by the task
static bool onTrial = false;
static uint32_t wifiSince = 0, restartAt = 0;

// The core would otherwise call any new firmware good before setup() has even run.
extern "C" bool verifyRollbackLater() { return true; }

static void set_state(UpdateState s, const char *error = "") {
    xSemaphoreTake(mux, portMAX_DELAY);
    st.state = s;
    strlcpy(st.error, error, sizeof(st.error));
    xSemaphoreGive(mux);
}

UpdateStatus update_status() {
    xSemaphoreTake(mux, portMAX_DELAY);
    UpdateStatus s = st;
    xSemaphoreGive(mux);
    return s;
}

bool update_installing() {
    UpdateState s = update_status().state;
    return s == UPDATE_INSTALLING || s == UPDATE_INSTALLED;
}

bool update_on_trial() { return onTrial; }

// ---------------------------------------------------------------- download

// Opens url and reads the headers. nullptr, with error set, unless the answer is 200.
static esp_http_client_handle_t open_url(const char *url, int64_t &length, const char *&error) {
    esp_http_client_config_t c = {};
    c.url = url;
    c.crt_bundle_attach = esp_crt_bundle_attach;
    c.timeout_ms = 15000;
    c.buffer_size = 2048;
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (!h) {
        error = "Out of memory";
        return nullptr;
    }
    if (esp_http_client_open(h, 0) != ESP_OK) {
        error = "Can't reach the update site";
    } else {
        length = esp_http_client_fetch_headers(h);
        int code = esp_http_client_get_status_code(h);
        if (code == 200) return h;
        error = code == 404 ? "No release published yet" : "The update site had a problem";
    }
    esp_http_client_cleanup(h);
    return nullptr;
}

static bool signed_by_us(const rc_update_manifest_t &m) {
    uint8_t key[RC_UPDATE_KEY_MAX], digest[RC_SHA256_LEN];
    size_t keyLen = rc_update_unhex(UPDATE_KEY_HEX, key, sizeof(key));
    char text[256];
    size_t n = rc_update_message(&m, text, sizeof(text));
    if (!keyLen || !n) return false;
    rc_sha256_t h;
    rc_sha256_init(&h);
    rc_sha256_update(&h, text, n);
    rc_sha256_final(&h, digest);
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    bool ok = mbedtls_pk_parse_public_key(&pk, key, keyLen) == 0 &&
              mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, digest, sizeof(digest), m.sig, m.sig_len) == 0;
    mbedtls_pk_free(&pk);
    return ok;
}

static void check_task(void *) {
    const char *error = nullptr;
    static char why[64];
    int64_t length = 0;
    rc_update_manifest_t m;
    char *buf = (char *)malloc(MANIFEST_MAX + 1);
    esp_http_client_handle_t h = buf ? open_url(UPDATE_URL, length, error) : nullptr;
    if (!buf) error = "Out of memory";
    if (h) {
        int got = esp_http_client_read_response(h, buf, MANIFEST_MAX);
        bool whole = got > 0 && esp_http_client_is_complete_data_received(h);
        esp_http_client_cleanup(h);
        buf[got > 0 ? got : 0] = '\0';
        if (!whole) error = "The check was cut short";
        else if (!rc_update_parse(buf, &m, why, sizeof(why))) error = why;
        else if (!signed_by_us(m)) error = "The update isn't signed by us";
    }
    free(buf);
    if (error) {
        Serial.printf("[update] check: %s\n", error);
        set_state(UPDATE_FAILED, error);
    } else if (rc_update_is_newer(m.version, FW_VERSION)) {
        Serial.printf("[update] %s is available\n", m.version);
        xSemaphoreTake(mux, portMAX_DELAY);
        offer = m;
        strlcpy(st.latest, m.version, sizeof(st.latest));
        st.state = UPDATE_AVAILABLE;
        xSemaphoreGive(mux);
    } else {
        Serial.printf("[update] up to date (%s published)\n", m.version);
        set_state(UPDATE_UP_TO_DATE);
    }
    vTaskDelete(nullptr);
}

// Returns what went wrong, or nullptr. Whatever happens, the running firmware is untouched.
static const char *install() {
    const esp_partition_t *slot = esp_ota_get_next_update_partition(nullptr);
    if (!slot || offer.size > slot->size) return "The update doesn't fit";
    String url = UPDATE_URL;
    url = url.substring(0, url.lastIndexOf('/') + 1) + offer.path;

    const char *error = nullptr;
    int64_t length = 0;
    esp_http_client_handle_t h = open_url(url.c_str(), length, error);
    if (!h) return error;
    uint8_t *buf = (uint8_t *)malloc(CHUNK);
    esp_ota_handle_t ota = 0;
    bool begun = false;
    if (!buf) error = "Out of memory";
    else if (length > 0 && length != offer.size) error = "The download is the wrong size";
    else if (esp_ota_begin(slot, OTA_WITH_SEQUENTIAL_WRITES, &ota) != ESP_OK) error = "Couldn't write the update";
    else begun = true;

    rc_sha256_t sha;
    rc_sha256_init(&sha);
    uint32_t got = 0;
    while (!error && got < offer.size) {
        int n = esp_http_client_read(h, (char *)buf, CHUNK);
        if (n <= 0) error = "The download was cut short";
        else if ((uint32_t)n > offer.size - got) error = "The download is the wrong size";
        else if (esp_ota_write(ota, buf, n) != ESP_OK) error = "Couldn't write the update";
        else {
            rc_sha256_update(&sha, buf, n);
            got += n;
            xSemaphoreTake(mux, portMAX_DELAY);
            st.percent = (int)((uint64_t)got * 100 / offer.size);
            xSemaphoreGive(mux);
            vTaskDelay(1);   // let the screen and the doors have a turn
        }
    }
    esp_http_client_cleanup(h);
    free(buf);

    uint8_t digest[RC_SHA256_LEN], want[RC_SHA256_LEN];
    rc_sha256_final(&sha, digest);
    if (!error && (rc_update_unhex(offer.sha256, want, sizeof(want)) != sizeof(want) || memcmp(digest, want, sizeof(want)) != 0))
        error = "The download was damaged";
    if (error) {
        if (begun) esp_ota_abort(ota);
        return error;
    }
    // Checks the image as written, and that it is for this chip.
    if (esp_ota_end(ota) != ESP_OK) return "The update isn't valid";
    if (esp_ota_set_boot_partition(slot) != ESP_OK) return "Couldn't switch to the update";
    return nullptr;
}

static void install_task(void *) {
    Serial.printf("[update] installing %s\n", offer.version);
    const char *error = install();
    Serial.printf("[update] %s\n", error ? error : "installed, restarting");
    set_state(error ? UPDATE_FAILED : UPDATE_INSTALLED, error ? error : "");
    vTaskDelete(nullptr);
}

// ---------------------------------------------------------------- for the rest

void update_check() {
    UpdateState s = update_status().state;
    if (s == UPDATE_NOT_SET_UP || s == UPDATE_CHECKING || update_installing()) return;
    set_state(UPDATE_CHECKING);
    if (xTaskCreatePinnedToCore(check_task, "update", 10240, nullptr, 1, nullptr, 0) != pdPASS)
        set_state(UPDATE_FAILED, "Out of memory");
}

void update_install() {
    if (update_status().state != UPDATE_AVAILABLE) return;
    xSemaphoreTake(mux, portMAX_DELAY);
    st.percent = 0;
    xSemaphoreGive(mux);
    set_state(UPDATE_INSTALLING);
    if (xTaskCreatePinnedToCore(install_task, "update", 10240, nullptr, 1, nullptr, 0) != pdPASS)
        set_state(UPDATE_FAILED, "Out of memory");
}

void update_begin() {
    mux = xSemaphoreCreateMutex();
    st.state = UPDATE_KEY_HEX[0] ? UPDATE_IDLE : UPDATE_NOT_SET_UP;
    esp_ota_img_states_t s;
    onTrial = esp_ota_get_state_partition(esp_ota_get_running_partition(), &s) == ESP_OK && s == ESP_OTA_IMG_PENDING_VERIFY;
    if (onTrial) Serial.println("[update] new firmware, on trial");
}

bool update_loop(bool wifi) {
    uint32_t now = millis();
    if (update_status().state == UPDATE_INSTALLED) {
        if (!restartAt) restartAt = now | 1;
        else if (now - restartAt > 2000) ESP.restart();
    }
    if (!onTrial) return false;
    if (!wifi) wifiSince = 0;
    else if (!wifiSince) wifiSince = now | 1;
    if (wifiSince && now - wifiSince >= GOOD_AFTER_MS) {
        esp_ota_mark_app_valid_cancel_rollback();
        onTrial = false;
        Serial.println("[update] new firmware is good");
        return true;
    }
    // It was on Wi-Fi minutes ago, to download this. Without Wi-Fi it could never be updated
    // again, so go back. (Crashing or losing power before now also goes back.)
    if (!wifiSince && now > TRIAL_MS) {
        Serial.println("[update] can't join Wi-Fi: going back to the last version");
        esp_ota_mark_app_invalid_rollback_and_reboot();
    }
    return false;
}
