#include "scene.h"
#include "graphics565.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

enum { TEX=32, MAX_TRIANGLES=850 };

typedef struct { float x,y,z,u,v; } point_t;
typedef struct {
    float camera_x,camera_y,sine,cosine,focal,center_x,center_y;
    unsigned count;
} scene_t;

static uint16_t backdrop[LAB_WIDTH*LAB_HEIGHT];
static uint16_t depth[LAB_WIDTH*LAB_HEIGHT];
static uint16_t road_tex[TEX*TEX],pylon_tex[TEX*TEX];
static graphics3d_triangle_t triangles[MAX_TRIANGLES];
static const graphics3d_texture_t road_image={road_tex,TEX*TEX,TEX,TEX,TEX};
static const graphics3d_texture_t pylon_image={pylon_tex,TEX*TEX,TEX,TEX,TEX};
static const graphics565_surface_t sky={backdrop,LAB_WIDTH*LAB_HEIGHT,LAB_WIDTH,LAB_HEIGHT,LAB_WIDTH};
static graphics565_context_t paint;

static uint16_t rgb(unsigned r,unsigned g,unsigned b)
{
    return (uint16_t)(((r>>3)<<11)|((g>>2)<<5)|(b>>3));
}

static uint32_t mix_hash(uint32_t x)
{
    x^=x>>16;
    x*=0x7feb352du;
    x^=x>>15;
    x*=0x846ca68bu;
    return x^(x>>16);
}

void lab_scene_init(void)
{
    for(unsigned y=0;y<TEX;y++)for(unsigned x=0;x<TEX;x++){
        const unsigned n=mix_hash(y*TEX+x)&15u;
        unsigned r=15+n,g=24+n,b=39+n;
        if(y==0 || x==0){r=25;g=36;b=51;}
        if(y==1 || x==1){r=9;g=15;b=31;}
        if((x==3 || x==29) && (y==5 || y==27)){r=57;g=76;b=101;}
        road_tex[y*TEX+x]=rgb(r,g,b);
        if(x==0 || y==0){r=31;g=48;b=77;}
        else if((x<4 || x>25) && y>10){r=12;g=37;b=50;}
        else if(y==7 || y==8){r=51;g=78;b=96;}
        else{r=28+n;g=37+n;b=58+n;}
        pylon_tex[y*TEX+x]=rgb(r,g,b);
    }
    int skyline[LAB_WIDTH];
    for(unsigned x=0;x<LAB_WIDTH;x++){
        float s=(float)x;
        skyline[x]=(int)(334.f-13.f*fabsf(sinf(s*.034f))-21.f*fabsf(sinf(s*.013f+.8f)));
    }
    for(unsigned y=0;y<LAB_HEIGHT;y++){
        for(unsigned x=0;x<LAB_WIDTH;x++){
            const int dx=(int)x-343,dy=(int)y-216;
            const unsigned radius=(unsigned)(dx*dx+dy*dy);
            const unsigned noise=mix_hash(x+y*LAB_WIDTH)&3u;
            unsigned r,g,b;
            if(y<335u){
                unsigned warm=y*y/3100u;
                r=8u+warm+noise;g=13u+y/21u;b=31u+y/9u;
                if(radius<63*63){
                    r=24u+(unsigned)(dy+63)/4u;
                    g=28u+(unsigned)(dy+63)/3u;
                    b=71u+(unsigned)(dy+63)/3u;
                    if(radius>59*59){r+=32;g+=29;b+=40;}
                    if((y%9u)<2u){r+=6;b+=16;}
                }else if(radius<73*73){
                    unsigned haze=(73u*73u-radius)/78u;
                    r+=haze;g+=haze/2u;b+=haze;
                }
                if((int)y>=skyline[x]){
                    r=12u+noise;g=25u+noise;b=41u+noise;
                    if((int)y==skyline[x]){r=34;g=58;b=82;}
                }
            }else{
                r=12u+noise;g=21u+noise;b=36u+noise;
            }
            backdrop[y*LAB_WIDTH+x]=rgb(r,g,b);
        }
    }
    for(unsigned i=0;i<104;i++){
        unsigned value=mix_hash(i+1201u),x=value%LAB_WIDTH,y=73u+(value>>11)%186u;
        int dx=(int)x-343,dy=(int)y-216;
        if(dx*dx+dy*dy>75*75){
            const unsigned shade=74u+((value>>22)&55u);
            backdrop[y*LAB_WIDTH+x]=rgb(shade,shade+24,shade+45);
            if(i%18u==0 && x+1<LAB_WIDTH)backdrop[y*LAB_WIDTH+x+1]=rgb(44,68,98);
        }
    }
}

static point_t world(float x,float y,float z)
{
    return (point_t){x,y,z,0.f,0.f};
}

static point_t camera(const scene_t *view,point_t p)
{
    const float y=p.y-view->camera_y;
    return (point_t){p.x-view->camera_x,y*view->cosine+p.z*view->sine,
                       p.z*view->cosine-y*view->sine,p.u,p.v};
}

static float distance(point_t p,unsigned plane)
{
    switch(plane){
        case 0:return p.z-.45f;
        case 1:return 1.25f*p.z+p.x;
        case 2:return 1.25f*p.z-p.x;
        case 3:return 1.62f*p.z+p.y;
        default:return 1.62f*p.z-p.y;
    }
}

static point_t interpolate(point_t a,point_t b,float t)
{
    return (point_t){a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,a.z+(b.z-a.z)*t,
                    a.u+(b.u-a.u)*t,a.v+(b.v-a.v)*t};
}

static graphics3d_vertex_t project(const scene_t *view,point_t p,unsigned light,unsigned perspective)
{
    const float reciprocal=1.f/p.z;
    const float depth_value=65400.f-20500.f*reciprocal;
    return (graphics3d_vertex_t){
        .x=(int32_t)((view->center_x+view->focal*p.x*reciprocal)*16.f),
        .y=(int32_t)((view->center_y-view->focal*p.y*reciprocal)*16.f),
        .z=(uint16_t)depth_value,.u=(int32_t)(p.u*65536.f),.v=(int32_t)(p.v*65536.f),
        .light=(uint8_t)light,.inv_w=perspective?(uint16_t)(24000.f*reciprocal):0,
    };
}

static void polygon(scene_t *view,const point_t *vertices,unsigned count,uint16_t color,
                    unsigned light,const graphics3d_texture_t *image,unsigned perspective)
{
    point_t first[12],second[12];
    point_t *source=first,*work=second;
    for(unsigned i=0;i<count;i++)source[i]=camera(view,vertices[i]);
    for(unsigned plane=0;plane<5 && count>=3;plane++){
        unsigned next=0;
        point_t a=source[count-1];
        float da=distance(a,plane);
        for(unsigned i=0;i<count;i++){
            point_t b=source[i];
            float db=distance(b,plane);
            if((da>=0)!=(db>=0))work[next++]=interpolate(a,b,da/(da-db));
            if(db>=0)work[next++]=b;
            a=b;da=db;
        }
        point_t *temporary=source;source=work;work=temporary;
        count=next;
    }
    if(count<3)return;
    const graphics3d_vertex_t anchor=project(view,source[0],light,perspective);
    graphics3d_vertex_t prior=project(view,source[1],light,perspective);
    for(unsigned i=2;i<count && view->count<MAX_TRIANGLES;i++){
        const graphics3d_vertex_t current=project(view,source[i],light,perspective);
        triangles[view->count++]=(graphics3d_triangle_t){{anchor,prior,current},image,color};
        prior=current;
    }
}

static void quad(scene_t *view,point_t a,point_t b,point_t c,point_t d,uint16_t color,
                 unsigned light,const graphics3d_texture_t *image,unsigned perspective)
{
    a.u=d.u=a.v=b.v=0.f;
    b.u=c.u=c.v=d.v=TEX-1.f;
    const point_t corners[]={a,b,c,d};
    polygon(view,corners,4,color,light,image,perspective);
}

static void box(scene_t *view,float x,float y,float z,float width,float height,float length,
                uint16_t color,const graphics3d_texture_t *image)
{
    const float xr=x+width,yr=y+height,zr=z+length;
    const point_t a=world(x,y,z),b=world(xr,y,z),c=world(xr,yr,z),d=world(x,yr,z);
    const point_t e=world(x,y,zr),f=world(xr,y,zr),g=world(xr,yr,zr),h=world(x,yr,zr);
    if(z>.1f)quad(view,a,b,c,d,color,215,image,!!image);
    if(view->camera_x<x)quad(view,e,a,d,h,color,168,image,!!image);
    if(view->camera_x>xr)quad(view,b,f,g,c,color,188,image,!!image);
    if(view->camera_y>yr)quad(view,d,c,g,h,color,255,image,!!image);
    if(view->camera_y<y)quad(view,a,e,f,b,color,140,image,!!image);
}

static float bend(float time,float distance_z)
{
    const float a=time*.093f;
    return 1.85f*(sinf(a+distance_z*.085f)-sinf(a));
}

static void strip(scene_t *view,float c0,float c1,float z0,float z1,float offset,float width,
                  float y,uint16_t color,const graphics3d_texture_t *image)
{
    quad(view,world(c0+offset,y,z0),world(c0+offset+width,y,z0),
              world(c1+offset+width,y,z1),world(c1+offset,y,z1),color,255,image,0);
}

static void scenery(scene_t *view,float travel)
{
    const float shift=fmodf(travel,4.f);
    for(int segment=24;segment>=0;segment--){
        const float z0=(float)segment*4.f-shift,z1=z0+4.f;
        const float c0=bend(travel,z0),c1=bend(travel,z1);
        strip(view,c0,c1,z0,z1,-2.82f,5.64f,0.f,0xffff,&road_image);
        strip(view,c0,c1,z0,z1,-2.80f,.080f,.015f,rgb(40,217,234),NULL);
        strip(view,c0,c1,z0,z1,2.72f,.080f,.015f,rgb(241,98,130),NULL);
        if(segment%2==0){
            const float end=z0+1.48f;
            strip(view,c0,bend(travel,end),z0,end,-.042f,.084f,.017f,rgb(90,120,135),NULL);
        }
    }
    const float stage=fmodf(travel,12.f);
    for(int gate=7;gate>=0;gate--){
        const float z=(float)gate*12.f+3.f-stage;
        if(z<.1f)continue;
        const float x=bend(travel,z);
        for(unsigned side=0;side<2;side++){
            const float dir=side?1.f:-1.f;
            const float px=x+dir*3.17f-.22f;
            const uint16_t neon=side?rgb(248,95,132):rgb(43,210,239);
            box(view,px,0.f,z,.42f,2.44f,.52f,0xffff,&pylon_image);
            box(view,px+.08f,.23f,z-.028f,.24f,1.82f,.052f,neon,NULL);
            box(view,px-.36f,0.f,z+.46f,1.18f,.30f,1.12f,rgb(38,55,78),NULL);
            const float far_x=x+dir*(5.6f+(float)((gate*3+(int)side)%4)*.39f);
            box(view,far_x,-.2f,z+2.8f,1.15f,1.8f+(float)((gate+(int)side)%4)*.45f,
                1.10f,rgb(142,166,203),&pylon_image);
        }
        if(gate%2==0){
            box(view,x-3.35f,2.41f,z,6.70f,.18f,.28f,rgb(21,42,66),NULL);
            box(view,x-2.50f,2.42f,z-.019f,5.f,.040f,.046f,rgb(108,215,227),NULL);
        }
    }
}

static void vehicle(scene_t *view,float travel,int steering)
{
    const float z=3.72f,x=bend(travel,z)+(float)steering*.0121f;
    const float y=.47f+.06f*sinf(travel*1.1f);
    const float turn=(float)steering*.0018f;
#define P(a,b,c) world(x+(a)+(c)*turn,y+(b),z+(c))
    const point_t tail_l=P(-.63f,0,-.88f),tail_r=P(.63f,0,-.88f);
    const point_t wing_l=P(-.98f,.07f,-.37f),wing_r=P(.98f,.07f,-.37f);
    const point_t nose_l=P(-.22f,.13f,1.00f),nose_r=P(.22f,.13f,1.00f);
    const point_t top_l=P(-.34f,.48f,-.41f),top_r=P(.34f,.48f,-.41f);
    const point_t mid_l=P(-.24f,.34f,.42f),mid_r=P(.24f,.34f,.42f);
    const uint16_t steel=rgb(85,157,181),bright=rgb(199,228,237),glass=rgb(29,79,111);
    quad(view,tail_l,tail_r,top_r,top_l,steel,195,NULL,0);
    quad(view,tail_l,wing_l,nose_l,top_l,steel,225,NULL,0);
    quad(view,tail_r,wing_r,nose_r,top_r,steel,175,NULL,0);
    quad(view,nose_l,nose_r,mid_r,mid_l,bright,255,NULL,0);
    quad(view,top_l,top_r,mid_r,mid_l,glass,255,NULL,0);
    quad(view,wing_l,top_l,mid_l,nose_l,bright,245,NULL,0);
    quad(view,wing_r,top_r,mid_r,nose_r,bright,215,NULL,0);
    quad(view,P(-.53f,.12f,-.895f),P(-.19f,.12f,-.895f),P(-.19f,.24f,-.895f),P(-.53f,.24f,-.895f),
         rgb(32,247,221),255,NULL,0);
    quad(view,P(.19f,.12f,-.895f),P(.53f,.12f,-.895f),P(.53f,.24f,-.895f),P(.19f,.24f,-.895f),
         rgb(32,247,221),255,NULL,0);
    quad(view,P(-.45f,.16f,-.89f),P(-.24f,.16f,-.89f),P(-.27f,.09f,-1.29f),P(-.40f,.09f,-1.42f),
         rgb(80,171,235),255,NULL,0);
    quad(view,P(.24f,.16f,-.89f),P(.45f,.16f,-.89f),P(.40f,.09f,-1.42f),P(.27f,.09f,-1.29f),
         rgb(80,171,235),255,NULL,0);
#undef P
}

static const uint8_t glyphs[26][7]={
    {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{14,17,16,16,16,17,14},
    {30,17,17,17,17,17,30},{31,16,16,30,16,16,31},{31,16,16,30,16,16,16},
    {14,17,16,23,17,17,15},{17,17,17,31,17,17,17},{31,4,4,4,4,4,31},
    {7,2,2,2,18,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17},{17,25,21,19,17,17,17},{14,17,17,17,17,17,14},
    {30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},
    {15,16,16,14,1,1,30},{31,4,4,4,4,4,4},{17,17,17,17,17,17,14},
    {17,17,17,17,17,10,4},{17,17,17,21,21,27,17},{17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4},{31,1,2,4,8,16,31},
};

static void fill(uint16_t *pixels,unsigned stride,unsigned x,unsigned y,unsigned width,
                 unsigned height,uint16_t color)
{
    for(unsigned row=0;row<height;row++)for(unsigned col=0;col<width;col++)
        pixels[(y+row)*stride+x+col]=color;
}

static void text(uint16_t *pixels,unsigned stride,unsigned x,unsigned y,unsigned scale,
                 const char *label,uint16_t color)
{
    for(;*label;label++,x+=6u*scale){
        if(*label<'A' || *label>'Z')continue;
        const uint8_t *glyph=glyphs[*label-'A'];
        for(unsigned row=0;row<7;row++)for(unsigned col=0;col<5;col++)
            if(glyph[row]&(16u>>col))fill(pixels,stride,x+col*scale,y+row*scale,scale,scale,color);
    }
}

static void overlay(uint16_t *pixels,unsigned stride,unsigned paused)
{
    const uint16_t pale=rgb(214,235,243),cyan=rgb(67,221,225),mute=rgb(135,178,204);
    const uint16_t bg=rgb(10,20,38),line=rgb(30,57,77);
    fill(pixels,stride,24,24,36,3,cyan);
    text(pixels,stride,24,40,4,"RIFT CIRCUIT",pale);
    fill(pixels,stride,24,82,432,1,line);
    fill(pixels,stride,0,790,480,64,bg);
    fill(pixels,stride,0,790,480,1,line);
    text(pixels,stride,25,818,2,"DRAG TO STEER",mute);
    fill(pixels,stride,350,803,105,35,line);
    text(pixels,stride,364,814,2,paused?"RESUME":"PAUSE",cyan);
}

int lab_scene_draw(uint16_t *pixels,uint32_t width,uint32_t height,uint32_t stride,
                   uint32_t frame,int steer,unsigned paused,int mode,lab_draw_stats_t *stats)
{
    if(!pixels || width!=LAB_WIDTH || height!=LAB_HEIGHT || stride<width || !stats)
        return -1;
    const uint32_t start=lab_now_us();
    graphics565_surface_t surface={pixels,(size_t)stride*height,width,height,stride};
    const graphics565_command_t command={
        .op=GRAPHICS565_BLIT,.dst=&surface,.rect={0,0,width,height},.src=&sky,
    };
    uint32_t fence;
    int rc=graphics565_submit(&paint,&command,1,GRAPHICS565_CPU,NULL,&fence);
    if(rc)return rc;
    do{rc=graphics565_poll(&paint,fence);}while(rc==GRAPHICS565_PENDING);
    if(rc)return rc;
    graphics3d_target_t target={
        .color=pixels,.depth=depth,.color_count=(size_t)stride*height,.depth_count=LAB_WIDTH*LAB_HEIGHT,
        .width=width,.height=height,.color_stride=stride,.depth_stride=LAB_WIDTH,
    };
    const uint32_t composition=lab_now_us();
    /* The final 64 rows contain opaque UI. Skip geometry outside that viewport. */
    const float travel=(float)(frame%36000u)*.105f;
    scene_t view={
        .camera_x=(float)steer*.0035f,.camera_y=2.42f,.sine=.20846f,.cosine=.97803f,
        .focal=.97f*(float)width,.center_x=.5f*(float)width,.center_y=.51f*(float)height,
    };
    scenery(&view,travel);
    vehicle(&view,travel,steer);
    uint32_t top=790,bottom=0;
    for(unsigned i=0;i<view.count;i++)for(unsigned j=0;j<3;j++){
        const int32_t y=triangles[i].v[j].y;
        const uint32_t row=y<0?0u:y>=790*16?790u:(uint32_t)y/16u;
        if(row<top)top=row;
        if(row+1u>bottom)bottom=row+1u;
    }
    if(bottom>790u)bottom=790u;
    const graphics3d_rect_t viewport={0,top,width,bottom>top?bottom-top:0};
    const uint32_t generated=lab_now_us();
    rc=graphics3d_clear_depth(&target,&viewport,GRAPHICS3D_DEPTH_FAR);
    if(rc)return rc;
    const uint32_t cleared=lab_now_us();
    rc=graphics3d_draw(&target,&viewport,triangles,view.count,mode,&stats->raster);
    if(rc)return rc;
    const uint32_t rastered=lab_now_us();
    overlay(pixels,stride,paused);
    const uint32_t end=lab_now_us();
    stats->compose_us=composition-start+cleared-generated;stats->geometry_us=generated-composition;
    stats->raster_us=rastered-cleared;stats->overlay_us=end-rastered;
    return 0;
}
