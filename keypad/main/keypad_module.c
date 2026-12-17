#include "keypad_module.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "board_pins.h"
#include "macro.h"
#include "settings.h"
#include "storage.h"
#include "touch_gt911.h"
#include "usb_hid.h"
#include "usb_role.h"
#include "web_server.h"

static const char *TAG = "kp_module";
static const char *KEYMAP_PATH = "/storage/keymap.json";

typedef struct {
    char label[16];
    uint8_t mod;
    uint8_t key;
    char macro[32];
} matrix_key_binding_t;

static const matrix_key_binding_t s_default_bindings[KEYPAD_MATRIX_KEY_COUNT] = {
    /* Row 0: 顶部 4 颗快捷/宏键 */
    { "Esc",   0x00, 0x29, "" },
    { "Tab",   0x00, 0x2B, "" },
    { "Bksp",  0x00, 0x2A, "" },
    { "复制",  0x01, 0x06, "复制" },
    /* Row 1: NumLock / * - */
    { "Num",   0x00, 0x53, "" },
    { "/",     0x00, 0x54, "" },
    { "*",     0x00, 0x55, "" },
    { "-",     0x00, 0x56, "" },
    /* Row 2: 7 8 9 + */
    { "7",     0x00, 0x5F, "" },
    { "8",     0x00, 0x60, "" },
    { "9",     0x00, 0x61, "" },
    { "+",     0x00, 0x57, "" },
    /* Row 3: 4 5 6 */
    { "4",     0x00, 0x5C, "" },
    { "5",     0x00, 0x5D, "" },
    { "6",     0x00, 0x5E, "" },
    /* Row 4: 1 2 3 Enter */
    { "1",     0x00, 0x59, "" },
    { "2",     0x00, 0x5A, "" },
    { "3",     0x00, 0x5B, "" },
    { "Enter", 0x00, 0x58, "" },
    /* Row 5: 0 . */
    { "0",     0x00, 0x62, "" },
    { ".",     0x00, 0x63, "" },
};

static SemaphoreHandle_t s_lock;
static matrix_key_binding_t s_bindings[KEYPAD_MATRIX_KEY_COUNT];
static volatile keypad_active_module_t s_active = KEYPAD_ACTIVE_SCREEN;
static volatile uint8_t s_last_side = KEYPAD_SIDE_RIGHT;
static volatile uint32_t s_pressed_mask = 0;
static volatile bool s_force_recheck = true;
static keypad_module_change_cb_t s_change_cb;
static keypad_matrix_event_cb_t s_key_event_cb;

static char *serialize_bindings_locked(void)
{
    cJSON *arr = cJSON_CreateArray();
    if (!arr) {
        return NULL;
    }
    for (int i = 0; i < KEYPAD_MATRIX_KEY_COUNT; i++) {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "index", i);
        cJSON_AddStringToObject(item, "label", s_bindings[i].label);
        cJSON_AddNumberToObject(item, "mod", s_bindings[i].mod);
        cJSON_AddNumberToObject(item, "key", s_bindings[i].key);
        cJSON_AddStringToObject(item, "macro", s_bindings[i].macro);
        cJSON_AddItemToArray(arr, item);
    }
    char *out = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    return out;
}

static bool parse_bindings_json(const char *json, matrix_key_binding_t out[KEYPAD_MATRIX_KEY_COUNT])
{
    if (!json) {
        return false;
    }
    cJSON *root = cJSON_Parse(json);
    if (!root || !cJSON_IsArray(root)) {
        cJSON_Delete(root);
        return false;
    }
    memcpy(out, s_default_bindings, sizeof(s_default_bindings));
    int idx_seq = 0;
    cJSON *item = NULL;
    cJSON_ArrayForEach(item, root) {
        if (!cJSON_IsObject(item)) {
            continue;
        }
        cJSON *j_idx = cJSON_GetObjectItemCaseSensitive(item, "index");
        int idx = cJSON_IsNumber(j_idx) ? j_idx->valueint : idx_seq;
        idx_seq++;
        if (idx < 0 || idx >= KEYPAD_MATRIX_KEY_COUNT) {
            continue;
        }
        cJSON *j_lbl = cJSON_GetObjectItemCaseSensitive(item, "label");
        cJSON *j_mod = cJSON_GetObjectItemCaseSensitive(item, "mod");
        cJSON *j_key = cJSON_GetObjectItemCaseSensitive(item, "key");
        cJSON *j_mac = cJSON_GetObjectItemCaseSensitive(item, "macro");
        if (cJSON_IsString(j_lbl) && j_lbl->valuestring) {
            strlcpy(out[idx].label, j_lbl->valuestring, sizeof(out[idx].label));
        }
        if (cJSON_IsNumber(j_mod)) {
            out[idx].mod = (uint8_t)j_mod->valueint;
        }
        if (cJSON_IsNumber(j_key)) {
            out[idx].key = (uint8_t)j_key->valueint;
        }
        if (cJSON_IsString(j_mac) && j_mac->valuestring) {
            strlcpy(out[idx].macro, j_mac->valuestring, sizeof(out[idx].macro));
        } else {
            out[idx].macro[0] = '\0';
        }
    }
    cJSON_Delete(root);
    return true;
}

static void load_keymap_from_storage(void)
{
    memcpy(s_bindings, s_default_bindings, sizeof(s_default_bindings));
    if (!storage_ready()) {
        return;
    }
    FILE *f = fopen(KEYMAP_PATH, "r");
    if (!f) {
        char *def = serialize_bindings_locked();
        if (def) {
            FILE *wf = fopen(KEYMAP_PATH, "w");
            if (wf) {
                fputs(def, wf);
                fclose(wf);
            }
            free(def);
        }
        return;
    }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len > 0 && len < 16384) {
        char *buf = heap_caps_malloc((size_t)len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (buf) {
            size_t n = fread(buf, 1, (size_t)len, f);
            buf[n] = '\0';
            matrix_key_binding_t parsed[KEYPAD_MATRIX_KEY_COUNT];
            if (parse_bindings_json(buf, parsed)) {
                memcpy(s_bindings, parsed, sizeof(s_bindings));
            }
            heap_caps_free(buf);
        }
    }
    fclose(f);
}

static void matrix_165d_gpio_init(void)
{
    /* 确保 LCD_SPI_CS 维持高电平，使共用 GPIO3 (SCK) 的脉冲不会影响 ILI9806 */
    gpio_set_level(LCD_SPI_CS_GPIO, 1);

    gpio_config_t out_cfg = {
        .pin_bit_mask = (1ULL << DIGIT_165D_PL_GPIO) |
                        (1ULL << DIGIT_165D_CE_GPIO) |
                        (1ULL << DIGIT_165D_SCK_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&out_cfg);
    gpio_set_level(DIGIT_165D_PL_GPIO, 1);
    gpio_set_level(DIGIT_165D_CE_GPIO, 1);
    gpio_set_level(DIGIT_165D_SCK_GPIO, 0);

    gpio_config_t in_cfg = {
        .pin_bit_mask = (1ULL << DIGIT_165D_MISO_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&in_cfg);
}

/* 读取 3 片级联 74HC165D（24 bit，低有效按键：未按下=1，按下=0） */
static uint32_t matrix_165d_read24(void)
{
    gpio_set_level(LCD_SPI_CS_GPIO, 1);
    gpio_set_level(DIGIT_165D_CE_GPIO, 1);
    gpio_set_level(DIGIT_165D_SCK_GPIO, 0);

    /* /PL 低脉冲锁存并行输入 */
    gpio_set_level(DIGIT_165D_PL_GPIO, 0);
    esp_rom_delay_us(2);
    gpio_set_level(DIGIT_165D_PL_GPIO, 1);
    esp_rom_delay_us(1);

    /* /CE 拉低允许移位 */
    gpio_set_level(DIGIT_165D_CE_GPIO, 0);
    esp_rom_delay_us(1);

    uint32_t bits = 0;
    for (int i = 0; i < 24; i++) {
        int level = gpio_get_level(DIGIT_165D_MISO_GPIO);
        if (level) {
            bits |= (1UL << i);
        }
        gpio_set_level(DIGIT_165D_SCK_GPIO, 1);
        esp_rom_delay_us(1);
        gpio_set_level(DIGIT_165D_SCK_GPIO, 0);
        esp_rom_delay_us(1);
    }

    gpio_set_level(DIGIT_165D_CE_GPIO, 1);
    return bits;
}

static void dispatch_matrix_key(int index, bool pressed)
{
    if (s_key_event_cb) {
        s_key_event_cb(index, pressed);
    }
    if (!pressed) {
        return;
    }

    matrix_key_binding_t b;
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    b = s_bindings[index];
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }

    if (b.macro[0] != '\0') {
        macro_play(b.macro);
        return;
    }
    if (b.key == 0) {
        return;
    }
    if (usb_role_get() == USB_ROLE_WIRED) {
        usb_hid_send_key(b.mod, b.key);
    } else {
        web_server_send_key(b.mod, b.key);
    }
}

static void keypad_module_task(void *arg)
{
    (void)arg;
    uint8_t debounce_cnt[KEYPAD_MATRIX_KEY_COUNT] = {0};
    uint32_t stable_pressed = 0;
    unsigned tick_count = 0;
    bool initialized_notify = false;

    for (;;) {
        if (s_force_recheck || (tick_count % 80) == 0) {
            s_force_recheck = false;
            const app_config_t *cfg = settings_get();
            uint8_t mode = cfg->module_mode;
            uint8_t side = cfg->dock_side ? KEYPAD_SIDE_LEFT : KEYPAD_SIDE_RIGHT;

            keypad_active_module_t next_active = s_active;
            if (mode == KEYPAD_MODULE_SCREEN) {
                (void)gt911_probe_online();
                next_active = KEYPAD_ACTIVE_SCREEN;
            } else if (mode == KEYPAD_MODULE_MATRIX) {
                next_active = KEYPAD_ACTIVE_MATRIX;
            } else {
                bool screen_on = gt911_probe_online();
                next_active = screen_on ? KEYPAD_ACTIVE_SCREEN : KEYPAD_ACTIVE_MATRIX;
            }

            if (!initialized_notify || next_active != s_active || side != s_last_side) {
                bool changed = initialized_notify && (next_active != s_active || side != s_last_side);
                s_active = next_active;
                s_last_side = side;
                initialized_notify = true;
                if (s_active != KEYPAD_ACTIVE_MATRIX && stable_pressed != 0) {
                    stable_pressed = 0;
                    s_pressed_mask = 0;
                    memset(debounce_cnt, 0, sizeof(debounce_cnt));
                }
                ESP_LOGI(TAG, "active module='%s' (mode=%u, gt911=%d), dock_side='%s'",
                         keypad_module_active_name(), mode, gt911_ready() ? 1 : 0,
                         keypad_module_side_name());
                if (changed && s_change_cb) {
                    s_change_cb(keypad_module_active_name(), keypad_module_side_name());
                }
            }
        }

        if (s_active == KEYPAD_ACTIVE_MATRIX) {
            uint32_t raw = matrix_165d_read24();
            /* 全 0 说明 MISO 被短接拉低或轴座电源未接通，跳过防止误触发连击 */
            if (raw != 0x000000UL) {
                for (int i = 0; i < KEYPAD_MATRIX_KEY_COUNT; i++) {
                    bool raw_down = ((raw >> i) & 1UL) == 0;
                    bool cur_down = ((stable_pressed >> i) & 1UL) != 0;
                    if (raw_down != cur_down) {
                        if (++debounce_cnt[i] >= 3) {
                            debounce_cnt[i] = 0;
                            if (raw_down) {
                                stable_pressed |= (1UL << i);
                            } else {
                                stable_pressed &= ~(1UL << i);
                            }
                            s_pressed_mask = stable_pressed;
                            dispatch_matrix_key(i, raw_down);
                        }
                    } else {
                        debounce_cnt[i] = 0;
                    }
                }
            }
            vTaskDelay(pdMS_TO_TICKS(5));
            tick_count++;
        } else {
            vTaskDelay(pdMS_TO_TICKS(25));
            tick_count += 5;
        }
    }
}

void keypad_module_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    load_keymap_from_storage();
    matrix_165d_gpio_init();
    s_last_side = settings_get()->dock_side ? KEYPAD_SIDE_LEFT : KEYPAD_SIDE_RIGHT;
    s_active = gt911_ready() ? KEYPAD_ACTIVE_SCREEN : KEYPAD_ACTIVE_MATRIX;
    xTaskCreate(keypad_module_task, "kp_mod", 4096, NULL, 4, NULL);
}

keypad_active_module_t keypad_module_active(void)
{
    return s_active;
}

const char *keypad_module_active_name(void)
{
    return s_active == KEYPAD_ACTIVE_MATRIX ? "matrix" : "screen";
}

const char *keypad_module_side_name(void)
{
    return (settings_get()->dock_side == KEYPAD_SIDE_LEFT) ? "left" : "right";
}

uint32_t keypad_module_pressed_mask(void)
{
    return s_pressed_mask;
}

void keypad_module_notify_config_changed(void)
{
    s_force_recheck = true;
}

void keypad_module_set_change_callback(keypad_module_change_cb_t cb)
{
    s_change_cb = cb;
}

void keypad_module_set_key_event_callback(keypad_matrix_event_cb_t cb)
{
    s_key_event_cb = cb;
}

char *keypad_module_keymap_dup_json(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    char *json = serialize_bindings_locked();
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    return json ? json : strdup("[]");
}

esp_err_t keypad_module_keymap_set_json(const char *json)
{
    matrix_key_binding_t parsed[KEYPAD_MATRIX_KEY_COUNT];
    if (!parse_bindings_json(json, parsed)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    memcpy(s_bindings, parsed, sizeof(s_bindings));
    char *normalized = serialize_bindings_locked();
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    if (normalized) {
        if (storage_ready()) {
            FILE *f = fopen(KEYMAP_PATH, "w");
            if (f) {
                fputs(normalized, f);
                fclose(f);
            }
        }
        free(normalized);
    }
    return ESP_OK;
}
