#include "squad_students.h"
#include "assets/sd_size.h"
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

extern int LZ4_decompress_safe(const char *,char *,int,int);
extern const uint8_t squad_student_lz4[],squad_student_lz4_end[];
enum { MAX_JOINTS=160, MAX_PART_VERTICES=8200, MAX_PART_FACES=8200, CLIP_EXTRA=2048 };
enum { STUDENT_COUNT=4, MAX_STUDENT_PARTS=32, SKIN_HASH_SIZE=16384 };
typedef struct {
    uint32_t vertices,triangles,parts,materials,clips;
    uint16_t nv,nt,np,nm,nj,nc;
} model_t;
typedef struct { int16_t xyz[3]; uint8_t uv[2],j[4],w[3],light; } vertex_t;
typedef struct { uint32_t first; uint16_t count,mat,cutout,bias,base,nv; } part_t;
typedef struct { uint32_t pixels; uint16_t w,h; } material_t;
typedef struct { uint32_t map,faces; uint16_t nv,nt; } lod_t;
typedef struct { uint32_t samples,visibility; uint16_t frames,millis,bits,pad; } clip_t;
#if (defined(__riscv_xingenicaie) && __RISCV_FEATURE_AIE_BITS == 128) || defined(SQUAD_TEST_VECTOR_SKIN)
#define SQUAD_VECTOR_SKIN 1
typedef float skin_vector_t __attribute__((vector_size(16)));
typedef union {
    float lane[4];
    skin_vector_t vector;
} skin_column_t;
typedef struct { skin_column_t column[4]; } matrix_t;
#else
typedef struct { float m[3][4]; } matrix_t;
#endif
typedef struct { float x,y,z,u,v,light; } point_t;
_Static_assert(sizeof(model_t)==32 && sizeof(part_t)==16 && sizeof(vertex_t)==16 &&
               sizeof(clip_t)==16 && sizeof(material_t)==8,"Student package ABI");
static _Alignas(64) uint8_t data[SD_RAW_SIZE];
static matrix_t palette[MAX_JOINTS];
static point_t camera_points[MAX_PART_VERTICES];
static graphics3d_vertex_t projected[MAX_PART_VERTICES+CLIP_EXTRA];
static graphics3d_indexed_triangle_t batch_faces[MAX_PART_FACES+CLIP_EXTRA];
static const uint16_t *skin_reuse[STUDENT_COUNT][MAX_STUDENT_PARTS][2];
static int ready;


/* Texture coordinates and lighting may differ at seams. Only identical
 * rest positions, joint indices, and weights can share a skin transform. */
static uint32_t skin_hash(const vertex_t *vertex)
{
    uint32_t hash = 2166136261U;
    for (unsigned axis = 0; axis < 3; ++axis)
        hash = (hash ^ (uint16_t)vertex->xyz[axis]) * 16777619U;
    for (unsigned joint = 0; joint < 4; ++joint)
        hash = (hash ^ vertex->j[joint]) * 16777619U;
    for (unsigned weight = 0; weight < 3; ++weight)
        hash = (hash ^ vertex->w[weight]) * 16777619U;
    return hash;
}

static bool same_skin(const vertex_t *a, const vertex_t *b)
{
    return !memcmp(a->xyz,b->xyz,sizeof(a->xyz)) &&
           !memcmp(a->j,b->j,sizeof(a->j)) &&
           !memcmp(a->w,b->w,sizeof(a->w));
}

static bool pack_skin_reuse(const vertex_t *vertices,const uint16_t *lod_map,unsigned count,
                            uint16_t *canonical,uint16_t *hash_table)
{
    unsigned capacity = 1;
    while (capacity < 2U*count)
        capacity *= 2U;
    const unsigned mask = capacity - 1U;
    memset(hash_table,0,capacity*sizeof(*hash_table));
    bool has_duplicates = false;
    for (unsigned i = 0; i < count; ++i) {
        const vertex_t *vertex = &vertices[lod_map?lod_map[i]:i];
        unsigned slot = skin_hash(vertex) & mask;
        while (hash_table[slot]) {
            const unsigned previous = hash_table[slot] - 1U;
            if (same_skin(vertex,&vertices[lod_map?lod_map[previous]:previous]))
                break;
            slot = (slot+1U) & mask;
        }
        if (!hash_table[slot])
            hash_table[slot] = (uint16_t)(i+1U);
        canonical[i] = hash_table[slot] - 1U;
        has_duplicates |= canonical[i] != i;
    }
    return has_duplicates;
}

static bool asset_has(uint32_t offset, size_t bytes)
{
    return offset <= sizeof(data) && bytes <= sizeof(data)-offset;
}

static void prepare_skin_reuse(void)
{
    static const unsigned lod_count = 2;
    const model_t *models = (const model_t *)(data+16U);
    const uint32_t *levels = (const uint32_t *)(data+sizeof(data)-STUDENT_COUNT*sizeof(*levels));
    size_t vertex_count = 0;
    for (unsigned id = 0; id < STUDENT_COUNT; ++id) {
        const model_t *model = &models[id];
        if (model->np > MAX_STUDENT_PARTS ||
            !asset_has(model->parts,model->np*sizeof(part_t)) ||
            !asset_has(model->vertices,model->nv*sizeof(vertex_t)) ||
            !asset_has(levels[id],model->np*sizeof(lod_t)))
            return;
        const part_t *parts = (const part_t *)(data+model->parts);
        const lod_t *lod = (const lod_t *)(data+levels[id]);
        for (unsigned part = 0; part < model->np; ++part) {
            if (parts[part].base+parts[part].nv > model->nv ||
                parts[part].nv > SKIN_HASH_SIZE/2U || lod[part].nv > parts[part].nv ||
                !asset_has(lod[part].map,lod[part].nv*sizeof(uint16_t)))
                return;
            const uint16_t *lod_map = (const uint16_t *)(data+lod[part].map);
            for (unsigned i = 0; i < lod[part].nv; ++i)
                if (lod_map[i] >= parts[part].nv)
                    return;
            vertex_count += parts[part].nv+lod[part].nv;
        }
    }

    uint16_t *hash_table = malloc(SKIN_HASH_SIZE*sizeof(*hash_table));
    uint16_t *canonical = malloc(vertex_count*sizeof(*canonical));
    if (!hash_table || !canonical) {
        free(hash_table);
        free(canonical);
        return;
    }
    for (unsigned id = 0; id < STUDENT_COUNT; ++id) {
        const model_t *model = &models[id];
        const part_t *parts = (const part_t *)(data+model->parts);
        const lod_t *lod = (const lod_t *)(data+levels[id]);
        const vertex_t *vertices = (const vertex_t *)(data+model->vertices);
        for (unsigned part = 0; part < model->np; ++part) {
            for (unsigned level = 0; level < lod_count; ++level) {
                const uint16_t *lod_map = level?(const uint16_t *)(data+lod[part].map):NULL;
                const unsigned count = level?lod[part].nv:parts[part].nv;
                if (pack_skin_reuse(vertices+parts[part].base,lod_map,count,canonical,hash_table)) {
                    skin_reuse[id][part][level] = canonical;
                    canonical += count;
                }
            }
        }
    }
    free(hash_table);
}

int squad_students_init(void)
{
    if (ready) return ready>0?0:-1;
    const int packed=(int)((uintptr_t)squad_student_lz4_end-(uintptr_t)squad_student_lz4);
    int size=LZ4_decompress_safe((const char *)squad_student_lz4,(char *)data,packed,sizeof(data));
    uint32_t header[4];
    memcpy(header,data,sizeof(header));
    ready=(size==(int)sizeof(data) && header[0]==0x31445342U && header[1]==3U &&
           header[2]==4U && header[3]==sizeof(data))?1:-1;
    if (ready>0) prepare_skin_reuse();
    return ready>0?0:-1;
}

static void pose(const model_t *m,const clip_t *clip,uint32_t time,const squad_student_view_t *view)
{
    const float frame=(float)time*(clip->frames-1U)/clip->millis;
    const unsigned a=(unsigned)frame,b=a+1U<clip->frames?a+1U:a;
    const float t=frame-a, scale=1.f/(float)(1U<<clip->bits);
    const int16_t *source=(const int16_t *)(data+clip->samples);
    const int16_t *first=source+(size_t)a*m->nj*12U,*next=source+(size_t)b*m->nj*12U;
    for (unsigned i=0;i<m->nj;++i,first+=12,next+=12) {
        float local[12];
        for (unsigned j=0;j<12;++j) local[j]=(first[j]+(next[j]-first[j])*t)*scale;
        for (unsigned r=0;r<3;++r) {
            const float *v=view->axis[r];
            for (unsigned c=0;c<4;++c) {
                float k=v[0]*local[c]+v[1]*local[c+4]+v[2]*local[c+8];
                const float value=c==3?k+view->offset[r]:k*(1.f/4096.f);
#ifdef SQUAD_VECTOR_SKIN
                palette[i].column[c].lane[r]=value;
#else
                palette[i].m[r][c]=value;
#endif
            }
        }
    }
}

#ifdef SQUAD_VECTOR_SKIN
static inline skin_vector_t skin_splat(float value)
{
    return (skin_vector_t){value, value, value, value};
}

static inline skin_vector_t skin_transform(const matrix_t *m, skin_vector_t x,
                                           skin_vector_t y, skin_vector_t z)
{
    /* Match the scalar RV32 operations and rounding, with no fused multiply-add. */
    const skin_vector_t xy = m->column[0].vector*x + m->column[1].vector*y;
    const skin_vector_t xyz = xy + m->column[2].vector*z;
    return xyz + m->column[3].vector;
}

static inline __attribute__((always_inline)) point_t skin(const vertex_t *v,float tex_u,float tex_v)
{
    const skin_vector_t x=skin_splat(v->xyz[0]), y=skin_splat(v->xyz[1]), z=skin_splat(v->xyz[2]);
    skin_vector_t value=skin_transform(&palette[v->j[0]],x,y,z);
    if (v->w[0]!=255U) {
        value*=skin_splat(v->w[0]);
        const unsigned weights[]={0,v->w[1],v->w[2],255U-v->w[0]-v->w[1]-v->w[2]};
        for (unsigned j=1;j<4 && weights[j];++j) {
            const skin_vector_t transformed=skin_transform(&palette[v->j[j]],x,y,z);
            value+=transformed*skin_splat((float)weights[j]);
        }
        value*=skin_splat(1.f/255.f);
    }
    return (point_t){value[0],value[1],value[2],v->uv[0]*tex_u,v->uv[1]*tex_v,v->light};
}
#else
static point_t skin(const vertex_t *v,float tex_u,float tex_v)
{
    const float x=v->xyz[0],y=v->xyz[1],z=v->xyz[2];
    const matrix_t *m=&palette[v->j[0]];
    float value[3];
    for (unsigned r=0;r<3;++r) {
        const float *row=m->m[r];
        value[r]=row[0]*x+row[1]*y+row[2]*z+row[3];
    }
    if (v->w[0]!=255U) {
        for (unsigned r=0;r<3;++r) value[r]*=v->w[0];
        const unsigned weights[]={0,v->w[1],v->w[2],255U-v->w[0]-v->w[1]-v->w[2]};
        for (unsigned j=1;j<4 && weights[j];++j) {
            m=&palette[v->j[j]];
            for (unsigned r=0;r<3;++r) {
                const float *row=m->m[r];
                value[r]+=(row[0]*x+row[1]*y+row[2]*z+row[3])*weights[j];
            }
        }
        for (unsigned r=0;r<3;++r) value[r]*=(1.f/255.f);
    }
    return (point_t){value[0],value[1],value[2],v->uv[0]*tex_u,v->uv[1]*tex_v,v->light};
}

#endif

static int32_t coord(float v)
{
    return (int32_t)(v<-64000.f?-64000.f:v>64000.f?64000.f:v);
}
static graphics3d_vertex_t project(point_t p,const squad_student_view_t *v,unsigned width,unsigned bias)
{
    const float w=1.f/p.z;
    const float depth=65520.f-28000.f*w-bias;
    return (graphics3d_vertex_t){.x=coord(8.f*width+16.f*p.x*v->focal*w),
        .y=coord(16.f*(v->center_y-p.y*v->focal*w)),.z=(uint16_t)(depth<0?0:depth),
        .u=(int32_t)(p.u*65536.f),.v=(int32_t)(p.v*65536.f),.light=(uint8_t)p.light};
}

static point_t at_near(point_t a,point_t b)
{
    const float t=(.43f-a.z)/(b.z-a.z);
    return (point_t){a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,.43f,
                     a.u+(b.u-a.u)*t,a.v+(b.v-a.v)*t,a.light+(b.light-a.light)*t};
}
static void append(unsigned *count,unsigned i,unsigned j,unsigned k,unsigned width,unsigned height)
{
    const graphics3d_vertex_t a=projected[i],b=projected[j],c=projected[k];
    const int32_t right=(int32_t)width*16,bottom=(int32_t)height*16;
    if ((a.x<0&&b.x<0&&c.x<0)||(a.y<0&&b.y<0&&c.y<0)||
        (a.x>=right&&b.x>=right&&c.x>=right)||(a.y>=bottom&&b.y>=bottom&&c.y>=bottom)) return;
    int32_t minx=a.x<b.x?a.x:b.x,maxx=a.x>b.x?a.x:b.x;
    int32_t miny=a.y<b.y?a.y:b.y,maxy=a.y>b.y?a.y:b.y;
    if (c.x<minx) minx=c.x;
    if (c.x>maxx) maxx=c.x;
    if (c.y<miny) miny=c.y;
    if (c.y>maxy) maxy=c.y;
    if (((minx+7)>>4)>((maxx-8)>>4) || ((miny+7)>>4)>((maxy-8)>>4)) return;
    const int64_t area=(int64_t)(b.x-a.x)*(c.y-a.y)-(int64_t)(b.y-a.y)*(c.x-a.x);
    if (!area) return;
    batch_faces[(*count)++]=(graphics3d_indexed_triangle_t){{i,j,k},0,0xffff};
}
int squad_student_draw(const graphics3d_target_t *target,unsigned id,unsigned action,
                       uint32_t time,const squad_student_view_t *view,graphics3d_stats_t *result)
{
    if (id>=4 || squad_students_init()) return -1;
    const model_t *m=(const model_t *)(data+16U+id*sizeof(model_t));
    if (action>=m->nc || m->nj>MAX_JOINTS || m->np>MAX_STUDENT_PARTS) return -1;
    const clip_t *clips=(const clip_t *)(data+m->clips);
    if (action==STUDENT_WIN_START && time>=clips[action].millis) {
        time-=clips[action].millis;action=STUDENT_WIN;
    }
    const clip_t *clip=&clips[action];
    time%=clip->millis;

    pose(m,clip,time,view);

    const unsigned sample=(uint32_t)time*(clip->frames-1U)/clip->millis;
    const uint32_t visible=((const uint32_t *)(data+clip->visibility))[sample];
    const part_t *parts=(const part_t *)(data+m->parts);
    const uint16_t *indices=(const uint16_t *)(data+m->triangles);
    const vertex_t *verts=(const vertex_t *)(data+m->vertices);
    const material_t *mats=(const material_t *)(data+m->materials);
    const uint32_t *levels=(const uint32_t *)(data+sizeof(data)-16);
    const lod_t *lod=(const lod_t *)(data+levels[id]);
    const bool far=view->offset[2]>0.f && view->focal*1.32f<115.f*view->offset[2];
    for (unsigned g=0;g<m->np;++g) {
        if (!(visible &(1U<<g))) continue;
        const part_t *p=&parts[g];const material_t *mt=&mats[p->mat];
        if (p->nv>MAX_PART_VERTICES || p->count>MAX_PART_FACES) return -1;
        unsigned base=far?0U:p->base;
        const unsigned source_nv=far?lod[g].nv:p->nv,source_nt=far?lod[g].nt:p->count;
        const uint16_t *map=(const uint16_t *)(data+lod[g].map);
        const uint16_t *faces=far?(const uint16_t *)(data+lod[g].faces):indices+3U*p->first;
        unsigned nv=source_nv,nt=0;
        const float tex_u=(mt->w-1U)/255.f,tex_v=(mt->h-1U)/255.f;

        const uint16_t *canonical=skin_reuse[id][g][far];
        bool all_in_front=true;
        for (unsigned i=0;i<source_nv;++i) {
            const vertex_t *vertex=&verts[p->base+(far?map[i]:i)];
            const unsigned previous=canonical?canonical[i]:i;
            if (previous!=i) {
                /* The first vertex with these inputs already established
                 * whether the shared position is in front of the near plane. */
                projected[i]=(graphics3d_vertex_t){
                    .x=projected[previous].x,.y=projected[previous].y,.z=projected[previous].z,
                    .u=(int32_t)((vertex->uv[0]*tex_u)*65536.f),
                    .v=(int32_t)((vertex->uv[1]*tex_v)*65536.f),.light=vertex->light,
                };
                continue;
            }
            const point_t q=skin(vertex,tex_u,tex_v);
            if (q.z>=.43f) projected[i]=project(q,view,target->width,p->bias);
            else all_in_front=false;
        }



        if (!all_in_front) {
            /* Near-plane clipping needs the unprojected attributes on both sides. */
            for (unsigned i=0;i<source_nv;++i)
                camera_points[i]=skin(&verts[p->base+(far?map[i]:i)],tex_u,tex_v);
            for (unsigned f=0;f<source_nt;++f) {
                const uint16_t *ix=faces+3*f;
                unsigned a=ix[0]-base,b=ix[1]-base,c=ix[2]-base;
                const bool ia=camera_points[a].z>=.43f,ib=camera_points[b].z>=.43f,ic=camera_points[c].z>=.43f;
                if (ia&&ib&&ic) { append(&nt,a,b,c,target->width,target->height);continue; }
                if (!ia&&!ib&&!ic) continue;
                if (nv+2>MAX_PART_VERTICES+CLIP_EXTRA || nt+2>MAX_PART_FACES+CLIP_EXTRA) return -1;
                unsigned polygon[4],n=0,prev=c;bool inside=ic;
                for (unsigned k=0;k<3;++k) {
                    unsigned cur=ix[k]-base;bool in=camera_points[cur].z>=.43f;
                    if (inside!=in) {
                        projected[nv]=project(at_near(camera_points[prev],camera_points[cur]),view,target->width,p->bias);
                        polygon[n++]=nv++;
                    }
                    if (in) polygon[n++]=cur;
                    prev=cur;inside=in;
                }
                for (unsigned k=2;k<n;++k) append(&nt,polygon[0],polygon[k-1],polygon[k],target->width,target->height);
            }
        }

        const graphics3d_texture_t texture = {(const uint16_t *)(data+mt->pixels),
            (size_t)mt->w * mt->h, mt->w, mt->h, mt->w};
        const graphics3d_mode_t mode = p->cutout ? GRAPHICS3D_INCREMENTAL_CUTOUT : GRAPHICS3D_INCREMENTAL;
        graphics3d_stats_t stats;
        int rc;

        if (all_in_front) {
            const graphics3d_mesh_batch_t mesh = {
                .vertices = projected, .vertex_count = nv, .indices = faces,
                .index_count = (size_t)source_nt * 3U, .first_index = base,
                .texture = &texture, .color = 0xffff,
            };
            rc = graphics3d_draw_mesh(target, NULL, &mesh, mode, &stats);
        } else {
            const graphics3d_indexed_batch_t batch = {projected, nv, &texture, 1, batch_faces, nt};
            rc = graphics3d_draw_indexed(target, NULL, &batch, mode, &stats);
        }

        if (rc) return rc;
        result->submitted_triangles+=stats.submitted_triangles;result->rasterized_triangles+=stats.rasterized_triangles;
        result->covered_pixels+=stats.covered_pixels;result->depth_passed_pixels+=stats.depth_passed_pixels;
    }
    return 0;
}
