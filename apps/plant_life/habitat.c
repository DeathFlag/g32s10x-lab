#include "habitat.h"
#include "plant_sim.h"
#include "life_aie.h"
#if defined(GARDEN_IMAGE_ACCEL)
#include "garden_board.h"
#include "image_accel.h"
#include <inttypes.h>
#include <stdio.h>
#endif
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

enum {
    PIXELS=HABITAT_W*HABITAT_H,
    VESSEL_ROW=HABITAT_H/2,
    VESSEL_OFFSET=VESSEL_ROW*HABITAT_W,
    VESSEL_PIXELS=PIXELS-VESSEL_OFFSET
};
#define PI 3.14159265358979323846f

typedef struct { float x, y, z; } point3;
typedef struct { float x, y, z, light; } vertex;
typedef struct { unsigned r, g, b; } color;
/* Raster colors are kept intact so that coverage can be refreshed locally. */
static uint16_t base[PIXELS], baked[PIXELS], depth[PIXELS];
/* Keep the raster and mask starts independent of the display port's BSS. */
_Alignas(64) static uint16_t canvas[PIXELS];
enum { LIGHT_STEP=20, LIGHT_LEVELS=6 };
static uint16_t room[LIGHT_LEVELS][PIXELS], room_fallback[PIXELS];
static uint16_t *glass=room[0];
static uint16_t enclosure_room[LIGHT_LEVELS][PIXELS], enclosure_fallback[PIXELS];
static uint8_t front_glass[PIXELS], projected_glass[PIXELS];
static uint16_t projected_room[PIXELS];
static const uint8_t *visible_glass=front_glass;
static unsigned projected_zoom,projected_light=UINT16_MAX;
enum { GLASS_SPANS=6 };
static unsigned enclosure_ready;
static int was_garden;
static unsigned room_ready;
_Alignas(64) static uint8_t occlusion[HABITAT_FIELD_W*HABITAT_FIELD_H];
static uint16_t vessel_color[VESSEL_PIXELS], vessel_depth[VESSEL_PIXELS];
static uint8_t soil_surface[VESSEL_PIXELS];
static unsigned vessel_light=UINT16_MAX, vessel_zoom;
static unsigned glass_light=UINT16_MAX;
static int previous_palette=-1;
static unsigned surface_light=100;
static float yaw_sin, yaw_cos, yaw_radians;
typedef struct { uint16_t low, high; uint8_t fraction; } sample_t;
typedef struct { uint16_t first, last; } span_t;  /* Right edge is exclusive. */
static span_t previous_spans[HABITAT_FIELD_H];
enum { SHOWCASE_PATTERN_GRID=128 };
static uint8_t pattern_rows[SHOWCASE_PATTERN_GRID][HABITAT_FIELD_W];
static span_t pattern_bounds[SHOWCASE_PATTERN_GRID];
static int pattern_rows_ready, presented_baked;
static span_t glass_spans[HABITAT_H][GLASS_SPANS];
static span_t projected_spans[HABITAT_H][GLASS_SPANS];
static const span_t (*visible_spans)[GLASS_SPANS]=glass_spans;
static uint16_t glass_reflections[4];
static habitat_rect_t previous_shape, current_shape, vessel_shape, pending_bake, presented_damage;
static const habitat_rect_t entire_habitat={0,0,HABITAT_W,HABITAT_H};
static int tracking_shape, static_ready, was_root, previous_overlay, previous_root;
static unsigned static_zoom;
/* Store the horizontal sample as a Q5 index. The last tap is clamped
 * once per row so every pixel can use two adjacent samples. */
_Static_assert(LIFE_MAX_GRID <= 2048, "Q5 index must fit uint16_t");
static uint16_t map_x[HABITAT_FIELD_W];
static sample_t map_y[HABITAT_FIELD_H];
static unsigned mapped_grid;
static float camera_scale=1.0f, camera_center=268.0f;
static unsigned visible_canopy, visible_crop, visible_stage, uptake_extent, waterlog_at;
static int ecosystem_view;
static uint32_t glow[96];
static uint8_t glow_alpha[96];

static unsigned clip_u(unsigned n,unsigned max){return n>max?max:n;}
static int clip_i(int n,int lo,int hi){return n<lo?lo:n>hi?hi:n;}
static int rect_empty(habitat_rect_t r)
{
    return r.left>=r.right || r.top>=r.bottom;
}

static void include_rect(habitat_rect_t *bounds,habitat_rect_t r)
{
    if(rect_empty(r))return;
    if(rect_empty(*bounds)){
        *bounds=r;
        return;
    }
    if(r.left<bounds->left)bounds->left=r.left;
    if(r.right>bounds->right)bounds->right=r.right;
    if(r.top<bounds->top)bounds->top=r.top;
    if(r.bottom>bounds->bottom)bounds->bottom=r.bottom;
}

static void copy_rect(uint16_t *dest,const uint16_t *source,habitat_rect_t r)
{
    if(rect_empty(r))return;
    if(r.left==0 && r.right==HABITAT_W){
        const size_t first=(size_t)r.top*HABITAT_W;
        memcpy(dest+first,source+first,(size_t)(r.bottom-r.top)*HABITAT_W*sizeof(*dest));
        return;
    }
    for(int y=r.top;y<r.bottom;y++){
        const unsigned at=(unsigned)y*HABITAT_W+r.left;
        memcpy(dest+at,source+at,(size_t)(r.right-r.left)*sizeof(*dest));
    }
}

static uint16_t rgb(unsigned r,unsigned g,unsigned b)
{
    return (uint16_t)(((r&248U)<<8)|((g&252U)<<3)|(b>>3));
}

static uint16_t mix(uint16_t a,uint16_t b,unsigned strength)
{
    const unsigned remaining=32U-strength;
    unsigned red_blue=((a&0xf81fU)*remaining+(b&0xf81fU)*strength)>>5;
    unsigned green=((a&0x07e0U)*remaining+(b&0x07e0U)*strength)>>5;
    return (uint16_t)((red_blue&0xf81fU)|(green&0x07e0U));
}

static sample_t sample_at(unsigned i,unsigned origin,unsigned size)
{
    int center=(int)(((2U*i+1U)*origin*16U)/size)-16;
    unsigned position=(unsigned)clip_i(center,0,((int)origin-1)*32);
    unsigned low=position>>5;
    return (sample_t){(uint16_t)low,(uint16_t)clip_u(low+1U,origin-1U),(uint8_t)(position&31U)};
}

static unsigned interpolate(unsigned a,unsigned b,unsigned t)
{
    const int level=(int)(a*32U+16U)+((int)b-(int)a)*(int)t;
    return (unsigned)level>>5;
}

static unsigned hash_at(unsigned x,unsigned y)
{
    unsigned h=x*1973U+y*9277U+8919U;
    h=(h^(h>>13))*1274126177U;
    return h^(h>>16);
}

static vertex project(point3 p,float shade)
{
    const float x=p.x*yaw_cos-p.z*yaw_sin;
    const float z=p.x*yaw_sin+p.z*yaw_cos;
    const float d=0.943f*z+0.333f*p.y;
    const float zoom=126.0f/(1.13f-0.19f*d);
    return (vertex){220.0f+x*zoom*camera_scale,camera_center+(65.0f+(-0.943f*p.y+0.333f*z)*zoom)*camera_scale,d,shade};
}

static float edge(vertex a,vertex b,float x,float y)
{
    return (b.x-a.x)*(y-a.y)-(b.y-a.y)*(x-a.x);
}

/* First pixel whose center lies at or beyond an edge. */
static int pixel_edge(float position,int extent)
{
    position-=0.5f;
    if(position<=0.0f)return 0;
    if(position>=extent)return extent;
    const int integral=(int)position;
    return integral+(position>(float)integral);
}

#define SHADE_CACHE_SIZE 16U

static const uint16_t (*shade_palette(color tint))[2]
{
    typedef struct {
        unsigned key, light;
        uint16_t colors[64][2];
    } palette_t;
    static palette_t cache[SHADE_CACHE_SIZE];
    static palette_t *last;
    static unsigned cursor;
    const unsigned key=(tint.r<<16)|(tint.g<<8)|tint.b;
    if(last && last->key==key && last->light==surface_light)return last->colors;
    for(unsigned i=0;i<SHADE_CACHE_SIZE;i++){
        if(cache[i].key==key && cache[i].light==surface_light){
            last=&cache[i];
            return last->colors;
        }
    }
    last=&cache[cursor];
    cursor=(cursor+1U)%SHADE_CACHE_SIZE;
    last->key=key;
    last->light=surface_light;
    const unsigned warm=63U+surface_light*37U/100U;
    const unsigned green=73U+surface_light*27U/100U;
    const unsigned cool=90U+surface_light*10U/100U;
    for(unsigned i=0;i<64;i++){
        const unsigned light=i*4U+12U;
        const unsigned r=tint.r*light*warm/19200U;
        const unsigned g=tint.g*light*green/19200U;
        const unsigned b=tint.b*light*cool/19500U;
        for(unsigned d=0;d<2;d++){
            last->colors[i][d]=rgb(clip_u(r+d*3U,255),clip_u(g+d,255),clip_u(b+d*3U,255));
        }
    }
    return last->colors;
}

static void raster_triangle(vertex a,vertex b,vertex c,const uint16_t shades[64][2])
{
    const float area=edge(a,b,c.x,c.y);
    if(fabsf(area)<0.1f)return;
    if(a.y>b.y){vertex tmp=a;a=b;b=tmp;}
    if(b.y>c.y){vertex tmp=b;b=c;c=tmp;}
    if(a.y>b.y){vertex tmp=a;a=b;b=tmp;}

    const int top=pixel_edge(a.y,HABITAT_H);
    const int split=pixel_edge(b.y,HABITAT_H);
    const int bottom=pixel_edge(c.y,HABITAT_H);
    if(top==bottom)return;
    if(tracking_shape){
        const float ab_min=a.x<b.x?a.x:b.x, ab_max=a.x>b.x?a.x:b.x;
        const int left=pixel_edge(ab_min<c.x?ab_min:c.x,HABITAT_W);
        const int right=pixel_edge(ab_max>c.x?ab_max:c.x,HABITAT_W);
        include_rect(&current_shape,(habitat_rect_t){left,top,right,bottom});
    }

    const float inv=1.0f/edge(a,b,c.x,c.y);
    const float za=(a.z-c.z)*9000.0f, zb=(b.z-c.z)*9000.0f, zc=(c.z+3.0f)*9000.0f;
    const float la=(a.light-c.light)*47.0f, lb=(b.light-c.light)*47.0f, lc=c.light*47.0f;
    const int dz=(int)((za*(b.y-c.y)+zb*(c.y-a.y))*inv*256.0f);
    const int dl=(int)((la*(b.y-c.y)+lb*(c.y-a.y))*inv*4096.0f);
    const float long_slope=(c.x-a.x)/(c.y-a.y);
    const float upper_slope=top<split?(b.x-a.x)/(b.y-a.y):0.0f;
    const float lower_slope=split<bottom?(c.x-b.x)/(c.y-b.y):0.0f;

    for(int y=top;y<bottom;y++){
        const float yc=y+0.5f;
        const float x0=a.x+(yc-a.y)*long_slope;
        const float x1=y<split?a.x+(yc-a.y)*upper_slope:b.x+(yc-b.y)*lower_slope;
        const int left=pixel_edge(x0<x1?x0:x1,HABITAT_W);
        const int right=pixel_edge(x0<x1?x1:x0,HABITAT_W);
        if(left>=right)continue;
        const float w0=edge(b,c,left+0.5f,yc)*inv;
        const float w1=edge(c,a,left+0.5f,yc)*inv;
        int z_value=(int)((za*w0+zb*w1+zc)*256.0f);
        int light_value=(int)((la*w0+lb*w1+lc)*4096.0f);
        unsigned at=(unsigned)y*HABITAT_W+(unsigned)left;
        for(int x=left;x<right;x++,at++,z_value+=dz,light_value+=dl){
            const unsigned z=(unsigned)clip_i(z_value>>8,1,65535);
            if(z<=depth[at])continue;
            const unsigned light=(unsigned)clip_i(light_value>>12,0,63);
            depth[at]=(uint16_t)z;
            base[at]=shades[light][(x^y)&1];
        }
    }
}

static void triangle(vertex a,vertex b,vertex c,color tint)
{
    raster_triangle(a,b,c,shade_palette(tint));
}

static void raster_quad(vertex a,vertex b,vertex c,vertex d,const uint16_t shades[64][2])
{
    raster_triangle(a,b,c,shades);
    raster_triangle(a,c,d,shades);
}

static void quad(vertex a,vertex b,vertex c,vertex d,color tint)
{
    raster_quad(a,b,c,d,shade_palette(tint));
}

static void plot(uint16_t *dest,int x,int y,uint16_t value,unsigned opacity)
{
    if((unsigned)x>=HABITAT_W || (unsigned)y>=HABITAT_H)return;
    unsigned at=(unsigned)y*HABITAT_W+(unsigned)x;
    dest[at]=mix(dest[at],value,opacity);
}

static void line(uint16_t *dest,int x,int y,int x1,int y1,uint16_t value,unsigned opacity)
{
    int dx=abs(x1-x), sx=x<x1?1:-1;
    int dy=-abs(y1-y), sy=y<y1?1:-1;
    int error=dx+dy;
    for(;;){
        plot(dest,x,y,value,opacity);
        if(x==x1 && y==y1)break;
        int twice=2*error;
        if(twice>=dy){error+=dy;x+=sx;}
        if(twice<=dx){error+=dx;y+=sy;}
    }
}

static point3 circle(float r,float y,float angle)
{
    return (point3){r*cosf(angle),y,r*sinf(angle)};
}

enum { RIM_SEGMENTS=56, CLAY_STREAKS=256, SOIL_GRAINS=1200, SOIL_CHUNKS=60 };
static point3 soil_grain[SOIL_GRAINS],soil_chunk[SOIL_CHUNKS];
static int8_t clay_streak[CLAY_STREAKS];
enum { SOIL_TEX_SIZE=128, SOIL_TEX_MASK=SOIL_TEX_SIZE-1 };
static uint8_t soil_texture[SOIL_TEX_SIZE][SOIL_TEX_SIZE];
static uint16_t soil_tints[32][64];
enum { CONTACT_SHADOW_ROWS=66 };
static span_t vessel_core[HABITAT_H-VESSEL_ROW];
typedef struct { span_t span; float x,z,dx; uint8_t solid; } soil_row_t;
static soil_row_t soil_rows[HABITAT_H-VESSEL_ROW];
static float rim_x[RIM_SEGMENTS+1],rim_z[RIM_SEGMENTS+1];

static unsigned soil_noise(unsigned x,unsigned y,unsigned cell)
{
    const unsigned u=x/cell,v=y/cell,a=x%cell,b=y%cell;
    const unsigned top=(hash_at(u,v)&31U)*(cell-a)+(hash_at(u+1U,v)&31U)*a;
    const unsigned bottom=(hash_at(u,v+1U)&31U)*(cell-a)+(hash_at(u+1U,v+1U)&31U)*a;
    return (top*(cell-b)+bottom*b)/(cell*cell);
}

static void prepare_soil_texture(void)
{
    for(unsigned y=0;y<SOIL_TEX_SIZE;y++){
        for(unsigned x=0;x<SOIL_TEX_SIZE;x++){
            const unsigned grain=hash_at(x,y);
            unsigned shade=2U+soil_noise(x,y,16)/3U+soil_noise(x,y,4)/4U+(grain&3U);
            if((grain&63U)==19U)shade+=10U;
            if((grain&127U)==94U)shade+=19U;
            soil_texture[y][x]=(uint8_t)shade;
        }
    }
    /* Mixed-in fragments stay at fixed coordinates in the pot. */
    for(unsigned chip=0;chip<23;chip++){
        const unsigned h=hash_at(chip,132);
        const int cx=17+(int)(h%94U),cy=17+(int)((h>>9)%94U);
        const int rx=1+(int)((h>>18)%3U),ry=1+(int)((h>>21)%2U);
        for(int dy=-ry;dy<=ry;dy++){
            for(int dx=-rx;dx<=rx;dx++){
                if(dx*dx*ry*ry+dy*dy*rx*rx>rx*rx*ry*ry)continue;
                const unsigned light=dy==-ry?47U:dy==ry?9U:26U+(h>>26)%16U;
                soil_texture[cy+dy][cx+dx]=(uint8_t)(light-(unsigned)(dx+rx));
            }
        }
    }
    for(unsigned level=0;level<32;level++){
        for(unsigned shade=0;shade<64;shade++){
            soil_tints[level][shade]=rgb(clip_u(12U+level*4U+shade*2U,255),
                                         clip_u(8U+level*3U+shade*3U/2U,255),
                                         clip_u(6U+level*2U+shade,255));
        }
    }
}

static void prepare_rim(void)
{
    for(unsigned i=0;i<=RIM_SEGMENTS;i++){
        const float angle=2*PI*(i%RIM_SEGMENTS)/RIM_SEGMENTS;
        rim_x[i]=cosf(angle);
        rim_z[i]=sinf(angle);
    }
    for(unsigned i=0;i<CLAY_STREAKS;i++){
        const float u=(float)i/CLAY_STREAKS;
        clay_streak[i]=(int8_t)(2.1f*sinf(u*48.0f)+1.4f*sinf(u*103.0f)+
                                3.0f*sinf(u*12.0f-18.0f*(PI/180.0f)));
    }
    for(unsigned i=0;i<SOIL_GRAINS;i++){
        const unsigned h=hash_at(i,106);
        const float angle=(h&2047U)*2*PI/2048.0f;
        const float radius=sqrtf(((h>>11)&1023U)/1024.0f)*1.01f;
        soil_grain[i]=circle(radius,-0.219f,angle);
    }
    for(unsigned i=0;i<SOIL_CHUNKS;i++){
        const unsigned h=hash_at(i,13);
        const float angle=(float)((h>>10)&1023U)*2*PI/1024.0f;
        const float radius=sqrtf((h&1023U)/1024.0f)*0.98f;
        soil_chunk[i]=circle(radius,-0.212f,angle);
    }
}

static vertex rim_point(unsigned i,float r,float y,float light)
{
    return project((point3){rim_x[i]*r,y,rim_z[i]*r},light);
}

static float glaze(unsigned i,float polish)
{
    const float nx=rim_x[i]*yaw_cos-rim_z[i]*yaw_sin;
    const float nz=rim_x[i]*yaw_sin+rim_z[i]*yaw_cos;
    const float lit=fmaxf(0.0f,-0.70f*nx+0.71f*nz);
    const float reflected=fmaxf(0.0f,0.86f*nx+0.51f*nz);
    const float sharp=lit*lit*lit;
    return 0.40f+polish*(0.60f*lit+0.34f*sharp*sharp+0.28f*reflected*reflected);
}

static void ring(float lower,float upper,float y0,float y1,color tint,float polish,float low,float high)
{
    const float first=glaze(0,polish);
    vertex a=rim_point(0,lower,y0,first*low);
    vertex d=rim_point(0,upper,y1,first*high);
    for(unsigned i=1;i<=RIM_SEGMENTS;i++){
        const float light=glaze(i,polish);
        const vertex b=rim_point(i,lower,y0,light*low);
        const vertex c=rim_point(i,upper,y1,light*high);
        quad(a,b,c,d,tint);
        a=b;
        d=c;
    }
}

static void surface_mark(vertex p,uint16_t value,unsigned opacity)
{
    if(p.x<=0 || p.x>=HABITAT_W || p.y<=0 || p.y>=HABITAT_H)return;
    const unsigned x=(unsigned)p.x,y=(unsigned)p.y;
    const unsigned at=y*HABITAT_W+x;
    if((p.z+3.0f)*9000.0f+12.0f>=depth[at]){
        base[at]=mix(base[at],value,opacity);
        if(tracking_shape)
            include_rect(&current_shape,(habitat_rect_t){(int)x,(int)y,(int)x+1,(int)y+1});
    }
}

static void glaze_texture(void)
{
    /* The footprint is projected from the same mesh. The lower bound excludes
     * the soil and deliberately follows the top roll of the opening. */
    const vertex lip=project((point3){0,-0.21f,1.17f},1);
    const vertex foot=project((point3){0,-0.91f,0.71f},1);
    const vertex axis=project((point3){0,-0.56f,0},1);
    const int left=clip_i((int)(axis.x-144*camera_scale),0,HABITAT_W);
    const int right=clip_i((int)(axis.x+144*camera_scale),left,HABITAT_W);
    const int top=clip_i((int)lip.y-18,0,HABITAT_H);
    const int bottom=clip_i((int)foot.y+3,top,HABITAT_H);
    int glaze[HABITAT_W];
    for(int x=left;x<right;x++)
        glaze[x]=clay_streak[(x-left)*CLAY_STREAKS/(right-left)];
    for(int y=top;y<bottom;y++){
        for(int x=left;x<right;x++){
            const unsigned at=(unsigned)y*HABITAT_W+(unsigned)x;
            if(!depth[at])continue;
            const uint16_t c=base[at];
            if(((c>>5)&63U)<(c>>11)+6U)continue;
            const int patina=glaze[x];
            const unsigned speck=hash_at((unsigned)x,(unsigned)y);
            uint16_t px=c;
            if(patina>1)px=mix(px,rgb(127,151,103),(unsigned)patina);
            if(patina<0)px=mix(px,rgb(35,67,60),(unsigned)(-patina)/2U);
            if((speck&127U)<3U)px=mix(px,rgb(145,147,93),7U);
            if((speck&63U)==13U)px=mix(px,rgb(26,50,45),6U);
            const int hx=(x-(left+right)/2)+(right-left)/4;
            const int hy=y-top-(bottom-top)/3;
            const int white=12-(hx*hx/9+hy*hy*2)/32;
            if(white>0)px=mix(px,rgb(170,180,145),(unsigned)white);
            const int reflected=7-abs(x-(left+right)/2-(right-left)/5)/8;
            if(reflected>0)px=mix(px,rgb(71,139,130),(unsigned)reflected);
            base[at]=px;
        }
    }
}

static void vessel(int garden)
{
    /* Build the glaze across the shared vertices of the bowl profile. */
    static const struct { float radius,y,light; } bowl[]={
        {0.77f,-0.90f,0.49f},{0.85f,-0.79f,0.63f},{0.95f,-0.65f,0.79f},
        {1.05f,-0.46f,0.94f},{1.13f,-0.25f,1.00f},{1.17f,-0.20f,1.09f}
    };
    const color celadon={58,123,107};
    ring(0.70f,0.77f,-0.96f,-0.90f,(color){125,102,78},0.68f,1.0f,1.19f);
    for(unsigned section=0;section+1<sizeof(bowl)/sizeof(*bowl);section++){
        const unsigned upper=section+1;
        ring(bowl[section].radius,bowl[upper].radius,bowl[section].y,bowl[upper].y,
             celadon,0.88f,bowl[section].light,bowl[upper].light);
    }
    ring(1.17f,1.18f,-0.20f,-0.17f,(color){107,176,139},0.68f,1.0f,1.18f);
    ring(1.18f,1.14f,-0.17f,-0.13f,(color){173,200,140},0.63f,1.0f,1.31f);
    ring(1.14f,1.04f,-0.13f,-0.18f,(color){83,136,110},0.60f,1.0f,0.78f);
    ring(1.04f,1.02f,-0.18f,-0.23f,(color){45,76,64},0.52f,1.0f,0.74f);

    glaze_texture();
    memcpy(vessel_depth,depth+VESSEL_OFFSET,sizeof(vessel_depth));
    const vertex center=project((point3){0,-0.222f,0},0.91f);
    for(unsigned i=0;i<RIM_SEGMENTS;i++){
        const float l0=0.59f+0.26f*rim_x[i];
        const float l1=0.59f+0.26f*rim_x[i+1];
        triangle(center,rim_point(i,1.026f,-0.223f,l0),rim_point(i+1,1.026f,-0.223f,l1),
                 (color){89,65,47});
    }
    const float plane=-0.2225f;
    const float projection=1.13f-0.19f*0.333f*plane;
    for(unsigned row=0;row<HABITAT_H-VESSEL_ROW;row++){
        span_t span={HABITAT_W,0};
        unsigned filled=0;
        const unsigned start=row*HABITAT_W;
        for(unsigned x=0;x<HABITAT_W;x++){
            const unsigned i=start+x;
            soil_surface[i]=(uint8_t)(vessel_depth[i]!=depth[i+VESSEL_OFFSET]);
            if(soil_surface[i]){
                filled++;
                if(x<span.first)span.first=(uint16_t)x;
                span.last=(uint16_t)(x+1U);
            }
        }
        if(filled && garden){
            const unsigned y=row+VESSEL_ROW;
            const float q=((float)y+0.5f-camera_center)/camera_scale-65.0f;
            const float z=(q*projection+126.0f*0.943f*plane)/(126.0f*0.333f+q*0.19f*0.943f);
            const float dx=(projection-0.19f*0.943f*z)/(126.0f*camera_scale);
            const float x=((float)span.first+0.5f-220.0f)*dx;
            soil_rows[row]=(soil_row_t){span,x,z,dx,filled==(unsigned)(span.last-span.first)};
        }else{
            soil_rows[row]=(soil_row_t){.span={0,0}};
        }
    }
    if(garden)return;
    for(unsigned i=0;i<SOIL_GRAINS;i++){
        vertex p=project(soil_grain[i],1);
        const unsigned fleck=hash_at(i,106)>>21;
        uint16_t tint=rgb(149+(fleck&31U),108+(fleck&15U),76);
        if((i&7U)==0)tint=rgb(103,112,57);
        if((i&3U)==1)tint=rgb(27,24,18);
        surface_mark(p,tint,6U+(fleck%18U));
        if((i&7U)==0){
            p.x+=1.0f;
            p.y+=1.0f;
            surface_mark(p,rgb(25,24,18),13);
        }
    }
    for(unsigned i=0;i<SOIL_CHUNKS;i++){
        const unsigned h=hash_at(i,13);
        vertex p=project(soil_chunk[i],0.85f);
        const unsigned n=2U+(h>>24)%4U;
        for(unsigned j=0;j<n;j++){
            const unsigned q=hash_at(h,j);
            vertex mark=p;
            mark.x+=(int)(q%4U)-2;
            mark.y+=(int)((q>>4)%3U)-1;
            surface_mark(mark,j==0?rgb(166,155,105):rgb(117,100,63),10U+q%13U);
        }
    }
}

static void prepare_vessel_core(void)
{
    span_t occupied[HABITAT_H-VESSEL_ROW];
    for(int y=CONTACT_SHADOW_ROWS-1;y<HABITAT_H-VESSEL_ROW;y++){
        const uint16_t *row=vessel_depth+y*HABITAT_W;
        span_t widest={0,0};
        int x=0;
        while(x<HABITAT_W){
            while(x<HABITAT_W && !row[x])x++;
            const int first=x;
            while(x<HABITAT_W && row[x])x++;
            if(x-first>widest.last-widest.first)
                widest=(span_t){(uint16_t)first,(uint16_t)x};
        }
        occupied[y]=widest;
    }
    for(int y=CONTACT_SHADOW_ROWS;y<HABITAT_H-VESSEL_ROW-1;y++){
        const span_t middle=occupied[y], above=occupied[y-1], below=occupied[y+1];
        int left=clip_i(middle.first+1,above.first,HABITAT_W);
        if(left<below.first)left=below.first;
        int right=clip_i((int)middle.last-1,0,above.last);
        if(right>below.last)right=below.last;
        vessel_core[y]=right>left?(span_t){(uint16_t)left,(uint16_t)right}:(span_t){0,0};
    }
}

static void draw_vessel(unsigned zoom,int garden)
{
    if(vessel_light==glass_light && vessel_zoom==zoom && was_garden==garden){
        memcpy(base+VESSEL_OFFSET,vessel_color,sizeof(vessel_color));
        memcpy(depth+VESSEL_OFFSET,vessel_depth,sizeof(vessel_depth));
        return;
    }
    /* The circular vessel and its room lighting stay fixed while the plant
     * turns. The nearer view has its own projection and is rasterized anew. */
    const float angle=yaw_radians,sine=yaw_sin,cosine=yaw_cos;
    yaw_radians=-18.0f*(PI/180.0f);
    yaw_sin=-0.309017f;
    yaw_cos=0.951057f;
    current_shape=(habitat_rect_t){0};
    tracking_shape=1;
    vessel(garden);
    tracking_shape=0;
    vessel_shape=current_shape;
    yaw_radians=angle;
    yaw_sin=sine;
    yaw_cos=cosine;
    for(unsigned i=0;i<VESSEL_OFFSET;i++){
        if(depth[i]){
            vessel_light=UINT16_MAX;
            return;
        }
    }
    vessel_light=glass_light;
    vessel_zoom=zoom;
    memcpy(vessel_color,base+VESSEL_OFFSET,sizeof(vessel_color));
    memcpy(vessel_depth,depth+VESSEL_OFFSET,sizeof(vessel_depth));
    prepare_vessel_core();
}

static inline void sample_soil_row(unsigned at,unsigned count,int u,int v,int du,int dv,int solid)
{
    const unsigned end=at+count;
    for(;at<end;at++,u+=du,v+=dv){
        const unsigned local=at-VESSEL_OFFSET;
        if(!solid && !soil_surface[local])continue;
        const unsigned grain=soil_texture[(unsigned)(v>>16)&SOIL_TEX_MASK]
                                         [(unsigned)(u>>16)&SOIL_TEX_MASK];
        base[at]=soil_tints[vessel_color[local]>>11][grain];
    }
}

static void rotate_soil(void)
{
    const float texture_scale=58.0f*65536.0f;
    const float center=64.0f*65536.0f;
    for(unsigned y=VESSEL_ROW;y<HABITAT_H;y++){
        const soil_row_t *row=&soil_rows[y-VESSEL_ROW];
        const span_t span=row->span;
        if(span.first>=span.last)continue;
        const int du=(int)(row->dx*yaw_cos*texture_scale);
        const int dv=(int)(-row->dx*yaw_sin*texture_scale);
        const int u=(int)(center+(row->x*yaw_cos+row->z*yaw_sin)*texture_scale);
        const int v=(int)(center+(row->z*yaw_cos-row->x*yaw_sin)*texture_scale);
        const unsigned at=y*HABITAT_W+span.first;
        const unsigned count=span.last-span.first;
        if(row->solid)sample_soil_row(at,count,u,v,du,dv,1);
        else sample_soil_row(at,count,u,v,du,dv,0);
        include_rect(&current_shape,(habitat_rect_t){span.first,(int)y,span.last,(int)y+1});
    }
}

typedef struct { int x,y,rx,ry; unsigned strength; } soil_shadow_t;
static soil_shadow_t shadows[64];
static unsigned shadow_count;
static int capture_soil_shadows;

static void queue_soil_shadow(point3 point,float extent,unsigned opacity)
{
    if(!capture_soil_shadows || shadow_count==sizeof(shadows)/sizeof(*shadows))return;
    const float height=fmaxf(0.0f,point.y+0.22f);
    /* Project the same warm key light onto the fixed soil plane. */
    point.x+=height*(0.30f*yaw_cos-0.20f*yaw_sin);
    point.z+=height*(0.30f*yaw_sin+0.20f*yaw_cos);
    point.y=-0.221f;
    const vertex p=project(point,0);
    const int rx=clip_i((int)((9.0f+extent*34.0f+height*2.0f)*camera_scale),5,43);
    const int ry=clip_i((int)(rx*0.42f),3,19);
    shadows[shadow_count++]=(soil_shadow_t){
        (int)(p.x+0.5f),(int)(p.y+0.5f),rx,ry,opacity
    };
}

static void apply_soil_shadows(void)
{
    const unsigned night=100U-surface_light;
    const uint16_t tint=rgb(22-night/20U,24-night/22U,20-night/28U);
    for(unsigned i=0;i<shadow_count;i++){
        const soil_shadow_t *stamp=&shadows[i];
        const int start=clip_i(stamp->x-stamp->rx,0,HABITAT_W);
        const int stop=clip_i(stamp->x+stamp->rx+1,start,HABITAT_W);
        const int top=clip_i(stamp->y-stamp->ry,VESSEL_ROW,HABITAT_H);
        const int bottom=clip_i(stamp->y+stamp->ry+1,top,HABITAT_H);
        const int xx_scale=256/(stamp->rx*stamp->rx/16+1);
        const int yy_scale=256/(stamp->ry*stamp->ry/16+1);
        const unsigned opacity=stamp->strength*(surface_light+160U)/260U;
        if(!opacity)continue;
        const unsigned threshold=(unsigned)sqrtf(65536.0f/opacity);
        const unsigned min_fade=threshold+(threshold*threshold*opacity<65536U);
        include_rect(&current_shape,(habitat_rect_t){start,top,stop,bottom});
        for(int y=top;y<bottom;y++){
            const int dy=y-stamp->y;
            const int vertical=dy*dy*yy_scale>>4;
            const int remaining=256-(int)min_fade-vertical;
            if(remaining<0)continue;
            const int extent=(int)sqrtf((float)((16*(remaining+1)-1)/xx_scale));
            const int first=clip_i(stamp->x-extent,start,stop);
            const int last=clip_i(stamp->x+extent+1,first,stop);
            const unsigned row=(unsigned)y*HABITAT_W;
            for(int x=first;x<last;x++){
                const unsigned at=row+(unsigned)x;
                const unsigned local=at-VESSEL_OFFSET;
                if(!soil_surface[local] || depth[at]!=vessel_depth[local])continue;
                const int dx=x-stamp->x;
                const int distance=vertical+(dx*dx*xx_scale>>4);
                const unsigned fade=256U-(unsigned)distance;
                const unsigned alpha=(fade*fade*opacity)>>16;
                base[at]=mix(base[at],tint,alpha);
            }
        }
    }
}

typedef struct {
    float x, z, inv_length, key_length, key_width, sheen_length, sheen_width;
    float gloss, transmission;
} leaf_light_t;

static vertex leaf_vertex(point3 root,const leaf_light_t *light,float width,float arch,float rise,
                          float portion,float side,float bend,float inv_width,
                          float along,float arch_slope,float pigment)
{
    const float u=width*side;
    const float side_square=side*side;
    const float cup=-bend*side_square+0.048f*side;
    point3 p={root.x+light->x*portion-light->z*u,root.y+rise+arch*(1.0f+cup),
              root.z+light->z*portion+light->x*u};
    /* Light the curved blade with its surface slope in leaf coordinates. */
    const float forward=-(along+arch_slope*(1.0f+cup))*light->inv_length;
    const float across=(2.0f*bend*side-0.048f)*arch*inv_width;
    const float norm=1.0f/sqrtf(1.0f+forward*forward+across*across);
    const float diffuse=(0.76f+light->key_length*forward+light->key_width*across)*norm;
    const float sheen=fmaxf(0.0f,(0.80f+light->sheen_length*forward+light->sheen_width*across)*norm);
    const float highlight=sheen*sheen;
    const float transmitted=fmaxf(0.0f,0.72f-diffuse)*light->transmission*side_square;
    const float lighting=0.16f+0.72f*fmaxf(0.0f,diffuse)+light->gloss*highlight*highlight+transmitted;
    return project(p,lighting+pigment);
}

static void leaf_vein(vertex a,vertex b,uint16_t tint,unsigned opacity)
{
    /* Veins obey the same depth buffer as the leaf mesh. */
    const float dx=b.x-a.x,dy=b.y-a.y;
    const int pixels=(int)(fmaxf(fabsf(dx),fabsf(dy))+0.5f);
    if(!pixels)return;
    const float inv=1.0f/pixels;
    const float sx=dx*inv,sy=dy*inv,sz=(b.z-a.z)*inv;
    a.z+=0.005f;
    for(int i=0;i<=pixels;i++){
        surface_mark(a,tint,opacity);
        a.x+=sx;
        a.y+=sy;
        a.z+=sz;
    }
}

enum { LEAF_ROWS=14, LEAF_COLS=5, STEM_SIDES=8 };
static const float leaf_sides[LEAF_COLS]={-1.0f,-0.46f,0.0f,0.46f,1.0f};
typedef struct {
    float t, shape, shape_slope, outline[PLANT_CROP_COUNT];
    float ripple[2][LEAF_COLS], ripple_slope[2][LEAF_COLS], pigment[PLANT_CROP_COUNT][LEAF_COLS];
} leaf_profile_t;
static leaf_profile_t leaf_profile[LEAF_ROWS+1];
static float stem_x[STEM_SIDES+1],stem_z[STEM_SIDES+1],stem_light[STEM_SIDES];

static void prepare_plant_mesh(void)
{
    for(unsigned row=0;row<=LEAF_ROWS;row++){
        leaf_profile_t *profile=&leaf_profile[row];
        const float t=(float)row/LEAF_ROWS;
        const float shape=fmaxf(0.0f,sinf(PI*t));
        const float asymmetry=1.14f-0.38f*t;
        profile->t=t;
        profile->shape=shape;
        profile->shape_slope=PI*cosf(PI*t);
        profile->outline[PLANT_CROP_BASIL]=powf(shape,0.84f)*asymmetry;
        profile->outline[PLANT_CROP_LETTUCE]=(0.93f+0.16f*cosf(8.0f*PI*t))*sqrtf(shape)*(0.71f+t*0.64f);
        profile->outline[PLANT_CROP_TOMATO]=shape*(0.86f+0.14f*cosf(10.0f*PI*t))*asymmetry;
        for(unsigned col=0;col<LEAF_COLS;col++){
            const float side=leaf_sides[col];
            const float angle=8.0f*PI*t+side*0.72f;
            const float curl=cosf(angle);
            const float side_square=side*side;
            const float ripple=shape*side_square*curl;
            const float ripple_slope=side_square*(profile->shape_slope*curl-8.0f*PI*shape*sinf(angle));
            profile->ripple[0][col]=0.014f*ripple;
            profile->ripple[1][col]=0.083f*ripple;
            profile->ripple_slope[0][col]=0.014f*ripple_slope;
            profile->ripple_slope[1][col]=0.083f*ripple_slope;
            /* Leaf bases are denser. Pigment follows lateral ribs and the margin. */
            const float ribs=shape*cosf(7.0f*PI*t-fabsf(side)*1.4f);
            profile->pigment[PLANT_CROP_BASIL][col]=-0.068f+0.126f*t+0.036f*ribs;
            profile->pigment[PLANT_CROP_LETTUCE][col]=-0.111f+0.186f*t+0.071f*ribs+0.043f*side_square;
            profile->pigment[PLANT_CROP_TOMATO][col]=-0.051f+0.094f*t+0.043f*ribs;
        }
    }
    for(unsigned i=0;i<=STEM_SIDES;i++){
        const float angle=2*PI*i/8.0f;
        stem_x[i]=cosf(angle);
        stem_z[i]=sinf(angle);
        if(i<STEM_SIDES)stem_light[i]=0.50f+0.55f*fmaxf(0.0f,cosf(angle+1.6f));
    }
}

static void blade(point3 root,float angle,float length,float width,float lift,float wilt,color tint,uint8_t crop)
{
    vertex mesh[LEAF_ROWS+1][LEAF_COLS];
    const float cx=cosf(angle),cz=sinf(angle);
    if(length>0.25f){
        const point3 caster={root.x+cx*length*0.58f,root.y+lift*0.5f+0.09f,
                             root.z+cz*length*0.58f};
        queue_soil_shadow(caster,width+length*0.20f,length>0.60f?11U:8U);
    }
    const float tilt=0.057f*sinf(angle+1.9f);
    const int lettuce=crop==PLANT_CROP_LETTUCE;
    const float bend=lettuce?0.35f:0.25f;
    const float vx=cx*yaw_cos-cz*yaw_sin,vz=cx*yaw_sin+cz*yaw_cos;
    const leaf_light_t light={
        .x=cx,.z=cz,.inv_length=1.0f/fmaxf(length,0.18f),
        .key_length=0.52f*vx-0.40f*vz,.key_width=-0.52f*vz-0.40f*vx,
        .sheen_length=0.31f*vx-0.41f*vz,.sheen_width=-0.31f*vz-0.41f*vx,
        .gloss=crop==PLANT_CROP_BASIL?0.38f:lettuce?0.22f:0.15f,
        .transmission=lettuce?0.42f:0.25f,
    };
    const float arch_height=0.16f-0.17f*wilt;
    float min_x=HABITAT_W,max_x=0.0f,min_y=HABITAT_H,max_y=0.0f;
    const int track_leaf=tracking_shape;
    for(unsigned row=0;row<=LEAF_ROWS;row++){
        const leaf_profile_t *profile=&leaf_profile[row];
        const float t=profile->t;
        const float arch=profile->shape*arch_height;
        const float arch_slope=profile->shape_slope*arch_height;
        const float rise=(lift+tilt)*t-wilt*t*t;
        const float along=lift+tilt-2.0f*wilt*t;
        const float row_width=width*profile->outline[crop];
        const float inv_width=1.0f/fmaxf(row_width,0.085f);
        for(unsigned col=0;col<LEAF_COLS;col++){
            const vertex p=leaf_vertex(root,&light,row_width,arch,rise+profile->ripple[lettuce][col],
                                       length*t,leaf_sides[col],bend,inv_width,
                                       along+profile->ripple_slope[lettuce][col],arch_slope,
                                       profile->pigment[crop][col]);
            mesh[row][col]=p;
            if(p.x<min_x)min_x=p.x;
            if(p.x>max_x)max_x=p.x;
            if(p.y<min_y)min_y=p.y;
            if(p.y>max_y)max_y=p.y;
        }
    }
    if(track_leaf)include_rect(&current_shape,(habitat_rect_t){
        pixel_edge(min_x,HABITAT_W),pixel_edge(min_y,HABITAT_H),
        pixel_edge(max_x,HABITAT_W),pixel_edge(max_y,HABITAT_H)
    });
    tracking_shape=0;
    const uint16_t (*shades)[2]=shade_palette(tint);
    for(unsigned r=0;r<LEAF_ROWS;r++){
        for(unsigned c=0;c+1<LEAF_COLS;c++){
            raster_quad(mesh[r][c],mesh[r][c+1],mesh[r+1][c+1],mesh[r+1][c],shades);
        }
    }
    tracking_shape=track_leaf;
    const uint16_t rib=lettuce?rgb(177,194,135):rgb(133,166,103);
    const uint16_t side_rib=lettuce?rgb(145,172,105):rgb(113,148,83);
    const int draw_laterals=width*camera_scale>=0.065f;
    for(unsigned r=0;r<LEAF_ROWS;r++){
        leaf_vein(mesh[r][2],mesh[r+1][2],rib,(lettuce?20U:16U)-r);
        if(draw_laterals && r>=2 && r<=8 && (r&1U)==0){
            leaf_vein(mesh[r][2],mesh[r+1][1],side_rib,13);
            leaf_vein(mesh[r+1][1],mesh[r+2][0],side_rib,7);
            leaf_vein(mesh[r][2],mesh[r+1][3],side_rib,14);
            leaf_vein(mesh[r+1][3],mesh[r+2][4],side_rib,7);
        }
    }
}

static vertex stem_corner(point3 center,float radius,unsigned side)
{
    const point3 radial={center.x+radius*stem_x[side],center.y,center.z+radius*stem_z[side]};
    return project(radial,0.0f);
}

static void stem_segment(point3 bottom,point3 top,float r0,float r1)
{
    const uint16_t (*shades)[2]=shade_palette((color){85,150,106});
    vertex a=stem_corner(bottom,r0,0),d=stem_corner(top,r1,0);
    for(unsigned side=0;side<STEM_SIDES;side++){
        vertex b=stem_corner(bottom,r0,side+1U),c=stem_corner(top,r1,side+1U);
        a.light=b.light=stem_light[side];
        d.light=c.light=stem_light[side]+0.14f;
        raster_quad(a,b,c,d,shades);
        a=b;
        d=c;
    }
}

static void seed(unsigned crop)
{
    const color shell=crop==PLANT_CROP_BASIL?(color){111,81,53}:
                      crop==PLANT_CROP_LETTUCE?(color){173,144,91}:(color){165,120,76};
    const float length=crop==PLANT_CROP_BASIL?6.0f:crop==PLANT_CROP_LETTUCE?11.0f:8.5f;
    const float width=crop==PLANT_CROP_LETTUCE?2.9f:4.7f;
    vertex center=project((point3){-0.11f,-0.12f,-0.02f},1.15f);
    for(unsigned i=0;i<12;i++){
        float a=2*PI*i/12.0f,b=2*PI*(i+1U)/12.0f;
        vertex p={center.x+length*cosf(a),center.y+width*sinf(a),center.z-0.015f,0.64f};
        vertex q={center.x+length*cosf(b),center.y+width*sinf(b),center.z-0.015f,0.64f};
        triangle(center,p,q,shell);
    }
}

void habitat_seed_life(life_sim_t *life,uint32_t seed_value)
{
    life_seed_field(life,seed_value);
    if(life->mode!=LIFE_MODE_GRAY_SCOTT ||
       life->preset==LIFE_GS_SPOTS || life->preset==LIFE_GS_BLOBS)return;

    unsigned n=life->grid;
    for(unsigned branch=0;branch<4;branch++){
        /* A narrow inoculation trail starts each colony. All subsequent shapes
         * emerge as the concentrations diffuse and react. */
        for(unsigned i=0;i<30;i++){
            float t=i/29.0f;
            float cx,cy;
            if(branch<2){
                cx=0.13f+0.18f*sinf(PI*t)+(branch?0.49f:0.0f);
                cy=0.11f+0.62f*t+(branch?0.08f:0.0f);
            }else{
                cx=0.12f+0.73f*t;
                cy=0.69f-0.25f*sinf(PI*t)+(branch==3?-0.40f:0.0f);
            }
            uint16_t x=(uint16_t)(n*cx)+(uint16_t)(seed_value%5U);
            uint16_t y=(uint16_t)(n*cy)+(uint16_t)((seed_value>>8)%5U);
            uint8_t radius=(uint8_t)(n/(i%7U==0?39U:61U));
            life_perturb(life,x,y,radius?radius:1U,0.69f);
        }
    }
}

static float unfold(float p)
{
    p=fmaxf(0.0f,fminf(1.0f,p));
    return p*p*(3.0f-2.0f*p);
}

static void seed_coat(uint8_t crop,float emergence)
{
    const float scale=1.0f-unfold((emergence-0.25f)/0.75f);
    const float length=(crop==PLANT_CROP_LETTUCE?0.094f:0.076f)*scale;
    const float width=(crop==PLANT_CROP_LETTUCE?0.033f:0.050f)*scale;
    const float split=0.031f*unfold(emergence*2.2f);
    const color coat=crop==PLANT_CROP_BASIL?(color){152,119,83}:(color){177,138,83};
    for(int side=-1;side<=1;side+=2){
        const float z=(float)side*split;
        const vertex ridge=project((point3){-0.011f,-0.216f+0.032f*scale,z},0.93f);
        for(unsigned i=0;i<6;i++){
            const float a=(i*PI/6.0f),b=((i+1U)*PI/6.0f);
            const point3 left={length*cosf(a),-0.216f,z+side*width*sinf(a)};
            const point3 right={length*cosf(b),-0.216f,z+side*width*sinf(b)};
            triangle(ridge,project(left,0.62f),project(right,0.65f),coat);
        }
    }
}

enum { PLANT_NODES=18, TOMATO_SITES=5 };

typedef struct {
    float angle, birth, length, width, lift, node;
    unsigned pairs;
} organ_traits_t;

typedef struct {
    uint32_t seed;
    uint8_t crop, count;
    float height, spread, lean_x, lean_z, angle, pigment;
    organ_traits_t organs[PLANT_NODES];
} plant_traits_t;

/* The hardware seed is expanded into bounded traits once. Rotation, drawing
 * order and frame rate never change the identity of a branch or a fruit. */
static plant_traits_t plant_traits;
static float trait_draw(uint32_t *state)
{
    uint32_t value=*state;
    value^=value<<13;
    value^=value>>17;
    value^=value<<5;
    *state=value;
    return (float)(value>>8)*(1.0f/16777216.0f);
}

static const plant_traits_t *traits_for(uint8_t crop,uint32_t seed)
{
    if(plant_traits.crop==crop && plant_traits.seed==seed)return &plant_traits;
    uint32_t rng=seed?seed:UINT32_C(0x6d2b79f5);
    const int lettuce=crop==PLANT_CROP_LETTUCE;
    const unsigned spread=lettuce?6U:3U;
    const unsigned minimum=lettuce?13U:5U;
    const float variety=trait_draw(&rng);
    plant_traits.seed=seed;
    plant_traits.crop=crop;
    plant_traits.count=(uint8_t)(seed?minimum+(unsigned)(variety*spread):minimum+spread-1U);
    plant_traits.height=0.76f+0.48f*trait_draw(&rng);
    plant_traits.spread=0.78f+0.43f*trait_draw(&rng);
    plant_traits.lean_x=0.38f*(trait_draw(&rng)-0.5f);
    plant_traits.lean_z=0.38f*(trait_draw(&rng)-0.5f);
    plant_traits.angle=seed?2.0f*PI*trait_draw(&rng):0.35f;
    plant_traits.pigment=trait_draw(&rng);
    const float turn=crop==PLANT_CROP_BASIL?PI*0.50f:2.399963f;
    for(unsigned i=0;i<plant_traits.count;i++){
        const float order=(float)i/plant_traits.count;
        organ_traits_t *leaf=&plant_traits.organs[i];
        leaf->angle=plant_traits.angle+turn*i+0.48f*(trait_draw(&rng)-0.5f);
        leaf->birth=0.05f+0.66f*order+0.054f*(trait_draw(&rng)-0.5f);
        leaf->length=0.76f+0.47f*trait_draw(&rng);
        leaf->width=0.77f+0.44f*trait_draw(&rng);
        leaf->lift=0.23f*(trait_draw(&rng)-0.36f);
        leaf->node=0.12f+0.74f*(order+0.035f*(trait_draw(&rng)-0.5f));
        leaf->pairs=(seed && trait_draw(&rng)<0.44f)?2U:3U;
    }
    return &plant_traits;
}

static point3 shoot(const habitat_view_t *view,const plant_traits_t *traits,float adult,color tint)
{
    const uint8_t crop=view->plant;
    const float emergence=view->emergence;
    const float extension=emergence*(1.48f-0.48f*emergence);
    const float low=crop==PLANT_CROP_LETTUCE?0.15f:0.25f;
    const point3 node={0.05f*traits->lean_x*extension,
        -0.22f+(low+adult*0.05f)*traits->height*extension,0.05f*traits->lean_z*extension};
    if(extension<=0.001f)return node;
    const point3 elbow={node.x*0.42f,-0.22f+(node.y+0.22f)*0.46f,node.z*0.42f-0.018f*extension};
    const float thick=0.14f+0.86f*extension;
    stem_segment((point3){0,-0.22f,0},elbow,0.018f*thick,0.014f*thick);
    stem_segment(elbow,node,0.014f*thick,0.010f*thick);

    /* Cotyledons remain attached as true leaves emerge, then dry from the base. */
    const float opening=unfold((emergence-0.20f)/0.80f);
    const float fading=unfold((adult-0.45f)*2.0f);
    const float size=(0.245f+0.096f*unfold((view->canopy-41.0f)/19.0f))*
        opening*(1.0f-0.98f*fading);
    if(size>0.009f){
        const unsigned leaf=crop==PLANT_CROP_LETTUCE?PLANT_CROP_LETTUCE:PLANT_CROP_BASIL;
        const float width=size*(crop==PLANT_CROP_TOMATO?0.23f:0.39f);
        const float lift=(0.20f-0.13f*opening)*opening-0.095f*fading;
        const color seed_leaf={tint.r+(unsigned)(30.0f*fading),
            tint.g-(unsigned)(43.0f*fading),tint.b};
        blade(node,traits->angle,size,width,lift,0.06f*fading,seed_leaf,leaf);
        blade(node,traits->angle+PI+0.09f,size*0.90f,width*0.91f,lift*0.83f,
              0.06f*fading,seed_leaf,leaf);
    }
    return node;
}

static point3 stem_node(point3 base,float height,float level,const plant_traits_t *traits)
{
    const float curve=level*level*unfold(height*4.0f);
    return (point3){base.x+traits->lean_x*curve,base.y+height*level,base.z+traits->lean_z*curve};
}

static void basil(point3 base,float g,float wilt,color tint,const plant_traits_t *traits)
{
    const float height=g*(0.50f+0.72f*g)*traits->height;
    const float radius=0.010f+g*0.024f;
    point3 previous=base;
    for(unsigned i=0;i<traits->count;i++){
        const organ_traits_t *leaf=&traits->organs[i];
        const float opening=unfold((g-leaf->birth)*5.6f);
        if(opening<=0.006f)continue;
        const point3 node=stem_node(base,height,leaf->node,traits);
        stem_segment(previous,node,radius-0.014f*g*leaf->node,radius*0.86f-0.012f*g*leaf->node);
        const float petiole=(0.07f+g*0.10f)*opening;
        for(unsigned side=0;side<2;side++){
            const float angle=leaf->angle+PI*side+(side?0.07f*leaf->lift:0.0f);
            const point3 attach={node.x+cosf(angle)*petiole,node.y+0.043f*opening,
                                  node.z+sinf(angle)*petiole};
            const float size=(0.27f+g*0.77f)*(1.03f-0.34f*leaf->node)*opening*
                leaf->length*traits->spread*(side?0.88f+0.09f*leaf->width:1.0f);
            stem_segment(node,attach,0.013f*opening,0.007f*opening);
            blade(attach,angle,size,size*0.32f*leaf->width,
                  (0.095f+leaf->lift-wilt*0.3f)*opening,wilt*opening,tint,PLANT_CROP_BASIL);
        }
        previous=node;
    }
    const point3 tip=stem_node(base,height,1.0f,traits);
    stem_segment(previous,tip,radius*0.48f,radius*0.27f);
    const float top=(0.10f+0.24f*g)*unfold(g*2.8f);
    if(top>0.009f){
        blade(tip,traits->angle+1.76f,top,top*0.31f,top*0.46f,wilt*g,tint,PLANT_CROP_BASIL);
        blade(tip,traits->angle+4.91f,top*0.83f,top*0.29f,top*0.30f,wilt*g,tint,PLANT_CROP_BASIL);
    }
}

static void lettuce(point3 heart,float g,float wilt,color tint,float bolting,const plant_traits_t *traits)
{
    for(unsigned i=0;i<traits->count;i++){
        const organ_traits_t *leaf=&traits->organs[i];
        const float opening=unfold((g-leaf->birth)*5.5f);
        if(opening<=0.006f)continue;
        const float age=1.0f-(float)i/traits->count;
        const float length=(0.29f+0.83f*g)*(0.30f+0.70f*age)*opening*leaf->length*traits->spread;
        const float width=length*(0.45f+0.24f*age)*leaf->width;
        const float lift=((0.16f+0.54f*(1.0f-age)+leaf->lift)*g*traits->height-wilt*age)*opening;
        const point3 base={heart.x+0.055f*cosf(leaf->angle)*opening,heart.y+0.19f*(1.0f-age)*opening,
                           heart.z+0.055f*sinf(leaf->angle)*opening};
        const unsigned bright=i*34U/traits->count;
        const color green={tint.r+bright+10U,tint.g+bright,tint.b+i%4U*3U};
        blade(base,leaf->angle,length,width,lift,wilt*opening,green,PLANT_CROP_LETTUCE);
    }
    if(bolting>0.004f){
        point3 prev=heart;
        const float flare=unfold(bolting);
        for(unsigned i=1;i<=4;i++){
            const float level=i*0.25f;
            const point3 tip=stem_node(heart,0.90f*flare*traits->height,level,traits);
            stem_segment(prev,tip,(0.021f-i*0.003f)*flare,(0.018f-i*0.003f)*flare);
            const float growth=unfold(flare*1.6f-level)*(0.24f-0.032f*i);
            if(growth>0.009f)blade(tip,traits->angle+i*2.2f,growth,growth*0.20f,growth*0.55f,0,tint,PLANT_CROP_BASIL);
            prev=tip;
        }
    }
}

static void tomato_flower(point3 at,float opening,float angle)
{
    if(opening<=0.01f)return;
    const vertex middle=project(at,1.16f);
    const float scale=opening*camera_scale*1.13f/(1.13f-0.19f*middle.z);
    for(unsigned i=0;i<5;i++){
        const float a=angle+i*2*PI/5.0f;
        const float cx=cosf(a),cy=sinf(a);
        const vertex tip={middle.x+7.0f*cx*scale,middle.y+7.0f*cy*scale,middle.z,0.96f};
        const vertex left={middle.x+(2.1f*cx-2.2f*cy)*scale,middle.y+(2.1f*cy+2.2f*cx)*scale,middle.z,0.72f};
        const vertex right={middle.x+(2.1f*cx+2.2f*cy)*scale,middle.y+(2.1f*cy-2.2f*cx)*scale,middle.z,0.86f};
        quad(middle,left,tip,right,(color){248,204,82});
    }
    if(opening>0.28f)surface_mark(middle,rgb(239,157,42),(unsigned)(opening*22.0f));
}


static void tomato_fruit(point3 at,float size,float ripeness)
{
    vertex p=project(at,1.0f);
    const float radius=size*camera_scale*1.13f/(1.13f-0.19f*p.z);
    const float inv_r=1.0f/radius,inv_h=inv_r/0.91f;
    const unsigned r_light=63U+surface_light*37U/100U;
    const unsigned g_light=69U+surface_light*31U/100U;
    const unsigned b_light=76U+surface_light*24U/100U;
    const unsigned color_mix=(unsigned)(ripeness*32.0f+0.5f);
    const float shine_scale=28.0f+surface_light*0.23f;
    const int top=clip_i((int)(p.y-radius),0,HABITAT_H);
    const int bottom=clip_i((int)(p.y+radius+1.0f),0,HABITAT_H);
    const int left=clip_i((int)(p.x-radius),0,HABITAT_W);
    const int right=clip_i((int)(p.x+radius+1.0f),0,HABITAT_W);
    if(tracking_shape)include_rect(&current_shape,(habitat_rect_t){left,top,right,bottom});
    for(int y=top;y<bottom;y++){
        for(int x=left;x<right;x++){
            const float u=(x+0.5f-p.x)*inv_r,v=(y+0.5f-p.y)*inv_h;
            const float sphere=1.0f-u*u-v*v;
            if(sphere<=0)continue;
            const float normal=sqrtf(sphere);
            const unsigned z=(unsigned)((p.z+0.10f*normal+3.0f)*9000.0f);
            const unsigned i=(unsigned)y*HABITAT_W+(unsigned)x;
            if(z<=depth[i])continue;
            float direct=fmaxf(0.0f,-0.43f*u-0.48f*v+0.75f*normal);
            float gloss=direct*direct;
            gloss*=gloss;
            gloss*=gloss;
            const unsigned light=(unsigned)(44.0f+57.0f*direct);
            const unsigned shine=(unsigned)(shine_scale*gloss);
            const unsigned r=(light*(32U+color_mix)+(16U+color_mix/2U)*shine)>>5;
            const unsigned g=((light*(48U-color_mix)+16U)>>5)+shine;
            const unsigned b=((light*(14U-color_mix/10U)+16U)>>5)+shine/2U;
            base[i]=rgb(clip_u(r*r_light/100U,255),g*g_light/100U,b*b_light/100U);
            depth[i]=(uint16_t)z;
        }
    }
    p.y-=radius*0.76f;
    p.z+=0.08f;
    for(unsigned i=0;i<5;i++){
        vertex t=p;
        t.x+=cosf(i*2*PI/5.0f)*radius*0.62f;
        t.y+=sinf(i*2*PI/5.0f)*radius*0.24f;
        leaf_vein(p,t,rgb(74,114,38),28);
    }
}

static void tomato_reproduction(const habitat_view_t *view,point3 base,float height,float wilt,
                                const plant_traits_t *traits)
{
    const unsigned total=TOMATO_SITES;
    const unsigned picked=view->fruit_picked;
    const float crop_age=view->canopy;
    for(unsigned cluster=0;cluster<2;cluster++){
        const organ_traits_t *organ=&traits->organs[cluster+1U];
        const float gate=unfold((crop_age-78.8f-cluster*0.8f)/5.3f);
        if(gate<=0.004f)continue;
        const float y=base.y+height*(0.43f+0.24f*cluster);
        const float angle=traits->angle+(cluster?0.47f:2.21f);
        const point3 root=stem_node(base,height,0.43f+0.24f*cluster,traits);
        const point3 fork={root.x+0.46f*gate*cosf(angle),y+0.048f*gate,
                           root.z+0.46f*gate*sinf(angle)};
        stem_segment(root,fork,0.017f*gate,0.010f*gate);
        const unsigned sites=cluster?2U:3U;
        for(unsigned i=0;i<sites;i++){
            const unsigned site=cluster*3U+i;
            const float onset=0.73f*i+0.92f*cluster+0.9f*organ->lift;
            const float spread=unfold((crop_age-80.0f-onset)/5.8f);
            if(spread<=0.004f)continue;
            const float a=angle+0.64f*(i-1.0f)+0.29f*organ->lift;
            const float reach=(0.16f+0.13f*i)*spread*organ->length;
            const point3 place={fork.x+reach*cosf(a),
                fork.y-(0.16f+0.065f*i+wilt*0.2f)*spread,fork.z+reach*sinf(a)};
            stem_segment(fork,place,0.011f*spread,0.006f*spread);

            /* Each blossom stays attached to its own stem. A harvested site can
             * start a later fruit without sending the other fruits back to green. */
            const unsigned cycle=picked>site?(picked-1U-site)/total+1U:0U;
            const unsigned sequence=site+cycle*total;
            float bloom=0.0f,fill,red;
            if(!cycle){
                const float setting=89.375f+onset*0.73f;
                bloom=unfold((crop_age-81.3f-onset)/4.5f)*(1.0f-unfold((crop_age-setting)/4.1f));
                fill=unfold((crop_age-setting+0.60f)/8.8f);
                red=unfold(0.55f*fmaxf(0.0f,(crop_age-95.0f)/5.0f)+
                           (view->fruit_progress-site+0.05f)*0.63f);
            }else{
                const float cycle_age=view->fruit_progress-sequence+1.25f;
                bloom=unfold((cycle_age+0.32f)*2.7f)*(1.0f-unfold((cycle_age-0.22f)*1.5f));
                fill=unfold((cycle_age-0.10f)*0.97f);
                red=unfold((cycle_age-0.71f)*1.8f);
            }
            tomato_flower(place,bloom,a);
            if(fill>0.014f)tomato_fruit(place,(9.3f+2.0f*organ->width+0.7f*(i&1U))*fill,red);
        }
    }
}

static void tomato(const habitat_view_t *view,point3 base,float g,float wilt,color tint,
                   const plant_traits_t *traits)
{
    const float height=g*(0.56f+0.84f*g)*traits->height;
    const float radius=0.010f+0.027f*g;
    point3 previous=base;
    for(unsigned i=0;i<traits->count;i++){
        const organ_traits_t *leaf=&traits->organs[i];
        const float opening=unfold((g-leaf->birth)*5.3f);
        if(opening<0.006f)continue;
        const point3 node=stem_node(base,height,leaf->node,traits);
        stem_segment(previous,node,radius-0.015f*g*leaf->node,radius*0.88f-0.011f*g*leaf->node);
        const float a=leaf->angle;
        const float dx=cosf(a),dz=sinf(a);
        const float stalk=(0.20f+0.67f*g)*(1.03f-0.32f*leaf->node)*opening*leaf->length*traits->spread;
        const float rise=(0.17f+leaf->lift-wilt)*opening;
        const point3 end={node.x+dx*stalk,node.y+rise,node.z+dz*stalk};
        stem_segment(node,end,0.022f*opening,0.009f*opening);
        const color leaflet={tint.r*89U/100U,tint.g*95U/100U,tint.b};
        for(unsigned j=0;j<leaf->pairs;j++){
            const float f=0.32f+0.23f*j;
            const point3 joint={node.x+dx*stalk*f,node.y+rise*f,node.z+dz*stalk*f};
            const float developing=opening*unfold((g-leaf->birth)*8.1f-0.39f*j);
            if(developing<0.015f)continue;
            const float size=(0.21f+0.24f*g)*(1.10f-0.28f*f)*developing*leaf->length;
            const float width=size*0.31f*leaf->width;
            blade(joint,a+0.97f+0.16f*j,size,width,(-0.06f+0.052f*j)*developing,wilt*developing,leaflet,PLANT_CROP_TOMATO);
            blade(joint,a-0.93f-0.21f*j,size*(0.78f+0.11f*leaf->width),width*0.92f,
                  (0.08f-0.052f*j)*developing,wilt*developing,leaflet,PLANT_CROP_TOMATO);
        }
        const float tip=(0.17f+0.31f*g)*opening*leaf->length;
        blade(end,a,tip,tip*0.30f*leaf->width,0.075f*opening,wilt*opening,tint,PLANT_CROP_TOMATO);
        previous=node;
    }
    const point3 tip=stem_node(base,height,1.0f,traits);
    stem_segment(previous,tip,radius*0.47f,radius*0.29f);
    const float length=0.30f*unfold(g*1.7f)*traits->spread;
    if(length>0.009f)blade(tip,traits->angle+1.23f,length,length*0.34f,length*0.30f,wilt*g,tint,PLANT_CROP_TOMATO);
    if(view->canopy>=78.5f)tomato_reproduction(view,base,height,wilt,traits);
}

static void plant(const habitat_view_t *view)
{
    const plant_traits_t *traits=traits_for(view->plant,view->traits_seed);
    const float first=view->plant==PLANT_CROP_LETTUCE?58.0f:46.0f;
    const float adult=unfold((view->canopy-first)/(100.0f-first));
    if(was_garden && view->emergence<1.0f)seed_coat(view->plant,view->emergence);
    if(!view->emergence && adult<=0.0f)return;
    const float wilt=view->droop/270.0f;
    const unsigned health=view->health;
    const color tint={73U+(100U-health)/2U+(unsigned)(traits->pigment*14.0f),
                      112U+health*61U/100U,48U+health*30U/100U+(unsigned)(traits->pigment*8.0f)};
    const point3 stem=shoot(view,traits,adult,tint);
    const unsigned shadow=(unsigned)(13.0f*(view->emergence+adult)+0.5f);
    if(shadow)queue_soil_shadow((point3){0,-0.214f,0},0.080f+0.10f*adult,shadow);
    if(adult<0.004f)return;
    switch(view->plant){
    case PLANT_CROP_BASIL:
        basil(stem,adult,wilt,tint,traits);
        break;
    case PLANT_CROP_LETTUCE:
        lettuce(stem,adult,wilt,tint,view->bolt_progress*unfold(adult*5.0f),traits);
        break;
    case PLANT_CROP_TOMATO:
        tomato(view,stem,adult,wilt,tint,traits);
        break;
    default:
        break;
    }
}


static int dome_half_width(int y)
{
    const float t=(180-y)/152.0f;
    if(t>=1.0f)return 0;
    if(t<=0.0f)return 180;
    return (int)(180.0f*sqrtf(1.0f-t*t));
}

static color room_light(int x,int y,unsigned daylight)
{
    const int dx=x-148,dy=y-144;
    const unsigned glow=(unsigned)clip_i(96-(dx*dx/3+dy*dy/5)/162,0,96);
    const int fx=x-184,fy=y-491;
    const unsigned reflection=(unsigned)clip_i(100-(fx*fx/5+fy*fy/2)/128,0,100);
    const unsigned floor=reflection*(unsigned)clip_i(y-365,0,100)/100U;
    return (color){
        7U+glow*(18U+daylight)/350U+floor*(17U+daylight)/450U,
        13U+glow*(28U+daylight)/360U+floor*(30U+daylight)/530U,
        20U+glow*(22U+daylight)/480U+floor*(13U+daylight)/660U
    };
}

static uint16_t room_rgb(color tint,int x,int y)
{
    static const uint8_t ordered[4][4]={{0,8,2,10},{12,4,14,6},{3,11,1,9},{15,7,13,5}};
    const unsigned bias=ordered[(unsigned)y&3U][(unsigned)x&3U];
    return rgb(clip_u(tint.r+(bias>>1),255),clip_u(tint.g+(bias>>2),255),
               clip_u(tint.b+(bias>>1),255));
}

static void backdrop(unsigned daylight)
{
    const uint16_t window=rgb(180,201,151), blue_glass=rgb(99,194,183);
    const uint16_t rim_light=rgb(170,220,201);
    for(int y=0;y<HABITAT_H;y++){
        const int width=dome_half_width(y);
        const int outside=abs(y-434);
        for(int x=0;x<HABITAT_W;x++){
            const int sx=x-220;
            const unsigned grain=hash_at(x,y)&3U;
            const unsigned inside=width && abs(sx)<width && y<432;
            color tint=room_light(x,y,daylight);
            unsigned r=tint.r,g=tint.g,b=tint.b;
            if(inside){
                const int tube=width-abs(sx);
                const int beam=abs(x-104-y/10);
                const unsigned pane=(unsigned)clip_i(24-beam,0,24);
                const unsigned pool=(unsigned)clip_i(45-(sx*sx/5+(y-402)*(y-402))/260,0,45);
                const unsigned wash=(unsigned)clip_i(50-abs(x-111-y/8)/2-abs(y-207)/7,0,50);
                r+=4U+pane*(10U+daylight)/95U+pool/4U+wash*(27U+daylight)/180U;
                g+=7U+pane*(24U+daylight)/110U+pool/2U+wash*(23U+daylight)/230U;
                b+=9U+pane/4U+pool/3U+wash/6U;
                const unsigned halo=(unsigned)clip_i(20-tube,0,20);
                r+=halo/4U;
                g+=halo/2U;
                b+=halo*3U/5U;

                /* Diffuse silhouettes beyond the curved glass. */
                const int distance=abs(x-120+(y-100)/16);
                const int distance2=abs(x-322-(y-100)/20);
                const unsigned shade=(unsigned)clip_i(9-distance,0,9)+
                                     (unsigned)clip_i(7-distance2,0,7);
                r-=shade/3U;g-=shade/2U;b-=shade/2U;
            }
            uint16_t pixel=room_rgb((color){r,g,b},x,y);
            if(width && y<430){
                const int distance=width-abs(sx);
                if(distance>=-3 && distance<13){
                    unsigned power=(unsigned)clip_i(21-abs(distance-2)*4,0,21);
                    if(sx>0)power=power*3U/4U;
                    pixel=mix(pixel,blue_glass,power);
                    if(distance>=1 && distance<=2)
                        pixel=mix(pixel,rim_light,(unsigned)clip_i(15-y/36,4,15));
                }
                const int streak=x-(220-width)-10-y/30;
                if(streak>=0 && streak<15 && y>59 && y<381){
                    unsigned power=(unsigned)clip_i(12-abs(streak-4)-abs(y-201)/37,0,12);
                    pixel=mix(pixel,window,power);
                }
                if(sx>134 && sx<158 && y>132 && y<367)
                    pixel=mix(pixel,blue_glass,(unsigned)clip_i(12-abs(sx-146),0,12)/2U);
            }
            if(outside<41){
                /* Elliptic rim of the resting saucer, with a dark outer skirt. */
                const int d=sx*sx*256/(189*189)+outside*outside*256/(39*39);
                if(d<=266){
                    const uint16_t stone=rgb(40U+grain+daylight/8U,54U+grain,53U+grain);
                    pixel=mix(pixel,stone,d<243?19U:14U);
                    if(d>=231 && y>=434)
                        pixel=mix(pixel,rgb(113,126,98),(unsigned)clip_i(18-abs(d-248),1,18));
                    if(d>=251 && y<434)
                        pixel=mix(pixel,rim_light,9U);
                    if(y>=442 && d<205){
                        const unsigned shadow=(unsigned)clip_i(25-(sx*sx/9+(y-452)*(y-452))/68,0,25);
                        pixel=mix(pixel,rgb(11,22,19),shadow);
                    }
                }
            }
            glass[(unsigned)y*HABITAT_W+(unsigned)x]=pixel;
        }
    }
    /* A bright segment of the arch and sparse capillary beads on the side panes. */
    for(int y=44;y<187;y++){
        const int left=220-dome_half_width(y);
        plot(glass,left+3,y,window,(unsigned)clip_i(22-abs(y-102)/7,2,22));
        if(y>82)plot(glass,left+5,y,window,(unsigned)clip_i(9-abs(y-131)/10,1,9));
    }
    for(unsigned i=0;i<126;i++){
        const unsigned h=hash_at(i,38);
        const int y=86+(int)(h%310);
        const int wall=dome_half_width(y)-8-(int)((h>>10)%46U);
        const int x=220+((h>>16)&1U?wall:-wall);
        const unsigned weight=7U+((h>>26)&15U);
        plot(glass,x,y,rim_light,weight);
        if((h&7U)==0){
            plot(glass,x+1,y+1,rgb(14,29,33),20);
            plot(glass,x,y-1,window,9);
        }
    }
}

/* Separate B, R and G into lanes at bits 0, 11 and 21. Each lane has
 * room for the sum of two channels weighted by complementary Q5 values. */
#define RGB_LANES UINT32_C(0x07e0f81f)
static inline uint32_t rgb_lanes(uint32_t rgb565)
{
    return (rgb565 | (rgb565 << 16)) & RGB_LANES;
}

static inline uint16_t mix_glow(uint16_t bg, uint32_t fg, unsigned strength)
{
    const uint32_t back = rgb_lanes(bg);
    const uint32_t mixed = ((back * 32U + (fg - back) * strength) >> 5) & RGB_LANES;
    return (uint16_t)(mixed | (mixed >> 16));
}

/* Bits 5 and 6 select glass material, five low bits give opacity. */
static uint32_t glass_weighted[4*32];

static void glass_lighting(unsigned daylight)
{
    glass_reflections[0]=rgb(186U+daylight/4U,205U+daylight/4U,191U+daylight/4U);
    glass_reflections[1]=rgb(127U+daylight/4U,174U+daylight/4U,179U+daylight/4U);
    glass_reflections[2]=rgb(151U+daylight/4U,181U+daylight/3U,171U+daylight/4U);
    glass_reflections[3]=rgb(41U+daylight/8U,68U+daylight/7U,64U+daylight/8U);
    for(unsigned i=0;i<4U*32U;i++)
        glass_weighted[i]=rgb_lanes(glass_reflections[i>>5])*(i&31U);
}

static void add_glass_sample(span_t spans[GLASS_SPANS],unsigned *count,int x)
{
    if(!*count){spans[0].first=(uint16_t)x;*count=1;}
    else if(x>spans[*count-1U].last+2 && *count<GLASS_SPANS)
        spans[(*count)++].first=(uint16_t)x;
    spans[*count-1U].last=(uint16_t)(x+1);
}

static void build_enclosure_room(unsigned daylight)
{
    /* The camera sees the rear of the glass and the rear half of the seat
     * before the pot is rasterized. Front reflections are composited later. */
    const int cx=HABITAT_W/2,seat_y=436,seat_r=182;
    int near_arc[HABITAT_W],far_arc[HABITAT_W];
    for(int x=0;x<HABITAT_W;x++){
        const float u=(float)(x-cx)/seat_r;
        const float arc=sqrtf(fmaxf(0.0f,1.0f-u*u));
        near_arc[x]=seat_y+(int)(44.0f*arc);
        far_arc[x]=seat_y-(int)(44.0f*arc);
    }
    const int build_front=!enclosure_ready;
    for(int y=0;y<HABITAT_H;y++){
        const int width=dome_half_width(y);
        const int cap=clip_i(180-y,0,152);
        span_t *spans=glass_spans[y];
        if(build_front)memset(spans,0,sizeof(glass_spans[y]));
        unsigned count=0;
        for(int x=0;x<HABITAT_W;x++){
            const int sx=x-cx,d=abs(sx);
            color tint=room_light(x,y,daylight);
            const int in_seat=d<seat_r && y>=far_arc[x] && y<=near_arc[x]+8;
            const int under_glass=width && d<=width && y<=near_arc[x];
            if(under_glass){
                const int t=width-d;
                const unsigned scattered=(unsigned)clip_i(34-abs(sx+33)/4-abs(y-246)/10,0,34);
                const unsigned back_edge=(unsigned)clip_i(8-t,0,8);
                tint.r+=scattered*(8U+daylight)/240U+back_edge/4U;
                tint.g+=scattered*(15U+daylight)/246U+back_edge/2U;
                tint.b+=scattered*(29U+daylight)/255U+back_edge;
            }
            uint16_t pixel=room_rgb(tint,x,y);
            if(in_seat){
                const int depth_on_seat=y-far_arc[x];
                const unsigned lit=(unsigned)clip_i(20-abs(sx+71)/9,3,20);
                const unsigned shadow=(unsigned)clip_i(26-(sx*sx/17+(y-472)*(y-472))/61,0,26);
                const uint16_t stone=rgb(26U+daylight/7U+lit,41U+lit,39U+lit/2U);
                pixel=mix(pixel,stone,y>near_arc[x]?24U:20U);
                if(depth_on_seat<4)pixel=mix(pixel,glass_reflections[1],(unsigned)(14-3*depth_on_seat));
                if(shadow)pixel=mix(pixel,rgb(10,19,17),shadow);
            }
            const unsigned at=(unsigned)y*HABITAT_W+(unsigned)x;
            glass[at]=pixel;
            if(!build_front)continue;

            int opacity=0;
            unsigned material=0;
            if(under_glass){
                /* Screen position of a pair of reflected light sources on the
                 * cylinder and cap, both driven by the local surface slope. */
                const int u=sx*256/width;
                const int edge=width-d;
                const int warm_center=-170-cap/5;
                const int cool_center=132+cap/7;
                const int window=clip_i(25-abs(u-warm_center)/3,0,25);
                const int soft_window=clip_i(25-abs(u-warm_center+17)/5,0,25);
                const int height=clip_i((y-36)/9,0,19)*clip_i((near_arc[x]-y)/9,0,14);
                const int key=(window*window/65+soft_window/4)*height/266;
                const int fill=clip_i(14-abs(u-cool_center)/5,0,14)*height/460;
                opacity=key;
                if(fill>opacity){opacity=fill;material=1U;}
                const int rim=clip_i(20-abs(edge-1)*4,0,20);
                if(rim>opacity){opacity=rim;material=2U;}
                if(cap && edge>1 && edge<33){
                    const int crown=clip_i(9-abs(edge-9)/2,0,9)*cap/152;
                    if(crown>opacity){opacity=crown;material=1U;}
                }
            }
            if(in_seat){
                const int front=y-near_arc[x];
                if(front>=-2 && front<=2){
                    const int bead=17-abs(front)*5+(d>148?2:0);
                    if(bead>opacity){opacity=bead;material=2U;}
                }else if(front>2 && front<=6){
                    const int lip=16-(front-3)*2;
                    if(lip>opacity){opacity=lip;material=3U;}
                }
            }
            front_glass[at]=(uint8_t)(material*32U+(unsigned)opacity);
            if(opacity)add_glass_sample(spans,&count,x);
        }
    }
}

static void project_enclosure(unsigned zoom)
{
    enum { ENCLOSURE_ZOOM=105, CENTER_X=HABITAT_W/2, CENTER_Y=268 };
    visible_glass=front_glass;
    visible_spans=glass_spans;
    if(zoom==ENCLOSURE_ZOOM)return;

    /* Apply the same scaling about the optical center as the pot geometry.
     * Reuse this projection while yaw or plant growth changes. */
    if(projected_zoom!=zoom || projected_light!=glass_light){
        const int redraw_glass=projected_zoom!=zoom;
        int src_x[HABITAT_W];
        for(int x=0;x<HABITAT_W;x++)
            src_x[x]=CENTER_X+((x-CENTER_X)*ENCLOSURE_ZOOM)/(int)zoom;
        for(int y=0;y<HABITAT_H;y++){
            const int sy=CENTER_Y+((y-CENTER_Y)*ENCLOSURE_ZOOM)/(int)zoom;
            const int row_valid=sy>=0 && sy<HABITAT_H;
            span_t *spans=projected_spans[y];
            if(redraw_glass)memset(spans,0,sizeof(projected_spans[y]));
            unsigned count=0;
            const unsigned row=(unsigned)y*HABITAT_W;
            for(int x=0;x<HABITAT_W;x++){
                const int sx=src_x[x];
                const unsigned at=row+(unsigned)x;
                if(row_valid && sx>=0 && sx<HABITAT_W){
                    const unsigned src=(unsigned)sy*HABITAT_W+(unsigned)sx;
                    projected_room[at]=glass[src];
                    if(redraw_glass)projected_glass[at]=front_glass[src];
                }else{
                    projected_room[at]=room_rgb(room_light(sx,sy,glass_light),sx,sy);
                    if(redraw_glass)projected_glass[at]=0;
                }
                if(redraw_glass && (projected_glass[at]&31U))add_glass_sample(spans,&count,x);
            }
        }
        projected_zoom=zoom;
        projected_light=glass_light;
    }
    glass=projected_room;
    visible_glass=projected_glass;
    visible_spans=projected_spans;
}

static void apply_front_glass(uint16_t *dest,habitat_rect_t r)
{
    for(int y=r.top;y<r.bottom;y++){
        const unsigned row=(unsigned)y*HABITAT_W;
        const span_t *spans=visible_spans[y];
        for(unsigned i=0;i<GLASS_SPANS && spans[i].last;i++){
            const int first=spans[i].first>r.left?spans[i].first:r.left;
            const int last=spans[i].last<r.right?spans[i].last:r.right;
            for(int x=first;x<last;x++){
                const unsigned at=row+(unsigned)x;
                const unsigned sample=visible_glass[at];
                const unsigned alpha=sample&31U;
                if(!alpha)continue;
                const uint32_t sum=rgb_lanes(dest[at])*(32U-alpha)+glass_weighted[sample];
                const uint32_t mixed=(sum>>5)&RGB_LANES;
                dest[at]=(uint16_t)(mixed|(mixed>>16));
            }
        }
    }
}

#if defined(GARDEN_IMAGE_ACCEL)
typedef struct {
    uint16_t base[IMAGE_ACCEL_BLEND_MAX],tint[IMAGE_ACCEL_BLEND_MAX],out[IMAGE_ACCEL_BLEND_MAX];
    uint8_t alpha[IMAGE_ACCEL_BLEND_MAX];
    unsigned offset[IMAGE_ACCEL_BLEND_MAX];
    unsigned count,total;
} glass_accel_t;

static int glass_flush(uint16_t *dest,glass_accel_t *batch)
{
    image_accel_job_t job={.engine=IMAGE_ACCEL_V0,.operation=IMAGE_ACCEL_BLEND565,
        .work.blend={batch->base,batch->tint,batch->alpha,batch->out,batch->count}};
    uint32_t ticket;
    int rc=image_accel_submit(&job,&ticket);
    if(rc)return rc;
    const uint32_t start=garden_board_us();
    do{
        rc=image_accel_poll(ticket,NULL);
        if(rc!=IMAGE_ACCEL_PENDING)break;
        if(garden_board_us()-start>50000U){
            image_accel_discard(ticket);
            return IMAGE_ACCEL_BUSY;
        }
    }while(1);
    if(rc)return rc;
    for(unsigned i=0;i<batch->count;i++)dest[batch->offset[i]]=batch->out[i];
    batch->total+=batch->count;
    batch->count=0;
    return 0;
}

static int apply_front_glass_v0(uint16_t *dest,habitat_rect_t rect,glass_accel_t *batch)
{
    batch->count=0;
    batch->total=0;
    for(int y=rect.top;y<rect.bottom;y++){
        const unsigned row=(unsigned)y*HABITAT_W;
        const span_t *spans=visible_spans[y];
        for(unsigned span=0;span<GLASS_SPANS && spans[span].last;span++){
            const int first=spans[span].first>rect.left?spans[span].first:rect.left;
            const int last=spans[span].last<rect.right?spans[span].last:rect.right;
            for(int x=first;x<last;x++){
                const unsigned at=row+(unsigned)x;
                const unsigned sample=visible_glass[at], alpha=sample&31U;
                if(alpha){
                    const unsigned i=batch->count++;
                    batch->base[i]=dest[at];
                    batch->tint[i]=glass_reflections[sample>>5];
                    batch->alpha[i]=(uint8_t)alpha;
                    batch->offset[i]=at;
                    if(batch->count==IMAGE_ACCEL_BLEND_MAX){
                        const int rc=glass_flush(dest,batch);
                        if(rc)return rc;
                    }
                }
            }
        }
    }
    return batch->count?glass_flush(dest,batch):0;
}

static int by_duration(const void *a,const void *b)
{
    const uint32_t left=*(const uint32_t *)a,right=*(const uint32_t *)b;
    return (left>right)-(left<right);
}

int habitat_glass_bench(unsigned samples,void (*log)(const char *))
{
    enum { MAX_SAMPLES=64 };
    if(!samples || samples>MAX_SAMPLES)return IMAGE_ACCEL_INVALID;
    if(!was_garden || !static_ready){
        log("IMGACCEL bench mode=glass rc=-3 requires=garden");
        return IMAGE_ACCEL_UNAVAILABLE;
    }
    uint16_t *frames=malloc(2U*sizeof(baked));
    glass_accel_t *batch=malloc(sizeof(*batch));
    int rc=frames && batch?image_accel_open():IMAGE_ACCEL_FAILED;
    const int opened=rc==0;
    uint32_t cpu[MAX_SAMPLES],v0[MAX_SAMPLES];
    unsigned measured=0,pixels=0,mismatches=0;
    if(opened){
        const uint32_t start=garden_board_us();
        do{
            rc=image_accel_ready(IMAGE_ACCEL_V0);
            if(rc==IMAGE_ACCEL_PENDING)garden_board_sleep_ms(1);
        }while(rc==IMAGE_ACCEL_PENDING && garden_board_us()-start<250000U);
        if(rc==IMAGE_ACCEL_PENDING)rc=IMAGE_ACCEL_BUSY;
    }
    const habitat_rect_t rect=entire_habitat;
    for(unsigned run=0;!rc && run<=samples;run++){
        uint16_t *expected=frames,*output=frames+PIXELS;
        uint32_t timings[2];
        /* Swap the order on successive samples and reset each destination
         * immediately before timing its render pass. */
        for(unsigned pass=0;!rc && pass<2;pass++){
            const unsigned offload=(run+pass)&1U;
            uint16_t *dest=offload?output:expected;
            memcpy(dest,baked,sizeof(baked));
            const uint32_t start=garden_board_us();
            if(offload)rc=apply_front_glass_v0(dest,rect,batch);
            else apply_front_glass(dest,rect);
            timings[offload]=garden_board_us()-start;
        }
        if(rc)break;
        pixels=batch->total;
        for(unsigned i=0;i<PIXELS;i++)mismatches+=expected[i]!=output[i];
        if(run){
            cpu[measured]=timings[0];
            v0[measured]=timings[1];
            measured++;
        }
    }
    if(opened){
        const int closed=image_accel_close();
        if(!rc)rc=closed;
    }
    free(batch);
    free(frames);
    qsort(cpu,measured,sizeof(*cpu),by_duration);
    qsort(v0,measured,sizeof(*v0),by_duration);
    const unsigned mid=measured/2U,tail=measured?(95U*measured+99U)/100U-1U:0;
    if(!rc && (!pixels || mismatches))rc=IMAGE_ACCEL_FAILED;
    char line[260];
    snprintf(line,sizeof(line),"IMGACCEL bench mode=glass samples=%u pixels=%u surface=%u"
             " cpu_p50_us=%" PRIu32 " cpu_p95_us=%" PRIu32
             " v0_p50_us=%" PRIu32 " v0_p95_us=%" PRIu32 " mismatches=%u rc=%d",
             measured,pixels,(unsigned)PIXELS,measured?cpu[mid]:0U,measured?cpu[tail]:0U,
             measured?v0[mid]:0U,measured?v0[tail]:0U,mismatches,rc);
    log(line);
    return rc;
}
#endif

static void prepare_glow(void)
{
    for(unsigned i=0;i<96;i++){
        const unsigned rim=(unsigned)clip_i(41-abs((int)i-38)*2,0,41);
        const unsigned core=(unsigned)clip_i((int)i-49,0,46);
        glow_alpha[i]=(uint8_t)(ecosystem_view?clip_u(5U+i/4U,25U):2U+i/9U);
        uint16_t tint;
        if(ecosystem_view)
            tint=rgb(31U+rim+core*2U,61U+rim*4U+core,87U+rim*3U+core*3U);
        else
            tint=rgb(37U+rim+core*2U,82U+rim*3U+core,71U+rim*2U+core*2U);
        glow[i]=rgb_lanes(tint);
    }
}

static void vessel_emblem(void)
{
    /* A small painted inlay gives the circular pot a visible orientation. */
    const float angle=1.65f;
    const point3 normal=circle(1.0f,0.0f,angle);
    if(normal.x*yaw_sin+normal.z*yaw_cos<0.30f)return;
    const color glaze_tint={158,178,140};
    for(int strip=-2;strip<2;strip++){
        const float left=angle+strip*0.045f,right=left+0.045f;
        const float lift=0.016f*(abs(strip)+abs(strip+1))/2.0f;
        const vertex a=project(circle(1.013f,-0.572f+lift,left),0.73f);
        const vertex b=project(circle(1.013f,-0.572f+lift,right),0.76f);
        const vertex c=project(circle(1.055f,-0.495f-lift,right),1.01f);
        const vertex d=project(circle(1.055f,-0.495f-lift,left),0.98f);
        quad(a,b,c,d,glaze_tint);
    }
    vertex left=project(circle(1.037f,-0.54f,angle-0.05f),1);
    vertex right=project(circle(1.037f,-0.54f,angle+0.05f),1);
    leaf_vein(left,right,rgb(55,98,86),25);
}

static void restore_shape(habitat_rect_t r,int root_view)
{
    if(rect_empty(r))return;
    for(int y=r.top;y<r.bottom;y++){
        const size_t at=(size_t)y*HABITAT_W+r.left;
        const size_t bytes=(size_t)(r.right-r.left)*sizeof(*base);
        if(!root_view && y>=VESSEL_ROW){
            memcpy(base+at,vessel_color+at-VESSEL_OFFSET,bytes);
            memcpy(depth+at,vessel_depth+at-VESSEL_OFFSET,bytes);
        }else{
            memcpy(base+at,glass+at,bytes);
            memset(depth+at,0,bytes);
        }
    }
}

/* The edge filter reads the centre and four axial neighbours. For a
 * clear eight-pixel run the base copy and cleared mask are already final.
 * Call only inside the one-pixel border, never across a span boundary. */
static inline int empty_depth_run(const uint16_t *row)
{
    if(row[-1] || row[8])return 0;
    for(int x=0;x<8;x++)
        if(row[x] | row[x-HABITAT_W] | row[x+HABITAT_W])return 0;
    return 1;
}

static void soften_silhouette(habitat_rect_t r,int whole)
{
    if(rect_empty(r))return;
    if(!whole)copy_rect(baked,base,r);
    /* Align row pointers once. The innermost loops only visit the damage. */
    const int start=clip_i(r.left,1,HABITAT_W-1);
    const int end=clip_i(r.right,1,HABITAT_W-1);
    for(int y=clip_i(r.top,1,HABITAT_H-1);y<clip_i(r.bottom,1,HABITAT_H-1);y++){
        const unsigned offset=(unsigned)y*HABITAT_W;
        uint8_t *mask=NULL;
        int mask_left=0,mask_right=0;
        if(y>=HABITAT_FIELD_Y && y<HABITAT_FIELD_Y+HABITAT_FIELD_H){
            mask=occlusion+(y-HABITAT_FIELD_Y)*HABITAT_FIELD_W;
            mask_left=clip_i(start,HABITAT_FIELD_X,HABITAT_FIELD_X+HABITAT_FIELD_W);
            mask_right=clip_i(end,mask_left,HABITAT_FIELD_X+HABITAT_FIELD_W);
            if(!whole)memset(mask+mask_left-HABITAT_FIELD_X,0,(size_t)(mask_right-mask_left));
        }
        /* Below the contact-shadow rows a solid bowl pixel and its four
         * solid neighbors always give full coverage, even when overdrawn. */
        int core_left=end,core_right=end;
        if(!was_root && vessel_light==glass_light && y>=VESSEL_ROW+CONTACT_SHADOW_ROWS){
            const span_t opaque=vessel_core[y-VESSEL_ROW];
            core_left=clip_i(opaque.first,start,end);
            core_right=clip_i(opaque.last,core_left,end);
            const int covered_left=core_left>mask_left?core_left:mask_left;
            const int covered_right=core_right<mask_right?core_right:mask_right;
            if(covered_left<covered_right)
                memset(mask+covered_left-HABITAT_FIELD_X,32,(size_t)(covered_right-covered_left));
        }
        for(unsigned pass=0;pass<2;pass++){
            const int first=pass?core_right:start;
            const int last=pass?end:core_left;
            for(int x=first;x<last;x++){
                const unsigned at=offset+(unsigned)x;
                if(!depth[at]){
                    if(!(x&7) && last-x>=8 && empty_depth_run(depth+at)){
                        x+=7;
                        continue;
                    }
                    const unsigned left=at-1U,right=at+1U,above=at-HABITAT_W,below=at+HABITAT_W;
                    const unsigned occupied=(depth[left]>0)+(depth[right]>0)+(depth[above]>0)+(depth[below]>0);
                    if(occupied){
                        unsigned nearest=depth[left]>depth[right]?left:right;
                        if(depth[above]>depth[nearest])nearest=above;
                        if(depth[below]>depth[nearest])nearest=below;
                        baked[at]=mix(base[at],base[nearest],occupied*3U);
                        if(x>=mask_left && x<mask_right)mask[x-HABITAT_FIELD_X]=(uint8_t)(occupied*3U);
                    }
                    continue;
                }
                const unsigned exposed=(depth[at-1U]==0)+(depth[at+1U]==0)+
                    (depth[at-HABITAT_W]==0)+(depth[at+HABITAT_W]==0);
                const unsigned coverage=32U-exposed*5U;
                if(exposed)baked[at]=mix(glass[at],base[at],coverage);
                if(y>=4 && x>=3 && x+3<HABITAT_W && y<VESSEL_ROW+CONTACT_SHADOW_ROWS){
                    const unsigned z=depth[at];
                    const unsigned a=depth[at-4U*HABITAT_W-3U];
                    const unsigned b=depth[at-3U*HABITAT_W+3U];
                    const unsigned c=depth[at-2U*HABITAT_W+1U];
                    /* A steep discontinuity means another surface is close to
                     * the light-facing side of this pixel. */
                    const unsigned near=(a>z+420U && a<z+2500U)+
                                        (b>z+480U && b<z+2500U)+
                                        (c>z+560U && c<z+2600U);
                    if(near)baked[at]=mix(baked[at],rgb(38,54,41),near*3U);
                }
                if(x>=mask_left && x<mask_right)mask[x-HABITAT_FIELD_X]=(uint8_t)coverage;
            }
        }
    }
}

void habitat_bake(const habitat_view_t *view)
{
    const unsigned zoom=view->zoom>100U && !view->root_view && !view->life_view?view->zoom:100U;
    const int garden=!view->root_view && !view->life_view;
    const int full=!static_ready || glass_light!=view->daylight || static_zoom!=zoom ||
        was_garden!=garden || was_root!=view->root_view ||
        (!view->root_view && vessel_light!=glass_light);
    camera_scale=zoom/100.0f;
    camera_center=268.0f;
    ecosystem_view=view->life_view;
    surface_light=clip_u(view->daylight,100U);
    yaw_radians=view->yaw*(PI/180.0f);
    yaw_sin=sinf(yaw_radians);
    yaw_cos=cosf(yaw_radians);
    if(!static_ready){
        prepare_plant_mesh();
        prepare_rim();
        prepare_soil_texture();
    }
    if(glass_light!=view->daylight || was_garden!=garden || (garden && zoom!=static_zoom)){
        glass_light=view->daylight;
        if(garden){
            glass_lighting(glass_light);
            if(glass_light<=100U && glass_light%LIGHT_STEP==0){
                const unsigned index=glass_light/LIGHT_STEP;
                glass=enclosure_room[index];
                if(!(enclosure_ready&(1U<<index))){
                    build_enclosure_room(glass_light);
                    enclosure_ready|=1U<<index;
                }
            }else{
                glass=enclosure_fallback;
                build_enclosure_room(glass_light);
            }
            project_enclosure(zoom);
        }else if(glass_light<=100U && glass_light%LIGHT_STEP==0){
            const unsigned index=glass_light/LIGHT_STEP;
            glass=room[index];
            if(!(room_ready&(1U<<index))){
                backdrop(glass_light);
                room_ready|=1U<<index;
            }
        }else{
            glass=room_fallback;
            backdrop(glass_light);
        }
    }
    if(previous_palette!=ecosystem_view){
        previous_palette=ecosystem_view;
        prepare_glow();
    }
    if(full){
        memset(depth,0,sizeof(depth));
        memcpy(base,glass,sizeof(base));
        if(!view->root_view)draw_vessel(zoom,garden);
        static_ready=1;
        was_garden=garden;
        static_zoom=zoom;
        was_root=view->root_view;
    }else{
        restore_shape(previous_shape,view->root_view);
    }

    visible_crop=view->plant;
    visible_stage=view->stage;
    uptake_extent=view->uptake_extent;
    waterlog_at=view->waterlog_at;
    visible_canopy=visible_crop && visible_stage>=2?view->canopy:0;
    current_shape=(habitat_rect_t){0};
    tracking_shape=1;
    shadow_count=0;
    capture_soil_shadows=!view->root_view && !view->life_view && vessel_light==glass_light;
    if(garden)rotate_soil();
    if(view->root_view){
        camera_scale=0.36f;
        camera_center=75.0f;
        if(visible_canopy)plant(view);
    }else{
        if(garden && view->plant)plant(view);
        else if(!view->life_view && view->plant)seed(view->plant);
    }
    if(capture_soil_shadows)apply_soil_shadows();
    if(garden)vessel_emblem();
    tracking_shape=0;

    habitat_rect_t changed=previous_shape;
    if(full){
        memcpy(baked,base,sizeof(baked));
        memset(occlusion,0,sizeof(occlusion));
        changed=view->root_view?(habitat_rect_t){0}:vessel_shape;
        pending_bake=entire_habitat;
    }
    include_rect(&changed,current_shape);
    previous_shape=current_shape;
    if(!rect_empty(changed)){
        /* A change in occupancy also affects its immediate neighbors. */
        changed.left=clip_i(changed.left-4,0,HABITAT_W);
        changed.top=clip_i(changed.top-1,0,HABITAT_H);
        changed.right=clip_i(changed.right+4,0,HABITAT_W);
        changed.bottom=clip_i(changed.bottom+4,0,HABITAT_H);
        soften_silhouette(changed,full);
        include_rect(&pending_bake,changed);
    }
    if(garden)apply_front_glass(baked,full?entire_habitat:changed);
}

static span_t shade_row(const float *source,unsigned grid,uint8_t *dst)
{
    uint8_t quantized[LIFE_MAX_GRID+1];
    life_quantize_row(source,quantized,grid);
    quantized[grid]=quantized[grid-1U];
    unsigned left=0,right=grid;
    while(left<right && !quantized[left])left++;
    memset(dst,0,HABITAT_FIELD_W);
    if(left==right)return (span_t){0,0};
    while(!quantized[right-1U])right--;
    unsigned begin=(unsigned)clip_i((int)(left*HABITAT_FIELD_W/grid)-3,0,HABITAT_FIELD_W);
    unsigned end=clip_u((right+1U)*HABITAT_FIELD_W/grid+2U,HABITAT_FIELD_W);
    for(unsigned x=begin;x<end;x++){
        const unsigned u=map_x[x];
        const uint8_t *pair=quantized+(u>>5);
        dst[x]=(uint8_t)interpolate(pair[0],pair[1],u&31U);
    }
    return (span_t){(uint16_t)begin,(uint16_t)end};
}

static span_t join_span(span_t a,span_t b)
{
    if(!a.last)return b;
    if(!b.last)return a;
    return (span_t){a.first<b.first?a.first:b.first,a.last>b.last?a.last:b.last};
}

static void life_overlay(const life_sim_t *life,int reuse_rows)
{
    const unsigned n=life->grid;
    if(n!=mapped_grid){
        for(unsigned x=0;x<HABITAT_FIELD_W;x++){
            const sample_t u=sample_at(x,n,HABITAT_FIELD_W);
            map_x[x]=(uint16_t)((u.low<<5)|u.fraction);
        }
        for(unsigned y=0;y<HABITAT_FIELD_H;y++)map_y[y]=sample_at(y,n,HABITAT_FIELD_H);
        mapped_grid=n;
    }
    const float *field=life->mode==LIFE_MODE_LENIA?life->a:life->b;
    if(reuse_rows && !pattern_rows_ready){
        for(unsigned row=0;row<n;row++)
            pattern_bounds[row]=shade_row(field+(size_t)row*n,n,pattern_rows[row]);
        pattern_rows_ready=1;
    }
    uint8_t rows[2][HABITAT_FIELD_W];
    span_t bounds[2]={{0,0},{0,0}};
    unsigned row_at[2]={LIFE_MAX_GRID,LIFE_MAX_GRID};
    for(unsigned y=0;y<HABITAT_FIELD_H;y++){
        const sample_t v=map_y[y];
        const unsigned lo=v.low&1U,hi=v.high&1U;
        const uint8_t *lower,*upper;
        span_t now;
        if(reuse_rows){
            lower=pattern_rows[v.low];
            upper=pattern_rows[v.high];
            now=join_span(pattern_bounds[v.low],pattern_bounds[v.high]);
        }else{
            if(row_at[lo]!=v.low){
                bounds[lo]=shade_row(field+(size_t)v.low*n,n,rows[lo]);
                row_at[lo]=v.low;
            }
            if(row_at[hi]!=v.high){
                bounds[hi]=shade_row(field+(size_t)v.high*n,n,rows[hi]);
                row_at[hi]=v.high;
            }
            lower=rows[lo];
            upper=rows[hi];
            now=join_span(bounds[lo],bounds[hi]);
        }
        const unsigned at=(y+HABITAT_FIELD_Y)*HABITAT_W+HABITAT_FIELD_X;
        span_t previous=previous_spans[y];
        if(previous.last)
            memcpy(canvas+at+previous.first,baked+at+previous.first,
                   (previous.last-previous.first)*sizeof(*canvas));
        const span_t dirty=join_span(previous,now);
        if(dirty.last)
            include_rect(&presented_damage,(habitat_rect_t){HABITAT_FIELD_X+dirty.first,HABITAT_FIELD_Y+(int)y,
                         HABITAT_FIELD_X+dirty.last,HABITAT_FIELD_Y+(int)y+1});
        previous_spans[y]=now;
        const uint8_t *mask=occlusion+y*HABITAT_FIELD_W;
        for(unsigned x=now.first;x<now.last;x++){
            const unsigned a=lower[x],b=upper[x];
            if((a|b)<3U)continue;
            unsigned coverage=mask[x];
            if(coverage>=32U)continue;
            unsigned concentration=interpolate(a,b,v.fraction);
            if(concentration<3U)continue;
            unsigned strength=glow_alpha[concentration];
            if(coverage)strength=strength*(32U-coverage)>>5;
            if(was_garden)strength=strength*(32U-(visible_glass[at+x]&31U))>>5;
            canvas[at+x]=mix_glow(baked[at+x],glow[concentration],strength);
        }
    }
}

enum { SOIL_X=47, SOIL_Y=106, SOIL_W=346, SOIL_H=330 };

static unsigned soil_inset(unsigned depth_row)
{
    return 38U*depth_row*depth_row/(SOIL_H*SOIL_H);
}

static void root_branch(int x,int y,int length,int spread,unsigned seed,unsigned strand)
{
    const uint16_t core=rgb(225,192,133), tip=rgb(219,205,159);
    const int seg=length/15+1;
    const int start_x=x,start_y=y;
    for(int k=1;k<=seg;k++){
        const unsigned h=hash_at(seed,(unsigned)k);
        const int next_y=start_y+length*k/seg;
        const int next_x=start_x+spread*k*(seg+k)/(2*seg*seg)+(int)(h%9U)-4;
        if(next_y>=SOIL_Y+SOIL_H-4)break;
        const unsigned edge=soil_inset((unsigned)(next_y-SOIL_Y));
        if(next_x<SOIL_X+(int)edge+5 || next_x>SOIL_X+SOIL_W-(int)edge-5)break;
        const unsigned opacity=(unsigned)clip_i(27-k/2-(int)strand,8,28);
        if(strand<2U && length>67 && k*3<seg*2){
            line(canvas,x+1,y,next_x+1,next_y,rgb(62,43,27),22);
            line(canvas,x-1,y,next_x-1,next_y,core,12);
        }
        line(canvas,x,y,next_x,next_y,core,opacity);
        if(k>2 && k<seg && ((h>>9)&3U)!=0){
            int side=(h&512U)?1:-1;
            const int dx=side*(5+(int)((h>>14)&15U));
            const int dy=5+(int)((h>>17)&15U);
            const int x1=clip_i(next_x+dx,SOIL_X+(int)edge+5,SOIL_X+SOIL_W-(int)edge-5);
            const int y1=clip_i(next_y+dy,SOIL_Y,SOIL_Y+SOIL_H-5);
            line(canvas,next_x,next_y,x1,y1,tip,11U+(h&7U));
            if((h&31U)<12U)line(canvas,x1,y1,x1-side*3,y1-5,tip,8U);
        }
        x=next_x;
        y=next_y;
    }
}

static void roots(void)
{
    if(!visible_canopy)return;
    const unsigned n=visible_stage==2?(unsigned)clip_i(30+(int)visible_canopy,40,88):visible_canopy;
    const int spread=visible_crop==PLANT_CROP_LETTUCE?116:visible_crop==PLANT_CROP_BASIL?85:129;
    const int depth_limit=visible_crop==PLANT_CROP_LETTUCE?170:visible_crop==PLANT_CROP_BASIL?250:298;
    const int model_depth=SOIL_H*(3U+uptake_extent/9U)/HABITAT_SOIL_H;
    const int length=clip_i((int)n*depth_limit/100,0,model_depth-10);
    const unsigned branches=visible_stage==2?3U:5U+n/15U;
    root_branch(220,SOIL_Y+3,length,visible_crop==PLANT_CROP_TOMATO?-15:7,51,0);
    for(unsigned i=0;i<branches;i++){
        const unsigned h=hash_at(i,77U+visible_crop);
        const int sign=(i&1U)?1:-1;
        const int lead=(int)(h%45U)*length/145;
        const int lateral=sign*(19+(int)((h>>7)%100U)*spread*(int)n/10000);
        const int extension=length*(49+(int)((h>>16)%49U))/100-lead;
        if(extension>8)root_branch(220+sign*(int)(h%4U),SOIL_Y+6+lead,extension,lateral,h,2U+i%3U);
    }
}

static void soil_overlay(const habitat_soil_t *soil)
{
    sample_t xmap[SOIL_W];
    for(unsigned x=0;x<SOIL_W;x++)xmap[x]=sample_at(x,HABITAT_SOIL_W,SOIL_W);
    const uint16_t dry=rgb(121,83,54), wet=rgb(36,103,94);
    const uint16_t quartz=rgb(194,155,111), glass_edge=rgb(139,196,167);
    const uint16_t uptake_tint=rgb(193,153,85), pooled_tint=rgb(65,168,178);
    uint16_t earth[32][16];
    for(unsigned i=0;i<32;i++){
        const uint16_t tint=mix(dry,wet,i);
        for(unsigned g=0;g<16;g++){
            earth[i][g]=g<8?mix(tint,rgb(20,27,24),10U-g):
                             mix(tint,quartz,(g-7U)*2U);
        }
    }
    for(int y=SOIL_Y-23;y<SOIL_Y;y++){
        const int dy=SOIL_Y-4-y;
        for(int x=SOIL_X;x<SOIL_X+SOIL_W;x++){
            const int dx=x-(SOIL_X+SOIL_W/2);
            const int d=dx*dx*256/(173*173)+dy*dy*256/(20*20);
            if(d>256)continue;
            const unsigned at=(unsigned)y*HABITAT_W+(unsigned)x;
            if(depth[at])continue;
            const unsigned grain=hash_at((unsigned)x,(unsigned)y)&15U;
            const unsigned moist=(unsigned)clip_i(((int)soil->cell[(x-SOIL_X)*HABITAT_SOIL_W/SOIL_W]-350)*31/500,0,31);
            uint16_t top=earth[moist][grain];
            if(d>225)top=mix(top,glass_edge,(unsigned)(d-225)/2U);
            canvas[at]=top;
        }
    }
    static unsigned clumps[(SOIL_W+3)/4];
    for(unsigned y=0;y<SOIL_H;y++){
        /* The grain hash is constant over each 4x4 patch. */
        if(!(y&3U))
            for(unsigned i=0;i<(SOIL_W+3)/4;i++)clumps[i]=hash_at(i,y/4U);
        const sample_t v=sample_at(y,HABITAT_SOIL_H,SOIL_H);
        const uint16_t *near=soil->cell+(unsigned)v.low*HABITAT_SOIL_W;
        const uint16_t *far=soil->cell+(unsigned)v.high*HABITAT_SOIL_W;
        unsigned moisture[HABITAT_SOIL_W],weights[HABITAT_SOIL_W];
        for(unsigned i=0;i<HABITAT_SOIL_W;i++){
            moisture[i]=interpolate(near[i],far[i],v.fraction);
            weights[i]=uptake_extent?interpolate(plant_soil_root_weight(uptake_extent,i,v.low),
                                                 plant_soil_root_weight(uptake_extent,i,v.high),v.fraction):0;
        }
        const unsigned edge=soil_inset(y);
        for(unsigned x=edge;x<SOIL_W-edge;x++){
            const sample_t u=xmap[x];
            const unsigned medium=interpolate(moisture[u.low],moisture[u.high],u.fraction);
            const unsigned t=(unsigned)clip_i(((int)medium-350)*31/500,0,31);
            const unsigned dust=hash_at(x,y);
            const unsigned clump=clumps[x/4U];
            const unsigned grain=(3U*(dust&15U)+(clump&15U))/4U;
            uint16_t c=earth[t][grain];
            const int offset=abs((int)x-149);
            const unsigned rim=x-edge<SOIL_W-edge-1U-x?x-edge:SOIL_W-edge-1U-x;
            if(rim<7U)c=mix(c,glass_edge,24U-rim*3U);
            else{
                if(rim<22U)c=mix(c,rgb(42,77,64),(22U-rim)/2U);
                const unsigned vertical=(unsigned)clip_i(23-offset/5,0,23);
                if(vertical>3)c=mix(c,rgb(156,144,103),vertical/5U);
                if((dust&63U)==3U)c=mix(c,quartz,11U);
                if(((clump>>12)&31U)==7U)c=mix(c,rgb(54,46,35),5);
                if(((y+(clump>>27))/31U)%3U==2U)c=mix(c,rgb(33,35,27),5U);
                if(y<58U && offset<105)c=mix(c,quartz,(58U-y)/11U);
            }
            const unsigned weight=interpolate(weights[u.low],weights[u.high],u.fraction);
            if(weight)c=mix(c,uptake_tint,2U+clip_u(weight/21U,8U));
            if(waterlog_at && medium>=waterlog_at){
                const unsigned ripple=hash_at(x/9U,(y+(dust&1U))/3U);
                c=mix(c,pooled_tint,9U+((ripple&15U)==3U?8U:0U));
            }
            if(y<3U)c=mix(c,glass_edge,15U-y*3U);
            if(y>=SOIL_H-4U)c=mix(c,glass_edge,(y-SOIL_H+5U)*4U);
            canvas[(y+SOIL_Y)*HABITAT_W+SOIL_X+x]=c;
        }
    }
    /* The same field occupies the whole section. The rim follows its touch boundary. */
    roots();
}

static void compose(const life_sim_t *life,const habitat_soil_t *soil,int root_view,
                    int showcase,int pattern_changed)
{
    const int overlay=!root_view && life && life->grid && life->a && life->b;
    const int direct=showcase && !overlay;
    const int reuse_rows=showcase && overlay && life->grid==SHOWCASE_PATTERN_GRID;
    if(!reuse_rows || pattern_changed)pattern_rows_ready=0;
    presented_damage=pending_bake;
    if(root_view || previous_root || previous_overlay!=overlay || presented_baked!=direct){
        presented_damage=entire_habitat;
        memset(previous_spans,0,sizeof(previous_spans));
    }
    if(!direct)copy_rect(canvas,baked,presented_damage);
    pending_bake=(habitat_rect_t){0};
    previous_overlay=overlay;
    previous_root=root_view;
    presented_baked=direct;
    if(root_view && soil)soil_overlay(soil);
    else if(overlay)life_overlay(life,reuse_rows);
}

void habitat_compose(const life_sim_t *life,const habitat_soil_t *soil,int root_view)
{
    compose(life,soil,root_view,0,0);
}

void habitat_compose_showcase(const life_sim_t *life,int pattern_changed)
{
    compose(life,NULL,0,1,pattern_changed);
}

habitat_rect_t habitat_damage(void){return presented_damage;}

const uint16_t *habitat_pixels(void){return presented_baked?baked:canvas;}
const uint16_t *habitat_baked_pixels(void){return baked;}

void habitat_fill_surround(uint16_t *pixels,unsigned width,unsigned height,unsigned top)
{
    const int left=((int)width-HABITAT_W)/2;
    for(unsigned y=0;y<height;y++){
        const int sy=(int)y-(int)top;
        uint16_t *dest=pixels+y*width;
        const int scene_row=sy>=0 && sy<HABITAT_H;
        const int first=scene_row?clip_i(left,0,(int)width):(int)width;
        const int last=scene_row?clip_i(left+HABITAT_W,first,(int)width):first;
        for(int x=0;x<first;x++)
            dest[x]=room_rgb(room_light(x-left,sy,glass_light),x-left,sy);
        if(first<last)
            memcpy(dest+first,glass+(unsigned)sy*HABITAT_W+first-left,(last-first)*sizeof(*dest));
        for(int x=last;x<(int)width;x++)
            dest[x]=room_rgb(room_light(x-left,sy,glass_light),x-left,sy);
    }
}

int habitat_root_touch_to_pot(int x,int y,uint8_t *column)
{
    if(x<SOIL_X || x>=SOIL_X+SOIL_W || y<SOIL_Y-23 || y>=SOIL_Y+SOIL_H)return 0;
    if(y<SOIL_Y){
        const int dx=x-(SOIL_X+SOIL_W/2),dy=SOIL_Y-4-y;
        if(dx*dx*256/(173*173)+dy*dy*256/(20*20)>256)return 0;
    }else{
        const int edge=(int)soil_inset((unsigned)(y-SOIL_Y));
        if(x<SOIL_X+edge || x>=SOIL_X+SOIL_W-edge)return 0;
    }
    *column=(uint8_t)((x-SOIL_X)*255/(SOIL_W-1));
    return 1;
}

int habitat_touch_to_grid(int x,int y,unsigned grid,uint16_t *gx,uint16_t *gy)
{
    x-=HABITAT_X+HABITAT_FIELD_X;
    y-=HABITAT_Y+HABITAT_FIELD_Y;
    if(x<0 || x>=HABITAT_FIELD_W || y<0 || y>=HABITAT_FIELD_H || !grid)return 0;
    *gx=(uint16_t)((unsigned)x*grid/HABITAT_FIELD_W);
    *gy=(uint16_t)((unsigned)y*grid/HABITAT_FIELD_H);
    return 1;
}
