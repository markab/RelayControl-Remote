#include "factory_reset.h"
#include <Arduino.h>
#include <esp_partition.h>
#include <nvs_flash.h>

bool factory_reset_erase() {
    // All of it, not key by key: the Wi-Fi stack keeps its own copy of the password there.
    esp_err_t err = nvs_flash_erase();
    // A crash saves a copy of memory here, which can hold the access codes.
    const esp_partition_t *dump =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP, NULL);
    esp_err_t dumpErr = dump ? esp_partition_erase_range(dump, 0, dump->size) : ESP_OK;
    Serial.printf("[reset] settings: %s, crash dump: %s\n", esp_err_to_name(err), esp_err_to_name(dumpErr));
    return err == ESP_OK && dumpErr == ESP_OK;
}
