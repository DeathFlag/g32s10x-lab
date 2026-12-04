/**
 * @file usb_display_osd.c
 * @brief 板端 OSD：把运行统计直接烧进 NV12 的 Y 平面。
 *
 * 为什么不占 USB 带宽：OSD 在 JPEGD 解码之后、fb_set_config 之前绘制，
 * 改的就是马上要上屏的那块 buffer。PC 端完全不知道它的存在，
 * 也就不需要为了显示几个数字去多传哪怕一个字节。
 *
 * 为什么只画 Y：NV12 里 Y 就是亮度，只改 Y 得到的是灰度文字。
 * 省掉 UV 寻址和色度插值，一帧的开销只有几千次字节写入，
 * 相对 414720 字节的整帧可以忽略。
 */
#include <stddef.h>

#include "usb_display_osd.h"

#include "usb_display_font.h"

#define OSD_PAD_X       6U
#define OSD_PAD_Y       4U
#define OSD_LINE_H      18U
#define OSD_ACCENT_W    2U
#define OSD_MARGIN      6U
#define OSD_LINES       3U
#define OSD_COLS        26U
#define OSD_LINE_MAX    (OSD_COLS + 1U)

#define OSD_FG_Y        235U    /* 文字亮度 */
#define OSD_ACCENT_Y    235U    /* 左侧竖条 */
#define OSD_BG_Y        22U     /* 底色目标亮度 */

/* ---------- 基础绘制 ---------- */

/** 把 [x0,x1) x [y0,y1) 直接置成固定亮度。 */
static void osd_set_rect(uint8_t *y, uint32_t stride, uint32_t w, uint32_t h,
                         uint32_t x0, uint32_t y0, uint32_t rw, uint32_t rh,
                         uint8_t val)
{
    uint32_t x;
    uint32_t yy;

    if (x0 >= w || y0 >= h) {
        return;
    }
    if ((x0 + rw) > w) {
        rw = w - x0;
    }
    if ((y0 + rh) > h) {
        rh = h - y0;
    }

    for (yy = 0U; yy < rh; yy++) {
        uint8_t *row = y + (y0 + yy) * stride + x0;
        for (x = 0U; x < rw; x++) {
            row[x] = val;
        }
    }
}

/** 把一块区域向目标亮度压暗（不透明度 70%），做出半透明底板的效果。 */
static void osd_dim_rect(uint8_t *y, uint32_t stride, uint32_t w, uint32_t h,
                         uint32_t x0, uint32_t y0, uint32_t rw, uint32_t rh)
{
    uint32_t x;
    uint32_t yy;

    if (x0 >= w || y0 >= h) {
        return;
    }
    if ((x0 + rw) > w) {
        rw = w - x0;
    }
    if ((y0 + rh) > h) {
        rh = h - y0;
    }

    for (yy = 0U; yy < rh; yy++) {
        uint8_t *row = y + (y0 + yy) * stride + x0;
        for (x = 0U; x < rw; x++) {
            /* (3*src + 7*BG) / 10，纯整数，无浮点。 */
            row[x] = (uint8_t)(((uint32_t)row[x] * 3U + OSD_BG_Y * 7U) / 10U);
        }
    }
}

/** 在 (px,py) 处画一个字符。 */
static void osd_char(uint8_t *y, uint32_t stride, uint32_t w, uint32_t h,
                     uint32_t px, uint32_t py, char ch)
{
    const uint8_t *glyph;
    uint32_t code = (uint32_t)(uint8_t)ch;
    uint32_t ry;

    if ((code < USB_DISPLAY_FONT_FIRST) || (code > USB_DISPLAY_FONT_LAST)) {
        code = (uint32_t)'?';
    }
    glyph = s_osd_font[code - USB_DISPLAY_FONT_FIRST];

    for (ry = 0U; ry < USB_DISPLAY_FONT_H; ry++) {
        uint8_t bits = glyph[ry];
        uint32_t rx;
        uint32_t yy = py + ry;
        uint8_t *row;

        if (yy >= h) {
            break;
        }
        if (bits == 0U) {
            continue;
        }
        row = y + yy * stride;
        for (rx = 0U; rx < USB_DISPLAY_FONT_W; rx++) {
            uint32_t xx = px + rx;
            if (xx >= w) {
                break;
            }
            if ((bits & (uint8_t)(0x80U >> rx)) != 0U) {
                row[xx] = OSD_FG_Y;
            }
        }
    }
}

/** 画一串字符。 */
static void osd_text(uint8_t *y, uint32_t stride, uint32_t w, uint32_t h,
                     uint32_t px, uint32_t py, const char *s)
{
    while ((*s != '\0') && (px + USB_DISPLAY_FONT_W <= w)) {
        osd_char(y, stride, w, h, px, py, *s);
        px += USB_DISPLAY_FONT_W;
        s++;
    }
}

static uint32_t osd_strlen(const char *s)
{
    uint32_t n = 0U;

    while ((s[n] != '\0') && (n < OSD_LINE_MAX)) {
        n++;
    }
    return n;
}

/* ---------- 无 printf 的格式化 ---------- */

static void osd_putc(char *buf, uint32_t *pos, char c)
{
    if (*pos < (OSD_LINE_MAX - 1U)) {
        buf[(*pos)++] = c;
        buf[*pos] = '\0';
    }
}

static void osd_puts(char *buf, uint32_t *pos, const char *s)
{
    while (*s != '\0') {
        osd_putc(buf, pos, *s);
        s++;
    }
}

static void osd_putu(char *buf, uint32_t *pos, uint32_t v)
{
    char tmp[11];
    uint32_t i = 0U;

    if (v == 0U) {
        osd_putc(buf, pos, '0');
        return;
    }
    while ((v > 0U) && (i < sizeof(tmp))) {
        tmp[i++] = (char)('0' + (char)(v % 10U));
        v /= 10U;
    }
    while (i > 0U) {
        osd_putc(buf, pos, tmp[--i]);
    }
}

/** 输出 "12.3"（v 是 x10 的定点数）。 */
static void osd_put_fixed1(char *buf, uint32_t *pos, uint32_t v)
{
    osd_putu(buf, pos, v / 10U);
    osd_putc(buf, pos, '.');
    osd_putc(buf, pos, (char)('0' + (char)(v % 10U)));
}

/** 输出 "h:mm:ss"。 */
static void osd_put_hms(char *buf, uint32_t *pos, uint32_t secs)
{
    osd_putu(buf, pos, secs / 3600U);
    osd_putc(buf, pos, ':');
    osd_putc(buf, pos, (char)('0' + (char)((secs / 60U) % 60U) / 10U));
    osd_putc(buf, pos, (char)('0' + (char)((secs / 60U) % 60U) % 10U));
    osd_putc(buf, pos, ':');
    osd_putc(buf, pos, (char)('0' + (char)(secs % 60U) / 10U));
    osd_putc(buf, pos, (char)('0' + (char)(secs % 60U) % 10U));
}

/* ---------- 主入口 ---------- */

void usb_display_osd_draw(uint8_t *y_plane, uint32_t stride,
                          uint32_t w, uint32_t h,
                          const usb_display_osd_info_t *info)
{
    char lines[OSD_LINES][OSD_LINE_MAX];
    uint32_t max_cols = 0U;
    uint32_t box_w;
    uint32_t box_h;
    uint32_t x0;
    uint32_t y0;
    uint32_t i;
    uint32_t pos;

    if ((y_plane == NULL) || (info == NULL)) {
        return;
    }
    if ((info->mode == USB_DISPLAY_OSD_OFF) || (info->mode > USB_DISPLAY_OSD_MODE_MAX)) {
        return;
    }
    if ((w < 120U) || (h < 90U)) {
        return;
    }

    /* 第一行：分辨率 + 帧率 */
    pos = 0U;
    lines[0][0] = '\0';
    osd_puts(lines[0], &pos, "G32 ");
    osd_putu(lines[0], &pos, info->width);
    osd_putc(lines[0], &pos, 'x');
    osd_putu(lines[0], &pos, info->height);
    osd_putc(lines[0], &pos, ' ');
    if (info->rates_valid) {
        osd_put_fixed1(lines[0], &pos, info->fps_x10);
    } else {
        osd_puts(lines[0], &pos, "--");
    }
    osd_puts(lines[0], &pos, "sub/s");

    /* 第二行：USB 速率 + CPU 占用 */
    pos = 0U;
    lines[1][0] = '\0';
    osd_puts(lines[1], &pos, "USB ");
    if (info->rates_valid) {
        osd_put_fixed1(lines[1], &pos, info->kbps / 100U);
    } else {
        osd_puts(lines[1], &pos, "--");
    }
    osd_puts(lines[1], &pos, "MB/s V1 ");
    if (info->cpu_valid) {
        osd_putu(lines[1], &pos, info->cpu_x10 / 10U);
    } else {
        osd_puts(lines[1], &pos, "--");
    }
    osd_putc(lines[1], &pos, '%');

    /* 第三行：堆余量 + 运行时长 */
    pos = 0U;
    lines[2][0] = '\0';
    osd_puts(lines[2], &pos, "heap ");
    if (info->heap_valid) {
        osd_putu(lines[2], &pos, info->ram_free_k);
    } else {
        osd_puts(lines[2], &pos, "--");
    }
    osd_puts(lines[2], &pos, "KiB ");
    osd_put_hms(lines[2], &pos, info->uptime_s);

    for (i = 0U; i < OSD_LINES; i++) {
        uint32_t n = osd_strlen(lines[i]);
        if (n > max_cols) {
            max_cols = n;
        }
    }

    box_w = max_cols * USB_DISPLAY_FONT_W + OSD_PAD_X * 2U + OSD_ACCENT_W;
    box_h = OSD_LINES * OSD_LINE_H + OSD_PAD_Y * 2U;

    switch (info->mode) {
    case USB_DISPLAY_OSD_TOP_RIGHT:
        x0 = (w > (box_w + OSD_MARGIN)) ? (w - box_w - OSD_MARGIN) : 0U;
        y0 = OSD_MARGIN;
        break;
    case USB_DISPLAY_OSD_BOT_LEFT:
        x0 = OSD_MARGIN;
        y0 = (h > (box_h + OSD_MARGIN)) ? (h - box_h - OSD_MARGIN) : 0U;
        break;
    case USB_DISPLAY_OSD_BOT_RIGHT:
        x0 = (w > (box_w + OSD_MARGIN)) ? (w - box_w - OSD_MARGIN) : 0U;
        y0 = (h > (box_h + OSD_MARGIN)) ? (h - box_h - OSD_MARGIN) : 0U;
        break;
    case USB_DISPLAY_OSD_TOP_LEFT:
    default:
        x0 = OSD_MARGIN;
        y0 = OSD_MARGIN;
        break;
    }

    /* 底板压暗，左侧一条白色竖线做视觉锚点。 */
    osd_dim_rect(y_plane, stride, w, h, x0, y0, box_w, box_h);
    osd_set_rect(y_plane, stride, w, h, x0, y0, OSD_ACCENT_W, box_h, OSD_ACCENT_Y);

    for (i = 0U; i < OSD_LINES; i++) {
        uint32_t ty = y0 + OSD_PAD_Y + i * OSD_LINE_H;
        uint32_t tx = x0 + OSD_ACCENT_W + OSD_PAD_X;
        osd_text(y_plane, stride, w, h, tx, ty, lines[i]);
    }
}
