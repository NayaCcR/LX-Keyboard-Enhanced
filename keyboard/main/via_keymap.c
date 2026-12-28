#include "via_keymap.h"
#include <stdlib.h>
#include <string.h>
#include "bringup_usb.h"
#include "diag_log.h"
#include "lx_protocol.h"
#include "user_controls.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

/* VIA Protocol v11 (0x000B) command identifiers */
enum {
    VIA_ID_GET_PROTOCOL_VERSION           = 0x01,
    VIA_ID_GET_KEYBOARD_VALUE             = 0x02,
    VIA_ID_SET_KEYBOARD_VALUE             = 0x03,
    VIA_ID_DYNAMIC_KEYMAP_GET_KEYCODE     = 0x04,
    VIA_ID_DYNAMIC_KEYMAP_SET_KEYCODE     = 0x05,
    VIA_ID_DYNAMIC_KEYMAP_RESET           = 0x06,
    VIA_ID_CUSTOM_SET_VALUE               = 0x07,
    VIA_ID_CUSTOM_GET_VALUE               = 0x08,
    VIA_ID_CUSTOM_SAVE                    = 0x09,
    VIA_ID_EEPROM_RESET                   = 0x0B,
    VIA_ID_DYNAMIC_KEYMAP_MACRO_GET_COUNT = 0x0C,
    VIA_ID_DYNAMIC_KEYMAP_MACRO_GET_SIZE  = 0x0D,
    VIA_ID_DYNAMIC_KEYMAP_MACRO_GET_BUF   = 0x0E,
    VIA_ID_DYNAMIC_KEYMAP_MACRO_SET_BUF   = 0x0F,
    VIA_ID_DYNAMIC_KEYMAP_MACRO_RESET     = 0x10,
    VIA_ID_DYNAMIC_KEYMAP_GET_LAYER_COUNT = 0x11,
    VIA_ID_DYNAMIC_KEYMAP_GET_BUFFER      = 0x12,
    VIA_ID_DYNAMIC_KEYMAP_SET_BUFFER      = 0x13,
    VIA_ID_UNHANDLED                      = 0xFF,
};

/* QMK VIA RGBLIGHT / RGB_MATRIX custom channel values */
enum {
    VIA_CH_RGB_MATRIX = 0x03,
    VIA_RGB_BRIGHTNESS = 0x01,
    VIA_RGB_EFFECT     = 0x02,
    VIA_RGB_SPEED      = 0x03,
    VIA_RGB_COLOR      = 0x04,
};

#define KC_NO   0x0000u
#define KC_TRNS 0x0001u
#define QK_MO_1 0x5221u /* QMK MO(1) */
#define QK_MO_2 0x5222u
#define QK_MO_3 0x5223u

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static uint16_t s_keymap[LX_VIA_LAYERS][LX_VIA_ROWS][LX_VIA_COLS];
static uint8_t s_macros[LX_VIA_MACRO_BUF_SIZE];
static uint16_t s_live_matrix[LX_VIA_ROWS]; /* bitmask per row (bit col) for VIA Matrix Tester */
static bool s_v1_top_row;
static bool s_customized;
static volatile bool s_nvs_dirty;
static volatile int64_t s_dirty_at_us;
static volatile bool s_lt_dirty;
static user_lighting_t s_pending_lt;

/* Physical scan bit (0..87) -> logical (row, col) in 6x16 VIA matrix. 0xFF = unmapped. */
static uint8_t s_bit_to_row[LX_KEY_COUNT];
static uint8_t s_bit_to_col[LX_KEY_COUNT];
static uint8_t s_rc_to_bit[LX_VIA_ROWS][LX_VIA_COLS];

static void build_matrix_maps(bool v1_top_row)
{
    s_v1_top_row = v1_top_row;
    memset(s_bit_to_row, 0xFF, sizeof(s_bit_to_row));
    memset(s_bit_to_col, 0xFF, sizeof(s_bit_to_col));
    memset(s_rc_to_bit, 0xFF, sizeof(s_rc_to_bit));

    /* Helper lambda-style macro to bind (row, col) <-> scan bit */
#define BIND(r, c, b) do { \
    s_bit_to_row[(b)] = (r); s_bit_to_col[(b)] = (c); s_rc_to_bit[(r)][(c)] = (b); \
} while (0)

    /* Row 0: Esc, F1..F12 (V1 reverses bits 8..11 -> F11..F8) */
    for (uint8_t c = 0; c <= 12; c++) {
        uint8_t b = c;
        if (v1_top_row && c >= 8 && c <= 11) b = (uint8_t)(19u - c);
        BIND(0, c, b);
    }
    /* Row 1: ` 1..0 - = Backspace (serpentine bits 26..13) */
    for (uint8_t c = 0; c <= 13; c++) BIND(1, c, (uint8_t)(26u - c));
    /* Row 2: Tab Q..P [ ] \ (bits 27..40) */
    for (uint8_t c = 0; c <= 13; c++) BIND(2, c, (uint8_t)(27u + c));
    /* Row 3: Caps A..' Enter (serpentine bits 53..41) */
    for (uint8_t c = 0; c <= 12; c++) BIND(3, c, (uint8_t)(53u - c));
    /* Row 4: LShift Z../ RShift (bits 54..65) + right cluster top (CustL=82, Up=83, CustR=84) */
    for (uint8_t c = 0; c <= 11; c++) BIND(4, c, (uint8_t)(54u + c));
    BIND(4, 13, 82);
    BIND(4, 14, 83);
    BIND(4, 15, 84);
    /* Row 5: LCtrl(73) LWin(72) LAlt(71) Space(70) RAlt(68) Fn(69) RCtrl(66) PTT(67) + Left/Down/Right */
    BIND(5, 0, 73);
    BIND(5, 1, 72);
    BIND(5, 2, 71);
    BIND(5, 3, 70);
    BIND(5, 4, 68);
    BIND(5, 5, 69);
    BIND(5, 6, 66);
    BIND(5, 7, 67);
    BIND(5, 13, 85);
    BIND(5, 14, 86);
    BIND(5, 15, 87);
#undef BIND
}

static void load_defaults_locked(void)
{
    for (unsigned l = 0; l < LX_VIA_LAYERS; l++) {
        for (unsigned r = 0; r < LX_VIA_ROWS; r++) {
            for (unsigned c = 0; c < LX_VIA_COLS; c++) {
                s_keymap[l][r][c] = (l == 0) ? KC_NO : KC_TRNS;
            }
        }
    }
    for (unsigned r = 0; r < LX_VIA_ROWS; r++) {
        for (unsigned c = 0; c < LX_VIA_COLS; c++) {
            uint8_t b = s_rc_to_bit[r][c];
            if (b == 0xFFu) continue;
            uint8_t u = lx_key_usage(b);
            if (s_v1_top_row && b >= 8 && b <= 11) u = lx_key_usage(19u - b);
            if (b == 69) s_keymap[0][r][c] = QK_MO_1;     /* Fn -> MO(1) */
            else if (b == 67) s_keymap[0][r][c] = KC_NO;  /* PTT */
            else if (b == 82) s_keymap[0][r][c] = 0x004C; /* Delete (Custom L default) */
            else if (b == 84) s_keymap[0][r][c] = KC_NO;  /* Power preview (Custom R default) */
            else s_keymap[0][r][c] = u;
        }
    }
    /* Helpful Layer 1 (Fn) defaults: media & navigation */
    s_keymap[1][0][1] = 0x00AA; /* Fn+F1 = Vol Down */
    s_keymap[1][0][2] = 0x00A9; /* Fn+F2 = Vol Up */
    s_keymap[1][0][3] = 0x00A8; /* Fn+F3 = Mute */
    s_keymap[1][0][4] = 0x00AE; /* Fn+F4 = Play/Pause */
    s_keymap[1][0][5] = 0x00AC; /* Fn+F5 = Prev Track */
    s_keymap[1][0][6] = 0x00AB; /* Fn+F6 = Next Track */
    s_keymap[1][4][14] = 0x004B; /* Fn+Up = PageUp */
    s_keymap[1][5][14] = 0x004E; /* Fn+Down = PageDown */
    s_keymap[1][5][13] = 0x004A; /* Fn+Left = Home */
    s_keymap[1][5][15] = 0x004D; /* Fn+Right = End */
    memset(s_macros, 0, sizeof(s_macros));
    s_customized = false;
}

void via_keymap_init(bool v1_top_row)
{
    build_matrix_maps(v1_top_row);
    portENTER_CRITICAL(&s_lock);
    load_defaults_locked();
    portEXIT_CRITICAL(&s_lock);

    nvs_handle_t h;
    if (nvs_open("lx_via", NVS_READONLY, &h) == ESP_OK) {
        size_t km_len = sizeof(s_keymap);
        if (nvs_get_blob(h, "keymap", s_keymap, &km_len) == ESP_OK && km_len == sizeof(s_keymap)) {
            s_customized = true;
        }
        size_t mac_len = sizeof(s_macros);
        (void)nvs_get_blob(h, "macros", s_macros, &mac_len);
        nvs_close(h);
    }
}

static esp_err_t via_keymap_save_nvs_now(void)
{
    uint16_t *km_copy = heap_caps_malloc(sizeof(s_keymap), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    uint8_t *mac_copy = heap_caps_malloc(sizeof(s_macros), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!km_copy || !mac_copy) {
        free(km_copy);
        free(mac_copy);
        return ESP_ERR_NO_MEM;
    }
    portENTER_CRITICAL(&s_lock);
    memcpy(km_copy, s_keymap, sizeof(s_keymap));
    memcpy(mac_copy, s_macros, sizeof(s_macros));
    s_nvs_dirty = false;
    portEXIT_CRITICAL(&s_lock);

    nvs_handle_t h;
    esp_err_t rc = nvs_open("lx_via", NVS_READWRITE, &h);
    if (rc == ESP_OK) {
        rc = nvs_set_blob(h, "keymap", km_copy, sizeof(s_keymap));
        if (rc == ESP_OK) rc = nvs_set_blob(h, "macros", mac_copy, sizeof(s_macros));
        if (rc == ESP_OK) rc = nvs_commit(h);
        nvs_close(h);
        diag_log_add(rc == ESP_OK ? DIAG_LVL_INFO : DIAG_LVL_WARN, DIAG_CAT_VIA,
                     "via nvs save rc=%d", (int)rc);
    }
    free(km_copy);
    free(mac_copy);
    return rc;
}

void via_keymap_flush_nvs(void)
{
    if (s_lt_dirty) {
        user_lighting_t lt;
        portENTER_CRITICAL(&s_lock);
        lt = s_pending_lt;
        s_lt_dirty = false;
        portEXIT_CRITICAL(&s_lock);
        (void)user_controls_lighting_set(&lt);
    }
    if (!s_nvs_dirty) return;
    if ((esp_timer_get_time() - s_dirty_at_us) < 400000LL) return;
    (void)via_keymap_save_nvs_now();
}

void via_keymap_note_matrix(const uint8_t stable[LX_SCAN_BYTES], bool v1_top_row)
{
    (void)v1_top_row;
    uint16_t rows[LX_VIA_ROWS] = {0};
    for (uint8_t b = 0; b < LX_KEY_COUNT; b++) {
        uint8_t r = s_bit_to_row[b];
        if (r >= LX_VIA_ROWS) continue;
        bool pressed = !(stable[b / 8u] & (0x80u >> (b % 8u)));
        if (pressed) rows[r] |= (uint16_t)(1u << s_bit_to_col[b]);
    }
    portENTER_CRITICAL(&s_lock);
    memcpy(s_live_matrix, rows, sizeof(rows));
    portEXIT_CRITICAL(&s_lock);
}

uint16_t via_keymap_lookup(uint8_t raw_bit, bool fn_held, void *arg)
{
    (void)arg;
    if (raw_bit >= LX_KEY_COUNT) return 0xFFFFu;
    uint8_t r = s_bit_to_row[raw_bit];
    uint8_t c = s_bit_to_col[raw_bit];
    if (r >= LX_VIA_ROWS || c >= LX_VIA_COLS) return 0xFFFFu;

    uint8_t top_layer = fn_held ? 1u : 0u;
    uint16_t kc = KC_TRNS;
    int resolved_layer = 0;
    portENTER_CRITICAL(&s_lock);
    /* Scan held keys on Layer 0 for MO(1)/MO(2)/MO(3) so all 4 layers work seamlessly */
    for (unsigned rr = 0; rr < LX_VIA_ROWS; rr++) {
        uint16_t row_mask = s_live_matrix[rr];
        if (!row_mask) continue;
        for (unsigned cc = 0; cc < LX_VIA_COLS; cc++) {
            if (!(row_mask & (1u << cc))) continue;
            uint16_t l0 = s_keymap[0][rr][cc];
            if (l0 == QK_MO_1 && top_layer < 1u) top_layer = 1u;
            else if (l0 == QK_MO_2 && top_layer < 2u) top_layer = 2u;
            else if (l0 == QK_MO_3 && top_layer < 3u) top_layer = 3u;
        }
    }
    if (!s_customized && top_layer == 0u) {
        portEXIT_CRITICAL(&s_lock);
        return 0xFFFFu;
    }
    for (int l = (int)top_layer; l >= 0; l--) {
        kc = s_keymap[l][r][c];
        resolved_layer = l;
        if (kc != KC_TRNS) break;
    }
    portEXIT_CRITICAL(&s_lock);

    /* Preserve dual custom-keys engine on Layer 0 unless the user explicitly remapped CustL/CustR */
    if (resolved_layer == 0 && ((raw_bit == 82 && kc == 0x004Cu) || (raw_bit == 84 && kc == KC_NO))) {
        return 0xFFFFu;
    }
    if (kc == QK_MO_1 || kc == QK_MO_2 || kc == QK_MO_3) return KC_NO;
    return kc;
}

size_t via_keymap_get_macro_text(uint8_t macro_id, char *dst, size_t dst_cap)
{
    if (!dst || dst_cap < 2 || macro_id >= LX_VIA_MACRO_COUNT) return 0;
    size_t out = 0;
    portENTER_CRITICAL(&s_lock);
    size_t idx = 0;
    uint8_t cur = 0;
    while (idx < LX_VIA_MACRO_BUF_SIZE && cur < macro_id) {
        if (s_macros[idx++] == 0) cur++;
    }
    while (idx < LX_VIA_MACRO_BUF_SIZE && s_macros[idx] != 0 && out + 1 < dst_cap) {
        uint8_t ch = s_macros[idx++];
        if (ch == 0x01u) {
            /* Skip VIA binary action escape if present (keep printable ASCII macros clean) */
            if (idx < LX_VIA_MACRO_BUF_SIZE) idx++;
            if (idx < LX_VIA_MACRO_BUF_SIZE) idx++;
            continue;
        }
        if (ch >= 0x20u && ch <= 0x7Eu) dst[out++] = (char)ch;
    }
    portEXIT_CRITICAL(&s_lock);
    dst[out] = '\0';
    return out;
}

void via_keymap_on_raw_hid(const uint8_t *data, uint16_t length)
{
    if (!data || length < 1) return;
    uint8_t resp[32];
    memset(resp, 0, sizeof(resp));
    size_t copy_n = length > 32 ? 32 : length;
    memcpy(resp, data, copy_n);

    uint8_t cmd = data[0];
    switch (cmd) {
        case VIA_ID_GET_PROTOCOL_VERSION:
            resp[1] = 0x00;
            resp[2] = 0x0B; /* VIA v11 */
            break;

        case VIA_ID_GET_KEYBOARD_VALUE: {
            uint8_t sub = data[1];
            if (sub == 0x01) { /* id_uptime (ms, big-endian) */
                uint32_t ms = (uint32_t)(esp_timer_get_time() / 1000LL);
                resp[2] = (uint8_t)(ms >> 24);
                resp[3] = (uint8_t)(ms >> 16);
                resp[4] = (uint8_t)(ms >> 8);
                resp[5] = (uint8_t)(ms & 0xFFu);
            } else if (sub == 0x02) { /* id_layout_options */
                resp[2] = 0; resp[3] = 0; resp[4] = 0; resp[5] = 0;
            } else if (sub == 0x03) { /* id_switch_matrix_state (2 bytes per row, big-endian) */
                uint16_t rows[LX_VIA_ROWS];
                portENTER_CRITICAL(&s_lock);
                memcpy(rows, s_live_matrix, sizeof(rows));
                portEXIT_CRITICAL(&s_lock);
                for (unsigned r = 0; r < LX_VIA_ROWS; r++) {
                    resp[2u + r * 2u] = (uint8_t)(rows[r] >> 8);
                    resp[3u + r * 2u] = (uint8_t)(rows[r] & 0xFFu);
                }
            } else if (sub == 0x04) { /* id_firmware_version */
                resp[2] = 0x00; resp[3] = 0x01; resp[4] = 0x01; resp[5] = 0x00;
            } else {
                resp[0] = VIA_ID_UNHANDLED;
            }
            break;
        }

        case VIA_ID_SET_KEYBOARD_VALUE:
            /* Accept layout options silently */
            break;

        case VIA_ID_DYNAMIC_KEYMAP_GET_KEYCODE: {
            uint8_t l = data[1], r = data[2], c = data[3];
            if (l < LX_VIA_LAYERS && r < LX_VIA_ROWS && c < LX_VIA_COLS) {
                portENTER_CRITICAL(&s_lock);
                uint16_t kc = s_keymap[l][r][c];
                portEXIT_CRITICAL(&s_lock);
                resp[4] = (uint8_t)(kc >> 8);
                resp[5] = (uint8_t)(kc & 0xFFu);
            }
            break;
        }

        case VIA_ID_DYNAMIC_KEYMAP_SET_KEYCODE: {
            uint8_t l = data[1], r = data[2], c = data[3];
            uint16_t kc = (uint16_t)(((uint16_t)data[4] << 8) | data[5]);
            if (l < LX_VIA_LAYERS && r < LX_VIA_ROWS && c < LX_VIA_COLS) {
                portENTER_CRITICAL(&s_lock);
                s_keymap[l][r][c] = kc;
                s_customized = true;
                s_nvs_dirty = true;
                s_dirty_at_us = esp_timer_get_time();
                portEXIT_CRITICAL(&s_lock);
                diag_log_add(DIAG_LVL_INFO, DIAG_CAT_VIA, "set L%u(%u,%u)=0x%04X", l, r, c, kc);
            }
            break;
        }

        case VIA_ID_DYNAMIC_KEYMAP_RESET:
        case VIA_ID_EEPROM_RESET:
            portENTER_CRITICAL(&s_lock);
            load_defaults_locked();
            s_nvs_dirty = true;
            s_dirty_at_us = esp_timer_get_time();
            portEXIT_CRITICAL(&s_lock);
            diag_log_add(DIAG_LVL_INFO, DIAG_CAT_VIA, "via keymap reset");
            break;

        case VIA_ID_CUSTOM_GET_VALUE: {
            uint8_t ch = data[1], val = data[2];
            if (ch == VIA_CH_RGB_MATRIX) {
                user_lighting_t lt = {0};
                (void)user_controls_lighting_get(&lt);
                if (val == VIA_RGB_BRIGHTNESS) resp[3] = lt.v;
                else if (val == VIA_RGB_EFFECT) resp[3] = lt.mode;
                else if (val == VIA_RGB_SPEED) resp[3] = (uint8_t)(lt.speed * 255u / 100u);
                else if (val == VIA_RGB_COLOR) { resp[3] = lt.h; resp[4] = lt.s; }
                else resp[0] = VIA_ID_UNHANDLED;
            } else {
                resp[0] = VIA_ID_UNHANDLED;
            }
            break;
        }

        case VIA_ID_CUSTOM_SET_VALUE: {
            uint8_t ch = data[1], val = data[2];
            if (ch == VIA_CH_RGB_MATRIX) {
                user_lighting_t lt = {0};
                if (s_lt_dirty) {
                    portENTER_CRITICAL(&s_lock);
                    lt = s_pending_lt;
                    portEXIT_CRITICAL(&s_lock);
                } else {
                    (void)user_controls_lighting_get(&lt);
                }
                if (val == VIA_RGB_BRIGHTNESS) lt.v = data[3];
                else if (val == VIA_RGB_EFFECT && data[3] <= LX_LIGHTING_MODE_MAX) lt.mode = data[3];
                else if (val == VIA_RGB_SPEED) {
                    uint8_t sp = (uint8_t)((uint32_t)data[3] * 100u / 255u);
                    lt.speed = sp < 1 ? 1 : (sp > 100 ? 100 : sp);
                } else if (val == VIA_RGB_COLOR) {
                    lt.h = data[3]; lt.s = data[4];
                }
                portENTER_CRITICAL(&s_lock);
                s_pending_lt = lt;
                s_lt_dirty = true;
                portEXIT_CRITICAL(&s_lock);
                user_controls_wake();
            } else {
                resp[0] = VIA_ID_UNHANDLED;
            }
            break;
        }

        case VIA_ID_CUSTOM_SAVE:
            break;

        case VIA_ID_DYNAMIC_KEYMAP_MACRO_GET_COUNT:
            resp[1] = LX_VIA_MACRO_COUNT;
            break;

        case VIA_ID_DYNAMIC_KEYMAP_MACRO_GET_SIZE:
            resp[1] = (uint8_t)(LX_VIA_MACRO_BUF_SIZE >> 8);
            resp[2] = (uint8_t)(LX_VIA_MACRO_BUF_SIZE & 0xFFu);
            break;

        case VIA_ID_DYNAMIC_KEYMAP_MACRO_GET_BUF: {
            uint16_t off = (uint16_t)(((uint16_t)data[1] << 8) | data[2]);
            uint8_t sz = data[3];
            if (sz > 28) sz = 28;
            portENTER_CRITICAL(&s_lock);
            for (uint8_t i = 0; i < sz && (size_t)off + i < LX_VIA_MACRO_BUF_SIZE; i++) {
                resp[4u + i] = s_macros[off + i];
            }
            portEXIT_CRITICAL(&s_lock);
            break;
        }

        case VIA_ID_DYNAMIC_KEYMAP_MACRO_SET_BUF: {
            uint16_t off = (uint16_t)(((uint16_t)data[1] << 8) | data[2]);
            uint8_t sz = data[3];
            if (sz > 28) sz = 28;
            portENTER_CRITICAL(&s_lock);
            for (uint8_t i = 0; i < sz && (size_t)off + i < LX_VIA_MACRO_BUF_SIZE; i++) {
                s_macros[off + i] = data[4u + i];
            }
            s_customized = true;
            s_nvs_dirty = true;
            s_dirty_at_us = esp_timer_get_time();
            portEXIT_CRITICAL(&s_lock);
            break;
        }

        case VIA_ID_DYNAMIC_KEYMAP_MACRO_RESET:
            portENTER_CRITICAL(&s_lock);
            memset(s_macros, 0, sizeof(s_macros));
            s_nvs_dirty = true;
            s_dirty_at_us = esp_timer_get_time();
            portEXIT_CRITICAL(&s_lock);
            break;

        case VIA_ID_DYNAMIC_KEYMAP_GET_LAYER_COUNT:
            resp[1] = LX_VIA_LAYERS;
            break;

        case VIA_ID_DYNAMIC_KEYMAP_GET_BUFFER: {
            uint16_t off = (uint16_t)(((uint16_t)data[1] << 8) | data[2]);
            uint8_t sz = data[3];
            if (sz > 28) sz = 28;
            const size_t total = LX_VIA_LAYERS * LX_VIA_ROWS * LX_VIA_COLS * 2u;
            portENTER_CRITICAL(&s_lock);
            for (uint8_t i = 0; i < sz && (size_t)off + i < total; i++) {
                size_t byte_pos = (size_t)off + i;
                size_t cell = byte_pos / 2u;
                unsigned l = (unsigned)(cell / (LX_VIA_ROWS * LX_VIA_COLS));
                unsigned rem = (unsigned)(cell % (LX_VIA_ROWS * LX_VIA_COLS));
                unsigned r = rem / LX_VIA_COLS;
                unsigned c = rem % LX_VIA_COLS;
                uint16_t kc = s_keymap[l][r][c];
                resp[4u + i] = (byte_pos & 1u) ? (uint8_t)(kc & 0xFFu) : (uint8_t)(kc >> 8);
            }
            portEXIT_CRITICAL(&s_lock);
            break;
        }

        case VIA_ID_DYNAMIC_KEYMAP_SET_BUFFER: {
            uint16_t off = (uint16_t)(((uint16_t)data[1] << 8) | data[2]);
            uint8_t sz = data[3];
            if (sz > 28) sz = 28;
            const size_t total = LX_VIA_LAYERS * LX_VIA_ROWS * LX_VIA_COLS * 2u;
            portENTER_CRITICAL(&s_lock);
            for (uint8_t i = 0; i < sz && (size_t)off + i < total; i++) {
                size_t byte_pos = (size_t)off + i;
                size_t cell = byte_pos / 2u;
                unsigned l = (unsigned)(cell / (LX_VIA_ROWS * LX_VIA_COLS));
                unsigned rem = (unsigned)(cell % (LX_VIA_ROWS * LX_VIA_COLS));
                unsigned r = rem / LX_VIA_COLS;
                unsigned c = rem % LX_VIA_COLS;
                if (byte_pos & 1u) {
                    s_keymap[l][r][c] = (uint16_t)((s_keymap[l][r][c] & 0xFF00u) | data[4u + i]);
                } else {
                    s_keymap[l][r][c] = (uint16_t)((s_keymap[l][r][c] & 0x00FFu) | ((uint16_t)data[4u + i] << 8));
                }
            }
            s_customized = true;
            s_nvs_dirty = true;
            s_dirty_at_us = esp_timer_get_time();
            portEXIT_CRITICAL(&s_lock);
            break;
        }

        default:
            resp[0] = VIA_ID_UNHANDLED;
            break;
    }

    (void)bringup_usb_raw_hid_send(resp);
}

static uint16_t macro_used_bytes_locked(void)
{
    size_t idx = 0;
    uint8_t seen = 0;
    while (idx < LX_VIA_MACRO_BUF_SIZE && seen < LX_VIA_MACRO_COUNT) {
        if (s_macros[idx++] == 0) seen++;
    }
    return (uint16_t)idx;
}

esp_err_t via_keymap_reset_defaults(bool reset_macros)
{
    uint8_t *saved_macros = NULL;
    if (!reset_macros) {
        saved_macros = heap_caps_malloc(LX_VIA_MACRO_BUF_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (!saved_macros) return ESP_ERR_NO_MEM;
    }
    portENTER_CRITICAL(&s_lock);
    if (saved_macros) {
        memcpy(saved_macros, s_macros, LX_VIA_MACRO_BUF_SIZE);
    }
    load_defaults_locked();
    if (saved_macros) {
        memcpy(s_macros, saved_macros, LX_VIA_MACRO_BUF_SIZE);
    }
    portEXIT_CRITICAL(&s_lock);
    free(saved_macros);
    diag_log_add(DIAG_LVL_INFO, DIAG_CAT_VIA, "keymap reset macros=%u", reset_macros ? 1u : 0u);
    return via_keymap_save_nvs_now();
}

size_t via_keymap_handle_v3(const uint8_t *req, size_t req_len, uint8_t *out, size_t out_cap)
{
    if (!out || out_cap < 8) return 0;
    if (!req || req_len < 1) {
        out[0] = LX_V3_ERR_INVALID_ARG;
        return 1;
    }
    uint8_t op = req[0];
    switch (op) {
        case 0: { /* GET_LAYER: req=[0, layer] -> out=[status, 0, layer, 6, 16, customized, 96*u16LE] */
            if (req_len != 2 || req[1] >= LX_VIA_LAYERS || out_cap < 6u + LX_VIA_ROWS * LX_VIA_COLS * 2u) {
                out[0] = LX_V3_ERR_INVALID_ARG;
                return 1;
            }
            uint8_t l = req[1];
            out[0] = LX_V3_OK;
            out[1] = 0;
            out[2] = l;
            out[3] = LX_VIA_ROWS;
            out[4] = LX_VIA_COLS;
            portENTER_CRITICAL(&s_lock);
            out[5] = s_customized ? 1u : 0u;
            size_t pos = 6;
            for (unsigned r = 0; r < LX_VIA_ROWS; r++) {
                for (unsigned c = 0; c < LX_VIA_COLS; c++) {
                    uint16_t kc = s_keymap[l][r][c];
                    out[pos++] = (uint8_t)(kc & 0xFFu);
                    out[pos++] = (uint8_t)(kc >> 8);
                }
            }
            portEXIT_CRITICAL(&s_lock);
            return pos;
        }
        case 1: { /* SET_KEY: req=[1, layer, row, col, kc_lo, kc_hi] */
            if (req_len != 6 || req[1] >= LX_VIA_LAYERS || req[2] >= LX_VIA_ROWS || req[3] >= LX_VIA_COLS) {
                out[0] = LX_V3_ERR_INVALID_ARG;
                return 1;
            }
            uint8_t l = req[1], r = req[2], c = req[3];
            uint16_t kc = (uint16_t)(req[4] | ((uint16_t)req[5] << 8));
            portENTER_CRITICAL(&s_lock);
            s_keymap[l][r][c] = kc;
            s_customized = true;
            portEXIT_CRITICAL(&s_lock);
            esp_err_t rc = via_keymap_save_nvs_now();
            diag_log_add(DIAG_LVL_INFO, DIAG_CAT_VIA, "v3 set L%u(%u,%u)=0x%04X", l, r, c, kc);
            out[0] = (rc == ESP_OK) ? LX_V3_OK : LX_V3_ERR_FAILED;
            out[1] = 1;
            out[2] = l;
            out[3] = r;
            out[4] = c;
            out[5] = (uint8_t)(kc & 0xFFu);
            out[6] = (uint8_t)(kc >> 8);
            return 7;
        }
        case 2: { /* SET_LAYER_BATCH: req=[2, layer, 96*u16LE] */
            const size_t need = 2u + LX_VIA_ROWS * LX_VIA_COLS * 2u;
            if (req_len != need || req[1] >= LX_VIA_LAYERS) {
                out[0] = LX_V3_ERR_INVALID_ARG;
                return 1;
            }
            uint8_t l = req[1];
            portENTER_CRITICAL(&s_lock);
            size_t pos = 2;
            for (unsigned r = 0; r < LX_VIA_ROWS; r++) {
                for (unsigned c = 0; c < LX_VIA_COLS; c++) {
                    s_keymap[l][r][c] = (uint16_t)(req[pos] | ((uint16_t)req[pos + 1] << 8));
                    pos += 2;
                }
            }
            s_customized = true;
            portEXIT_CRITICAL(&s_lock);
            esp_err_t rc = via_keymap_save_nvs_now();
            diag_log_add(DIAG_LVL_INFO, DIAG_CAT_VIA, "v3 batch L%u rc=%d", l, (int)rc);
            out[0] = (rc == ESP_OK) ? LX_V3_OK : LX_V3_ERR_FAILED;
            out[1] = 2;
            out[2] = l;
            return 3;
        }
        case 3: { /* GET_MACRO: req=[3, macro_id] */
            if (req_len != 2 || req[1] >= LX_VIA_MACRO_COUNT) {
                out[0] = LX_V3_ERR_INVALID_ARG;
                return 1;
            }
            uint8_t mid = req[1];
            char text[129];
            size_t tlen = via_keymap_get_macro_text(mid, text, sizeof(text));
            if (tlen > 128) tlen = 128;
            if (8u + tlen > out_cap) tlen = out_cap - 8u;
            portENTER_CRITICAL(&s_lock);
            uint16_t used = macro_used_bytes_locked();
            portEXIT_CRITICAL(&s_lock);
            out[0] = LX_V3_OK;
            out[1] = 3;
            out[2] = mid;
            out[3] = (uint8_t)(used & 0xFFu);
            out[4] = (uint8_t)(used >> 8);
            out[5] = (uint8_t)(LX_VIA_MACRO_BUF_SIZE & 0xFFu);
            out[6] = (uint8_t)(LX_VIA_MACRO_BUF_SIZE >> 8);
            out[7] = (uint8_t)tlen;
            if (tlen) memcpy(out + 8, text, tlen);
            return 8u + tlen;
        }
        case 4: { /* SET_MACRO: req=[4, macro_id, text_len, text...] */
            if (req_len < 3 || req[1] >= LX_VIA_MACRO_COUNT) {
                out[0] = LX_V3_ERR_INVALID_ARG;
                return 1;
            }
            uint8_t mid = req[1];
            uint8_t tlen = req[2];
            if (tlen > 128 || req_len != (size_t)(3u + tlen)) {
                out[0] = LX_V3_ERR_INVALID_ARG;
                return 1;
            }
            for (uint8_t i = 0; i < tlen; i++) {
                uint8_t ch = req[3u + i];
                if (ch < 0x20u || ch > 0x7Eu) {
                    out[0] = LX_V3_ERR_INVALID_ARG;
                    return 1;
                }
            }
            uint8_t *rebuilt = heap_caps_calloc(1, LX_VIA_MACRO_BUF_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            if (!rebuilt) {
                out[0] = LX_V3_ERR_FAILED;
                return 1;
            }
            size_t dst_pos = 0;
            bool overflow = false;
            portENTER_CRITICAL(&s_lock);
            size_t src_pos = 0;
            for (uint8_t slot = 0; slot < LX_VIA_MACRO_COUNT; slot++) {
                size_t start = src_pos;
                while (src_pos < LX_VIA_MACRO_BUF_SIZE && s_macros[src_pos] != 0) src_pos++;
                size_t old_len = src_pos - start;
                if (src_pos < LX_VIA_MACRO_BUF_SIZE && s_macros[src_pos] == 0) src_pos++;

                const uint8_t *seg = (slot == mid) ? (req + 3) : (s_macros + start);
                size_t seg_len = (slot == mid) ? (size_t)tlen : old_len;
                if (dst_pos + seg_len + 1u > LX_VIA_MACRO_BUF_SIZE) {
                    overflow = true;
                    break;
                }
                if (seg_len) memcpy(rebuilt + dst_pos, seg, seg_len);
                dst_pos += seg_len;
                rebuilt[dst_pos++] = 0;
            }
            uint16_t used = 0;
            if (!overflow) {
                memcpy(s_macros, rebuilt, sizeof(s_macros));
                s_customized = true;
                used = macro_used_bytes_locked();
            }
            portEXIT_CRITICAL(&s_lock);
            free(rebuilt);
            if (overflow) {
                out[0] = LX_V3_ERR_INVALID_ARG;
                return 1;
            }
            esp_err_t rc = via_keymap_save_nvs_now();
            diag_log_add(DIAG_LVL_INFO, DIAG_CAT_VIA, "v3 macro M%u len=%u used=%u", mid, tlen, used);
            out[0] = (rc == ESP_OK) ? LX_V3_OK : LX_V3_ERR_FAILED;
            out[1] = 4;
            out[2] = mid;
            out[3] = (uint8_t)(used & 0xFFu);
            out[4] = (uint8_t)(used >> 8);
            out[5] = (uint8_t)(LX_VIA_MACRO_BUF_SIZE & 0xFFu);
            out[6] = (uint8_t)(LX_VIA_MACRO_BUF_SIZE >> 8);
            out[7] = tlen;
            return 8;
        }
        case 5: { /* RESET_KEYMAP: req=[5] or [5, reset_macros(0/1)] */
            bool reset_macros = (req_len < 2) ? true : (req[1] != 0);
            esp_err_t rc = via_keymap_reset_defaults(reset_macros);
            out[0] = (rc == ESP_OK) ? LX_V3_OK : LX_V3_ERR_FAILED;
            out[1] = 5;
            out[2] = reset_macros ? 1u : 0u;
            return 3;
        }
        default:
            out[0] = LX_V3_ERR_UNSUPPORTED;
            return 1;
    }
}
