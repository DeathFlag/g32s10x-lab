/**
 * @file life_sim.c
 * @brief Gray-Scott / Lenia 实现。参考后端为浮点，优化后端为定点分块。
 *
 * 关键约定：
 *  - 双缓冲。life_step 在内部完成交换，外部永远只看到已提交状态。
 *  - 边长为 2 的幂时用位掩码取环绕下标，否则用取模。
 *  - 渲染只做色表转换，不改状态。
 */
#include "life_sim.h"
#include "life_lenia.h"
#include "life_aie.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------------- */
/* 预设                                                                      */
/* ------------------------------------------------------------------------- */

static const life_preset_t s_gs[] = {
    { "coral",  "珊瑚纹",   0.0545f, 0.0620f, 0.16f, 0.08f, 1.0f },
    { "spots",  "分裂斑点", 0.0390f, 0.0615f, 0.20f, 0.10f, 1.0f },
    { "blobs",  "游动团块", 0.0180f, 0.0530f, 0.16f, 0.08f, 1.0f },
    { "worms",  "条纹虫",   0.0580f, 0.0650f, 0.12f, 0.06f, 1.0f }
};

static const lenia_preset_t s_lenia[] = {
    { "orbium", "圆泡", 0.15f, 0.015f, 0.10f, 13 },
    { "geminium", "双生", 0.13f, 0.020f, 0.10f, 13 }
};

/* 渲染色表：把 A 浓度映射到一套从深土到嫩叶的渐变。 */
typedef struct { uint8_t r, g, b; } rgb_t;

static const rgb_t s_soil_ramp[9] = {
    { 18, 22, 20 }, { 28, 44, 32 }, { 36, 66, 42 }, { 52, 92, 52 },
    { 78, 124, 62 }, { 112, 156, 70 }, { 152, 186, 84 }, { 190, 208, 100 },
    { 226, 232, 140 }
};

static life_sim_t s_sim;
static int s_ready;

uint8_t life_preset_count(uint8_t mode)
{
    return (mode == LIFE_MODE_LENIA)
               ? (uint8_t)(sizeof(s_lenia) / sizeof(s_lenia[0]))
               : (uint8_t)(sizeof(s_gs) / sizeof(s_gs[0]));
}

const life_preset_t *life_gray_scott_preset(uint8_t index)
{
    if (index >= sizeof(s_gs) / sizeof(s_gs[0])) {
        return &s_gs[0];
    }
    return &s_gs[index];
}

const lenia_preset_t *life_lenia_preset(uint8_t index)
{
    if (index >= sizeof(s_lenia) / sizeof(s_lenia[0])) {
        return &s_lenia[0];
    }
    return &s_lenia[index];
}

/* ------------------------------------------------------------------------- */
/* 生命周期                                                                  */
/* ------------------------------------------------------------------------- */

int life_init(void)
{
    /* 512x512 双通道双缓冲 = 4 MiB，另加同尺寸 RGBA 颜色面 1 MiB。
     * PSRAM 32 MiB 足够；这里一次性分配，避免运行期碎片。 */
    const size_t cells = (size_t)LIFE_MAX_CELLS;
    if (s_ready) {
        return 0;
    }
    s_sim.a = (float *)calloc(cells, sizeof(float));
    s_sim.b = (float *)calloc(cells, sizeof(float));
    s_sim.na = (float *)calloc(cells, sizeof(float));
    s_sim.nb = (float *)calloc(cells, sizeof(float));
    s_sim.raster = (uint8_t *)calloc(cells, 4U);
    if (!s_sim.a || !s_sim.b || !s_sim.na || !s_sim.nb || !s_sim.raster) {
        life_shutdown();
        return -1;
    }
    s_sim.grid = LIFE_MAX_GRID;
    s_sim.mode = LIFE_MODE_GRAY_SCOTT;
    s_sim.backend = LIFE_BACKEND_SCALAR;
    s_sim.preset = 0;
    s_sim.steps_per_frame = 4;
    s_sim.seed = 0x20261124u;
    s_ready = 1;
    return 0;
}

void life_shutdown(void)
{
    life_lenia_release();
    free(s_sim.a); free(s_sim.b); free(s_sim.na); free(s_sim.nb); free(s_sim.raster);
    memset(&s_sim, 0, sizeof(s_sim));
    s_ready = 0;
}

life_sim_t *life_handle(void) { return &s_sim; }

uint16_t life_max_grid(void) { return LIFE_MAX_GRID; }

int life_resize(life_sim_t *sim, uint16_t grid)
{
    if (!s_ready || sim != &s_sim) {
        return -1;
    }
    if (grid != 128 && grid != 256 && grid != 512) {
        return -2;
    }
    life_lenia_abort();
    sim->grid = grid;
    return 0;
}

/* ------------------------------------------------------------------------- */
/* 场初始化                                                                  */
/* ------------------------------------------------------------------------- */

static uint32_t xs32(uint32_t *state)
{
    uint32_t x = *state ? *state : 0x9e3779b9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void seed_gray_scott_colonies(life_sim_t *sim,uint32_t *rng)
{
    enum { CELL_TILE=128 };
    const int spots=sim->preset==LIFE_GS_SPOTS;
    for(unsigned top=0;top<sim->grid;top+=CELL_TILE){
        for(unsigned left=0;left<sim->grid;left+=CELL_TILE){
            const int shift_x=(int)(xs32(rng)%7U)-3;
            const int shift_y=(int)(xs32(rng)%7U)-3;
            for(unsigned i=0;i<10;i++){
                const uint16_t x=(uint16_t)((int)left+23+(int)((i*41U)%88U)+shift_x);
                const uint16_t y=(uint16_t)((int)top+17+(int)((i*67U)%80U)+shift_y);
                const uint8_t radius=spots?(uint8_t)(8U+i%4U):(uint8_t)(7U+i%3U);
                life_perturb(sim,x,y,radius,0.73f);
                if(!spots)life_perturb(sim,(uint16_t)(x+4U),(uint16_t)(y+3U*(i&1U)),
                                       (uint8_t)(radius-3U),0.28f);
            }
        }
    }
}

void life_seed_field(life_sim_t *sim, uint32_t seed)
{
    uint32_t rng = seed ? seed : 0x20261124u;
    uint16_t n = sim->grid;
    size_t cells = (size_t)n * n;

    life_lenia_abort();
    float clear = sim->mode == LIFE_MODE_LENIA ? 0.0f : 1.0f;
    for (size_t i = 0; i < cells; i++) {
        sim->a[i] = clear;
        sim->b[i] = 0.0f;
        sim->na[i] = clear;
        sim->nb[i] = 0.0f;
    }

    if (sim->mode == LIFE_MODE_GRAY_SCOTT &&
        (sim->preset == LIFE_GS_SPOTS || sim->preset == LIFE_GS_BLOBS)) {
        /* Inoculate colonies without connecting them. The split and movement
         * develop under the rule, even with the weakest light modulation. */
        seed_gray_scott_colonies(sim,&rng);
    } else if (sim->mode == LIFE_MODE_GRAY_SCOTT) {
        /* 对称分布的种子块：让预设能长成可辨认的图案而不是一片噪声。 */
        uint16_t blocks = (uint16_t)(n / 32U);
        if (blocks < 3) {
            blocks = 3;
        }
        for (uint16_t k = 0; k < blocks; k++) {
            uint16_t cx = (uint16_t)((xs32(&rng) % (n - 16U)) + 8U);
            uint16_t cy = (uint16_t)((xs32(&rng) % (n - 16U)) + 8U);
            uint16_t r = (uint16_t)(4U + (xs32(&rng) % 6U));
            for (int16_t dy = -(int16_t)r; dy <= (int16_t)r; dy++) {
                for (int16_t dx = -(int16_t)r; dx <= (int16_t)r; dx++) {
                    if (dx * dx + dy * dy > (int16_t)r * (int16_t)r) {
                        continue;
                    }
                    {
                        int32_t x = (int32_t)cx + dx;
                        int32_t y = (int32_t)cy + dy;
                        if (x < 0 || y < 0 || x >= (int32_t)n || y >= (int32_t)n) {
                            continue;
                        }
                        sim->a[(size_t)y * n + (size_t)x] = 0.5f;
                        sim->b[(size_t)y * n + (size_t)x] = 0.25f;
                        sim->na[(size_t)y * n + (size_t)x] = 0.5f;
                        sim->nb[(size_t)y * n + (size_t)x] = 0.25f;
                    }
                }
            }
        }
    } else {
        /* Isolated Gaussian seeds calibrated against the two local rules.
         * Keep spacing above the kernel diameter, including on the 128 grid. */
        const float sigma=sim->preset?5.7f:4.5f;
        const int mask=(int)n-1;
        const int count=sim->preset?2:4;
        for(int k=0;k<count;k++){
            int cx=(k&1)?3*n/4:n/4;
            int cy=count==2?n/2:(k&2)?3*n/4:n/4;
            cx+=(int)(xs32(&rng)%13U)-6;
            cy+=(int)(xs32(&rng)%13U)-6;
            for(int dy=-18;dy<=18;dy++){
                for(int dx=-18;dx<=18;dx++){
                    unsigned at=(unsigned)((cy+dy)&mask)*n+(unsigned)((cx+dx)&mask);
                    float value=0.7f*expf(-(dx*dx+dy*dy)/(2.0f*sigma*sigma));
                    sim->a[at]=sim->na[at]=value;
                }
            }
        }
    }
    sim->seed = seed ? seed : 0x20261124u;
    sim->step_count = 0;
}

void life_set_preset(life_sim_t *sim, uint8_t preset)
{
    life_lenia_abort();
    sim->preset = preset;
}

/* ------------------------------------------------------------------------- */
/* Gray-Scott 单步（参考浮点）                                                */
/* ------------------------------------------------------------------------- */

/*
 * 9 点拉普拉斯，权重：
 *      0.05 0.20 0.05
 *      0.20 -1.0 0.20
 *      0.05 0.20 0.05
 * 环绕边界（wrap），因此是环面反应扩散。
 *
 * 第二轮优化（保留）：每行预算上下行基址；边长是 2 的幂时用位掩码取环绕下标，
 * 内层无分支。行指针提到内层循环外，内层只做加法。
 *
 * 已试过的负优化（见 PERFORMANCE.md）：把 xl/xr 换成「首尾特判 + 中间无分支」
 * 写法后 256 网格从 7929 µs 变成 8447 µs（慢 6.5%）。原因是编译器把位掩码
 * 已经优化成单条 and，而特判引入的 cmov 让内层代码更长、寄存器压力更大。
 */
static void gs_step_scalar(life_sim_t *sim, const life_preset_t *p)
{
    const uint16_t n = sim->grid;
    const uint32_t mask = (uint32_t)(n - 1U);
    const int pow2 = ((n & (n - 1U)) == 0U);
    const float feed = p->feed;
    const float kill = p->kill;
    const float da = p->diffuse_a;
    const float db = p->diffuse_b;
    const float dt = p->dt;

    for (uint16_t y = 0; y < n; y++) {
        const uint32_t yb = pow2 ? ((uint32_t)(y - 1) & mask) : (uint32_t)((y + n - 1) % n);
        const uint32_t yf = pow2 ? ((uint32_t)(y + 1) & mask) : (uint32_t)((y + 1) % n);
        const float *row  = sim->a + (size_t)y * n;
        const float *rowb = sim->a + (size_t)yb * n;
        const float *rowf = sim->a + (size_t)yf * n;
        const float *brow  = sim->b + (size_t)y * n;
        const float *browb = sim->b + (size_t)yb * n;
        const float *browf = sim->b + (size_t)yf * n;
        float *out_a = sim->na + (size_t)y * n;
        float *out_b = sim->nb + (size_t)y * n;

        for (uint16_t x = 0; x < n; x++) {
            const uint32_t xl = pow2 ? ((uint32_t)(x - 1) & mask) : (uint32_t)((x + n - 1) % n);
            const uint32_t xr = pow2 ? ((uint32_t)(x + 1) & mask) : (uint32_t)((x + 1) % n);
            const float a = row[x];
            const float b = brow[x];
            const float la = 0.20f * (row[xl] + row[xr] + rowb[x] + rowf[x])
                           + 0.05f * (rowb[xl] + rowb[xr] + rowf[xl] + rowf[xr]) - a;
            const float lb = 0.20f * (brow[xl] + brow[xr] + browb[x] + browf[x])
                           + 0.05f * (browb[xl] + browb[xr] + browf[xl] + browf[xr]) - b;
            const float reaction = a * b * b;
            out_a[x] = a + (da * la - reaction + feed * (1.0f - a)) * dt;
            out_b[x] = b + (db * lb + reaction - (kill + feed) * b) * dt;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Gray-Scott 单步（定点分块后端）                                            */
/* ------------------------------------------------------------------------- */

/*
 * 用 int32 Q16 定点重写同一公式，遍历顺序改为行块（8 行一块），
 * 让相邻两行共享上一行的读取，减少 PSRAM 往返。
 * 数值上与浮点参考有极小差异，作为独立实验记录误差。
 */
static void gs_step_fixed(life_sim_t *sim, const life_preset_t *p)
{
    const uint16_t n = sim->grid;
    const uint32_t mask = (uint32_t)(n - 1U);
    const int pow2 = ((n & (n - 1U)) == 0U);
    const int32_t Q = 1 << 12;
    const int32_t feed = (int32_t)(p->feed * (float)Q);
    const int32_t kill = (int32_t)(p->kill * (float)Q);
    const int32_t da = (int32_t)(p->diffuse_a * (float)Q);
    const int32_t db = (int32_t)(p->diffuse_b * (float)Q);
    const int32_t dt = (int32_t)(p->dt * (float)Q);
    const int32_t one = Q;

    for (uint16_t y0 = 0; y0 < n; y0 = (uint16_t)(y0 + 8U)) {
        uint16_t yend = (uint16_t)((y0 + 8U > n) ? n : (y0 + 8U));
        for (uint16_t y = y0; y < yend; y++) {
            uint32_t yb = pow2 ? ((uint32_t)(y - 1) & mask) : (uint32_t)((y + n - 1) % n);
            uint32_t yf = pow2 ? ((uint32_t)(y + 1) & mask) : (uint32_t)((y + 1) % n);
            for (uint16_t x = 0; x < n; x++) {
                size_t i = (size_t)y * n + x;
                uint32_t xl = pow2 ? ((uint32_t)(x - 1) & mask) : (uint32_t)((x + n - 1) % n);
                uint32_t xr = pow2 ? ((uint32_t)(x + 1) & mask) : (uint32_t)((x + 1) % n);
                int32_t a = (int32_t)(sim->a[i] * (float)Q);
                int32_t b = (int32_t)(sim->b[i] * (float)Q);
                int32_t la, lb, reac;

                la = (int32_t)(sim->a[(size_t)y * n + xl] * (float)Q) +
                     (int32_t)(sim->a[(size_t)y * n + xr] * (float)Q) +
                     (int32_t)(sim->a[(size_t)yb * n + x] * (float)Q) +
                     (int32_t)(sim->a[(size_t)yf * n + x] * (float)Q);
                lb = (int32_t)(sim->b[(size_t)y * n + xl] * (float)Q) +
                     (int32_t)(sim->b[(size_t)y * n + xr] * (float)Q) +
                     (int32_t)(sim->b[(size_t)yb * n + x] * (float)Q) +
                     (int32_t)(sim->b[(size_t)yf * n + x] * (float)Q);
                la = la * 819 / 4096;
                lb = lb * 819 / 4096;
                la += ((int32_t)(sim->a[(size_t)yb * n + xl] * (float)Q) +
                       (int32_t)(sim->a[(size_t)yb * n + xr] * (float)Q) +
                       (int32_t)(sim->a[(size_t)yf * n + xl] * (float)Q) +
                       (int32_t)(sim->a[(size_t)yf * n + xr] * (float)Q)) * 205 / 4096;
                lb += ((int32_t)(sim->b[(size_t)yb * n + xl] * (float)Q) +
                       (int32_t)(sim->b[(size_t)yb * n + xr] * (float)Q) +
                       (int32_t)(sim->b[(size_t)yf * n + xl] * (float)Q) +
                       (int32_t)(sim->b[(size_t)yf * n + xr] * (float)Q)) * 205 / 4096;
                la -= a;
                lb -= b;

                /* a*b*b 在 Q12 下是 Q36，右移 24 位回到 Q12。 */
                reac = (int32_t)(((int64_t)a * b * b) >> 24);
                sim->na[i] = (float)(a + (((da * la) >> 12) - reac + ((feed * (one - a)) >> 12)) * dt / Q) / (float)Q;
                sim->nb[i] = (float)(b + (((db * lb) >> 12) + reac - (((kill + feed) * b) >> 12)) * dt / Q) / (float)Q;
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Lenia 单步                                                                */
/* ------------------------------------------------------------------------- */

static float normalized(uint32_t value, int midpoint)
{
    int clipped=value>1000U?1000:(int)value;
    return (clipped-midpoint)/1000.0f;
}

static void commit(life_sim_t *sim)
{
    float *a=sim->a, *b=sim->b;
    sim->a=sim->na; sim->b=sim->nb;
    sim->na=a; sim->nb=b;
    sim->step_count++;
}

int life_slice(life_sim_t *sim, unsigned work, uint32_t light_mod, uint32_t moisture_mod)
{
    if (!s_ready || !work) return 0;
    float light=normalized(light_mod,800);
    float moisture=normalized(moisture_mod,600);
    if (sim->mode==LIFE_MODE_LENIA) {
        if (sim->backend!=LIFE_BACKEND_FIXED) {
            life_lenia_reference(sim,moisture,light);
        } else {
            int done=life_lenia_fft_slice(sim,work,moisture,light);
            if (done<=0) return done;
        }
    } else {
        life_preset_t p=*life_gray_scott_preset(sim->preset);
        p.feed+=0.0016f*light;
        p.diffuse_a*=1.0f+0.10f*moisture;
        p.diffuse_b*=1.0f+0.10f*moisture;
        if (sim->backend==LIFE_BACKEND_FIXED) gs_step_fixed(sim,&p);
        else if (sim->backend==LIFE_BACKEND_VECTOR) life_gray_scott_vector(sim,&p);
        else gs_step_scalar(sim,&p);
    }
    commit(sim);
    return 1;
}

void life_step(life_sim_t *sim, uint8_t steps, uint32_t light_mod, uint32_t moisture_mod)
{
    for (uint8_t i=0; i<steps && s_ready; i++) {
        int result;
        do { result=life_slice(sim,64,light_mod,moisture_mod); } while (!result);
        if (result<0) return;
    }
}

/* ------------------------------------------------------------------------- */
/* 渲染                                                                      */
/* ------------------------------------------------------------------------- */

/*
 * 每个像素原来要算 3 次整数除法 + 3 次乘法 + 3 次 clamp。
 * 改成「B 量化成 10 位索引查表」后，内层只剩一次数组读取和一次 32 位写。
 * 亮度调制也并进了表，所以一块表覆盖全部亮度档。
 */
static uint32_t s_ramp_lut[1024 * 4];
static int s_ramp_ready;

static void build_ramp_lut(void)
{
    for (uint32_t b = 0; b < 1024U; b++) {
        /* 把 q/1023 映射到原来的 idx = b*8 + shade*1.2，shade 取中值 0.5。 */
        float q = (float)b / 1023.0f;
        int idx = (int)(q * 8.0f + 0.6f);
        if (idx < 0) idx = 0;
        if (idx > 8) idx = 8;
        for (uint32_t l = 0; l < 4U; l++) {
            uint32_t bright = 700U + l * 100U;    /* 0.7 / 0.8 / 0.9 / 1.0 */
            uint32_t r = (uint32_t)s_soil_ramp[idx].r * bright / 1000U;
            uint32_t g = (uint32_t)s_soil_ramp[idx].g * bright / 1000U;
            uint32_t bl = (uint32_t)s_soil_ramp[idx].b * bright / 1000U;
            if (r > 255U) r = 255U;
            if (g > 255U) g = 255U;
            if (bl > 255U) bl = 255U;
            s_ramp_lut[b * 4U + l] = (r) | (g << 8) | (bl << 16) | (0xFFu << 24);
        }
    }
    s_ramp_ready = 1;
}

/** 把 0..1 的浓度量化成 10 位查表索引。 */
static inline uint32_t ramp_index(float v)
{
    if (v <= 0.0f) {
        return 0U;
    }
    if (v >= 1.0f) {
        return 1023U;
    }
    return (uint32_t)(v * 1023.0f);
}

void life_render(life_sim_t *sim, uint32_t light_mod)
{
    const uint16_t n = sim->grid;
    const uint32_t level = ((700U + (light_mod % 400U)) - 700U) / 100U;
    const uint32_t lut_shift = (level > 3U ? 3U : level) * 4U;
    size_t cells = (size_t)n * n;
    uint32_t *dst = (uint32_t *)sim->raster;

    if (!s_ramp_ready) {
        build_ramp_lut();
    }
    for (size_t i = 0; i < cells; i++) {
        dst[i] = s_ramp_lut[ramp_index(sim->b[i]) * 4U + lut_shift];
    }
}

/* ------------------------------------------------------------------------- */
/* 交互                                                                      */
/* ------------------------------------------------------------------------- */

void life_perturb(life_sim_t *sim, uint16_t x, uint16_t y, uint8_t radius, float strength)
{
    const uint16_t n = sim->grid;
    life_lenia_abort();
    for (int16_t dy = -(int16_t)radius; dy <= (int16_t)radius; dy++) {
        for (int16_t dx = -(int16_t)radius; dx <= (int16_t)radius; dx++) {
            int32_t px = (int32_t)x + dx;
            int32_t py = (int32_t)y + dy;
            float falloff, v;
            if (px < 0) px += n;
            if (py < 0) py += n;
            px %= n; py %= n;
            falloff = 1.0f - sqrtf((float)(dx * dx + dy * dy)) / (float)(radius + 1);
            if (falloff <= 0.0f) continue;
            {
                size_t i = (size_t)py * n + (size_t)px;
                float *channel=sim->mode==LIFE_MODE_LENIA?sim->a:sim->b;
                v = channel[i] + strength * falloff;
                if (v > 1.0f) v = 1.0f;
                if (v < 0.0f) v = 0.0f;
                channel[i] = v;
                if(sim->mode==LIFE_MODE_GRAY_SCOTT){
                    sim->nb[i] = v;
                    sim->a[i] = 0.6f;
                    sim->na[i] = 0.6f;
                }
            }
        }
    }
}

void life_erase(life_sim_t *sim, uint16_t x, uint16_t y, uint8_t radius)
{
    const uint16_t n = sim->grid;
    life_lenia_abort();
    for (int16_t dy = -(int16_t)radius; dy <= (int16_t)radius; dy++) {
        for (int16_t dx = -(int16_t)radius; dx <= (int16_t)radius; dx++) {
            int32_t px = (int32_t)x + dx;
            int32_t py = (int32_t)y + dy;
            if (px < 0) px += n;
            if (py < 0) py += n;
            px %= n; py %= n;
            if (dx * dx + dy * dy > (int32_t)radius * (int32_t)radius) continue;
            {
                size_t i = (size_t)py * n + (size_t)px;
                float clear=sim->mode==LIFE_MODE_LENIA?0.0f:1.0f;
                sim->a[i] = clear; sim->na[i] = clear;
                sim->b[i] = 0.0f; sim->nb[i] = 0.0f;
            }
        }
    }
}

void life_sample(const life_sim_t *sim, uint16_t x, uint16_t y, float *a, float *b)
{
    size_t i = (size_t)(y % sim->grid) * sim->grid + (x % sim->grid);
    if (a) *a = sim->a[i];
    if (b) *b = sim->b[i];
}

void life_totals(const life_sim_t *sim, float *sum_a, float *sum_b)
{
    size_t cells = (size_t)sim->grid * sim->grid;
    double sa = 0.0, sb = 0.0;
    for (size_t i = 0; i < cells; i++) {
        sa += sim->a[i];
        sb += sim->b[i];
    }
    if (sum_a) *sum_a = (float)sa;
    if (sum_b) *sum_b = (float)sb;
}

uint32_t life_poisoned(const life_sim_t *sim)
{
    size_t cells = (size_t)sim->grid * sim->grid;
    uint32_t bad = 0;
    for (size_t i = 0; i < cells; i++) {
        /* NaN 不等于自己；用这个判定避免引入 isfinite 的平台差异。 */
        if (!(sim->a[i] == sim->a[i]) || !(sim->b[i] == sim->b[i])) {
            bad++;
        } else if (sim->a[i] > 1e9f || sim->a[i] < -1e9f ||
                   sim->b[i] > 1e9f || sim->b[i] < -1e9f) {
            bad++;
        }
    }
    return bad;
}
