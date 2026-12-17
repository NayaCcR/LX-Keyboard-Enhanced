#include "storage.h"

#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "wear_levelling.h"

static const char *TAG = "storage";
static wl_handle_t s_wl;
static bool s_ready;

esp_err_t storage_init(void)
{
    esp_vfs_fat_mount_config_t cfg = {
        .format_if_mount_failed = true,
        .max_files = 8,
        .allocation_unit_size = 16 * 1024,
    };
    esp_err_t err = esp_vfs_fat_spiflash_mount_rw_wl("/storage", "storage", &cfg, &s_wl);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "mount /storage failed: %s", esp_err_to_name(err));
        return err;
    }
    s_ready = true;
    ESP_LOGI(TAG, "storage mounted at /storage");
    return ESP_OK;
}

bool storage_ready(void)
{
    return s_ready;
}
