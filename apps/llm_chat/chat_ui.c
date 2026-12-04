/**
 * @file chat_ui.c
 * @brief 480x854 portrait conversation screen.
 *
 * Why the transcript is one textarea instead of per-message bubbles: a widget
 * per turn would create hundreds of objects over a long conversation, and this
 * device has 30 MiB of heap shared with a 13.9 MiB model. One textarea that
 * grows with newline-separated turns keeps allocation flat and scrolling cheap.
 *
 * Chinese rendering depends on LV_FONT_CHAT_SC_16, the GB2312 subset produced by
 * tools/gen_final_font.py. The stock LVGL CJK font carried only 1,118 hanzi and
 * omitted common characters, so real model output showed boxes.
 *
 * CCG:
 * 功能名: 对话界面实现
 * 生效条件: 渲染线程内调用，且显示已初始化
 * 子功能: 顶栏 / 可滚动对话区 / 状态行 / 输入行 / 语言切换 / 自绘键盘
 * 执行: 见 chat_ui_create
 * 验证方式: 串口出现 "CHAT|font glyphs 22/22 resolved" 与 "KB|mode=k9 keys=16"
 * 不适用条件: 非渲染线程
 */
#include "chat_ui.h"

#include <stdio.h>
#include <string.h>

#include "chat_kb.h"
#include "chat_tables.h"
#include "im_log.h"
#include "lvgl.h"
#if !LV_FONT_FMT_TXT_LARGE
#error "Chat font bitmap exceeds 64 KiB; enable LV_FONT_FMT_TXT_LARGE"
#endif

#define UI_W 480
#define UI_H 854

/* Phone-chat proportions: slim bar, tall composer, keyboard over half the
 * screen so 9-key cells stay tappable at 480 px.
 *
 * The keyboard sits at the very bottom and the composer lifts ABOVE it while
 * the keypad is open. Earlier the composer stayed put and the keyboard covered
 * it, so a tap on the keypad's top-left cell actually hit the language chip --
 * which is why the mode flipped to k26 with no touch logged anywhere near it. */
#define UI_BAR_H     52
#define UI_INPUT_H   84
#define UI_STATUS_H  26
#define UI_KB_H      400
#define UI_KB_TOP    (UI_H - UI_KB_H)
#define UI_COMPOSER_Y (UI_H - UI_INPUT_H + 4)

/* Palette: one background, two surfaces, one accent. Four colours is what makes
 * the screen look deliberate rather than assembled. */
#define COL_BG       0x0F1115
#define COL_SURFACE  0x181C22
#define COL_KEY      0x242A33
#define COL_ACCENT   0x3D7EFF
#define COL_TEXT     0xE8EDF2
#define COL_TEXT_DIM 0x8B97A5

/* Transcript grows to a few hundred lines in a long conversation; this cap
 * keeps the textarea from re-laying-out forever. */
#define UI_TEXT_MAX 3072U

static lv_obj_t *s_scr;
static lv_obj_t *s_ta_transcript;
static lv_obj_t *s_ta_input;
static lv_obj_t *s_kb;
static lv_obj_t *s_lbl_status;
static lv_obj_t *s_btn_engine;
static lv_obj_t *s_btn_clear;
static lv_obj_t *s_btn_send;
static lv_obj_t *s_btn_ime;
static lv_obj_t *s_lbl_ime;

static char s_transcript[UI_TEXT_MAX];
static uint32_t s_transcript_len;
static int s_engine_request;
static int s_clear_request;

/* Snapshot at the arm of each turn, so a partial assistant line can be redrawn
 * from scratch instead of patched. */
static int s_assistant_open;

/* The generated subset is a standalone translation unit with no header of its
 * own, so declare the symbol here rather than inventing one for a single use. */
LV_FONT_DECLARE(lv_font_chat_sc_16);

static const lv_font_t *ui_font(void)
{
    /* GB2312 level-1 subset: 4,534 glyphs including punctuation.
     *
     * The stock LVGL CJK font carried only 1,118 hanzi and omitted common
     * characters (对 发 这 过 们 为 于 产 后 经 说 个), so real model output
     * rendered as boxes. A vocabulary-derived subset is NOT sufficient either:
     * the detokeniser concatenates raw bytes before decoding, and the vocabulary
     * offers 31,625 distinct byte fragments, which makes all 20,992 CJK
     * characters reachable. That is how 庞 appeared even though no single token
     * contains it. */
    return &lv_font_chat_sc_16;
}

/* ---- transcript ------------------------------------------------------- */

/** @brief Text currently shown in the transcript widget.
 *
 * Tracking what the widget holds is what allows the append path below to skip a
 * full relayout when nothing changed. chat_ui_tick runs every frame; calling
 * lv_textarea_set_text() unconditionally re-shaped up to 3 KB of CJK text 28
 * times a second, which is exactly the "typing feels stuck" symptom. */
static char s_shown[UI_TEXT_MAX];

/** @brief Push the whole buffer into the widget.
 *
 * Used for the rare full redraws (clear, first paint, turn boundary). The
 * per-token path uses transcript_append_visible() instead. */
static void transcript_redraw(void)
{
    if (s_ta_transcript == NULL) {
        return;
    }
    if (strcmp(s_shown, s_transcript) == 0) {
        return;
    }
    lv_textarea_set_text(s_ta_transcript, s_transcript);
    (void)snprintf(s_shown, sizeof(s_shown), "%s", s_transcript);
    /* Stick to the bottom so new text is visible without scrolling. */
    lv_obj_scroll_to_y(s_ta_transcript, LV_COORD_MAX, LV_ANIM_OFF);
}

/** @brief Append only the new tail to the widget.
 *
 * The common case during generation is "a few more characters arrived". Adding
 * just those characters costs one small layout instead of re-shaping the whole
 * transcript, and it keeps the scroll position stable.
 */
static void transcript_append_visible(const char *tail)
{
    uint32_t shown_len = (uint32_t)strlen(s_shown);

    if (s_ta_transcript == NULL) {
        return;
    }
    /* Only safe when the widget really holds exactly what we think it holds. */
    if ((shown_len > s_transcript_len) ||
        (memcmp(s_shown, s_transcript, shown_len) != 0)) {
        transcript_redraw();
        return;
    }
    if (tail == NULL || tail[0] == '\0') {
        return;
    }
    if (shown_len == s_transcript_len) return;
    lv_textarea_set_cursor_pos(s_ta_transcript, LV_TEXTAREA_CURSOR_LAST);
    lv_textarea_add_text(s_ta_transcript, s_transcript + shown_len);
    (void)snprintf(s_shown, sizeof(s_shown), "%s", s_transcript);
    lv_obj_scroll_to_y(s_ta_transcript, LV_COORD_MAX, LV_ANIM_OFF);
}

static void transcript_append(const char *s)
{
    uint32_t n = (uint32_t)strlen(s);
    if (n >= UI_TEXT_MAX) return;
    while (s_transcript_len + n >= UI_TEXT_MAX) {
        char *line = strchr(s_transcript, '\n');
        uint32_t drop = line ? (uint32_t)(line - s_transcript) + 1U : s_transcript_len;
        memmove(s_transcript, s_transcript + drop, s_transcript_len - drop + 1U);
        s_transcript_len -= drop;
    }
    memcpy(s_transcript + s_transcript_len, s, n);
    s_transcript_len += n;
    s_transcript[s_transcript_len] = '\0';
}

/* ---- callbacks -------------------------------------------------------- */

static void ui_set_keyboard_open(int open);

static void on_input_clicked(lv_event_t *e)
{
    (void)e;
    IM_LOGI("UI|input tapped");
    if ((s_kb != NULL) && (s_ta_input != NULL)) {
        ui_set_keyboard_open(1);
        lv_obj_remove_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_kb);
    }
}

/** @brief Submit the input line to the inference thread. */
static void submit_input(void)
{
    const char *text;

    if (s_ta_input == NULL) {
        return;
    }
    const chat_status_t *active=chat_task_status();
    if(active->state==CHAT_PREFILL || active->state==CHAT_GENERATING) {chat_task_stop();return;}
    if(chat_kb_commit_pending()!=0) {lv_label_set_text(s_lbl_status,"请先选字或退格");return;}
    text = lv_textarea_get_text(s_ta_input);
    if ((text == NULL) || (text[0] == '\0')) {
        return;
    }

    /* Drain the completed reply before a new request can replace its state. */
    chat_ui_tick();
    if (chat_task_submit_text(text, CHAT_GEN_LIMIT, NULL, 0U) != 0) {
        if (s_lbl_status != NULL) {
            lv_label_set_text(s_lbl_status, "上一条还没跑完，或内容无法编码");
        }
        return;
    }

    chat_ui_add_user(text);
    lv_textarea_set_text(s_ta_input, "");
    if (s_kb != NULL) {
        lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
        ui_set_keyboard_open(0);
    }
}

static void on_send_clicked(lv_event_t *e)
{
    (void)e;
    submit_input();
}

/** @brief Switch the keyboard between pinyin 9-key and latin 26-key. */
static void on_ime_mode_toggle(lv_event_t *e)
{
    (void)e;
    chat_kb_toggle_mode();
    if (s_lbl_ime != NULL) {
        lv_label_set_text(s_lbl_ime,
                          (chat_kb_is_k9() != 0) ? "中" : "EN");
    }
    IM_LOGI("UI|ime toggled -> %s", (chat_kb_is_k9() != 0) ? "k9" : "k26");
}

/** @brief Lift the composer and transcript above the keypad, or drop them back.
 *
 * Without this the keyboard covered the composer entirely, so every tap on the
 * keypad's top row hit the row underneath instead. Moving the composer is the
 * behaviour a phone chat app has, and it also frees the full screen height for
 * the transcript when the keypad is closed.
 *
 * @param open non-zero when the keypad is visible.
 */
static void ui_set_keyboard_open(int open)
{
    lv_coord_t dy = (open != 0) ? -(lv_coord_t)UI_KB_H : 0;

    if (s_ta_input != NULL) {
        lv_obj_set_y(s_ta_input, UI_COMPOSER_Y + dy);
    }
    if (s_btn_ime != NULL) {
        lv_obj_set_y(s_btn_ime,
                     UI_H - UI_INPUT_H + 4 + dy);
    }
    if (s_btn_send != NULL) {
        lv_obj_set_y(s_btn_send,
                     UI_H - UI_INPUT_H + 4 + dy);
    }
    if (s_lbl_status != NULL) {
        lv_obj_set_y(s_lbl_status, UI_COMPOSER_Y - UI_STATUS_H - 2 + dy);
    }
    if (s_ta_transcript != NULL) {
        lv_coord_t top = UI_BAR_H + 6;
        lv_coord_t bottom = UI_COMPOSER_Y - UI_STATUS_H - 4 + dy;

        lv_obj_set_size(s_ta_transcript, UI_W - 16, bottom - top);
    }
}

static void on_engine_clicked(lv_event_t *e)
{
    (void)e;
    s_engine_request = 1;   /* main toggles to the other engine */
}

static void on_clear_clicked(lv_event_t *e)
{
    (void)e;
    s_clear_request = 1;
}

/* ---- construction ----------------------------------------------------- */

/** @brief Label for the switch button, short enough for a 250 px button. */
static const char *engine_button_text(const char *name)
{
    /* The button used to show only the model name, which read as a status
     * label and nobody realised it could be pressed. Leading with the action
     * makes it discoverable without needing an icon font. */
    static char buf[32];

    if (name == NULL) {
        return "切换模型";
    }
    if (strncmp(name, "MiniMind", 8) == 0) {
        return "切换 MiniMind";
    }
    if (strncmp(name, "SmolLM2", 7) == 0) {
        return "切换 SmolLM2";
    }
    (void)snprintf(buf, sizeof(buf), "切换 %s", name);
    return buf;
}

static lv_obj_t *make_button(lv_obj_t *parent,
                             const char *text,
                             lv_event_cb_t cb,
                             lv_coord_t x, lv_coord_t y,
                             lv_coord_t w, lv_coord_t h)
{
    lv_obj_t *btn = lv_button_create(parent);

    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(COL_KEY), 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);

    {
        lv_obj_t *lbl = lv_label_create(btn);

        lv_label_set_text(lbl, text);
        lv_obj_set_style_text_font(lbl, ui_font(), 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(COL_TEXT), 0);
        lv_obj_center(lbl);
    }
    return btn;
}

void chat_ui_create(const char *engine_name)
{
    lv_obj_t *bar;

    /* Step markers. A previous build stopped after "thread started" with no
     * exception at all, which means the failure was silent: a stall inside
     * LVGL, not a fault. A line per stage turns "it hung somewhere in the UI"
     * into "it hung at step N". */
    IM_LOGI("CHAT|ui step 1 screen");
    s_scr = lv_screen_active();
    lv_obj_set_style_bg_color(s_scr, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_text_font(s_scr, ui_font(), 0);

    /* --- title bar: model switch on the left, clear on the right --- */
    bar = lv_obj_create(s_scr);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_set_size(bar, UI_W, UI_BAR_H);
    lv_obj_set_style_bg_color(bar, lv_color_hex(COL_SURFACE), 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_radius(bar, 0, 0);
    lv_obj_set_style_pad_all(bar, 0, 0);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    s_btn_engine = make_button(bar, engine_button_text(engine_name),
                               on_engine_clicked, 6, 6, 246, 40);
    s_btn_clear = make_button(bar, "清空", on_clear_clicked, 312, 6, 162, 40);

    /* --- transcript: a rounded surface, not a bare textarea --- */
    s_ta_transcript = lv_textarea_create(s_scr);
    lv_obj_set_pos(s_ta_transcript, 8, UI_BAR_H + 6);
    lv_obj_set_size(s_ta_transcript, UI_W - 16,
                    UI_COMPOSER_Y - UI_STATUS_H - 4 - (UI_BAR_H + 6));
    lv_obj_set_style_bg_color(s_ta_transcript, lv_color_hex(COL_SURFACE), 0);
    lv_obj_set_style_bg_opa(s_ta_transcript, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_ta_transcript, 12, 0);
    lv_obj_set_style_border_width(s_ta_transcript, 0, 0);
    lv_obj_set_style_pad_all(s_ta_transcript, 10, 0);
    lv_obj_set_style_text_color(s_ta_transcript, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_style_text_font(s_ta_transcript, ui_font(), 0);
    /* Read-only transcript: the user types in the input line, not here. */
    lv_obj_remove_flag(s_ta_transcript, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_ta_transcript, LV_OBJ_FLAG_CLICK_FOCUSABLE);

    /* --- status line: quiet, one line --- */
    s_lbl_status = lv_label_create(s_scr);
    lv_obj_set_pos(s_lbl_status, 12, UI_COMPOSER_Y - UI_STATUS_H - 2);
    lv_obj_set_style_text_font(s_lbl_status, ui_font(), 0);
    lv_obj_set_style_text_color(s_lbl_status, lv_color_hex(COL_TEXT_DIM), 0);
    lv_label_set_text(s_lbl_status, "就绪");

    /* --- composer: input pill, language chip, send button --- */
    s_ta_input = lv_textarea_create(s_scr);
    lv_obj_set_pos(s_ta_input, 8, UI_H - UI_INPUT_H + 4);
    lv_obj_set_size(s_ta_input, UI_W - 176, UI_INPUT_H - 20);
    lv_obj_set_style_radius(s_ta_input, 18, 0);
    lv_obj_set_style_bg_color(s_ta_input, lv_color_hex(COL_SURFACE), 0);
    lv_obj_set_style_border_width(s_ta_input, 0, 0);
    lv_obj_set_style_pad_left(s_ta_input, 12, 0);
    lv_obj_set_style_text_color(s_ta_input, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_style_text_font(s_ta_input, ui_font(), 0);
    lv_textarea_set_one_line(s_ta_input, true);
    lv_textarea_set_max_length(s_ta_input, 192);
    lv_textarea_set_placeholder_text(s_ta_input, "输入消息");
    lv_obj_add_event_cb(s_ta_input, on_input_clicked, LV_EVENT_CLICKED, NULL);

    /* Language chip: one big key showing 中 or EN. Switching is a mode change
     * on the one self-drawn keyboard, so the textarea binding survives it. */
    s_btn_ime = make_button(s_scr, "中", on_ime_mode_toggle,
                            UI_W - 164, UI_H - UI_INPUT_H + 4,
                            68, UI_INPUT_H - 20);
    s_lbl_ime = lv_obj_get_child(s_btn_ime, 0);

    s_btn_send = make_button(s_scr, "发送", on_send_clicked,
                             UI_W - 88, UI_H - UI_INPUT_H + 4,
                             80, UI_INPUT_H - 20);

    /* --- keyboard: self-drawn, because lv_keyboard's 26 keys come out ~18 px
     *     wide at 480 px and lv_ime_pinyin's 9-key mode livelocks on this board
     *     (the measurement is recorded in chat_kb.c). --- */
    IM_LOGI("CHAT|ui step kb create");
    s_kb = chat_kb_create(s_scr, s_ta_input, submit_input);
    IM_LOGI("CHAT|ui step kb ok");

    s_transcript_len = 0U;
    s_transcript[0] = '\0';

    IM_LOGI("CHAT|ui created %dx%d engine=%s kb=%d",
            UI_W, UI_H, engine_name != NULL ? engine_name : "?", UI_KB_H);
}

void chat_ui_set_engine(const char *name)
{
    lv_obj_t *lbl;

    if ((s_btn_engine == NULL) || (name == NULL)) {
        return;
    }
    lbl = lv_obj_get_child(s_btn_engine, 0);
    if (lbl != NULL) {
        lv_label_set_text(lbl, engine_button_text(name));
    }
}

void chat_ui_add_user(const char *text)
{
    if (text == NULL) {
        return;
    }
    transcript_append("你：");
    transcript_append(text);
    transcript_append("\n");
    transcript_redraw();

    /* Next assistant text starts a fresh line from here. */
    s_assistant_open = 0;
}

void chat_ui_clear(void)
{
    s_transcript_len = 0U;
    s_transcript[0] = '\0';
    s_shown[0] = '\0';
    s_assistant_open = 0;
    if (s_ta_transcript != NULL) {
        lv_textarea_set_text(s_ta_transcript, "");
    }
}

static const char *status_text(const chat_status_t *st)
{
    switch (st->state) {
    case CHAT_PREFILL:    return "读入问题";
    case CHAT_GENERATING: return "生成中";
    case CHAT_DONE:       return "完成";
    case CHAT_ERROR:      return "出错";
    case CHAT_STOPPED:    return "已停止";
    default:              return "就绪";
    }
}

void chat_ui_tick(void)
{
    const chat_status_t *st;
    if (s_lbl_ime) {
        const char *mode=chat_kb_is_k9() ? "中" : "EN";
        if(strcmp(lv_label_get_text(s_lbl_ime),mode)) lv_label_set_text(s_lbl_ime,mode);
    }
    st = chat_task_status();
    if(s_btn_send) {
        lv_obj_t *label=lv_obj_get_child(s_btn_send,0);
        const char *action=(st->state==CHAT_PREFILL || st->state==CHAT_GENERATING)?"停止":"发送";
        if(strcmp(lv_label_get_text(label),action)) lv_label_set_text(label,action);
    }
    const char *delta;
    char line[160];

    /* Status line: state plus the position/limit counters, so a stalled
     * generation is distinguishable from an idle one at a glance.
     *
     * SmolLM2 streams every layer from NAND per token, so a prompt of N tokens
     * spends a long time in PREFILL before the first character appears. Without
     * saying so, the screen shows "读入问题 0/20 pos 1" for the better part of a
     * minute and looks hung. Naming the reason turns "it is broken" into
     * "it is slow", which is the truth. */
    if (s_lbl_status != NULL) {
        if (st->state == CHAT_ERROR) {
            snprintf(line, sizeof(line), "%s", (const char *)st->err);
        } else if (st->state == CHAT_PREFILL) {
            snprintf(line, sizeof(line),
                     "%s %lu/%lu  历史%lu轮",
                     status_text(st), (unsigned long)st->pos, (unsigned long)st->prompt_tokens, (unsigned long)st->turns);
        } else {
            snprintf(line, sizeof(line), "%s  %lu/%lu  pos %lu",
                     status_text(st),
                     (unsigned long)st->tokens_out,
                     (unsigned long)st->limit,
                     (unsigned long)st->pos);
        }
        if (strcmp(lv_label_get_text(s_lbl_status), line) != 0)
            lv_label_set_text(s_lbl_status, line);
    }

    /* Pull any newly decoded text and extend the current assistant line.
     *
     * Delta, not full redraw: a generated character arriving used to trigger
     * lv_textarea_set_text() over the whole 3 KB buffer, re-shaping every CJK
     * glyph in the transcript. At 28 fps that is what made typing feel stuck.
     */
    delta = chat_task_take_text();
    if ((delta != NULL) && (delta[0] != '\0')) {
        if (s_assistant_open == 0) {
            /* The "模型：" prefix is new text as well, so it goes through the
             * same append path rather than a full redraw. */
            s_assistant_open = 1;
            transcript_append("模型：");
            transcript_append_visible("模型：");
        }
        transcript_append(delta);
        transcript_append_visible(delta);
    }

    /* Close the assistant line once the turn ends, so the next one starts
     * on its own line rather than running on. */
    if ((s_assistant_open != 0) &&
        ((st->state == CHAT_DONE) || (st->state == CHAT_ERROR) ||
         (st->state == CHAT_STOPPED) || (st->state == CHAT_IDLE))) {
        transcript_append("\n");
        s_assistant_open = 0;
        transcript_redraw();
    }
}

int chat_ui_take_engine_request(void)
{
    int r = s_engine_request;

    s_engine_request = 0;
    return r;
}

int chat_ui_take_clear_request(void)
{
    int r = s_clear_request;

    s_clear_request = 0;
    return r;
}

#ifdef CHAT_REVIEW_SELFTEST
void chat_ui_review_toggle_ime(void)
{
    lv_obj_send_event(s_btn_ime, LV_EVENT_CLICKED, NULL);
}
#endif
