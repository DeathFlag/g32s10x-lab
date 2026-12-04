#include "squad_arena.h"

#include <stdbool.h>
#include <stddef.h>

#define RGB565(r, g, b) ((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3))

typedef squad_arena_point_t point_t;

typedef struct {
    squad_arena_emit_face_t emit;
    void *context;
    float camera_x, camera_z;
    uint32_t frame;
} arena_t;

typedef struct {
    uint16_t top, front, side, rear;
} material_t;

static const material_t ivory = {
    RGB565(252, 249, 225), RGB565(232, 234, 216),
    RGB565(181, 207, 199), RGB565(163, 190, 185),
};
static const material_t graphite = {
    RGB565(119, 171, 176), RGB565(87, 137, 147),
    RGB565(64, 111, 128), RGB565(52, 96, 108),
};

static point_t point(float x, float y, float z)
{
    return (point_t){x, y, z};
}

static void quad(const arena_t *arena, point_t a, point_t b, point_t c, point_t d,
                 uint16_t color, uint8_t flags)
{
    const squad_arena_face_t face = {{a, b, c, d}, color, 4U, flags};
    arena->emit(arena->context, &face);
}

static void triangle(const arena_t *arena, point_t a, point_t b, point_t c,
                     uint16_t color, uint8_t flags)
{
    const squad_arena_face_t face = {{a, b, c, {0, 0, 0}}, color, 3U, flags};
    arena->emit(arena->context, &face);
}

static void floor_panel(const arena_t *arena, float x0, float x1, float z0, float z1, float y,
                        uint16_t color, uint8_t flags)
{
    quad(arena, point(x0, y, z0), point(x0, y, z1), point(x1, y, z1), point(x1, y, z0),
         color, flags);
}

static void front_panel(const arena_t *arena, float x0, float x1, float y0, float y1, float z,
                        uint16_t color, uint8_t flags)
{
    quad(arena, point(x0, y0, z), point(x0, y1, z), point(x1, y1, z), point(x1, y0, z),
         color, flags);
}

/* Most upright parts share a footprint and a slightly raked upper section.
 * The floor hides their undersides. Elevated beams optionally emit a bottom. */
static void prism(const arena_t *arena, float x0, float x1, float y0, float y1, float z0, float z1,
                  float lean, const material_t *material, bool underside)
{
    const point_t a = point(x0, y0, z0), b = point(x1, y0, z0);
    const point_t c = point(x1, y0, z1), d = point(x0, y0, z1);
    const point_t A = point(x0 + lean, y1, z0), B = point(x1 + lean, y1, z0);
    const point_t C = point(x1 + lean, y1, z1), D = point(x0 + lean, y1, z1);
    quad(arena, a, A, B, b, material->front, 0);
    quad(arena, d, c, C, D, material->rear, 0);
    quad(arena, a, d, D, A, material->side, 0);
    quad(arena, b, B, C, c, material->side, 0);
    quad(arena, A, D, C, B, material->top, 0);
    if (underside)
        quad(arena, a, b, c, d, material->rear, 0);
}

static const material_t brick = {
    RGB565(227,209,191), RGB565(213,179,161), RGB565(193,164,157), RGB565(164,149,149)};
static const material_t stone = {
    RGB565(223,231,234), RGB565(205,216,221), RGB565(172,193,205), RGB565(157,178,193)};
static const material_t blue = {
    RGB565(134,172,181), RGB565(96,147,166), RGB565(77,119,143), RGB565(66,98,121)};
static const material_t wood = {
    RGB565(211,175,133), RGB565(175,141,113), RGB565(140,116,106), RGB565(121,104,99)};
static const material_t leaf = {
    RGB565(150,202,159), RGB565(117,181,146), RGB565(95,158,139), RGB565(82,141,132)};
static const uint8_t both=SQUAD_ARENA_DOUBLE_SIDED;

static void side_panel(const arena_t *a,float x,float z0,float z1,float y0,float y1,uint16_t c)
{
    quad(a,point(x,y0,z0),point(x,y1,z0),point(x,y1,z1),point(x,y0,z1),c,both);
}

static void pavement(const arena_t *a)
{
    for (int iz=-2;iz<7;++iz) {
        const float z=iz*8.f;
        for (int side=-1;side<=1;side+=2)
            for (int lane=0;lane<4;++lane) {
                float x=side*(13.9f+lane*7.f);
                floor_panel(a,x-3.5f,x+3.5f,z,z+8,-.13f,RGB565(160,177,175),both);
            }
        floor_panel(a,-6.8f,6.8f,z,z+8,0,RGB565(150,162,177),both);
        for (int side=-1;side<=1;side+=2) {
            float x=side*8.53f;
            floor_panel(a,x-1.73f,x+1.73f,z,z+8,.08f,RGB565(221,216,201),both);
            side_panel(a,side*6.81f,z,z+8,-.02f,.08f,RGB565(180,181,178));
            floor_panel(a,side*6.34f-.040f,side*6.34f+.040f,z,z+8,.010f,RGB565(238,224,173),both);
            for (unsigned i=0;i<4;++i)
                floor_panel(a,x-1.7f,x+1.7f,z+2*i,z+2*i+.035f,.087f,RGB565(193,192,181),both);
            floor_panel(a,x-.16f,x+.16f,z,z+8,.089f,RGB565(219,190,130),both);
        }
        if (iz!=0 && iz!=2 && iz!=4)
            floor_panel(a,-.055f,.055f,z+.6f,z+3.9f,.013f,RGB565(236,232,219),both);
    }
    for (unsigned crosswalk=0;crosswalk<3;++crosswalk) {
        const float z=3.1f+crosswalk*13.9f;
        for (int j=-5;j<=5;++j)
            floor_panel(a,j*1.02f-.26f,j*1.02f+.26f,z,z+1.68f,.016f,RGB565(231,231,219),both);
    }
}

static void shop(const arena_t *a,int side,float z,float length,float height,unsigned palette)
{
    const float facade=side*(10.2f+.42f*(palette%2)),x=facade+side*2.72f;
    const material_t *wall=palette%3==0?&brick:palette%3==1?&ivory:&stone;
    const uint16_t ink=RGB565(101,128,146), glass=RGB565(150,187,199);
    prism(a,x-2.72f,x+2.72f,0,height,z,z+length,0,wall,false);
    prism(a,x-2.84f,x+2.84f,height,height+.17f,z-.08f,z+length+.08f,0,&ivory,false);
    const float front=facade-side*.070f;
    for (int level=0;2.1f+level*2.05f<height;level++) {
        float y=.4f+level*2.05f;
        for (float dz=.48f;dz+1.2f<length;dz+=1.68f) {
            side_panel(a,front,z+dz,z+dz+1.33f,y,y+1.39f,ink);
            side_panel(a,front-side*.070f,z+dz+.075f,z+dz+1.25f,y+.10f,y+1.30f,glass);
            side_panel(a,front-side*.12f,z+dz+.60f,z+dz+.65f,y+.10f,y+1.30f,wall->front);
        }
        side_panel(a,front-side*.04f,z,z+length,y+1.49f,y+1.61f,wall->top);
        for (float dx=-2.29f;dx<2.1f;dx+=1.51f)
            front_panel(a,x+dx,x+dx+1.14f,y+.09f,y+1.37f,z-.075f,ink,both);
    }
    const float edge=facade-side*.76f, dz=z+.26f;
    const uint16_t awning=palette%2?RGB565(114,168,172):RGB565(211,149,141);
    for (unsigned i=0;i<8;i++) {
        const float za=dz+i*(length-.52f)/8.f,zb=za+(length-.52f)/8.f;
        uint16_t c=i%2?awning:RGB565(237,227,199);
        quad(a,point(front,2.71f,za),point(front,2.71f,zb),point(edge,2.51f,zb),point(edge,2.51f,za),c,both);
        side_panel(a,edge,za,zb,2.37f,2.51f,c);
    }
}

static void canopy(const arena_t *a,float x,float z)
{
    prism(a,x-.12f,x+.12f,.07f,2.1f,z-.12f,z+.12f,0,&wood,false);
    for (int layer=0;layer<2;++layer) {
        const float cx=x+layer*.26f, cz=z-layer*.11f, r=layer?.91f:1.16f, y=2.34f+layer*.59f;
        static const float oct[8][2]={{1,0},{.71f,.71f},{0,1},{-.71f,.71f},{-1,0},{-.71f,-.71f},{0,-1},{.71f,-.71f}};
        for (unsigned i=0;i<8;++i) {
            unsigned j=(i+1)&7;
            const point_t p=point(cx+oct[i][0]*r,y,cz+oct[i][1]*r),q=point(cx+oct[j][0]*r,y,cz+oct[j][1]*r);
            triangle(a,p,q,point(cx+.08f,y+.81f,cz-.12f),i<4?leaf.top:leaf.front,both);
            triangle(a,q,p,point(cx-.09f,y-.55f,cz+.08f),i<4?leaf.side:leaf.rear,both);
        }
    }
}

static void furniture(const arena_t *a,int side,float z,unsigned idx)
{
    const float x=side*7.40f;
    prism(a,x-.15f,x+.15f,.07f,.36f,z-.16f,z+.16f,0,&stone,false);
    prism(a,x-.056f,x+.056f,.33f,3.33f,z-.057f,z+.057f,0,&graphite,false);
    const float dx=side*.38f;
    prism(a,x-dx-.44f,x-dx+.44f,3.23f,3.35f,z-.15f,z+.15f,0,&graphite,true);
    if (idx%2==0) {
        side_panel(a,x-side*.07f,z+.02f,z+.62f,1.86f,2.86f,RGB565(93,162,172));
        side_panel(a,x-side*.084f,z+.12f,z+.49f,2.24f,2.35f,RGB565(238,229,203));
    }
    canopy(a,side*8.38f,z+2.f);
}

static void school(const arena_t *a)
{
    prism(a,-15,15,0,6.7f,37,43,0,&ivory,false);
    prism(a,-15.2f,15.2f,6.7f,7.f,36.86f,43.1f,0,&blue,false);
    for (int floor=0;floor<3;++floor)
        for (int i=-7;i<=7;++i) {
            float x=i*1.91f,y=.52f+floor*2.05f;
            front_panel(a,x-.74f,x+.74f,y,y+1.24f,36.91f,RGB565(113,147,166),both);
            front_panel(a,x-.62f,x-.02f,y+.12f,y+1.08f,36.83f,RGB565(164,194,201),both);
        }
    prism(a,-2.1f,2.1f,0,9.5f,35.8f,39.5f,0,&brick,false);
    prism(a,-2.28f,2.28f,9.49f,9.81f,35.61f,39.7f,0,&blue,false);
    front_panel(a,-1.37f,1.37f,.05f,2.81f,35.76f,graphite.side,both);
    const point_t mid=point(0,7.75f,35.72f);
    static const float clock[12][2]={{0,1},{.5f,.866f},{.866f,.5f},{1,0},{.866f,-.5f},{.5f,-.866f},{0,-1},{-.5f,-.866f},{-.866f,-.5f},{-1,0},{-.866f,.5f},{-.5f,.866f}};
    for(unsigned i=0;i<12;++i) {
        unsigned j=(i+1)%12;
        triangle(a,mid,point(clock[i][0],7.75f+clock[i][1],35.72f),point(clock[j][0],7.75f+clock[j][1],35.72f),ivory.top,both);
    }
    front_panel(a,-.045f,.05f,7.73f,8.46f,35.69f,graphite.rear,both);
    front_panel(a,-.04f,.56f,7.69f,7.79f,35.685f,graphite.rear,both);
}

void squad_arena_emit(float camera_x,float camera_z,uint32_t frame,squad_arena_emit_face_t emit,void *context)
{
    if (!emit) return;
    const arena_t a={emit,context,camera_x,camera_z,frame};
    pavement(&a);
    for (int side=-1;side<=1;side+=2) {
        for (unsigned i=0;i<5;++i) {
            float z=-9.f+i*8.8f+(side>0?1.6f:0.f);
            shop(&a,side,z,8.1f,5.45f+((i+(side>0))%3)*1.79f,i+(side>0));
            if (z>camera_z-3.f) furniture(&a,side,z+1.f,i);
        }
    }
    school(&a);
}
