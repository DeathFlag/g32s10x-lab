#include "squad_render.h"

#include "squad_arena.h"
#include "squad_hud.h"
#include "squad_models.h"
#include "squad_students.h"
#include "squad_particles.h"

#include <math.h>
#include <string.h>

enum { VERTICES = 12288, TRIANGLES = 10000, MODEL_VERTICES = SQUAD_MODEL_MAX_VERTICES, MODEL_BONES = 32 };
static const float near_plane = .43f;

typedef struct { float x, y, z; } vec3_t;
typedef struct { vec3_t eye, right, up, forward; float focal, center_y; } camera_t;
typedef struct { float m[3][3]; vec3_t t; } transform_t;
typedef struct {
    uint16_t *pixels;
    unsigned stride;
    camera_t camera;
    unsigned nv, nt;
    uint32_t cycle;
} renderer_t;
typedef struct { vec3_t camera; int index; } work_vertex_t;

static _Alignas(64) uint16_t depth[SQUAD_WIDTH * SQUAD_HEIGHT];
static graphics3d_vertex_t vertices[VERTICES];
static graphics3d_indexed_triangle_t triangles[TRIANGLES];
static work_vertex_t work[MODEL_VERTICES];
static vec3_t posed[MODEL_VERTICES];
static transform_t bones[MODEL_BONES];
extern const uint16_t squad_sky_pixels[512*448];
static float minf(float a, float b) { return a < b ? a : b; }
static float maxf(float a, float b) { return a > b ? a : b; }
static float clampf(float x, float lo, float hi) { return minf(maxf(x, lo), hi); }
static vec3_t add(vec3_t a, vec3_t b) { return (vec3_t){a.x+b.x,a.y+b.y,a.z+b.z}; }
static vec3_t sub(vec3_t a, vec3_t b) { return (vec3_t){a.x-b.x,a.y-b.y,a.z-b.z}; }
static vec3_t scale(vec3_t v, float a) { return (vec3_t){v.x*a,v.y*a,v.z*a}; }
static float dot(vec3_t a, vec3_t b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
static vec3_t cross(vec3_t a, vec3_t b)
{
    return (vec3_t){a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
}
static vec3_t unit(vec3_t v)
{
    return scale(v, 1.f/sqrtf(dot(v,v)));
}

static uint16_t mix565(uint16_t a, uint16_t b, unsigned k)
{
    const unsigned inverse = 32U-k;
    const unsigned red = ((a>>11)*inverse+(b>>11)*k+16U)>>5;
    const unsigned green = (((a>>5)&63U)*inverse+((b>>5)&63U)*k+16U)>>5;
    const unsigned blue = ((a&31U)*inverse+(b&31U)*k+16U)>>5;
    return (uint16_t)(red*2048U+green*32U+blue);
}

static uint16_t shade565(uint16_t paint, unsigned value)
{
    const unsigned red = ((paint>>11)*value+128U)>>8;
    const unsigned green = (((paint>>5)&63U)*value+128U)>>8;
    const unsigned blue = ((paint&31U)*value+128U)>>8;
    return (uint16_t)(red*2048U+green*32U+blue);
}

static camera_t camera_at(const squad_sim_t *sim)
{
    const squad_camera_t *c = &sim->camera;
    vec3_t eye = {c->eye_x,c->eye_y,c->eye_z};
    vec3_t aim = {c->aim_x,c->aim_y,c->aim_z};
    float focal = (c->focal_scale+.13f-.17f*c->chase)*SQUAD_WIDTH;
    float center_y = 427.f-21.f*c->chase;
    /* Keep the whole formation inside the portrait view during the chase. */
    eye.x -= .73f*c->chase;
    eye.y -= .88f*c->chase;
    eye.z += .39f*c->chase;
    if (sim->phase == SQUAD_VICTORY || sim->phase == SQUAD_DEFEAT) {
        const float t = (float)sim->phase_ticks * .009f;
        eye = (vec3_t){.42f*cosf(t),1.66f,5.34f-.19f*sinf(t)};
        aim = (vec3_t){0.f,.90f,0.f};
        focal = 727.f;
        center_y = 432.f;
    }
    const vec3_t forward = unit(sub(aim,eye));
    const vec3_t right = unit(cross((vec3_t){0,1,0},forward));
    return (camera_t){eye,right,cross(forward,right),forward,focal,center_y};
}

static vec3_t view_point(const camera_t *camera, vec3_t point)
{
    const vec3_t rel = sub(point,camera->eye);
    return (vec3_t){dot(rel,camera->right),dot(rel,camera->up),dot(rel,camera->forward)};
}

static bool screen_point(const camera_t *camera, vec3_t view, float *x, float *y)
{
    if (view.z < near_plane)
        return false;
    const float factor = camera->focal/view.z;
    *x = SQUAD_WIDTH*.5f+view.x*factor;
    *y = camera->center_y-view.y*factor;
    return true;
}

bool squad_screen_ground(const squad_sim_t *sim, unsigned x, unsigned y, float *wx, float *wz)
{
    if (x >= SQUAD_WIDTH || y >= 746 || y < 100 ||
        sim->phase == SQUAD_VICTORY || sim->phase == SQUAD_DEFEAT)
        return false;
    const camera_t c = camera_at(sim);
    const vec3_t ray = add(c.forward,add(scale(c.right,((float)x-SQUAD_WIDTH*.5f)/c.focal),
                                       scale(c.up,(c.center_y-(float)y)/c.focal)));
    if (ray.y >= -.015f)
        return false;
    const vec3_t hit = add(c.eye,scale(ray,-c.eye.y/ray.y));
    *wx = clampf(hit.x,-8.1f,8.1f);
    *wz = clampf(hit.z,-4.5f,31.2f);
    return true;
}

static int append_vertex(renderer_t *r, vec3_t point)
{
    float x, y;
    if (r->nv >= VERTICES || !screen_point(&r->camera,point,&x,&y))
        return -1;
    graphics3d_vertex_t *v = &vertices[r->nv];
    v->x = (int32_t)(clampf(x,-4000,4000)*16.f);
    v->y = (int32_t)(clampf(y,-4000,4000)*16.f);
    /* Reciprocal view depth stays affine across the projected triangle. */
    v->z = (uint16_t)clampf(65520.f - 28000.f/point.z,0.f,65519.f);
    v->light = 255;
    return (int)r->nv++;
}

static void indexed(renderer_t *r, int a, int b, int c, uint16_t paint, bool two_sided)
{
    if (a<0 || b<0 || c<0 || r->nt >= TRIANGLES)
        return;
    const graphics3d_vertex_t *p = &vertices[a];
    const graphics3d_vertex_t *q = &vertices[b];
    const graphics3d_vertex_t *s = &vertices[c];
    const int64_t left = (int64_t)(q->x-p->x)*(s->y-p->y);
    const int64_t right = (int64_t)(q->y-p->y)*(s->x-p->x);
    if (left == right || (!two_sided && left < right))
        return;
    if ((p->x<0 && q->x<0 && s->x<0) ||
        (p->x>=SQUAD_WIDTH*16 && q->x>=SQUAD_WIDTH*16 && s->x>=SQUAD_WIDTH*16) ||
        (p->y<0 && q->y<0 && s->y<0) ||
        (p->y>=SQUAD_HEIGHT*16 && q->y>=SQUAD_HEIGHT*16 && s->y>=SQUAD_HEIGHT*16))
        return;
    triangles[r->nt++] = (graphics3d_indexed_triangle_t){
        {(uint16_t)a,(uint16_t)b,(uint16_t)c},GRAPHICS3D_INDEXED_SOLID,paint};
}

static void clipped(renderer_t *r, const vec3_t *input, unsigned n, uint16_t paint, bool two_sided)
{
    vec3_t output[6];
    unsigned count = 0;
    vec3_t previous = input[n-1];
    for (unsigned i = 0; i < n; ++i) {
        const vec3_t current = input[i];
        if ((current.z < near_plane) != (previous.z < near_plane)) {
            const float t = (near_plane-previous.z)/(current.z-previous.z);
            vec3_t intersection = add(previous,scale(sub(current,previous),t));
            intersection.z = near_plane;
            output[count++] = intersection;
        }
        if (current.z >= near_plane)
            output[count++] = current;
        previous = current;
    }
    if (count < 3)
        return;
    int dst[6];
    for (unsigned i = 0; i < count; ++i)
        dst[i] = append_vertex(r,output[i]);
    for (unsigned i = 2; i < count; ++i)
        indexed(r,dst[0],dst[i-1],dst[i],paint,two_sided);
}

static void world_face(renderer_t *r, const vec3_t *world, unsigned n,
                       uint16_t paint, bool two_sided)
{
    vec3_t view[4];
    for (unsigned i = 0; i < n; ++i)
        view[i] = view_point(&r->camera,world[i]);
    clipped(r,view,n,paint,two_sided);
}

static void arena_face(void *context, const squad_arena_face_t *face)
{
    renderer_t *r = context;
    vec3_t world[4];
    for (unsigned i = 0; i < face->count; ++i)
        world[i] = (vec3_t){face->vertices[i].x,face->vertices[i].y,face->vertices[i].z};
    uint16_t paint = face->color;
    if (!(face->flags & SQUAD_ARENA_EMISSIVE)) {
        const float z = view_point(&r->camera,world[0]).z;
        const unsigned fog = (unsigned)clampf((z-20.f)*.55f,0.f,10.f);
        paint = mix565(paint,0x748e,fog);
    }
    world_face(r,world,face->count,paint,(face->flags & SQUAD_ARENA_DOUBLE_SIDED)!=0);
}

static vec3_t apply(const transform_t *matrix, vec3_t p)
{
    return (vec3_t){matrix->m[0][0]*p.x+matrix->m[0][1]*p.y+matrix->m[0][2]*p.z+matrix->t.x,
                    matrix->m[1][0]*p.x+matrix->m[1][1]*p.y+matrix->m[1][2]*p.z+matrix->t.y,
                    matrix->m[2][0]*p.x+matrix->m[2][1]*p.y+matrix->m[2][2]*p.z+matrix->t.z};
}

static transform_t local_bone(vec3_t pivot, float pitch, float roll)
{
    const float sp=sinf(pitch),cp=cosf(pitch),sr=sinf(roll),cr=cosf(roll);
    transform_t t = {{{cr,-sr*cp,sr*sp},{sr,cr*cp,-cr*sp},{0,sp,cp}},{0,0,0}};
    t.t = sub(pivot,apply(&t,pivot));
    return t;
}

static void compose_bone(transform_t *t, const transform_t *parent)
{
    const transform_t local = *t;
    t->t = apply(parent,local.t);
    for (unsigned i = 0; i < 3; ++i)
        for (unsigned j = 0; j < 3; ++j)
            t->m[i][j] = parent->m[i][0]*local.m[0][j] +
                         parent->m[i][1]*local.m[1][j] +
                         parent->m[i][2]*local.m[2][j];
}

static squad_model_id_t model_for(unsigned kind)
{
    static const squad_model_id_t by_kind[] = {
        SQUAD_MODEL_MEDIC, SQUAD_MODEL_SCOUT, SQUAD_MODEL_ARTIFICER, SQUAD_MODEL_VANGUARD,
        SQUAD_MODEL_RIDER, SQUAD_MODEL_GANG_LEADER, SQUAD_MODEL_SHIELD_GUARD, SQUAD_MODEL_ARMORED_BOSS,
    };
    return by_kind[kind];
}

static void actor_mesh(renderer_t *r, const squad_actor_t *actor, unsigned tick, bool victory)
{
    const squad_model_t *model = squad_opponent_get(model_for(actor->kind));
    if (!model || model->vertex_count > MODEL_VERTICES || model->joint_count > MODEL_BONES)
        return;
    const bool allied = actor->kind < SQUAD_SCOUT;
    const float speed = minf(.95f,2.f*sqrtf(actor->vx*actor->vx+actor->vz*actor->vz));
    const float step = sinf((float)(tick%1280U)*.19634954f+actor->kind*.73f);
    const float idle = sinf((float)(tick%1250U)*.05026548f+actor->kind*.91f);
    const float action = (actor->shot_wait>=10 && actor->shot_wait<=55) ?
                         maxf(0.f,1.f-(float)(tick%9U)*.135f) : 0.f;
    for (unsigned i = 0; i < model->joint_count; ++i) {
        const squad_model_joint_t *j = &model->joints[i];
        float pitch = 0.f, roll = 0.f;
        if (actor->kind==SQUAD_BOSS) {
            if (i==SQUAD_BONE_BODY) pitch=-.035f*action+.009f*idle;
        } else {
            const bool hoshino=actor->kind==SQUAD_VANGUARD, kayoko=actor->kind==SQUAD_MARKSMAN;
            const bool konoka=actor->kind==SQUAD_PULSE, hina=actor->kind==SQUAD_SUPPORT;
            const float swing=step*speed;
            const float set=victory?0.f:1.f;
            switch (i) {
            case SQUAD_BONE_BODY:
                pitch=speed*.11f+idle*.014f;
                roll=hoshino?-.074f:konoka?.087f:kayoko?-.034f:.014f;
                break;
            case SQUAD_BONE_HEAD:
                pitch=(kayoko?.074f:hoshino?.043f:-.018f)+idle*.027f-speed*.05f;
                roll=hoshino?.113f:konoka?-.132f:kayoko?.046f:.021f;
                break;
            case SQUAD_BONE_ARM_L:
                pitch=(kayoko?-.14f:-.53f)-set*.18f-swing*.20f;
                roll=kayoko?-.14f:hoshino?.58f:hina?.54f:.23f;
                if (victory && konoka) {pitch=-.84f;roll=-.54f;}
                break;
            case SQUAD_BONE_ARM_R:
                pitch=(kayoko?-.09f:hoshino?-.81f:hina?-.54f:-.32f)-set*(kayoko?.70f:.20f)+swing*.12f;
                roll=hoshino?-.35f:hina?-.39f:kayoko?.04f:-.18f;
                break;
            case SQUAD_BONE_FOREARM_L:
                pitch=kayoko?-.30f:hoshino?-.99f:hina?-.77f:-.60f;
                if (victory && konoka) pitch=-1.27f+idle*.13f;
                break;
            case SQUAD_BONE_FOREARM_R:
                pitch=(kayoko?-.20f:hoshino?-.80f:hina?-.91f:-.73f)-set*(kayoko?.49f:.07f)-action*.13f;
                break;
            case SQUAD_BONE_THIGH_L:
                pitch=swing*.66f+(hoshino?.12f:konoka?-.12f:.025f);roll=hoshino?-.13f:konoka?.067f:-.056f;break;
            case SQUAD_BONE_THIGH_R:
                pitch=-swing*.66f+(konoka?.09f:-.056f);roll=konoka?-.067f:.064f;break;
            case SQUAD_BONE_SHIN_L: pitch=.077f+maxf(0.f,-swing)*.70f;break;
            case SQUAD_BONE_SHIN_R: pitch=.077f+maxf(0.f,swing)*.70f;break;
            case SQUAD_BONE_HAIR:
                pitch=idle*.040f+speed*(.12f+.13f*step);roll=.028f*idle+.085f*swing;break;
            default: break;
            }
        }
        const vec3_t pivot = {j->x*.001f,j->y*.001f,j->z*.001f};
        transform_t pose = local_bone(pivot,pitch,roll);
        if (j->parent >= 0 && (unsigned)j->parent < i)
            compose_bone(&pose,&bones[(unsigned)j->parent]);
        bones[i] = pose;
    }
    const float sn = sinf(actor->heading), cs = cosf(actor->heading);
    const float bob =  (allied ? .013f : .028f)*idle + fabsf(step)*speed*.037f;
    const vec3_t origin = {actor->x,actor->y+bob,actor->z};
    const vec3_t center = view_point(&r->camera,add(origin,(vec3_t){0,1.f,0}));
    float px, py;
    const float radius = actor->kind == SQUAD_BOSS ? 2.9f : 1.65f;
    if (center.z < near_plane-radius)
        return;
    if (center.z>radius && screen_point(&r->camera,center,&px,&py)) {
        const float screen_radius = radius*r->camera.focal/(center.z-radius);
        if (px<-screen_radius || px>SQUAD_WIDTH+screen_radius ||
            py<-screen_radius || py>SQUAD_HEIGHT+screen_radius)
            return;
    }
    for (unsigned i = 0; i < model->vertex_count; ++i) {
        const squad_model_vertex_t *v = &model->vertices[i];
        vec3_t local = {v->x*.001f,v->y*.001f,v->z*.001f};
        if (v->bone < model->joint_count)
            local = apply(&bones[v->bone],local);
        const vec3_t rotated = {local.x*cs+local.z*sn,local.y,local.z*cs-local.x*sn};
        const float figure_scale=actor->kind==SQUAD_BOSS?1.32f:1.f;
        posed[i] = rotated;
        work[i].camera = view_point(&r->camera,add(origin,scale(rotated,figure_scale)));
        work[i].index = -1;
    }
    for (unsigned i = 0; i < model->face_count; ++i) {
        const squad_model_face_t *f = &model->faces[i];
        unsigned a=f->vertex[0], b=f->vertex[1], c=f->vertex[2];
        const bool double_sided = (f->flags & SQUAD_FACE_TWO_SIDED)!=0;
        const vec3_t va=work[a].camera, vb=work[b].camera, vc=work[c].camera;
        if ((!double_sided && dot(va,cross(sub(vb,va),sub(vc,va)))>=0.f) ||
            (va.z<near_plane && vb.z<near_plane && vc.z<near_plane))
            continue;
        uint16_t paint = f->color;
        if (!(f->flags & SQUAD_FACE_EMISSIVE)) {
            const vec3_t n = cross(sub(posed[b],posed[a]),sub(posed[c],posed[a]));
            const float size2 = dot(n,n);
            float l = size2>0.f ? dot(n,(vec3_t){-.38f,.88f,-.29f})/sqrtf(size2) : 0.f;
            if (double_sided) l=fabsf(l);
            const unsigned value = l>.62f ? 255U : l>.14f ? 233U : l>-.27f ? 208U : 183U;
            const unsigned tone=(f->flags & SQUAD_FACE_SOFT_LIGHT) ? 221U+(value-183U)*34U/72U : value;
            paint = (f->flags & SQUAD_FACE_PORTRAIT) ? 0xffffU : shade565(paint,tone);
        }
        if (actor->hit_flash && !victory)
            paint = mix565(paint,allied?0xff97:0xffff,actor->hit_flash>6U?12U:6U);
        if (va.z>=near_plane && vb.z>=near_plane && vc.z>=near_plane) {
            if (work[a].index<0) work[a].index = append_vertex(r,va);
            if (work[b].index<0) work[b].index = append_vertex(r,vb);
            if (work[c].index<0) work[c].index = append_vertex(r,vc);
            indexed(r,work[a].index,work[b].index,work[c].index,paint,true);
        } else {
            const vec3_t polygon[] = {va,vb,vc};
            clipped(r,polygon,3,paint,true);
        }
    }
}

static int raster(renderer_t *r, const graphics3d_target_t *target, graphics3d_stats_t *sum)
{
    const graphics3d_indexed_batch_t batch = {
        .vertices=vertices,.vertex_count=r->nv,.triangles=triangles,.triangle_count=r->nt,
        .textures=NULL,.texture_count=0
    };
    graphics3d_stats_t s;
    const int result = graphics3d_draw_indexed(target,0,&batch,GRAPHICS3D_INCREMENTAL,&s);
    if (result == GRAPHICS3D_OK) {
        sum->submitted_triangles += s.submitted_triangles;
        sum->rasterized_triangles += s.rasterized_triangles;
        sum->covered_pixels += s.covered_pixels;
        sum->depth_passed_pixels += s.depth_passed_pixels;
    }
    r->nv = r->nt = 0;
    return result;
}

static void copy_sky(uint16_t *to,const uint16_t *from,unsigned count)
{
    if (((uintptr_t)to | (uintptr_t)from) & 3U) {
        memcpy(to,from,(size_t)count*sizeof(uint16_t));
        return;
    }
    while (count>=16U) {
        __builtin_memcpy(__builtin_assume_aligned(to,4),
                         __builtin_assume_aligned(from,4),32U);
        from+=16;
        to+=16;
        count-=16;
    }
    if (count) memcpy(to,from,(size_t)count*sizeof(uint16_t));
}

static void backdrop(renderer_t *r)
{
    const unsigned offset=(unsigned)clampf(16.f+16.f*r->camera.forward.x,0,32) & ~1U;
    for (unsigned y=0;y<SQUAD_HEIGHT;++y) {
        const unsigned row=y<448U?y:447U;
        copy_sky(r->pixels+y*r->stride,squad_sky_pixels+row*512U+offset,SQUAD_WIDTH);
    }
}

static void ellipse(renderer_t *r, float x, float z, float width, float length,
                    float y, uint16_t paint, bool ring)
{
    static const float circle[][2] = {
        {1,0},{.866f,.5f},{.5f,.866f},{0,1},{-.5f,.866f},{-.866f,.5f},
        {-1,0},{-.866f,-.5f},{-.5f,-.866f},{0,-1},{.5f,-.866f},{.866f,-.5f},
    };
    for (unsigned i = 0, j = 11; i < 12; j=i++) {
        const vec3_t outer_a={x+width*circle[j][0],y,z+length*circle[j][1]};
        const vec3_t outer_b={x+width*circle[i][0],y,z+length*circle[i][1]};
        const vec3_t inner_b={x+width*circle[i][0]*.86f,y,z+length*circle[i][1]*.86f};
        const vec3_t inner_a={x+width*circle[j][0]*.86f,y,z+length*circle[j][1]*.86f};
        const vec3_t points[]={outer_a,outer_b,ring?inner_b:(vec3_t){x,y,z},inner_a};
        world_face(r,points,ring?4U:3U,paint,true);
    }
}

static void victory_stage(renderer_t *r, uint32_t tick)
{
    const vec3_t floor[]={{-8,-.03f,6},{-8,-.03f,-6},{8,-.03f,-6},{8,-.03f,6}};
    world_face(r,floor,4,0xc6d8,true);
    ellipse(r,0,0,2.55f,1.25f,.006f,0xe79c,false);
    ellipse(r,0,0,2.55f,1.25f,.018f,0x7c95,true);
    for (int i=0;i<2;++i) {
        const float y=.55f+.37f*i;
        const vec3_t rail[]={{-7,y,-3.7f},{7,y,-3.7f},{7,y+.045f,-3.7f},{-7,y+.045f,-3.7f}};
        world_face(r,rail,4,0xf7de,true);
    }
    for (int i=-5;i<=5;++i) {
        const float x=i*1.18f;
        const vec3_t post[]={{x,0,-3.7f},{x+.035f,0,-3.7f},{x+.035f,.96f,-3.7f},{x,.96f,-3.7f}};
        world_face(r,post,4,0x956f,true);
    }
    (void)tick;
}

static int finish_actor_batch(renderer_t *r,const graphics3d_target_t *target,
                              graphics3d_stats_t *stats)
{
    if (r->nv + SQUAD_MODEL_MAX_VERTICES + 128U < VERTICES &&
        r->nt + SQUAD_MODEL_MAX_FACES + 128U < TRIANGLES) return GRAPHICS3D_OK;
    return raster(r,target,stats);
}

static int draw_student(renderer_t *r,const graphics3d_target_t *target,const squad_actor_t *a,
                        const squad_sim_t *sim,bool victory,graphics3d_stats_t *stats)
{
    const vec3_t eye=view_point(&r->camera,(vec3_t){a->x,a->y,a->z});
    const float sn=sinf(a->heading),cs=cosf(a->heading);
    const vec3_t axes[]={r->camera.right,r->camera.up,r->camera.forward};
    squad_student_view_t view={.offset={eye.x,eye.y,eye.z},.focal=r->camera.focal,.center_y=r->camera.center_y};
    for (unsigned row=0;row<3;++row) {
        view.axis[row][0]=1.32f*(-axes[row].x*cs+axes[row].z*sn);
        view.axis[row][1]=1.32f*axes[row].y;
        view.axis[row][2]=1.32f*(axes[row].x*sn+axes[row].z*cs);
    }
    unsigned clip=STUDENT_IDLE;
    uint32_t ms=sim->frame*20U+a->kind*53U;
    if (victory) {clip=STUDENT_WIN_START;ms=sim->phase_ticks*20U;}
    else if (a->cast_ticks && a->vx*a->vx+a->vz*a->vz<.09f) {
        clip=STUDENT_SKILL;
        ms=360U+(54U-a->cast_ticks)*38U;
    } else if (a->vx*a->vx+a->vz*a->vz>.09f) clip=STUDENT_MOVE;
    else if (sim->phase==SQUAD_DEPLOY) clip=STUDENT_FORMATION;
    else if (a->shot_wait>0U) clip=STUDENT_ATTACK;
    return squad_student_draw(target,a->kind,clip,ms,&view,stats);
}

static int victory_actor(renderer_t *r,const graphics3d_target_t *target,const squad_sim_t *sim,unsigned i,graphics3d_stats_t *stats)
{
    static const float place_x[] = {1.35f,.46f,-.46f,-1.35f};
    static const float places_z[] = {-.10f,.15f,.18f,-.11f};
    static const float heading[] = {-.27f,.06f,.17f,.28f};
    squad_actor_t hero = sim->allies[i];
    hero.kind = (uint8_t)i;
    hero.hit_flash = 0;
    hero.x = place_x[i];
    hero.y = 0;
    hero.z = places_z[i];
    hero.heading = heading[i];
    hero.vx = hero.vz = 0.f;
    ellipse(r,hero.x,hero.z,.40f,.25f,.027f,0x6b8e,false);
    return draw_student(r,target,&hero,sim,true,stats);
}

static void gather_lights(renderer_t *r,const squad_sim_t *sim,squad_render_stats_t *stats,
                          squad_particles_job_t *job)
{
    for (unsigned i=0;i<SQUAD_EFFECTS && stats->light_count<SQUAD_LIGHTS;++i) {
        const squad_effect_t *fx=&sim->effects[i];
        if (!fx->active || fx->kind==SQUAD_FX_ORDER)
            continue;
        const vec3_t v=view_point(&r->camera,(vec3_t){fx->x,fx->y+.09f,fx->z});
        float x,y;
        if (screen_point(&r->camera,v,&x,&y) && x>0 && x<SQUAD_WIDTH && y>0 && y<SQUAD_HEIGHT) {
            const unsigned strength=(fx->duration-fx->age)*185U/fx->duration;
            const bool warm=fx->kind==SQUAD_FX_HIT || fx->kind==SQUAD_FX_BREAK;
            stats->lights[stats->light_count++]=(squad_light_t){(int16_t)x,(int16_t)y,(uint8_t)strength,warm};
            if (job->count<SQUAD_PARTICLES_MAX_SOURCES && strength>25U) {
                const unsigned radius=(unsigned)clampf(fx->radius*r->camera.focal/v.z*.67f,3.f,120.f);
                job->sources[job->count++]=(squad_particle_source_t){
                    (int16_t)x,(int16_t)y,(uint16_t)(i*197U+fx->kind*17U),(uint8_t)radius,
                    (uint8_t)strength,warm,
                };
            }
        }
    }
}

static void draw_effects(renderer_t *r, const squad_sim_t *sim)
{
    static const uint16_t palette[]={0xfee5,0xff23,0x56ff,0x6ff0,0x42fc};
    for (unsigned i=0;i<SQUAD_SHOTS;++i) {
        const squad_shot_t *p=&sim->shots[i];
        if (!p->active) continue;
        const vec3_t tip={p->x,p->y,p->z};
        const vec3_t tail={p->x-p->vx*.065f,p->y-p->vy*.065f,p->z-p->vz*.065f};
        const vec3_t v=view_point(&r->camera,tip), b=view_point(&r->camera,tail);
        float x,y,u,w;
        if (!screen_point(&r->camera,v,&x,&y) || !screen_point(&r->camera,b,&u,&w))
            continue;
        const unsigned size=(unsigned)clampf(35.f/v.z,1.f,7.f);
        const uint16_t paint=p->enemy?0xfd30:palette[p->kind%5U];
        if (!squad_hud_shot(r->pixels,r->stride,depth,x,y,u,w,v.z,size,paint))
            continue;
        squad_hud_diamond(r->pixels,r->stride,(int)x,(int)y,(int)size+1,0xffde);
    }
    for (unsigned i=0;i<SQUAD_EFFECTS;++i) {
        const squad_effect_t *fx=&sim->effects[i];
        if (!fx->active || fx->kind==SQUAD_FX_ORDER) continue;
        const vec3_t v=view_point(&r->camera,(vec3_t){fx->x,fx->y+.1f,fx->z});
        float x,y;
        if (!screen_point(&r->camera,v,&x,&y) || x<0 || x>=SQUAD_WIDTH || y<0 || y>=SQUAD_HEIGHT)
            continue;
        const float age=(float)fx->age/(float)fx->duration;
        const unsigned radius=(unsigned)clampf(fx->radius*r->camera.focal/v.z*(.25f+age*.58f),2,120);
        squad_hud_sparks(r->pixels,r->stride,(int)x,(int)y,radius,i+sim->frame/11U,
                         palette[fx->kind],(unsigned)(10.f*(1.f-age)));
    }
}

int squad_render(uint16_t *pixels,unsigned stride,const squad_sim_t *sim,squad_render_stats_t *stats,
                 squad_light_begin_t begin,squad_light_finish_t finish,bool use_v0)
{
    if (!pixels || !sim || !stats || stride<SQUAD_WIDTH)
        return GRAPHICS3D_INVALID;
    memset(stats,0,sizeof(*stats));
    renderer_t r={.pixels=pixels,.stride=stride,.camera=camera_at(sim),.cycle=sim->cycle};
    const bool victory=sim->phase==SQUAD_VICTORY || sim->phase==SQUAD_DEFEAT;
    const graphics3d_target_t target={pixels,depth,(size_t)stride*SQUAD_HEIGHT,
        SQUAD_WIDTH*SQUAD_HEIGHT,SQUAD_WIDTH,SQUAD_HEIGHT,stride,SQUAD_WIDTH};
    squad_particles_job_t particle_job={.frame=sim->frame};
    uint32_t particle_ticket=0;
    if (!victory) gather_lights(&r,sim,stats,&particle_job);
    if (use_v0 && particle_job.count)
        (void)squad_particles_submit(&particle_job,&particle_ticket);
    if (begin) begin(stats->lights,stats->light_count,sim->frame);
    uint32_t start=squad_now_us();
    backdrop(&r);
    int rc=graphics3d_clear_depth(&target,0,GRAPHICS3D_DEPTH_FAR);
    stats->background_us=squad_now_us()-start;
    if (rc) {
        if (particle_ticket) (void)squad_particles_discard(particle_ticket);
        return rc;
    }
    start=squad_now_us();
    if (victory)
        victory_stage(&r,sim->phase_ticks);
    else
        squad_arena_emit(r.camera.eye.x,r.camera.eye.z,sim->frame,arena_face,&r);
    rc=raster(&r,&target,&stats->raster);
    stats->arena_us=squad_now_us()-start;
    if (rc) {
        if (particle_ticket) (void)squad_particles_discard(particle_ticket);
        return rc;
    }
    start=squad_now_us();
    if (victory) {
        for (unsigned i=0;!rc && i<SQUAD_ALLIES;++i) {
            rc=victory_actor(&r,&target,sim,i,&stats->raster);
            if (!rc) rc=finish_actor_batch(&r,&target,&stats->raster);
        }
    } else {
        for (unsigned i=0;!rc && i<SQUAD_ALLIES;++i) {
            const squad_actor_t *a=&sim->allies[i];
            if (!a->active) continue;
            ellipse(&r,a->x,a->z,.47f,.32f,.019f,0x7baf,false);
            if (sim->selected==i)
                ellipse(&r,a->x,a->z,.60f,.59f,.029f,0x5fbd,true);
            if (sim->orders[i].hold)
                ellipse(&r,sim->orders[i].x,sim->orders[i].z,.40f,.40f,.029f,0x7ff5,true);
            rc=draw_student(&r,&target,a,sim,false,&stats->raster);
            if (!rc) rc=finish_actor_batch(&r,&target,&stats->raster);
        }
        for (unsigned i=0;!rc && i<SQUAD_ENEMIES;++i) {
            const squad_actor_t *a=&sim->enemies[i];
            if (!a->active) continue;
            const float size=a->kind==SQUAD_BOSS?1.04f:.64f;
            ellipse(&r,a->x,a->z,size,size*.7f,.021f,0x4aeb,false);
            actor_mesh(&r,a,sim->frame,false);
            rc=finish_actor_batch(&r,&target,&stats->raster);
        }
    }
    if (!rc) rc=raster(&r,&target,&stats->raster);
    stats->actors_us=squad_now_us()-start;
    if (rc) {
        if (particle_ticket) (void)squad_particles_discard(particle_ticket);
        return rc;
    }
    start=squad_now_us();
    if (!victory) draw_effects(&r,sim);
    if (particle_job.count) {
        squad_particles_result_t trails;
        if (particle_ticket && !squad_particles_poll(particle_ticket,&trails)) {
            stats->v0_rendered=1;
            (void)squad_particles_timing(particle_ticket,&stats->particle_timing);
        } else {
            if (particle_ticket) (void)squad_particles_discard(particle_ticket);
            squad_particles_reference(&particle_job,&trails);
            stats->cpu_particles=1;
        }
        for (unsigned i=0;i<trails.count;++i)
            squad_hud_trail(pixels,stride,&trails.trails[i]);
    }
    if (finish) finish(pixels,stride);
    stats->effects_us=squad_now_us()-start;
    start=squad_now_us();
    squad_hud(pixels,stride,sim);
    stats->hud_us=squad_now_us()-start;
    return GRAPHICS3D_OK;
}
