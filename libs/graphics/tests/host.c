#include "graphics565.h"
#include "image_accel.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static int device_open, outstanding, polls, state;
static image_accel_blend_t job;

int image_accel_open(void)
{
    if (device_open) return IMAGE_ACCEL_BUSY;
    device_open = 1;
    return 0;
}
int image_accel_close(void)
{
    assert(device_open && !outstanding);
    device_open = 0;
    return 0;
}
int image_accel_ready(enum image_accel_engine engine)
{
    assert(device_open && engine == IMAGE_ACCEL_V0);
    return state;
}
int image_accel_submit(const image_accel_job_t *request, uint32_t *ticket)
{
    assert(device_open && !outstanding && request->engine == IMAGE_ACCEL_V0);
    job = request->work.blend;
    outstanding = 1;
    polls = 0;
    *ticket = 42;
    return 0;
}
int image_accel_poll(uint32_t ticket, image_accel_result_t *result)
{
    assert(ticket == 42 && outstanding && !result);
    if (!polls++) return IMAGE_ACCEL_PENDING;
    image_accel_blend_cpu(&job);
    outstanding = 0;
    return 0;
}
int image_accel_discard(uint32_t ticket)
{
    assert(ticket == 42 && outstanding);
    outstanding = 0;
    return 0;
}

static void wait(graphics565_context_t *ctx, uint32_t fence)
{
    for (unsigned n = 0; n < 100; ++n) {
        const int ret = graphics565_poll(ctx, fence);
        if (!ret) return;
        assert(ret == GRAPHICS565_PENDING);
    }
    assert(!"fence did not complete");
}

static uint16_t independent_blend(uint16_t dst, uint16_t src, unsigned a)
{
    const unsigned r = ((dst >> 11) * (32U - a) + (src >> 11) * a) / 32U;
    const unsigned g = (((dst >> 5) & 63U) * (32U - a) + ((src >> 5) & 63U) * a) / 32U;
    const unsigned b = ((dst & 31U) * (32U - a) + (src & 31U) * a) / 32U;
    return (uint16_t)(r << 11 | g << 5 | b);
}

static void test_dimming(void)
{
    enum { WIDTH = 19, HEIGHT = 3, STRIDE = 23 };
    uint16_t pixels[HEIGHT * STRIDE + 1];
    const graphics565_surface_t surface = {pixels + 1, HEIGHT * STRIDE, WIDTH, HEIGHT, STRIDE};
    for (unsigned scale = 0; scale <= 32; ++scale) {
        for (unsigned i = 0; i < sizeof(pixels) / sizeof(pixels[0]); ++i)
            pixels[i] = (uint16_t)(i * 3419U + 1234U);
        assert(graphics565_dim(&surface, scale) == GRAPHICS565_OK);
        assert(pixels[0] == 1234U);
        for (unsigned y = 0; y < HEIGHT; ++y) {
            for (unsigned x = 0; x < STRIDE; ++x) {
                const unsigned i = y * STRIDE + x + 1U;
                const uint16_t source = (uint16_t)(i * 3419U + 1234U);
                const uint16_t expected = x < WIDTH ? independent_blend(source, 0, 32U - scale) : source;
                assert(pixels[i] == expected);
            }
        }
    }
    assert(graphics565_dim(&surface, 33) == GRAPHICS565_INVALID);
}

static void sprite_reference(const graphics565_command_t *cmd, uint16_t *expected)
{
    const graphics565_sprite_t *sp = &cmd->sprite;
    uint16_t rgb[32][32];
    uint8_t coverage[32][32];
    unsigned width = sp->src_width, height = sp->src_height;
    if (sp->rotation == GRAPHICS565_ROTATE_90 || sp->rotation == GRAPHICS565_ROTATE_270) {
        width = sp->src_height;
        height = sp->src_width;
    }
    assert(width <= 32 && height <= 32);
    for (unsigned sy = 0; sy < sp->src_height; ++sy) {
        for (unsigned sx = 0; sx < sp->src_width; ++sx) {
            unsigned x = sx, y = sy;
            if (sp->rotation == GRAPHICS565_ROTATE_90) {
                x = sp->src_height - sy - 1U;
                y = sx;
            } else if (sp->rotation == GRAPHICS565_ROTATE_180) {
                x = sp->src_width - sx - 1U;
                y = sp->src_height - sy - 1U;
            } else if (sp->rotation == GRAPHICS565_ROTATE_270) {
                x = sy;
                y = sp->src_width - sx - 1U;
            }
            if (sp->flags & GRAPHICS565_SPRITE_FLIP_X)
                x = width - x - 1U;
            if (sp->flags & GRAPHICS565_SPRITE_FLIP_Y)
                y = height - y - 1U;
            rgb[y][x] = cmd->src->pixels[(size_t)(cmd->src_y + sy) * cmd->src->stride + cmd->src_x + sx];
            coverage[y][x] = cmd->mask ?
                cmd->mask->pixels[(size_t)(cmd->mask_y + sy) * cmd->mask->stride + cmd->mask_x + sx] : 255U;
        }
    }
    for (unsigned dy = 0; dy < cmd->dst->height; ++dy) {
        for (unsigned dx = 0; dx < cmd->dst->width; ++dx) {
            const int64_t x = (int64_t)dx - sp->x;
            const int64_t y = (int64_t)dy - sp->y;
            if (x < 0 || y < 0 || x >= sp->width || y >= sp->height)
                continue;
            const unsigned u = (unsigned)((uint64_t)x * width / sp->width);
            const unsigned v = (unsigned)((uint64_t)y * height / sp->height);
            const uint16_t color = rgb[v][u];
            if ((sp->flags & GRAPHICS565_SPRITE_KEY) && color == sp->key)
                continue;
            const unsigned opacity = (cmd->opacity * coverage[v][u] + 127U) / 255U;
            uint16_t *pixel = &expected[(size_t)dy * cmd->dst->stride + dx];
            *pixel = independent_blend(*pixel, color, opacity);
        }
    }
}

static void test_sprites(void)
{
    enum { W=100, H=52, DST_STRIDE=105, SRC_STRIDE=29, MASK_STRIDE=31 };
    static uint16_t dst[H*DST_STRIDE], expected[H*DST_STRIDE];
    static uint16_t src[20*SRC_STRIDE];
    static uint8_t mask[20*MASK_STRIDE];
    const graphics565_surface_t target = {dst, H*DST_STRIDE, W, H, DST_STRIDE};
    const graphics565_surface_t image = {src, 20*SRC_STRIDE, 27, 20, SRC_STRIDE};
    const graphics565_alpha_t alpha = {mask, 20*MASK_STRIDE, 27, 20, MASK_STRIDE};
    static const struct { int32_t x,y; uint32_t w,h; } viewport[] = {
        {5,8,19,11}, {-3,-2,41,57}, {1,0,98,52}, {93,45,31,21},
        {INT32_MIN,0,UINT32_MAX,4}, {INT32_MAX,INT32_MAX,4,7}, {-200,-200,6,5},
        {0,0,3,2}, {14,-60,UINT32_MAX,UINT32_MAX}
    };
    for (unsigned i=0; i<20U*SRC_STRIDE; ++i)
        src[i] = i%7 == 0 ? 0x07e0U : (uint16_t)(4237U*i);
    for (unsigned i=0; i<20U*MASK_STRIDE; ++i)
        mask[i] = (uint8_t)(39U*i);
    const unsigned modes[] = {0, 19, 32};
    graphics565_context_t ctx = {0};
    uint32_t fence;
    graphics565_command_t cmd = {
        .op=GRAPHICS565_SPRITE, .dst=&target,.src=&image,.src_x=3,.src_y=1,
        .mask_x=2,.mask_y=3,.sprite={.src_width=19,.src_height=11,.key=0x07e0},
    };
    for (unsigned rot=0; rot<=GRAPHICS565_ROTATE_270; ++rot) {
        cmd.sprite.rotation = (graphics565_rotation_t)rot;
        for (unsigned flags=0; flags<8; ++flags) {
            cmd.sprite.flags = flags;
            for (unsigned v=0; v<sizeof(viewport)/sizeof(viewport[0]); ++v) {
                cmd.sprite.x=viewport[v].x;
                cmd.sprite.y=viewport[v].y;
                cmd.sprite.width=viewport[v].w;
                cmd.sprite.height=viewport[v].h;
                for (unsigned m=0; m<2; ++m) {
                    cmd.mask = m ? &alpha : NULL;
                    for (unsigned opacity=0; opacity<sizeof(modes)/sizeof(modes[0]); ++opacity) {
                        cmd.opacity = (uint8_t)modes[opacity];
                        for (unsigned j=0; j<H*DST_STRIDE; ++j)
                            dst[j] = expected[j] = (uint16_t)(j*5837U);
                        sprite_reference(&cmd, expected);
                        assert(!graphics565_submit(&ctx,&cmd,1,GRAPHICS565_V0,NULL,&fence));
                        wait(&ctx,fence);
                        assert(!device_open && !ctx.stats.v0_tiles);
                        assert(ctx.stats.completed_commands==1);
                        assert(!memcmp(dst,expected,sizeof(dst)));
                    }
                }
            }
        }
    }

    const graphics565_command_t clear = {.op=GRAPHICS565_CLEAR, .dst=&target,
                                         .rect={0,0,W,H},.color=0xf800};
    graphics565_command_t list[] = {clear, cmd};
    list[1].sprite.rotation = (graphics565_rotation_t)42;
    assert(graphics565_submit(&ctx,list,2,GRAPHICS565_CPU,NULL,&fence)==GRAPHICS565_INVALID);
    assert(!memcmp(dst,expected,sizeof(dst)));

    cmd=(graphics565_command_t){.op=GRAPHICS565_SPRITE,.src=&target,.dst=&target,
        .opacity=32,.sprite={.x=8,.y=0,.width=5,.height=6,.src_width=5,.src_height=6}};
    sprite_reference(&cmd,expected);
    assert(!graphics565_submit(&ctx,&cmd,1,GRAPHICS565_CPU,NULL,&fence));
    wait(&ctx,fence);
    assert(!memcmp(dst,expected,sizeof(dst)));
    cmd.sprite.x = 3;
    assert(graphics565_submit(&ctx,&cmd,1,GRAPHICS565_CPU,NULL,&fence)==GRAPHICS565_INVALID);
    assert(!memcmp(dst,expected,sizeof(dst)));
}

int main(void)
{
    enum { STRIDE = 105, WIDTH = 100, HEIGHT = 52 };
    static uint16_t dst[STRIDE * HEIGHT], src[STRIDE * HEIGHT], expected[STRIDE * HEIGHT];
    static uint8_t mask[STRIDE * HEIGHT];
    static graphics565_scratch_t scratch;
    for (unsigned i = 0; i < STRIDE * HEIGHT; ++i) {
        src[i] = (uint16_t)(i * 11455U);
        mask[i] = (uint8_t)(i * 73U);
    }
    const graphics565_surface_t target = {dst, STRIDE*HEIGHT, WIDTH, HEIGHT, STRIDE};
    const graphics565_surface_t image = {src, STRIDE*HEIGHT, WIDTH, HEIGHT, STRIDE};
    const graphics565_alpha_t coverage = {mask, STRIDE*HEIGHT, WIDTH, HEIGHT, STRIDE};
    graphics565_command_t list[] = {
        {.op=GRAPHICS565_CLEAR,.dst=&target,.rect={0,0,WIDTH,HEIGHT},.color=0xf81f},
        {.op=GRAPHICS565_BLIT,.dst=&target,.rect={5,2,10,4},.src=&image,.src_x=3,.src_y=3},
        {.op=GRAPHICS565_BLEND,.dst=&target,.rect={1,1,WIDTH-2,HEIGHT-2},
         .src=&image,.src_x=2,.opacity=23,.mask=&coverage,.mask_x=1,.mask_y=1},
        {.op=GRAPHICS565_BLEND,.dst=&target,.rect={10,8,15,9},
         .src=&image,.src_x=10,.src_y=8,.opacity=17},
    };
    memset(expected, 0xce, sizeof(expected));
    for (unsigned y = 0; y < HEIGHT; y++)
        for (unsigned x = 0; x < WIDTH; x++) expected[y*STRIDE+x] = 0xf81f;
    for (unsigned y = 0; y < 4; y++)
        for (unsigned x = 0; x < 10; x++) expected[(y+2)*STRIDE+x+5] = src[(y+3)*STRIDE+x+3];
    for (unsigned y = 1; y < HEIGHT-1; y++) {
        for (unsigned x = 1; x < WIDTH-1; x++) {
            const unsigned alpha = (23U * mask[y*STRIDE+x] + 127U) / 255U;
            expected[y*STRIDE+x] = independent_blend(expected[y*STRIDE+x],
                                                      src[(y-1)*STRIDE+x+1],alpha);
        }
    }
    for (unsigned y = 8; y < 17; y++)
        for (unsigned x = 10; x < 25; x++)
            expected[y*STRIDE+x] = independent_blend(expected[y*STRIDE+x],src[y*STRIDE+x],17);

    graphics565_context_t ctx = {0};
    uint32_t fence = 0;
    memset(dst, 0xce, sizeof(dst));
    list[3].opacity = 33;
    assert(graphics565_submit(&ctx,list,4,GRAPHICS565_CPU,NULL,&fence)==GRAPHICS565_INVALID);
    assert(dst[0] == 0xcece && !fence);
    list[3].opacity = 17;

    for (unsigned route = GRAPHICS565_CPU; route <= GRAPHICS565_V0; ++route) {
        memset(dst, 0xce, sizeof(dst));
        const uint32_t old = fence;
        assert(!graphics565_submit(&ctx,list,4,route,route==GRAPHICS565_V0?&scratch:NULL,&fence));
        assert(!old || graphics565_poll(&ctx,old) == GRAPHICS565_INVALID);
        assert(graphics565_submit(&ctx,list,4,route,&scratch,&fence)==GRAPHICS565_BUSY);
        assert(dst[0] == 0xcece);
        wait(&ctx,fence);
        assert(!memcmp(dst,expected,sizeof(dst)));
        assert(ctx.stats.completed_commands==4);
        assert(ctx.stats.v0_tiles==(route==GRAPHICS565_V0?3U:0U));
        assert(!graphics565_poll(&ctx,fence));
    }

    memset(dst, 0xce, sizeof(dst));
    state = IMAGE_ACCEL_UNAVAILABLE;
    assert(!graphics565_submit(&ctx,list,4,GRAPHICS565_V0,&scratch,&fence));
    assert(graphics565_poll(&ctx,fence)==GRAPHICS565_UNAVAILABLE);
    assert(dst[0]==0xcece && !device_open);
    state = 0;
    assert(!graphics565_submit(&ctx,list+2,1,GRAPHICS565_V0,&scratch,&fence));
    assert(graphics565_poll(&ctx,fence)==GRAPHICS565_PENDING && outstanding);
    assert(graphics565_discard(&ctx,fence)==GRAPHICS565_OK);
    assert(graphics565_poll(&ctx,fence)==GRAPHICS565_CANCELLED && !outstanding && !device_open);
    assert(dst[STRIDE+1]==0xcece);

    static uint16_t wide[3][5020], wide_expected[3][5020];
    for (unsigned i = 0; i < 3; i++)
        for (unsigned j = 0; j < 5020; j++)
            wide[i][j] = (uint16_t)(1143*i+j);
    memcpy(wide_expected,wide,sizeof(wide));
    memmove(wide_expected[2]+10,wide_expected[1]+2,5000*sizeof(uint16_t));
    memmove(wide_expected[1]+10,wide_expected[0]+2,5000*sizeof(uint16_t));
    memmove(wide_expected[0]+10,wide_expected[0]+2,5000*sizeof(uint16_t));
    const graphics565_surface_t large={&wide[0][0],3*5020,5020,3,5020};
    const graphics565_command_t overlap[] = {
        {.op=GRAPHICS565_BLIT, .dst=&large, .rect={10,1,5000,2}, .src=&large, .src_x=2},
        {.op=GRAPHICS565_BLIT, .dst=&large, .rect={10,0,5000,1}, .src=&large, .src_x=2},
    };
    assert(!graphics565_submit(&ctx,overlap,2,GRAPHICS565_CPU,NULL,&fence));
    wait(&ctx,fence);
    assert(!memcmp(wide,wide_expected,sizeof(wide)));
    test_dimming();
    test_sprites();
    puts("PASS batch, CPU/V0 blends, overlapping blit, fence, discard, clipped/rotated/keyed sprites");
    return 0;
}
