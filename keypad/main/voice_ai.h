#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VOICE_IDLE = 0,
    VOICE_LISTENING,
    VOICE_RECOGNIZING,
    VOICE_THINKING,
    VOICE_SPEAKING,
    VOICE_ERROR,
} voice_state_t;

/** 事件回调：event = "state" / "user" / "reply" / "error"，text 为对应文本 */
typedef void (*voice_event_cb_t)(const char *event, const char *text);

void voice_init(void);

void voice_set_event_callback(voice_event_cb_t cb);

/** 开始/结束按键说话 */
void voice_start_listen(void);
void voice_stop_listen(void);

/** 直接输入文字进行对话（上位机/屏幕键盘） */
void voice_chat_text(const char *text);

/** 打断当前识别/合成/播放 */
void voice_cancel(void);

voice_state_t voice_get_state(void);
/** 以下复制接口线程安全，调用方提供缓冲区 */
void voice_copy_state_text(char *out, size_t len);
void voice_copy_last_user(char *out, size_t len);
void voice_copy_last_reply(char *out, size_t len);

#ifdef __cplusplus
}
#endif
