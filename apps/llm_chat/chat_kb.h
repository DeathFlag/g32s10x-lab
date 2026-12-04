/**
 * @file chat_kb.h
 * @brief Self-drawn 9-key / 26-key keyboard that does not depend on LVGL's IME.
 *
 * CCG:
 * 功能名: 自绘中英键盘接口
 * 生效条件: lv_init 与显示已就绪；target textarea 必须存在
 * 子功能: 创建、九键拼音候选、QWERTY 和符号切换
 * 执行: chat_ui 建在屏幕底部，点输入框时显形
 * 验证方式: 串口 "KB|mode=k9 keys=16" / "KB|mode=k26 keys=28"，真机按键出字
 */
#ifndef CHAT_KB_H
#define CHAT_KB_H

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Build the keyboard into @p parent, sending text to @p target.
 *  @param on_send called when the 发送 key is hit. */
lv_obj_t *chat_kb_create(lv_obj_t *parent, lv_obj_t *target,
                         void (*on_send)(void));

/** @brief Re-lay the current mode (call after changing shift or mode). */
void chat_kb_rebuild(void);

/** @brief Switch between pinyin digits and latin letters. */
void chat_kb_toggle_mode(void);
int chat_kb_commit_pending(void);

/** @brief 1 when in 9-key mode. */
int  chat_kb_is_k9(void);

#ifdef CHAT_REVIEW_SELFTEST
void chat_kb_review_open(void);
int chat_kb_review_point(char digit,lv_point_t *point);
int chat_kb_review_test(void);
#endif

#ifdef __cplusplus
}
#endif

#endif /* CHAT_KB_H */
