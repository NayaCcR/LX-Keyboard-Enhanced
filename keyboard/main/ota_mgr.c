#include "ota_mgr.h"
#include <stdio.h>
#include <string.h>
#include "diag_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lx_protocol.h"
#include "mbedtls/sha256.h"
#include "power_policy.h"

#define LX_OTA_MIN_IMAGE_BYTES (16u * 1024u)
#define LX_ESP_IMAGE_MAGIC     0xE9u

static SemaphoreHandle_t s_mtx;
static lx_ota_state_t s_state = LX_OTA_STATE_IDLE;
static const esp_partition_t *s_part;
static esp_ota_handle_t s_handle;
static uint32_t s_total;
static uint32_t s_received;
static bool s_has_sha;
static uint8_t s_expected_sha[32];
static mbedtls_sha256_context s_sha_ctx;
static bool s_sha_init;
static char s_last_err[64];

static void ensure_mtx(void)
{
    if (!s_mtx) s_mtx = xSemaphoreCreateMutex();
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void set_err_locked(const char *msg)
{
    strlcpy(s_last_err, msg ? msg : "", sizeof(s_last_err));
}

static void cleanup_locked(void)
{
    if (s_handle) {
        (void)esp_ota_abort(s_handle);
        s_handle = 0;
    }
    if (s_sha_init) {
        mbedtls_sha256_free(&s_sha_ctx);
        s_sha_init = false;
    }
    s_part = NULL;
    s_total = 0;
    s_received = 0;
    s_has_sha = false;
    if (s_state != LX_OTA_STATE_REBOOTING) s_state = LX_OTA_STATE_IDLE;
}

static void deferred_reboot_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(650));
    fflush(stdout);
    esp_restart();
}

void ota_mgr_get_status(lx_ota_status_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    ensure_mtx();
    if (s_mtx) xSemaphoreTake(s_mtx, portMAX_DELAY);

    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    out->supported = (next != NULL);
    out->running_slot = (running && running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1) ? 1u : 0u;
    out->state = (uint8_t)s_state;
    out->part_size = next ? next->size : 0;
    out->total_size = s_total;
    out->received = s_received;
    if (next) strlcpy(out->next_label, next->label, sizeof(out->next_label));
    strlcpy(out->last_error, s_last_err, sizeof(out->last_error));

    if (s_mtx) xSemaphoreGive(s_mtx);
}

esp_err_t ota_mgr_begin(uint32_t total_size, const uint8_t expected_sha256[32], bool has_sha256)
{
    ensure_mtx();
    if (!s_mtx) return ESP_ERR_NO_MEM;
    xSemaphoreTake(s_mtx, portMAX_DELAY);

    if (s_state == LX_OTA_STATE_REBOOTING) {
        set_err_locked("rebooting");
        xSemaphoreGive(s_mtx);
        return ESP_ERR_INVALID_STATE;
    }
    cleanup_locked();
    set_err_locked("");

    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    if (!next) {
        set_err_locked("no_ota_slot: flash 16MB partition-table (0x8000) first");
        xSemaphoreGive(s_mtx);
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (total_size < LX_OTA_MIN_IMAGE_BYTES || total_size > next->size) {
        set_err_locked("invalid_image_size");
        xSemaphoreGive(s_mtx);
        return ESP_ERR_INVALID_SIZE;
    }

    power_policy_activity();
    esp_err_t rc = esp_ota_begin(next, OTA_WITH_SEQUENTIAL_WRITES, &s_handle);
    if (rc != ESP_OK) {
        set_err_locked(esp_err_to_name(rc));
        s_handle = 0;
        xSemaphoreGive(s_mtx);
        return rc;
    }

    mbedtls_sha256_init(&s_sha_ctx);
    mbedtls_sha256_starts(&s_sha_ctx, 0);
    s_sha_init = true;
    s_part = next;
    s_total = total_size;
    s_received = 0;
    s_has_sha = has_sha256 && expected_sha256 != NULL;
    if (s_has_sha) memcpy(s_expected_sha, expected_sha256, 32);
    s_state = LX_OTA_STATE_RECEIVING;

    diag_log_add(DIAG_LVL_INFO, DIAG_CAT_SYS, "ota begin %s %lu B", next->label, (unsigned long)total_size);
    printf("LX_OTA begin part=%s offset=0x%lx size=%lu sha=%u\n",
           next->label, (unsigned long)next->address, (unsigned long)total_size, s_has_sha ? 1u : 0u);
    xSemaphoreGive(s_mtx);
    return ESP_OK;
}

esp_err_t ota_mgr_write(uint32_t offset, const uint8_t *data, size_t len)
{
    if (!data || len == 0) return ESP_ERR_INVALID_ARG;
    ensure_mtx();
    if (!s_mtx) return ESP_ERR_NO_MEM;
    xSemaphoreTake(s_mtx, portMAX_DELAY);

    if (s_state != LX_OTA_STATE_RECEIVING || !s_handle) {
        xSemaphoreGive(s_mtx);
        return ESP_ERR_INVALID_STATE;
    }
    /* Idempotent duplicate re-transmission guard for BLE/CDC retries */
    if (offset + len <= s_received) {
        xSemaphoreGive(s_mtx);
        return ESP_OK;
    }
    if (offset != s_received || s_received + len > s_total) {
        set_err_locked("offset_mismatch");
        xSemaphoreGive(s_mtx);
        return ESP_ERR_INVALID_ARG;
    }
    if (offset == 0 && data[0] != LX_ESP_IMAGE_MAGIC) {
        set_err_locked("bad_esp_image_magic");
        cleanup_locked();
        xSemaphoreGive(s_mtx);
        return ESP_ERR_INVALID_ARG;
    }

    power_policy_activity();
    esp_err_t rc = esp_ota_write(s_handle, data, len);
    if (rc != ESP_OK) {
        set_err_locked(esp_err_to_name(rc));
        cleanup_locked();
        xSemaphoreGive(s_mtx);
        return rc;
    }
    if (s_sha_init) mbedtls_sha256_update(&s_sha_ctx, data, len);
    s_received += (uint32_t)len;

    xSemaphoreGive(s_mtx);
    return ESP_OK;
}

esp_err_t ota_mgr_finish_and_reboot(void)
{
    ensure_mtx();
    if (!s_mtx) return ESP_ERR_NO_MEM;
    xSemaphoreTake(s_mtx, portMAX_DELAY);

    if (s_state != LX_OTA_STATE_RECEIVING || !s_handle || !s_part) {
        set_err_locked("not_receiving");
        xSemaphoreGive(s_mtx);
        return ESP_ERR_INVALID_STATE;
    }
    if (s_received != s_total) {
        set_err_locked("incomplete_image");
        cleanup_locked();
        xSemaphoreGive(s_mtx);
        return ESP_ERR_INVALID_SIZE;
    }

    s_state = LX_OTA_STATE_VERIFYING;
    if (s_has_sha && s_sha_init) {
        uint8_t actual[32];
        mbedtls_sha256_finish(&s_sha_ctx, actual);
        mbedtls_sha256_free(&s_sha_ctx);
        s_sha_init = false;
        if (memcmp(actual, s_expected_sha, 32) != 0) {
            set_err_locked("sha256_mismatch");
            diag_log_add(DIAG_LVL_ERR, DIAG_CAT_SYS, "ota sha256 mismatch");
            cleanup_locked();
            xSemaphoreGive(s_mtx);
            return ESP_ERR_INVALID_CRC;
        }
    }

    esp_ota_handle_t h = s_handle;
    const esp_partition_t *part = s_part;
    s_handle = 0;
    esp_err_t rc = esp_ota_end(h);
    if (rc != ESP_OK) {
        set_err_locked(esp_err_to_name(rc));
        diag_log_add(DIAG_LVL_ERR, DIAG_CAT_SYS, "ota end fail %s", esp_err_to_name(rc));
        cleanup_locked();
        xSemaphoreGive(s_mtx);
        return rc;
    }

    rc = esp_ota_set_boot_partition(part);
    if (rc != ESP_OK) {
        set_err_locked(esp_err_to_name(rc));
        diag_log_add(DIAG_LVL_ERR, DIAG_CAT_SYS, "ota set_boot fail %s", esp_err_to_name(rc));
        cleanup_locked();
        xSemaphoreGive(s_mtx);
        return rc;
    }

    s_state = LX_OTA_STATE_REBOOTING;
    set_err_locked("");
    diag_log_add(DIAG_LVL_INFO, DIAG_CAT_SYS, "ota ok -> %s reboot", part->label);
    printf("LX_OTA verified=1 next=%s rebooting=1\n", part->label);
    xSemaphoreGive(s_mtx);

    (void)xTaskCreatePinnedToCore(deferred_reboot_task, "ota_reboot", 2048, NULL, 5, NULL, 0);
    return ESP_OK;
}

void ota_mgr_abort(const char *reason)
{
    ensure_mtx();
    if (!s_mtx) return;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (s_state != LX_OTA_STATE_REBOOTING) {
        set_err_locked(reason ? reason : "aborted");
        cleanup_locked();
    }
    xSemaphoreGive(s_mtx);
}

static size_t encode_ota_reply(uint8_t status, uint8_t op, uint8_t *out, size_t out_cap)
{
    if (!out || out_cap < 18) return 0;
    lx_ota_status_t st;
    ota_mgr_get_status(&st);
    out[0] = status;
    out[1] = op;
    out[2] = st.running_slot;
    out[3] = st.supported ? 1u : 0u;
    out[4] = st.state;
    out[5] = LX_OTA_MAX_CHUNK;
    put_u32(out + 6, st.part_size);
    put_u32(out + 10, st.received);
    put_u32(out + 14, st.total_size);
    return 18;
}

size_t ota_mgr_handle_v3(const uint8_t *req, size_t req_len, uint8_t *out, size_t out_cap)
{
    if (!out || out_cap < 18) return 0;
    if (!req || req_len < 1) return encode_ota_reply(LX_V3_ERR_INVALID_ARG, 0, out, out_cap);
    uint8_t op = req[0];

    if (op == 0) { /* STATUS */
        return encode_ota_reply(LX_V3_OK, 0, out, out_cap);
    }
    if (op == 1) { /* BEGIN: [1, total_u32LE, sha256[32]] (37 B) or [1, total_u32LE] (5 B) */
        if (req_len != 5 && req_len != 37) {
            return encode_ota_reply(LX_V3_ERR_INVALID_ARG, 1, out, out_cap);
        }
        uint32_t total = get_u32(req + 1);
        bool has_sha = (req_len == 37);
        esp_err_t rc = ota_mgr_begin(total, has_sha ? (req + 5) : NULL, has_sha);
        uint8_t st = LX_V3_OK;
        if (rc == ESP_ERR_NOT_SUPPORTED) st = LX_V3_ERR_UNSUPPORTED;
        else if (rc == ESP_ERR_INVALID_SIZE || rc == ESP_ERR_INVALID_ARG) st = LX_V3_ERR_INVALID_ARG;
        else if (rc == ESP_ERR_INVALID_STATE) st = LX_V3_ERR_BUSY;
        else if (rc != ESP_OK) st = LX_V3_ERR_FAILED;
        return encode_ota_reply(st, 1, out, out_cap);
    }
    if (op == 2) { /* DATA: [2, offset_u32LE, chunk(1..224)] */
        if (req_len < 6 || req_len > 5u + LX_OTA_MAX_CHUNK) {
            return encode_ota_reply(LX_V3_ERR_INVALID_ARG, 2, out, out_cap);
        }
        uint32_t offset = get_u32(req + 1);
        esp_err_t rc = ota_mgr_write(offset, req + 5, req_len - 5);
        uint8_t st = LX_V3_OK;
        if (rc == ESP_ERR_INVALID_ARG) st = LX_V3_ERR_INVALID_ARG;
        else if (rc == ESP_ERR_INVALID_STATE) st = LX_V3_ERR_BUSY;
        else if (rc != ESP_OK) st = LX_V3_ERR_FAILED;
        return encode_ota_reply(st, 2, out, out_cap);
    }
    if (op == 3) { /* FINISH */
        if (req_len != 1) return encode_ota_reply(LX_V3_ERR_INVALID_ARG, 3, out, out_cap);
        esp_err_t rc = ota_mgr_finish_and_reboot();
        uint8_t st = (rc == ESP_OK) ? LX_V3_ACCEPTED_REBOOT
                   : (rc == ESP_ERR_INVALID_CRC || rc == ESP_ERR_INVALID_SIZE) ? LX_V3_ERR_INVALID_ARG
                   : LX_V3_ERR_FAILED;
        return encode_ota_reply(st, 3, out, out_cap);
    }
    if (op == 4) { /* ABORT */
        ota_mgr_abort("host_abort");
        return encode_ota_reply(LX_V3_OK, 4, out, out_cap);
    }
    return encode_ota_reply(LX_V3_ERR_UNSUPPORTED, op, out, out_cap);
}
