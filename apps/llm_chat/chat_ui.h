/**
 * @file chat_ui.h
 * @brief The conversation screen: title bar, transcript, input line, keyboard.
 *
 * Layout is 480x854 portrait. Everything here runs on the render thread only;
 * chat_task publishes token text and this module polls it once a frame.
 *
 * CCG:
 * 功能名: 对话界面
 * 生效条件: lv_init 与 lv_port_disp_init 已完成
 * 子功能: 顶栏切换/清空 / 对话区滚动气泡 / 输入框+键盘+拼音 IME
 * 执行: chat_ui_create 建树，chat_ui_tick 每帧拉文本
 * 验证方式: 真机屏幕中文非方块 + 触摸点角落高亮正确
 * 不适用条件: 无显示设备时
 */
#ifndef CHAT_UI_H
#define CHAT_UI_H

#include <stdint.h>

#include "chat_task.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Build the whole screen.
 * @param engine_name shown in the title bar
 */
void chat_ui_create(const char *engine_name);

/** @brief Update the engine name after a switch. */
void chat_ui_set_engine(const char *name);

/**
 * @brief Poll the inference thread and update the transcript.
 * @note Call once per lv_timer_handler cycle, from the render thread.
 */
void chat_ui_tick(void);

/** @brief Append text as the user's own line. */
void chat_ui_add_user(const char *text);

/** @brief Clear the transcript. */
void chat_ui_clear(void);

/** @brief True when the user asked for a different engine; index into the
 *         engine list, or -1 when nothing changed. Consumed by main. */
int chat_ui_take_engine_request(void);

/** @brief True when the user pressed clear since the last call. */
int chat_ui_take_clear_request(void);

#ifdef CHAT_REVIEW_SELFTEST
void chat_ui_review_toggle_ime(void);
#endif

#ifdef __cplusplus
}
#endif

#endif /* CHAT_UI_H */
