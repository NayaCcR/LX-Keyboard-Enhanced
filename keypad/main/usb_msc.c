#include "usb_msc.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "usb/msc_host.h"
#include "usb/msc_host_vfs.h"

static const char *TAG = "usbmsc";
static const char *MOUNT_POINT = "/usb";

static msc_host_device_handle_t s_device;
static msc_host_vfs_handle_t s_vfs;
static bool s_mounted;
static bool s_has_device;
static uint8_t s_dev_addr;
static uint64_t s_total_bytes;
static char s_name[32] = "USB";

static void wstr_to_ascii(const wchar_t *in, char *out, size_t out_len)
{
    size_t i = 0;
    for (; i + 1 < out_len && in[i]; i++) {
        out[i] = (in[i] >= 0x20 && in[i] < 0x7F) ? (char)in[i] : '?';
    }
    out[i] = 0;
}

static void msc_event_cb(const msc_host_event_t *event, void *arg)
{
    (void)arg;
    if (event->event == MSC_DEVICE_CONNECTED) {
        uint8_t addr = event->device.address;
        if (s_has_device) {
            /* 目前只提供 /usb 一个挂载点，第二个 U 盘先忽略，避免覆盖已有句柄 */
            ESP_LOGW(TAG, "已有一个 U 盘挂载，忽略 addr=%u", addr);
            return;
        }
        if (msc_host_install_device(addr, &s_device) != ESP_OK) {
            ESP_LOGE(TAG, "install device %u failed", addr);
            return;
        }
        s_dev_addr = addr;

        msc_host_device_info_t info;
        if (msc_host_get_device_info(s_device, &info) == ESP_OK) {
            s_total_bytes = (uint64_t)info.sector_count * info.sector_size;
            wstr_to_ascii(info.iProduct, s_name, sizeof(s_name));
            if (s_name[0] == 0) {
                strlcpy(s_name, "USB", sizeof(s_name));
            }
            ESP_LOGI(TAG, "MSC: '%s' %llu MB", s_name,
                     (unsigned long long)(s_total_bytes >> 20));
        }

        esp_vfs_fat_mount_config_t mount_cfg = {
            .format_if_mount_failed = false,
            .max_files = 8,
            .allocation_unit_size = 16 * 1024,
        };
        esp_err_t err = msc_host_vfs_register(s_device, MOUNT_POINT, &mount_cfg, &s_vfs);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "mount failed: %s", esp_err_to_name(err));
            msc_host_uninstall_device(s_device);
            s_device = NULL;
            return;
        }
        s_mounted = true;
        s_has_device = true;
        ESP_LOGI(TAG, "mounted at %s", MOUNT_POINT);
    } else if (event->event == MSC_DEVICE_DISCONNECTED) {
        if (!s_has_device || s_dev_addr != event->device.address) {
            return;   /* 不是当前挂载的那个盘，忽略 */
        }
        if (s_vfs) {
            msc_host_vfs_unregister(s_vfs);
            s_vfs = NULL;
        }
        if (s_device) {
            msc_host_uninstall_device(s_device);
            s_device = NULL;
        }
        s_mounted = false;
        s_has_device = false;
        s_total_bytes = 0;
        ESP_LOGI(TAG, "unmounted");
    }
}

esp_err_t usb_msc_start(void)
{
    msc_host_driver_config_t cfg = {
        .create_backround_task = true,
        .task_priority = 5,
        .stack_size = 4096,
        .core_id = tskNO_AFFINITY,
        .callback = msc_event_cb,
        .callback_arg = NULL,
    };
    esp_err_t err = msc_host_install(&cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "msc_host_install failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "MSC driver installed");
    return ESP_OK;
}

bool usb_msc_mounted(void)
{
    return s_mounted;
}

uint64_t usb_msc_total_bytes(void)
{
    return s_total_bytes;
}

const char *usb_msc_name(void)
{
    return s_name;
}
