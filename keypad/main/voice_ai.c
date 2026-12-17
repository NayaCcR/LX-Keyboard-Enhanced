#include "voice_ai.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "audio_codec.h"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "settings.h"
#include "spectrum.h"

static const char *TAG = "voice";

#define HTTP_TIMEOUT_MS   30000
#define MAX_RESP_SIZE     (2 * 1024 * 1024)
#define HIST_TURNS        3

typedef enum {
    CMD_START = 1,
    CMD_STOP,
    CMD_TEXT,
    CMD_CANCEL,
} voice_cmd_t;

typedef struct {
    voice_cmd_t cmd;
    char text[320];
} voice_msg_t;

static QueueHandle_t s_queue;
static volatile bool s_stop_request;
static volatile bool s_cancel;
static volatile voice_state_t s_state = VOICE_IDLE;
static voice_event_cb_t s_event_cb;

static char s_last_user[320];
static char s_last_reply[1024];
static char s_state_text[64] = "待命";
static SemaphoreHandle_t s_text_lock;

static char s_hist_user[HIST_TURNS][320];
static char s_hist_assistant[HIST_TURNS][1024];
static int s_hist_count;

static void emit(const char *event, const char *text)
{
    if (s_event_cb) {
        s_event_cb(event, text ? text : "");
    }
}

static void set_state(voice_state_t st, const char *text)
{
    char local[64];
    strlcpy(local, text ? text : "", sizeof(local));

    s_state = st;
    if (s_text_lock) {
        xSemaphoreTake(s_text_lock, portMAX_DELAY);
    }
    strlcpy(s_state_text, local, sizeof(s_state_text));
    if (s_text_lock) {
        xSemaphoreGive(s_text_lock);
    }
    emit("state", local);
}

static void join_url(char *out, size_t out_len, const char *base, const char *path)
{
    size_t n = strlen(base);
    while (n > 0 && base[n - 1] == '/') {
        n--;
    }
    snprintf(out, out_len, "%.*s/%s", (int)n, base, path);
}

static void make_wav_header(uint8_t *h, uint32_t data_len, uint32_t rate, uint16_t channels, uint16_t bits)
{
    uint32_t byte_rate = rate * channels * bits / 8;
    uint16_t block_align = channels * bits / 8;
    uint32_t chunk = 36 + data_len;

    memcpy(h + 0, "RIFF", 4);
    memcpy(h + 4, &chunk, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    uint32_t fmt_len = 16;
    memcpy(h + 16, &fmt_len, 4);
    uint16_t pcm = 1;
    memcpy(h + 20, &pcm, 2);
    memcpy(h + 22, &channels, 2);
    memcpy(h + 24, &rate, 4);
    memcpy(h + 28, &byte_rate, 4);
    memcpy(h + 32, &block_align, 2);
    memcpy(h + 34, &bits, 2);
    memcpy(h + 36, "data", 4);
    memcpy(h + 40, &data_len, 4);
}

static esp_err_t http_post(const char *url, const char *api_key, const char *content_type,
                           const char *body, int body_len, uint8_t **resp, int *resp_len)
{
    *resp = NULL;
    *resp_len = 0;

    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = HTTP_TIMEOUT_MS,
        .buffer_size = 4096,
        .buffer_size_tx = 4096,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (client == NULL) {
        return ESP_FAIL;
    }

    if (content_type) {
        esp_http_client_set_header(client, "Content-Type", content_type);
    }
    if (api_key && api_key[0]) {
        char auth[256];
        snprintf(auth, sizeof(auth), "Bearer %s", api_key);
        esp_http_client_set_header(client, "Authorization", auth);
    }
    esp_http_client_set_header(client, "Accept", "application/json, audio/wav, */*");

    /*
     * 注意：不能用 esp_http_client_perform()。
     * perform() 会把响应体自己读完并丢弃（IDF 里 on_body 在 perform 期间不缓存），
     * 之后再 esp_http_client_read() 只能读到 0 字节，STT/LLM/TTS 会全部失败。
     * 这里用 open -> write -> fetch_headers -> read 的分步写法保留响应体。
     */
    esp_err_t err = esp_http_client_open(client, body_len > 0 ? body_len : 0);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "HTTP open %s failed: %s", url, esp_err_to_name(err));
        esp_http_client_cleanup(client);
        return err;
    }

    if (body && body_len > 0) {
        int written = 0;
        while (written < body_len) {
            int w = esp_http_client_write(client, body + written, body_len - written);
            if (w <= 0) {
                ESP_LOGW(TAG, "HTTP write %s failed", url);
                esp_http_client_close(client);
                esp_http_client_cleanup(client);
                return ESP_FAIL;
            }
            written += w;
        }
    }

    if (esp_http_client_fetch_headers(client) < 0) {
        ESP_LOGW(TAG, "HTTP fetch headers %s failed", url);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return ESP_FAIL;
    }

    int status = esp_http_client_get_status_code(client);
    int content_len = esp_http_client_get_content_length(client);
    int cap = (content_len > 0 && content_len < MAX_RESP_SIZE) ? content_len + 1 : 8192;

    uint8_t *buf = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buf == NULL) {
        esp_http_client_cleanup(client);
        return ESP_ERR_NO_MEM;
    }

    int total = 0;
    for (;;) {
        if (total >= cap - 1) {
            if (cap >= MAX_RESP_SIZE) {
                break;
            }
            int new_cap = cap * 2;
            if (new_cap > MAX_RESP_SIZE) {
                new_cap = MAX_RESP_SIZE;
            }
            uint8_t *nb = heap_caps_realloc(buf, new_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (nb == NULL) {
                break;
            }
            buf = nb;
            cap = new_cap;
        }
        int r = esp_http_client_read(client, (char *)buf + total, cap - 1 - total);
        if (r <= 0) {
            break;
        }
        total += r;
    }
    buf[total] = 0;

    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    if (status < 200 || status >= 300) {
        ESP_LOGW(TAG, "HTTP status %d: %.200s", status, (char *)buf);
        heap_caps_free(buf);
        return ESP_FAIL;
    }

    *resp = buf;
    *resp_len = total;
    return ESP_OK;
}

static char *extract_json_string(const char *json, const char *const *path, int path_len)
{
    cJSON *root = cJSON_Parse(json);
    if (root == NULL) {
        return NULL;
    }
    cJSON *item = root;
    for (int i = 0; i < path_len; i++) {
        if (cJSON_IsArray(item)) {
            item = cJSON_GetArrayItem(item, atoi(path[i]));
        } else {
            item = cJSON_GetObjectItemCaseSensitive(item, path[i]);
        }
        if (item == NULL) {
            break;
        }
    }
    char *out = NULL;
    if (cJSON_IsString(item) && item->valuestring) {
        out = strdup(item->valuestring);
    }
    cJSON_Delete(root);
    return out;
}

static char *stt_transcribe(const int16_t *pcm, int pcm_bytes)
{
    const app_config_t *cfg = settings_get();
    if (cfg->stt_base[0] == 0) {
        set_state(VOICE_ERROR, "未配置语音识别 API");
        return NULL;
    }

    const char *boundary = "----espkeyboardboundary";
    int wav_len = 44 + pcm_bytes;
    int cap = wav_len + 1024;
    uint8_t *body = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (body == NULL) {
        return NULL;
    }

    int n = snprintf((char *)body, cap,
                     "--%s\r\n"
                     "Content-Disposition: form-data; name=\"model\"\r\n\r\n%s\r\n"
                     "--%s\r\n"
                     "Content-Disposition: form-data; name=\"language\"\r\n\r\nzh\r\n"
                     "--%s\r\n"
                     "Content-Disposition: form-data; name=\"file\"; filename=\"audio.wav\"\r\n"
                     "Content-Type: audio/wav\r\n\r\n",
                     boundary, cfg->stt_model, boundary, boundary);

    make_wav_header(body + n, pcm_bytes, 16000, 1, 16);
    n += 44;
    memcpy(body + n, pcm, pcm_bytes);
    n += pcm_bytes;
    n += snprintf((char *)body + n, cap - n, "\r\n--%s--\r\n", boundary);

    char url[256];
    join_url(url, sizeof(url), cfg->stt_base, "audio/transcriptions");
    char ctype[96];
    snprintf(ctype, sizeof(ctype), "multipart/form-data; boundary=%s", boundary);

    uint8_t *resp = NULL;
    int resp_len = 0;
    esp_err_t err = http_post(url, cfg->stt_key, ctype, (char *)body, n, &resp, &resp_len);
    heap_caps_free(body);
    if (err != ESP_OK || resp == NULL) {
        set_state(VOICE_ERROR, "语音识别失败");
        heap_caps_free(resp);
        return NULL;
    }

    const char *path[] = {"text"};
    char *text = extract_json_string((char *)resp, path, 1);
    heap_caps_free(resp);
    if (text == NULL || text[0] == 0) {
        free(text);
        set_state(VOICE_ERROR, "没有识别到内容");
        return NULL;
    }
    return text;
}

static char *llm_chat(const char *user_text)
{
    const app_config_t *cfg = settings_get();
    if (cfg->llm_base[0] == 0) {
        set_state(VOICE_ERROR, "未配置大模型 API");
        return NULL;
    }

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "model", cfg->llm_model);
    cJSON *msgs = cJSON_AddArrayToObject(root, "messages");

    cJSON *sys = cJSON_CreateObject();
    cJSON_AddStringToObject(sys, "role", "system");
    cJSON_AddStringToObject(sys, "content", cfg->system_prompt);
    cJSON_AddItemToArray(msgs, sys);

    for (int i = 0; i < s_hist_count; i++) {
        cJSON *u = cJSON_CreateObject();
        cJSON_AddStringToObject(u, "role", "user");
        cJSON_AddStringToObject(u, "content", s_hist_user[i]);
        cJSON_AddItemToArray(msgs, u);
        cJSON *a = cJSON_CreateObject();
        cJSON_AddStringToObject(a, "role", "assistant");
        cJSON_AddStringToObject(a, "content", s_hist_assistant[i]);
        cJSON_AddItemToArray(msgs, a);
    }

    cJSON *u = cJSON_CreateObject();
    cJSON_AddStringToObject(u, "role", "user");
    cJSON_AddStringToObject(u, "content", user_text);
    cJSON_AddItemToArray(msgs, u);

    cJSON_AddNumberToObject(root, "temperature", 0.7);
    cJSON_AddNumberToObject(root, "max_tokens", 512);
    cJSON_AddBoolToObject(root, "stream", false);

    char *body = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (body == NULL) {
        return NULL;
    }

    char url[256];
    join_url(url, sizeof(url), cfg->llm_base, "chat/completions");

    uint8_t *resp = NULL;
    int resp_len = 0;
    esp_err_t err = http_post(url, cfg->llm_key, "application/json", body, strlen(body), &resp, &resp_len);
    free(body);
    if (err != ESP_OK || resp == NULL) {
        set_state(VOICE_ERROR, "大模型请求失败");
        heap_caps_free(resp);
        return NULL;
    }

    const char *path[] = {"choices", "0", "message", "content"};
    char *text = extract_json_string((char *)resp, path, 4);
    heap_caps_free(resp);
    if (text == NULL || text[0] == 0) {
        free(text);
        set_state(VOICE_ERROR, "大模型返回为空");
        return NULL;
    }
    return text;
}

static bool play_wav(const uint8_t *data, int len)
{
    if (len < 44 || memcmp(data, "RIFF", 4) != 0 || memcmp(data + 8, "WAVE", 4) != 0) {
        ESP_LOGW(TAG, "TTS 返回的不是 WAV（可能服务端只支持 mp3）");
        return false;
    }

    uint16_t channels = 1;
    uint32_t rate = 16000;
    uint16_t bits = 16;
    const uint8_t *pcm = NULL;
    int pcm_len = 0;

    int pos = 12;
    while (pos + 8 <= len) {
        const uint8_t *ch = data + pos;
        uint32_t sz;
        memcpy(&sz, ch + 4, 4);
        if (memcmp(ch, "fmt ", 4) == 0 && pos + 8 + 16 <= len) {
            memcpy(&channels, ch + 10, 2);
            memcpy(&rate, ch + 12, 4);
            memcpy(&bits, ch + 22, 2);
        } else if (memcmp(ch, "data", 4) == 0) {
            pcm = ch + 8;
            pcm_len = (int)sz;
            if (pcm_len > len - (pos + 8)) {
                pcm_len = len - (pos + 8);
            }
            break;
        }
        if (sz > (uint32_t)(len - pos - 8)) {
            break;
        }
        pos += 8 + (int)sz + (sz & 1);
    }

    if (pcm == NULL || pcm_len <= 0 || bits != 16) {
        ESP_LOGW(TAG, "WAV 解析失败 ch=%u rate=%u bits=%u", channels, (unsigned)rate, bits);
        return false;
    }

    /* 先停麦克风采集，再改 I2S 时钟，避免与频谱任务的读操作并发 */
    spectrum_set_capture_enabled(false);
    vTaskDelay(pdMS_TO_TICKS(80));

    if (rate != audio_get_rate()) {
        if (audio_set_rate(rate) != ESP_OK) {
            spectrum_set_capture_enabled(true);
            return false;
        }
    }

    s_state = VOICE_SPEAKING;
    set_state(VOICE_SPEAKING, "正在说话");

    int frame_bytes = (int)channels * 2;
    int frames_total = pcm_len / frame_bytes;
    int16_t stereo[512 * 2];
    int done = 0;
    while (done < frames_total && !s_cancel) {
        int frames = frames_total - done;
        if (frames > 512) {
            frames = 512;
        }
        for (int i = 0; i < frames; i++) {
            int16_t l = 0, r = 0;
            if (channels == 1) {
                memcpy(&l, pcm + (done + i) * frame_bytes, 2);
                r = l;
            } else {
                memcpy(&l, pcm + (done + i) * frame_bytes, 2);
                memcpy(&r, pcm + (done + i) * frame_bytes + 2, 2);
            }
            stereo[i * 2] = l;
            stereo[i * 2 + 1] = r;
        }
        audio_write(stereo, frames, 2000);
        done += frames;
    }

    audio_set_rate(16000);
    spectrum_set_capture_enabled(true);
    return true;
}

static void tts_speak(const char *text)
{
    const app_config_t *cfg = settings_get();
    if (cfg->tts_base[0] == 0) {
        return;
    }

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "model", cfg->tts_model);
    cJSON_AddStringToObject(root, "voice", cfg->tts_voice);
    cJSON_AddStringToObject(root, "input", text);
    cJSON_AddStringToObject(root, "response_format", "wav");
    cJSON_AddNumberToObject(root, "speed", 1.0);
    char *body = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (body == NULL) {
        return;
    }

    char url[256];
    join_url(url, sizeof(url), cfg->tts_base, "audio/speech");

    uint8_t *resp = NULL;
    int resp_len = 0;
    esp_err_t err = http_post(url, cfg->tts_key, "application/json", body, strlen(body), &resp, &resp_len);
    free(body);
    if (err == ESP_OK && resp) {
        play_wav(resp, resp_len);
    } else {
        ESP_LOGW(TAG, "TTS 失败");
    }
    heap_caps_free(resp);
}

static void push_history(const char *user, const char *assistant)
{
    if (s_hist_count >= HIST_TURNS) {
        for (int i = 1; i < HIST_TURNS; i++) {
            strlcpy(s_hist_user[i - 1], s_hist_user[i], sizeof(s_hist_user[0]));
            strlcpy(s_hist_assistant[i - 1], s_hist_assistant[i], sizeof(s_hist_assistant[0]));
        }
        s_hist_count = HIST_TURNS - 1;
    }
    strlcpy(s_hist_user[s_hist_count], user, sizeof(s_hist_user[0]));
    strlcpy(s_hist_assistant[s_hist_count], assistant, sizeof(s_hist_assistant[0]));
    s_hist_count++;
}

static void run_llm_and_tts(const char *user_text)
{
    if (s_text_lock) {
        xSemaphoreTake(s_text_lock, portMAX_DELAY);
    }
    strlcpy(s_last_user, user_text, sizeof(s_last_user));
    if (s_text_lock) {
        xSemaphoreGive(s_text_lock);
    }
    emit("user", user_text);

    if (s_cancel) {
        return;
    }
    set_state(VOICE_THINKING, "正在思考");
    char *reply = llm_chat(user_text);
    if (reply == NULL || s_cancel) {
        free(reply);
        return;
    }

    if (s_text_lock) {
        xSemaphoreTake(s_text_lock, portMAX_DELAY);
    }
    strlcpy(s_last_reply, reply, sizeof(s_last_reply));
    if (s_text_lock) {
        xSemaphoreGive(s_text_lock);
    }
    emit("reply", reply);
    push_history(user_text, reply);

    tts_speak(reply);
    free(reply);
}

static void do_listen_and_process(void)
{
    if (spectrum_record_start(10000) != ESP_OK) {
        set_state(VOICE_ERROR, "录音启动失败");
        return;
    }

    set_state(VOICE_LISTENING, "正在聆听");
    uint32_t start = xTaskGetTickCount();
    uint32_t last_voice = start;
    bool speech = false;

    while (!s_stop_request && !s_cancel) {
        uint32_t now = xTaskGetTickCount();
        uint32_t elapsed_ms = pdTICKS_TO_MS(now - start);
        if (elapsed_ms > 10000) {
            break;
        }
        float level = spectrum_get_level();
        if (level > 0.025f) {
            speech = true;
            last_voice = now;
        }
        if (speech && pdTICKS_TO_MS(now - last_voice) > 900) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    const int16_t *pcm = NULL;
    int pcm_bytes = spectrum_record_stop(&pcm);
    if (s_cancel) {
        return;
    }
    if (!speech || pcm == NULL || pcm_bytes < 8000) {
        set_state(VOICE_ERROR, "没有听到说话");
        return;
    }

    set_state(VOICE_RECOGNIZING, "正在识别");
    char *text = stt_transcribe(pcm, pcm_bytes);
    if (text == NULL || s_cancel) {
        free(text);
        return;
    }

    run_llm_and_tts(text);
    free(text);
}

static void voice_task(void *arg)
{
    (void)arg;
    voice_msg_t msg;
    for (;;) {
        if (xQueueReceive(s_queue, &msg, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        s_cancel = false;
        s_stop_request = false;

        if (msg.cmd == CMD_CANCEL) {
            s_cancel = true;
            set_state(VOICE_IDLE, "已取消");
            continue;
        }
        if (msg.cmd == CMD_STOP) {
            s_stop_request = true;
            continue;
        }
        if (msg.cmd == CMD_TEXT) {
            run_llm_and_tts(msg.text);
        } else if (msg.cmd == CMD_START) {
            do_listen_and_process();
        }

        /* 清掉处理过程中积压的停止/取消命令 */
        while (xQueueReceive(s_queue, &msg, 0) == pdTRUE) {
            if (msg.cmd == CMD_TEXT) {
                run_llm_and_tts(msg.text);
            }
        }

        if (s_state != VOICE_ERROR) {
            set_state(VOICE_IDLE, "待命");
        }
    }
}

void voice_init(void)
{
    s_text_lock = xSemaphoreCreateMutex();
    s_queue = xQueueCreate(4, sizeof(voice_msg_t));
    xTaskCreatePinnedToCore(voice_task, "voice", 16384, NULL, 5, NULL, 0);
    ESP_LOGI(TAG, "voice assistant ready");
}

void voice_set_event_callback(voice_event_cb_t cb)
{
    s_event_cb = cb;
}

void voice_start_listen(void)
{
    if (s_state == VOICE_LISTENING) {
        return;
    }
    voice_msg_t msg = {.cmd = CMD_START};
    s_cancel = false;
    s_stop_request = false;
    xQueueSend(s_queue, &msg, 0);
}

void voice_stop_listen(void)
{
    s_stop_request = true;
}

void voice_chat_text(const char *text)
{
    if (text == NULL || text[0] == 0) {
        return;
    }
    voice_msg_t msg = {.cmd = CMD_TEXT};
    strlcpy(msg.text, text, sizeof(msg.text));
    xQueueSend(s_queue, &msg, pdMS_TO_TICKS(100));
}

void voice_cancel(void)
{
    s_cancel = true;
    s_stop_request = true;
    voice_msg_t msg = {.cmd = CMD_CANCEL};
    xQueueSend(s_queue, &msg, 0);
    set_state(VOICE_IDLE, "已取消");
}

voice_state_t voice_get_state(void)
{
    return s_state;
}

void voice_copy_state_text(char *out, size_t len)
{
    if (out == NULL || len == 0) {
        return;
    }
    if (s_text_lock) {
        xSemaphoreTake(s_text_lock, portMAX_DELAY);
    }
    strlcpy(out, s_state_text, len);
    if (s_text_lock) {
        xSemaphoreGive(s_text_lock);
    }
}

void voice_copy_last_user(char *out, size_t len)
{
    if (out == NULL || len == 0) {
        return;
    }
    if (s_text_lock) {
        xSemaphoreTake(s_text_lock, portMAX_DELAY);
    }
    strlcpy(out, s_last_user, len);
    if (s_text_lock) {
        xSemaphoreGive(s_text_lock);
    }
}

void voice_copy_last_reply(char *out, size_t len)
{
    if (out == NULL || len == 0) {
        return;
    }
    if (s_text_lock) {
        xSemaphoreTake(s_text_lock, portMAX_DELAY);
    }
    strlcpy(out, s_last_reply, len);
    if (s_text_lock) {
        xSemaphoreGive(s_text_lock);
    }
}
