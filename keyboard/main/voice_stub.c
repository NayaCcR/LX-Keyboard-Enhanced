/* Compile-time stubs for the no-voice firmware variant (CONFIG_LX_VOICE_ENABLED=n).
 * Creates no voice tasks, allocates no voice buffers, leaves audio hardware off,
 * and returns ESP_ERR_NOT_SUPPORTED on voice-only protocol/console entry points. */
#include <stdio.h>
#include <string.h>
#include "board.h"
#include "voice_capture.h"
#include "voice_duplex.h"
#include "activation_ui.h"
#include "asr_baidu.h"
#include "chat_client.h"
#include "chat_official.h"
#include "chat_protocol.h"
#include "bringup_usb.h"
#include "driver/gpio.h"

esp_err_t board_audio_setup(void) { return ESP_OK; }
esp_err_t board_audio_init(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t board_audio_stop(void)
{
    gpio_set_level(PIN_AUDIO_POWER_OFF, 1);
    return ESP_OK;
}
unsigned board_audio_level(void) { return 0; }
unsigned board_audio_rx_overflows(void) { return 0; }
void board_audio_stats(void) { puts("LX_AUDIO_HW compiled=0 variant=no-voice gpio1=1"); }
void board_audio_test(void) { puts("LX_AUDIO_HW unsupported variant=no-voice"); }
void board_audio_channel_test(void) { puts("LX_AUDIO_HW unsupported variant=no-voice"); }
esp_err_t board_audio_tone(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t board_audio_shutdown_cue(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t board_audio_startup_cue(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t board_audio_tone_volume(unsigned volume) { (void)volume; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t board_audio_capture_begin(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t board_audio_capture_fresh_begin(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t board_audio_capture_read(int16_t mono[320]) { (void)mono; return ESP_ERR_NOT_SUPPORTED; }
void board_audio_capture_end(void) {}
esp_err_t board_audio_play_begin(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t board_audio_play_write(const int16_t *mono, size_t samples) { (void)mono; (void)samples; return ESP_ERR_NOT_SUPPORTED; }
void board_audio_play_end(void) {}
esp_err_t board_audio_duplex_begin(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t board_audio_duplex_read(int16_t mic[240], int16_t ref[240]) { (void)mic; (void)ref; return ESP_ERR_NOT_SUPPORTED; }
void board_audio_duplex_end(void) {}

esp_err_t voice_capture_start(void) { return ESP_OK; }
void voice_set_text_handler(bool (*submit)(const char *), bool (*busy)(void), void (*cancel)(void))
{
    (void)submit; (void)busy; (void)cancel;
}
void voice_audio_enable(bool enabled) { (void)enabled; }
bool voice_audio_ready(void) { return false; }
bool voice_busy(void) { return false; }
bool voice_audio_stopped(void) { return true; }
bool voice_capture_active(void) { return false; }
void voice_ptt(bool down) { (void)down; }
void voice_cancel(void) {}
void voice_suspend(void) {}
void voice_wake_enable(bool enabled) { (void)enabled; }
esp_err_t voice_chat_request(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t voice_replay(uint8_t action, const int16_t *pcm, size_t n) { (void)action; (void)pcm; (void)n; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t voice_test_capture(unsigned duration_ms) { (void)duration_ms; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t voice_test_codec(unsigned duration_ms) { (void)duration_ms; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t voice_test_opus(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t voice_test_chat(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t voice_chat_setup(bool activate) { (void)activate; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t voice_chat_setup_ui(uint32_t owner) { (void)owner; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t voice_chat_probe(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t voice_chat_diagnostic(bool local) { (void)local; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t voice_test_activation(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t voice_test_aec(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t voice_test_asr(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t voice_test_dictation(unsigned duration_ms) { (void)duration_ms; return ESP_ERR_NOT_SUPPORTED; }
void voice_capture_stats(void) { puts("LX_VOICE compiled=0 variant=no-voice"); }
void voice_capture_dump(void) { puts("LX_VOICE dump unsupported variant=no-voice"); }
unsigned voice_playout_selftest(void) { return 0; }

esp_err_t asr_baidu_setting(uint8_t op, const uint8_t *data, size_t n) { (void)op; (void)data; (void)n; return ESP_ERR_NOT_SUPPORTED; }
unsigned asr_baidu_selftest(void) { return 0; }
esp_err_t chat_setting(uint8_t op, const uint8_t *data, size_t n) { (void)op; (void)data; (void)n; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t chat_cloud_enable(bool enabled) { (void)enabled; return ESP_ERR_NOT_SUPPORTED; }
void chat_stats(void) { puts("LX_CHAT compiled=0 variant=no-voice"); }
unsigned chat_protocol_selftest(void) { return 0; }
unsigned chat_official_selftest(void) { return 0; }

void activation_ui_receive(const lx_packet_t *packet)
{
    if (!packet || packet->length != 6 || packet->payload[0] != 1 || packet->payload[1] > 2) return;
    uint8_t reply[18] = {0};
    esp_err_t rc = ESP_ERR_NOT_SUPPORTED;
    reply[0] = 1;
    reply[1] = 4; /* error */
    reply[10] = (uint8_t)rc;
    reply[11] = (uint8_t)(rc >> 8);
    memcpy(reply + 12, packet->payload + 2, 4);
    reply[16] = (uint8_t)rc;
    reply[17] = (uint8_t)(rc >> 8);
    bringup_usb_packet(LX_MSG_ACTIVATION_REPLY, packet->sequence, reply, sizeof(reply));
}
esp_err_t activation_ui_run(uint32_t owner, bool allowed, bool (*cancelled)(void))
{
    (void)owner; (void)allowed; (void)cancelled;
    return ESP_ERR_NOT_SUPPORTED;
}
void activation_ui_code(const char *code) { (void)code; }
void activation_ui_digit(int digit) { (void)digit; }
void activation_ui_overlay(uint8_t (*pixels)[3], unsigned count) { (void)pixels; (void)count; }
uint32_t activation_ui_revision(void) { return 0; }
unsigned activation_ui_selftest(void) { return 0; }
