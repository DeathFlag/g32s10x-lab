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
#include <string.h>
#include <stdio.h>

#include "usb_display_osd.h"
#include "usb_display_video_overlay.h"

#include "usb_display_font.h"
#include "ui/core/hub_draw.h"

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

#define OSD_MASK_W      (OSD_COLS * USB_DISPLAY_FONT_W + OSD_PAD_X * 2U + OSD_ACCENT_W)
#define OSD_MASK_H      (OSD_LINES * OSD_LINE_H + OSD_PAD_Y * 2U)

_Static_assert(USB_DISPLAY_FONT_H <= OSD_LINE_H, "OSD glyph height must fit its line");
/* Only the media worker draws OSD. Reuse the glyph mask across JPEG frames
 * with identical text; each video byte in the box is written at most once. */
static char cached_lines[OSD_LINES][OSD_LINE_MAX];
static uint8_t mask[OSD_MASK_H][OSD_MASK_W];
static uint8_t dimmed[256];
static uint8_t dimmed_uv[256];

/** 在 (px,py) 处画一个字符。 */
static void osd_char(uint32_t px, uint32_t py, char ch)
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
        if (bits == 0U) {
            continue;
        }
        uint8_t *row = mask[py + ry] + px;
        for (rx = 0U; rx < USB_DISPLAY_FONT_W; rx++) {
            if ((bits & (uint8_t)(0x80U >> rx)) != 0U) {
                row[rx] = 0xffU;
            }
        }
    }
}

/** 画一串字符。 */
static void osd_text(uint32_t px, uint32_t py, const char *s)
{
    while (*s != '\0') {
        osd_char(px, py, *s);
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

static void osd_to_panel(uint8_t rot, uint32_t pw, uint32_t ph,
                         uint32_t lx, uint32_t ly,
                         uint32_t *px, uint32_t *py)
{
    switch (rot & 3U) {
    case 1U: *px = pw - 1U - ly; *py = lx; break;
    case 2U: *px = pw - 1U - lx; *py = ph - 1U - ly; break;
    case 3U: *px = ly;           *py = ph - 1U - lx; break;
    default: *px = lx;           *py = ly; break;
    }
}

static bool osd_prepare_layout(uint32_t pw, uint32_t ph,
                               const usb_display_osd_info_t *info,
                               uint32_t *out_x0, uint32_t *out_y0,
                               uint32_t *out_box_w, uint32_t *out_box_h,
                               uint32_t *out_glyph_end)
{
    char lines[OSD_LINES][OSD_LINE_MAX] = {{0}};
    uint32_t max_cols = 0U;
    uint32_t box_w, box_h, x0, y0, i, pos;
    uint8_t rot = (info != NULL) ? (info->rotation & 3U) : 0U;
    uint32_t w = (rot & 1U) ? ph : pw;
    uint32_t h = (rot & 1U) ? pw : ph;

    if ((info == NULL) || (info->mode == USB_DISPLAY_OSD_OFF) ||
        (info->mode > USB_DISPLAY_OSD_MODE_MAX) || (w < 120U) || (h < 90U)) {
        return false;
    }

    pos = 0U;
    osd_puts(lines[0], &pos, "FPS ");
    if (info->rates_valid) osd_put_fixed1(lines[0], &pos, info->fps_x10);
    else osd_puts(lines[0], &pos, "--");
    osd_puts(lines[0], &pos, "  ");
    osd_putu(lines[0], &pos, (rot & 1U) ? info->height : info->width);
    osd_putc(lines[0], &pos, 'x');
    osd_putu(lines[0], &pos, (rot & 1U) ? info->width : info->height);

    pos = 0U;
    osd_puts(lines[1], &pos, "USB ");
    if (info->rates_valid) osd_put_fixed1(lines[1], &pos, info->kbps / 100U);
    else osd_puts(lines[1], &pos, "--");
    osd_puts(lines[1], &pos, "MB/s CPU ");
    if (info->cpu_valid) osd_putu(lines[1], &pos, info->cpu_x10 / 10U);
    else osd_puts(lines[1], &pos, "--");
    osd_putc(lines[1], &pos, '%');

    pos = 0U;
    osd_puts(lines[2], &pos, "RAM ");
    if (info->heap_valid) osd_putu(lines[2], &pos, info->ram_free_k);
    else osd_puts(lines[2], &pos, "--");
    osd_puts(lines[2], &pos, "KiB ");
    osd_put_hms(lines[2], &pos, info->uptime_s);

    for (i = 0U; i < OSD_LINES; i++) {
        uint32_t n = osd_strlen(lines[i]);
        if (n > max_cols) max_cols = n;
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

    if (memcmp(cached_lines, lines, sizeof(lines)) != 0) {
        for (i = 0U; i < 256U; i++) {
            dimmed[i] = (uint8_t)((i * 3U + OSD_BG_Y * 7U) / 10U);
            dimmed_uv[i] = (uint8_t)((i * 3U + 128U * 7U) / 10U);
        }
        memcpy(cached_lines, lines, sizeof(lines));
        memset(mask, 0, sizeof(mask));
        for (i = 0U; i < OSD_LINES; i++) {
            osd_text(OSD_ACCENT_W + OSD_PAD_X, OSD_PAD_Y + i * OSD_LINE_H, lines[i]);
        }
    }
    if (box_w > w - x0) box_w = w - x0;
    if (box_h > h - y0) box_h = h - y0;
    uint32_t glyph_end = box_w;
    if (box_w < OSD_MASK_W && box_w > OSD_ACCENT_W + OSD_PAD_X) {
        uint32_t text_end = OSD_ACCENT_W + OSD_PAD_X + max_cols * USB_DISPLAY_FONT_W;
        if (box_w < text_end) {
            glyph_end = OSD_ACCENT_W + OSD_PAD_X +
                ((box_w - OSD_ACCENT_W - OSD_PAD_X) / USB_DISPLAY_FONT_W) * USB_DISPLAY_FONT_W;
        }
    }
    *out_x0 = x0;
    *out_y0 = y0;
    *out_box_w = box_w;
    *out_box_h = box_h;
    *out_glyph_end = glyph_end;
    return true;
}

void usb_display_osd_draw(uint8_t *y_plane, uint32_t stride,
                          uint32_t w, uint32_t h,
                          const usb_display_osd_info_t *info)
{
    uint32_t x0, y0, box_w, box_h, glyph_end;
    if (y_plane == NULL) return;
    if (!osd_prepare_layout(w, h, info, &x0, &y0, &box_w, &box_h, &glyph_end)) return;
    uint8_t rot = info->rotation & 3U;
    if (rot == 0U) {
        for (uint32_t row = 0; row < box_h; row++) {
            uint8_t *dst = y_plane + (y0 + row) * stride + x0;
            for (uint32_t x = 0; x < box_w; x++) {
                if (x < OSD_ACCENT_W) dst[x] = OSD_ACCENT_Y;
                else if (x < glyph_end && mask[row][x]) dst[x] = OSD_FG_Y;
                else dst[x] = dimmed[dst[x]];
            }
        }
        return;
    }
    for (uint32_t row = 0; row < box_h; row++) {
        uint32_t ly = y0 + row;
        for (uint32_t x = 0; x < box_w; x++) {
            uint32_t px, py;
            osd_to_panel(rot, w, h, x0 + x, ly, &px, &py);
            uint8_t *dst = y_plane + py * stride + px;
            if (x < OSD_ACCENT_W) *dst = OSD_ACCENT_Y;
            else if (x < glyph_end && mask[row][x]) *dst = OSD_FG_Y;
            else *dst = dimmed[*dst];
        }
    }
}

void usb_display_osd_draw_yuyv(uint8_t *yuyv, uint32_t stride_bytes,
                               uint32_t w, uint32_t h,
                               const usb_display_osd_info_t *info)
{
    uint32_t x0, y0, box_w, box_h, glyph_end;
    if (yuyv == NULL || stride_bytes < w * 2U) return;
    if (!osd_prepare_layout(w, h, info, &x0, &y0, &box_w, &box_h, &glyph_end)) return;
    uint8_t rot = info->rotation & 3U;
    if (rot == 0U) {
        for (uint32_t row = 0; row < box_h; row++) {
            uint8_t *dst = yuyv + (y0 + row) * stride_bytes + x0 * 2U;
            for (uint32_t x = 0; x < box_w; x++, dst += 2U) {
                if (x < OSD_ACCENT_W) {
                    dst[0] = OSD_ACCENT_Y;
                    dst[1] = 128U;
                } else if (x < glyph_end && mask[row][x]) {
                    dst[0] = OSD_FG_Y;
                    dst[1] = 128U;
                } else {
                    dst[0] = dimmed[dst[0]];
                    dst[1] = dimmed_uv[dst[1]];
                }
            }
        }
        return;
    }
    for (uint32_t row = 0; row < box_h; row++) {
        uint32_t ly = y0 + row;
        for (uint32_t x = 0; x < box_w; x++) {
            uint32_t px, py;
            osd_to_panel(rot, w, h, x0 + x, ly, &px, &py);
            uint8_t *dst = yuyv + py * stride_bytes + px * 2U;
            if (x < OSD_ACCENT_W) {
                dst[0] = OSD_ACCENT_Y;
                dst[1] = 128U;
            } else if (x < glyph_end && mask[row][x]) {
                dst[0] = OSD_FG_Y;
                dst[1] = 128U;
            } else {
                dst[0] = dimmed[dst[0]];
                dst[1] = dimmed_uv[dst[1]];
            }
        }
    }
}

void usb_display_osd_draw_rgb565(uint16_t *fb, uint32_t stride_bytes,
                                 uint32_t w, uint32_t h,
                                 const usb_display_osd_info_t *info)
{
    uint32_t x0, y0, box_w, box_h, glyph_end;
    if (fb == NULL || stride_bytes < w * 2U) return;
    if (!osd_prepare_layout(w, h, info, &x0, &y0, &box_w, &box_h, &glyph_end)) return;
    uint32_t stride_px = stride_bytes / 2U;
    const uint16_t bg_rgb565 = 0x10A2U;
    const uint16_t accent_rgb565 = 0xE7EAU;
    const uint16_t fg_rgb565 = 0xFFFFU;
    uint8_t rot = info->rotation & 3U;
    if (rot == 0U) {
        for (uint32_t row = 0; row < box_h; row++) {
            uint16_t *dst = fb + (y0 + row) * stride_px + x0;
            for (uint32_t x = 0; x < box_w; x++) {
                if (x < OSD_ACCENT_W) dst[x] = accent_rgb565;
                else if (x < glyph_end && mask[row][x]) dst[x] = fg_rgb565;
                else dst[x] = hub_blend(dst[x], bg_rgb565, 180U);
            }
        }
        return;
    }
    for (uint32_t row = 0; row < box_h; row++) {
        uint32_t ly = y0 + row;
        for (uint32_t x = 0; x < box_w; x++) {
            uint32_t px, py;
            osd_to_panel(rot, w, h, x0 + x, ly, &px, &py);
            uint16_t *dst = fb + py * stride_px + px;
            if (x < OSD_ACCENT_W) *dst = accent_rgb565;
            else if (x < glyph_end && mask[row][x]) *dst = fg_rgb565;
            else *dst = hub_blend(*dst, bg_rgb565, 180U);
        }
    }
}

static unsigned packed_bytes(fb_pixel_format_t format)
{
    return (format == FB_PIXEL_FORMAT_RGB565 || format == FB_PIXEL_FORMAT_YUV422) ? 2U : 4U;
}

fb_layer_config_t usb_video_patch_view(const fb_layer_config_t *frame,usb_display_rect_t r,const void *data)
{
    fb_layer_config_t patch={.format=frame->format,.width=r.width,.height=r.height};
    uint8_t *bytes=(uint8_t *)data;
    if(frame->format==FB_PIXEL_FORMAT_NV12){
        patch.y.addr=bytes;
        patch.uv.addr=bytes+(unsigned)r.width*r.height;
        patch.y.stride_bytes=patch.uv.stride_bytes=r.width;
    }else{
        patch.rgb.addr=bytes;
        patch.rgb.stride_bytes=r.width*packed_bytes(frame->format);
    }
    return patch;
}

static void patch_rows(uint8_t *plane,unsigned stride,uint8_t *data,unsigned bytes,unsigned rows,bool restore)
{
    for(unsigned row=0;row<rows;row++){
        if(restore)memcpy(plane,data,bytes);
        else memcpy(data,plane,bytes);
        plane+=stride;
        data+=bytes;
    }
}

static void transfer_patch(const fb_layer_config_t *frame,usb_display_rect_t r,void *data,bool restore)
{
    if(!r.width||!r.height)return;
    fb_layer_config_t patch=usb_video_patch_view(frame,r,data);
    if(frame->format==FB_PIXEL_FORMAT_NV12){
        uint8_t *y=(uint8_t *)frame->y.addr+(unsigned)r.y*frame->y.stride_bytes+r.x;
        uint8_t *uv=(uint8_t *)frame->uv.addr+(unsigned)(r.y/2)*frame->uv.stride_bytes+r.x;
        patch_rows(y,frame->y.stride_bytes,patch.y.addr,r.width,r.height,restore);
        patch_rows(uv,frame->uv.stride_bytes,patch.uv.addr,r.width,r.height/2,restore);
    }else{
        uint8_t *rgb=(uint8_t *)frame->rgb.addr+(unsigned)r.y*frame->rgb.stride_bytes+r.x*packed_bytes(frame->format);
        patch_rows(rgb,frame->rgb.stride_bytes,patch.rgb.addr,patch.rgb.stride_bytes,r.height,restore);
    }
}

void usb_video_patch_save(const fb_layer_config_t *frame,usb_display_rect_t r,void *data)
{
    transfer_patch(frame,r,data,false);
}

void usb_video_patch_restore(const fb_layer_config_t *frame,usb_display_rect_t r,const void *data)
{
    transfer_patch(frame,r,(void *)data,true);
}

enum { TOAST_CLEAR,TOAST_FILL,TOAST_RIM,TOAST_INK,TOAST_ACCENT,TOAST_TRACK,TOAST_COLORS };
typedef struct {
    uint32_t rgb;
    uint16_t rgb565,opacity;
    uint8_t y,u,v;
} toast_color_t;
static struct {
    usb_display_rect_t rect;
    uint32_t revision;
    uint8_t action,value,rotation;
    bool brass;
    unsigned opacity;
    uint8_t pixels[USB_TOAST_WIDTH*USB_TOAST_HEIGHT];
    toast_color_t colors[TOAST_COLORS];
} toast;

static int toast_inset(int y,int radius,bool brass)
{
    int near=y<USB_TOAST_HEIGHT/2?y:USB_TOAST_HEIGHT-1-y;
    int dy=radius-1-near;
    if(dy<=0)return 0;
    if(!brass)return dy;
    return radius-(int)hub_isqrt((uint32_t)(radius*radius-dy*dy));
}

static void draw_toast_mask(const hub_ui_t *s)
{
    static uint8_t logical[USB_TOAST_HEIGHT][USB_TOAST_WIDTH];
    memset(logical,0,sizeof(logical));
    int radius=toast.brass?16:13;
    for(int y=0;y<USB_TOAST_HEIGHT;y++){
        int inset=toast_inset(y,radius,toast.brass);
        int above=toast_inset(y>0?y-1:y,radius,toast.brass);
        int below=toast_inset(y<USB_TOAST_HEIGHT-1?y+1:y,radius,toast.brass);
        int inner=(above>below?above:below)+1;
        for(int x=inset;x<USB_TOAST_WIDTH-inset;x++){
            bool rim=y<=1||y>=USB_TOAST_HEIGHT-2||x<=inner||x>=USB_TOAST_WIDTH-1-inner;
            logical[y][x]=rim?TOAST_RIM:TOAST_FILL;
        }
    }

    char label[16];
    bool level=toast.action==HUB_VOL_UP||toast.action==HUB_VOL_DOWN||
               toast.action==HUB_DIM_UP||toast.action==HUB_DIM_DOWN;
    if(level){
        bool vol=toast.action==HUB_VOL_UP||toast.action==HUB_VOL_DOWN;
        snprintf(label,sizeof(label),"%s %u%%",vol?"VOL":"DIM",toast.value);
    }else{
        const char *text=toast.action==HUB_MUTE?(toast.value?"MUTE ON":"MUTE OFF"):
                         toast.action==HUB_NEXT?"NEXT TRACK":toast.action==HUB_PREV?"PREV TRACK":
                         toast.value?"ORB OFF":"ORB ON";
        snprintf(label,sizeof(label),"%s",text);
    }
    int left=30,top=level?7:13;
    for(unsigned i=0;label[i];i++){
        const uint8_t *glyph=s_osd_font[(unsigned char)label[i]-USB_DISPLAY_FONT_FIRST];
        for(unsigned y=0;y<USB_DISPLAY_FONT_H;y++)
            for(unsigned x=0;x<USB_DISPLAY_FONT_W;x++)
                if(glyph[y]&(0x80U>>x))logical[top+y][left+i*USB_DISPLAY_FONT_W+x]=TOAST_INK;
    }
    for(int y=15;y<26;y++)for(int x=15;x<22;x++)
        if(toast.brass?(x-18)*(x-18)+(y-20)*(y-20)<=13:(x-15)+(y-15)>=4)
            logical[y][x]=TOAST_ACCENT;
    if(level){
        int filled=(USB_TOAST_WIDTH-48)*toast.value/100;
        for(int y=31;y<35;y++)
            for(int x=0;x<USB_TOAST_WIDTH-48;x++)
                logical[y][24+x]=x<filled?TOAST_ACCENT:TOAST_TRACK;
    }

    int w,h;
    hub_ui_size(s,&w,&h);
    (void)h;
    int ox=((w-USB_TOAST_WIDTH)/2)&~1,oy=14;
    int x0,y0,x1,y1;
    hub_ui_to_panel(s,ox,oy,&x0,&y0);
    hub_ui_to_panel(s,ox+USB_TOAST_WIDTH-1,oy+USB_TOAST_HEIGHT-1,&x1,&y1);
    toast.rect=(usb_display_rect_t){x0<x1?x0:x1,y0<y1?y0:y1,
                                   s->rotation&1?USB_TOAST_HEIGHT:USB_TOAST_WIDTH,
                                   s->rotation&1?USB_TOAST_WIDTH:USB_TOAST_HEIGHT};
    for(int y=0;y<USB_TOAST_HEIGHT;y++)for(int x=0;x<USB_TOAST_WIDTH;x++){
        int px,py;
        hub_ui_to_panel(s,ox+x,oy+y,&px,&py);
        toast.pixels[(py-toast.rect.y)*toast.rect.width+px-toast.rect.x]=logical[y][x];
    }
}

uint32_t usb_display_toast_prepare(const hub_ui_t *s,uint8_t action,uint8_t value,unsigned opacity,bool brass)
{
    if(!action||!opacity)return 0;
    /* Firmware scanout is fixed at the native panel size. Keep the patch
     * even after a 90 degree transform, including its UV origin. */
    if(s->panel_w!=480||s->panel_h!=854)return 0;
    if(value>100)value=100;
    bool shape=toast.action!=action||toast.value!=value||toast.rotation!=s->rotation||toast.brass!=brass;
    if(shape){
        toast.action=action;
        toast.value=value;
        toast.rotation=s->rotation;
        toast.brass=brass;
        draw_toast_mask(s);
    }
    if(shape||toast.opacity!=opacity){
        static const uint32_t colors[2][TOAST_COLORS]={
            {0,0x101e1b,0x97a460,0xe5e8d9,0xe2ea36,0x38483d},
            {0,0x211711,0xbc935d,0xf2ddaf,0xeab46b,0x554333},
        };
        static const unsigned alpha[TOAST_COLORS]={0,218,240,256,256,224};
        for(unsigned i=0;i<TOAST_COLORS;i++){
            uint32_t rgb=colors[brass][i];
            int r=(rgb>>16)&255,g=(rgb>>8)&255,b=rgb&255;
            toast.colors[i]=(toast_color_t){.rgb=rgb,.rgb565=(uint16_t)((r>>3)<<11|(g>>2)<<5|(b>>3)),
                .opacity=(uint16_t)(opacity*alpha[i]/256),
                .y=(uint8_t)((77*r+150*g+29*b+128)>>8),
                .u=(uint8_t)(128+((-43*r-85*g+128*b+128)>>8)),
                .v=(uint8_t)(128+((128*r-107*g-21*b+128)>>8))};
        }
        toast.opacity=opacity;
        if(!++toast.revision)toast.revision++;
    }
    return toast.revision;
}

usb_display_rect_t usb_display_toast_bounds(void)
{
    return toast.rect;
}

static uint8_t toast_blend8(uint8_t back,uint8_t ink,unsigned opacity)
{
    return (uint8_t)(((256-opacity)*back+opacity*ink+128)>>8);
}

static void toast_nv12(const fb_layer_config_t *frame,usb_display_rect_t r)
{
    for(unsigned row=0;row<r.height;row+=2){
        uint8_t *a=(uint8_t *)frame->y.addr+(r.y+row)*frame->y.stride_bytes+r.x;
        uint8_t *b=a+frame->y.stride_bytes;
        uint8_t *uv=(uint8_t *)frame->uv.addr+((r.y+row)/2)*frame->uv.stride_bytes+r.x;
        const uint8_t *m=toast.pixels+row*r.width,*n=m+r.width;
        for(unsigned x=0;x<r.width;x+=2){
            if(!(m[x]|m[x+1]|n[x]|n[x+1]))continue;
            const toast_color_t p=toast.colors[m[x]],q=toast.colors[m[x+1]];
            if(m[x])a[x]=toast_blend8(a[x],p.y,p.opacity);
            if(m[x+1])a[x+1]=toast_blend8(a[x+1],q.y,q.opacity);
            if(n[x])b[x]=toast_blend8(b[x],toast.colors[n[x]].y,toast.colors[n[x]].opacity);
            if(n[x+1])b[x+1]=toast_blend8(b[x+1],toast.colors[n[x+1]].y,toast.colors[n[x+1]].opacity);
            /* A UV sample covers all four luma pixels. Average the four
             * premultiplied chroma contributions, including clear corners. */
            const toast_color_t t=toast.colors[n[x]],v=toast.colors[n[x+1]];
            unsigned alpha=p.opacity+q.opacity+t.opacity+v.opacity;
            uv[x]=(uint8_t)(((1024-alpha)*uv[x]+p.opacity*p.u+q.opacity*q.u+t.opacity*t.u+v.opacity*v.u+512)>>10);
            uv[x+1]=(uint8_t)(((1024-alpha)*uv[x+1]+p.opacity*p.v+q.opacity*q.v+t.opacity*t.v+v.opacity*v.v+512)>>10);
        }
    }
}

static void toast_yuyv(const fb_layer_config_t *frame,usb_display_rect_t r)
{
    for(unsigned row=0;row<r.height;row++){
        uint8_t *line=(uint8_t *)frame->rgb.addr+(r.y+row)*frame->rgb.stride_bytes;
        const uint8_t *m=toast.pixels+row*r.width;
        for(unsigned x=0;x+1<r.width;x+=2){
            if(!(m[x]|m[x+1]))continue;
            uint8_t *dst=line+(r.x+x)*2U;
            const toast_color_t p=toast.colors[m[x]],q=toast.colors[m[x+1]];
            if(m[x])dst[0]=toast_blend8(dst[0],p.y,p.opacity);
            if(m[x+1])dst[2]=toast_blend8(dst[2],q.y,q.opacity);
            unsigned alpha=p.opacity+q.opacity;
            dst[1]=(uint8_t)(((512U-alpha)*dst[1]+p.opacity*p.u+q.opacity*q.u+256U)>>9);
            dst[3]=(uint8_t)(((512U-alpha)*dst[3]+p.opacity*p.v+q.opacity*q.v+256U)>>9);
        }
    }
}

void usb_display_toast_draw(const fb_layer_config_t *frame)
{
    usb_display_rect_t r=toast.rect;
    if(!usb_display_rect_valid(&r,frame->width,frame->height,100))return;
    if(frame->format==FB_PIXEL_FORMAT_NV12){
        toast_nv12(frame,r);
        return;
    }
    if(frame->format==FB_PIXEL_FORMAT_YUV422){
        toast_yuyv(frame,r);
        return;
    }
    for(unsigned y=0;y<r.height;y++){
        uint8_t *row=(uint8_t *)frame->rgb.addr+(r.y+y)*frame->rgb.stride_bytes;
        for(unsigned x=0;x<r.width;x++){
            unsigned index=toast.pixels[y*r.width+x];
            if(!index)continue;
            const toast_color_t *color=&toast.colors[index];
            unsigned px=r.x+x;
            if(frame->format==FB_PIXEL_FORMAT_RGB565){
                uint16_t *p=(uint16_t *)row+px;
                *p=hub_blend(*p,color->rgb565,color->opacity);
            }else{
                uint32_t *p=(uint32_t *)row+px,v=*p,rgb=color->rgb;
                uint32_t red=toast_blend8((uint8_t)(v>>16),(uint8_t)(rgb>>16),color->opacity);
                uint32_t green=toast_blend8((uint8_t)(v>>8),(uint8_t)(rgb>>8),color->opacity);
                uint32_t blue=toast_blend8((uint8_t)v,(uint8_t)rgb,color->opacity);
                *p=(v&0xff000000U)|(red<<16)|(green<<8)|blue;
            }
        }
    }
}
