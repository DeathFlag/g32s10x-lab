/**
 * @file garden_render.c
 * @brief 像素级渲染。所有绘制都是直接对 ARGB8888 缓冲做矩形/圆填充。
 *
 * 设计要点：
 *  - 只画变化的部分：培养视图按状态哈希判断是否需要重画。
 *  - 所有循环都有固定上界，不依赖动态内存。
 *  - 色表查询用查表而不是浮点运算，避免在渲染热路径里用 FPU。
 */
#include "garden_render.h"

#include <math.h>
#include <string.h>

#include "garden_board.h"
#include "lvgl.h"

static uint8_t s_buf[RENDER_W * RENDER_H * 4];
static lv_image_dsc_t s_dsc;
static uint8_t s_life_buf[RENDER_LIFE_W * RENDER_LIFE_H * 4];
static lv_image_dsc_t s_life_dsc;

/* 轮转一批描述符，每次贴图用一个「结构体地址与内容都不同」的描述符。
 *
 * LVGL9 的图像缓存以 src 指针为键；set_src 遇相同指针直接返回。
 * 只换两个描述符会在缓存里留下两份指向同一地址的记录，命中错的那个会整块空白
 * （实测过：填纯红后屏幕仍全黑）。用一个足够大的轮转池，让最近若干帧的
 * 描述符都互不相同，缓存就不会串。 */
#define DSC_RING 16
static lv_image_dsc_t s_dsc_ring[DSC_RING];
static lv_image_dsc_t s_life_dsc_ring[DSC_RING];
static uint8_t s_dsc_toggle;

static void fill_dsc(lv_image_dsc_t *dsc, void *data, uint16_t w, uint16_t h)
{
    memset(dsc, 0, sizeof(*dsc));
    dsc->header.magic = LV_IMAGE_HEADER_MAGIC;
    dsc->header.cf = LV_COLOR_FORMAT_ARGB8888;
    dsc->header.w = w;
    dsc->header.h = h;
    dsc->header.stride = (uint16_t)(w * 4U);
    dsc->data = (const uint8_t *)data;
    dsc->data_size = (uint32_t)w * h * 4U;
}

/* 简易调色板 */
#define RGB(r, g, b) ((uint32_t)(((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b)))

static void put_px(int32_t x, int32_t y, uint32_t rgb)
{
    size_t off;
    if (x < 0 || y < 0 || x >= RENDER_W || y >= RENDER_H) {
        return;
    }
    off = ((size_t)y * RENDER_W + (size_t)x) * 4U;
    /* LVGL 的 ARGB8888 在内存里是 B,G,R,A 顺序。 */
    s_buf[off + 0U] = (uint8_t)(rgb & 0xFFu);
    s_buf[off + 1U] = (uint8_t)((rgb >> 8) & 0xFFu);
    s_buf[off + 2U] = (uint8_t)((rgb >> 16) & 0xFFu);
    s_buf[off + 3U] = 0xFFu;
}

static void fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb)
{
    int32_t y0 = (y < 0) ? 0 : y;
    int32_t y1 = y + h;
    int32_t x0 = (x < 0) ? 0 : x;
    int32_t x1 = x + w;
    if (y1 > RENDER_H) y1 = RENDER_H;
    if (x1 > RENDER_W) x1 = RENDER_W;
    for (int32_t yy = y0; yy < y1; yy++) {
        uint8_t *row = s_buf + ((size_t)yy * RENDER_W) * 4U;
        for (int32_t xx = x0; xx < x1; xx++) {
            uint8_t *px = row + (size_t)xx * 4U;
            px[0] = (uint8_t)(rgb & 0xFFu);
            px[1] = (uint8_t)((rgb >> 8) & 0xFFu);
            px[2] = (uint8_t)((rgb >> 16) & 0xFFu);
            px[3] = 0xFFu;
        }
    }
}

static void fill_disc(int32_t cx, int32_t cy, int32_t r, uint32_t rgb)
{
    int32_t r2 = r * r;
    for (int32_t dy = -r; dy <= r; dy++) {
        for (int32_t dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy <= r2) {
                put_px(cx + dx, cy + dy, rgb);
            }
        }
    }
}

static void fill_ellipse(int32_t cx, int32_t cy, int32_t rx, int32_t ry, uint32_t rgb)
{
    if (rx <= 0 || ry <= 0) {
        return;
    }
    for (int32_t dy = -ry; dy <= ry; dy++) {
        int32_t span = rx - (int32_t)(((int64_t)rx * (int64_t)(dy * dy)) / ((int64_t)ry * ry));
        for (int32_t dx = -span; dx <= span; dx++) {
            put_px(cx + dx, cy + dy, rgb);
        }
    }
}

static void draw_vline_taper(int32_t x, int32_t y0, int32_t y1, int32_t w0, int32_t w1,
                             int32_t bend, uint32_t rgb)
{
    int32_t span = (y1 > y0) ? (y1 - y0) : 1;
    for (int32_t y = y0; y < y1; y++) {
        int32_t t = y - y0;
        int32_t w = w0 + (w1 - w0) * t / span;
        int32_t bx = x + bend * t / span;
        if (w < 1) w = 1;
        for (int32_t i = -w / 2; i <= w / 2; i++) {
            put_px(bx + i, y, rgb);
        }
    }
}

static uint32_t mix_rgb(uint32_t a, uint32_t b, uint32_t t /* 0..255 */)
{
    uint32_t ar = (a >> 16) & 0xFFu, ag = (a >> 8) & 0xFFu, ab = a & 0xFFu;
    uint32_t br = (b >> 16) & 0xFFu, bg = (b >> 8) & 0xFFu, bb = b & 0xFFu;
    uint32_t r = ar + ((br - ar) * t) / 255U;
    uint32_t g = ag + ((bg - ag) * t) / 255U;
    uint32_t bl = ab + ((bb - ab) * t) / 255U;
    return RGB(r, g, bl);
}

int garden_render_init(void)
{
    memset(s_buf, 0, sizeof(s_buf));
    s_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
    s_dsc.header.w = RENDER_W;
    s_dsc.header.h = RENDER_H;
    s_dsc.header.stride = (uint16_t)(RENDER_W * 4);
    s_dsc.data = s_buf;
    s_dsc.data_size = sizeof(s_buf);

    memset(s_life_buf, 0, sizeof(s_life_buf));
    s_life_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_life_dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
    s_life_dsc.header.w = RENDER_LIFE_W;
    s_life_dsc.header.h = RENDER_LIFE_H;
    s_life_dsc.header.stride = (uint16_t)(RENDER_LIFE_W * 4);
    s_life_dsc.data = s_life_buf;
    s_life_dsc.data_size = sizeof(s_life_buf);
    return 0;
}

uint8_t *garden_render_buffer(void) { return s_buf; }
const void *garden_render_dsc(void) { return &s_dsc; }
uint8_t *garden_render_life_buffer(void) { return s_life_buf; }
const void *garden_render_life_dsc(void) { return &s_life_dsc; }

const void *garden_render_dsc_flip(void)
{
    lv_image_dsc_t *dsc = &s_dsc_ring[s_dsc_toggle % DSC_RING];
    s_dsc_toggle = (uint8_t)((s_dsc_toggle + 1U) % DSC_RING);
    fill_dsc(dsc, s_buf, RENDER_W, RENDER_H);
    return dsc;
}

const void *garden_render_life_dsc_flip(void)
{
    lv_image_dsc_t *dsc = &s_life_dsc_ring[s_dsc_toggle % DSC_RING];
    s_dsc_toggle = (uint8_t)((s_dsc_toggle + 1U) % DSC_RING);
    fill_dsc(dsc, s_life_buf, RENDER_LIFE_W, RENDER_LIFE_H);
    return dsc;
}

int garden_render_hit(int16_t x, int16_t y, uint16_t *rx, uint16_t *ry)
{
    int32_t lx = (int32_t)x - 30;    /* view_area 在屏幕上的位置 */
    int32_t ly = (int32_t)y - 136;
    if (lx < 0 || ly < 0 || lx >= RENDER_W || ly >= RENDER_H) {
        return 0;
    }
    *rx = (uint16_t)lx;
    *ry = (uint16_t)ly;
    return 1;
}

uint32_t garden_render_fingerprint(uint32_t *coverage_permille)
{
    /* 采样每 17 个像素取一个，算一个 FNV 风格的校验和；
     * 同时统计「明显不是背景色」的比例，用来区分空盆与成熟植株。 */
    uint32_t hash = 2166136261u;
    uint32_t sampled = 0;
    uint32_t inked = 0;
    for (size_t i = 0; i < (size_t)RENDER_W * RENDER_H; i += 17U) {
        uint32_t px = ((const uint32_t *)s_buf)[i];
        uint32_t r = (px >> 16) & 0xFFu;
        uint32_t g = (px >> 8) & 0xFFu;
        uint32_t b = px & 0xFFu;
        sampled++;
        hash ^= px;
        hash *= 16777619u;
        /* 背景是深绿渐变，亮度很低；叶片/果实/水槽都明显更亮或更蓝。 */
        if (r + g + b > 180U) {
            inked++;
        }
    }
    if (coverage_permille != NULL) {
        *coverage_permille = (uint32_t)((uint64_t)inked * 1000U / (sampled ? sampled : 1U));
    }
    return hash;
}

uint32_t garden_render_life_fingerprint(uint32_t *coverage_permille)
{
    /* 生态视图写的是独立的小缓冲，指纹必须读那块，否则量到的是植物画布的旧内容
     * （曾经的 bug：life 的指纹和 plant_empty 一模一样）。 */
    uint32_t hash = 2166136261u;
    uint32_t sampled = 0;
    uint32_t inked = 0;
    for (size_t i = 0; i < (size_t)RENDER_LIFE_W * RENDER_LIFE_H; i += 7U) {
        uint32_t px = ((const uint32_t *)s_life_buf)[i];
        uint32_t r = (px >> 16) & 0xFFu;
        uint32_t g = (px >> 8) & 0xFFu;
        uint32_t b = px & 0xFFu;
        sampled++;
        hash ^= px;
        hash *= 16777619u;
        if (r + g + b > 90U) {
            inked++;
        }
    }
    if (coverage_permille != NULL) {
        *coverage_permille = (uint32_t)((uint64_t)inked * 1000U / (sampled ? sampled : 1U));
    }
    return hash;
}

/* ------------------------------------------------------------------------- */
/* 培养视图                                                                  */
/* ------------------------------------------------------------------------- */

void garden_render_plant(const plant_pot_t *pot, const plant_env_t *env,
                         uint16_t moisture, uint8_t stage_progress)
{
    const int32_t cx = 210;
    /* 花盆顶沿放在视图框中偏下，给上方留出足够株高。
     * 视图框高 380：成熟罗勒冠幅 100 → 茎高约 220，
     * 盆顶 270 时叶簇落在 y≈50，刚好在框内且居中。 */
    const int32_t pot_top = 270;
    uint8_t canopy;
    uint8_t droop;
    uint32_t health;
    uint32_t leaf;

    (void)env;
    (void)stage_progress;

    /* 背景：温室墙面渐变（上浅下深） */
    for (int32_t y = 0; y < RENDER_H; y++) {
        uint32_t t = (uint32_t)y * 255U / RENDER_H;
        uint32_t bg = mix_rgb(RGB(26, 36, 24), RGB(14, 18, 12), t);
        fill_rect(0, y, RENDER_W, 1, bg);
    }

    /* 花盆 */
    fill_rect(cx - 110, pot_top, 220, 110, RGB(0x5A, 0x46, 0x30));
    fill_rect(cx - 118, pot_top - 14, 236, 20, RGB(0x6E, 0x57, 0x3C));

    /* 土面：颜色随湿度从干褐到深蓝 */
    {
        uint32_t dry = RGB(0x3A, 0x2C, 0x1E);
        uint32_t wet = RGB(0x20, 0x30, 0x44);
        uint32_t t = (uint32_t)((uint32_t)moisture * 255U / 1000U);
        fill_rect(cx - 104, pot_top + 6, 208, 26, mix_rgb(dry, wet, t));
    }

    if (pot->crop == PLANT_CROP_NONE || !pot->alive) {
        /* 空盆：画一个种子轮廓提示 */
        fill_disc(cx, pot_top + 20, 5, RGB(0x8A, 0x74, 0x4A));
        return;
    }

    canopy = plant_pot_canopy(pot);
    droop = plant_pot_droop(pot);
    health = (uint32_t)(pot->health * 100.0f);
    leaf = RGB(60 + (health * 120U) / 100U, 90 + (health * 120U) / 100U, 40);
    if (pot->bolted) {
        leaf = RGB(0xC8, 0xB4, 0x4C);
    }

    {
        int32_t stem_h = 20 + (int32_t)canopy * 2;
        int32_t stem_top = pot_top - stem_h;
        int32_t bend = (int32_t)droop / 2;

        /* 茎：底部粗、顶部细，缺水时弯曲 */
        draw_vline_taper(cx, stem_top, pot_top, 3, 8, bend, RGB(0x4E, 0x7A, 0x33));

        /* 叶片：按冠幅分层铺椭圆，两侧交替 */
        {
            int32_t layers = 2 + (int32_t)(canopy / 20);
            int32_t leaf_rx = 16 + (int32_t)(canopy / 6);
            int32_t leaf_ry = (leaf_rx * 2) / 3;
            for (int32_t i = 0; i < layers; i++) {
                int32_t side = (i % 2 == 0) ? -1 : 1;
                int32_t tier = i / 2;
                int32_t x = cx + side * (leaf_rx + 6 + tier * 6) + bend;
                int32_t y = stem_top + 12 + tier * 18 + (int32_t)(droop / 3);
                /* 下垂时叶片向下偏 */
                fill_ellipse(x, y + (int32_t)droop / 2, leaf_rx, leaf_ry, leaf);
                fill_ellipse(x, y + (int32_t)droop / 2, leaf_rx * 2 / 3, leaf_ry * 2 / 3,
                             mix_rgb(leaf, RGB(255, 255, 255), 40));
            }
        }

        /* 成熟：画可收获的单位提示 */
        if (plant_pot_harvestable(pot)) {
            uint32_t fruit = (pot->crop == PLANT_CROP_TOMATO) ? RGB(0xD4, 0x55, 0x3F)
                                                              : RGB(0x8F, 0xD1, 0x4F);
            int32_t n = (int32_t)pot->harvest_units;
            if (n > 6) n = 6;
            for (int32_t i = 0; i < n; i++) {
                int32_t fx = cx - 40 + i * 16;
                int32_t fy = stem_top + 30 + (i % 2) * 18;
                fill_disc(fx, fy, 7, fruit);
            }
        }
    }

    /* 底部状态条：水分 */
    {
        int32_t bar_w = 200;
        int32_t fill_w = (int32_t)((uint32_t)moisture * (uint32_t)bar_w / 1000U);
        fill_rect(cx - bar_w / 2, RENDER_H - 24, bar_w, 12, RGB(0x22, 0x2A, 0x1E));
        fill_rect(cx - bar_w / 2, RENDER_H - 24, fill_w, 12,
                  (moisture < 260U) ? RGB(0xD4, 0x8A, 0x3F) : RGB(0x4C, 0x9B, 0xD6));
    }
}

/* ------------------------------------------------------------------------- */
/* 根区视图                                                                  */
/* ------------------------------------------------------------------------- */

void garden_render_root(const plant_pot_t *pot, const plant_env_t *env)
{
    const int32_t cx = 210;
    const int32_t cy = 190;
    const plant_crop_def_t *def = plant_crop_def(pot->crop);
    uint16_t moisture = pot->moisture;

    (void)env;

    /* 背景 */
    fill_rect(0, 0, RENDER_W, RENDER_H, RGB(0x12, 0x0E, 0x0A));

    /* 土壤格：由外到内 6 层，含水的格子更亮更蓝 */
    for (int32_t i = 5; i >= 0; i--) {
        int32_t radius = 34 + i * 26;
        uint32_t local = (uint32_t)moisture;
        /* 外圈略干，内圈略湿，形成可读的梯度 */
        uint32_t d = (uint32_t)(i * 30);
        local = (local > d) ? (local - d) : 0U;
        {
            uint32_t t = local * 255U / 1000U;
            uint32_t col = mix_rgb(RGB(0x3A, 0x2C, 0x1E), RGB(0x3C, 0x7E, 0xB4), t);
            fill_ellipse(cx, cy + i * 6, radius, radius * 4 / 5, col);
        }
    }

    /* 根系范围：幼苗窄，成熟宽 */
    {
        int32_t span = (def != NULL) ? (24 + (int32_t)plant_pot_canopy(pot) * 3 / 2) : 40;
        for (int32_t i = -3; i <= 3; i++) {
            int32_t x_end = cx + i * span / 3;
            int32_t y_end = cy + span + (i < 0 ? -i : i) * 4;
            /* 用离散点画根，避免一条粗线看起来像茎 */
            for (int32_t t = 0; t < 20; t++) {
                int32_t x = cx + (x_end - cx) * t / 20;
                int32_t y = cy + (y_end - cy) * t / 20;
                put_px(x, y, (i == 0) ? RGB(0xE6, 0xEB, 0xDD) : RGB(0x8F, 0xD1, 0x4F));
                put_px(x + 1, y, RGB(0x6E, 0x8A, 0x3C));
            }
        }
    }

    /* 含水图例：10 档色块 + 刻度 */
    for (int32_t i = 0; i < 10; i++) {
        uint32_t t = (uint32_t)i * 255U / 9U;
        uint32_t col = mix_rgb(RGB(0x3A, 0x2C, 0x1E), RGB(0x3C, 0x7E, 0xB4), t);
        fill_rect(40 + i * 34, RENDER_H - 58, 34, 22, col);
    }
    /* 指标线：干线与湿线位置 */
    {
        int32_t dry_x = 40 + (int32_t)((uint32_t)(def ? def->dry_line : 260U) * 340U / 1000U);
        int32_t wet_x = 40 + (int32_t)((uint32_t)(def ? def->wet_line : 840U) * 340U / 1000U);
        fill_rect(dry_x, RENDER_H - 62, 2, 30, RGB(0xD4, 0x8A, 0x3F));
        fill_rect(wet_x, RENDER_H - 62, 2, 30, RGB(0xD4, 0x55, 0x3F));
    }
}

/* ------------------------------------------------------------------------- */
/* 生态纹样                                                                  */
/* ------------------------------------------------------------------------- */

void garden_render_life(const life_sim_t *sim)
{
    const uint32_t n = sim->grid;

    if (n == 0U) {
        memset(s_life_buf, 0, sizeof(s_life_buf));
        return;
    }
    /* 直接按目标小图采样：目标只有 RENDER_LIFE_W×RENDER_LIFE_H，
     * 采样索引预建两张表，内层只做一次读取 + 一次 32 位写。 */
    {
        static uint16_t src_x[RENDER_LIFE_W];
        static uint16_t src_y[RENDER_LIFE_H];
        static int tables_ready;
        static uint16_t table_grid;

        if (!tables_ready || table_grid != (uint16_t)n) {
            for (int32_t i = 0; i < RENDER_LIFE_W; i++) {
                src_x[i] = (uint16_t)((uint32_t)i * n / (uint32_t)RENDER_LIFE_W);
            }
            for (int32_t i = 0; i < RENDER_LIFE_H; i++) {
                src_y[i] = (uint16_t)((uint32_t)i * n / (uint32_t)RENDER_LIFE_H);
            }
            tables_ready = 1;
            table_grid = (uint16_t)n;
        }
        for (int32_t y = 0; y < RENDER_LIFE_H; y++) {
            const uint32_t *src_row = (const uint32_t *)(sim->raster) + (size_t)src_y[y] * n;
            uint32_t *dst_row = (uint32_t *)(s_life_buf + ((size_t)y * RENDER_LIFE_W) * 4U);
            for (int32_t x = 0; x < RENDER_LIFE_W; x++) {
                dst_row[x] = src_row[src_x[x]] | 0xFF000000u;
            }
        }
    }
}
