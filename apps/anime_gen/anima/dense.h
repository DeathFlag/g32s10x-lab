#ifndef ANIMA_DENSE_H
#define ANIMA_DENSE_H
#include "anime_ops.h"
AnImage *anima_dense(AnRun *r,const char *name,const AnImage *x);
AnImage *anima_dense_reuse(AnRun *r,const char *name,AnImage *x);
AnPanelRead anima_output_request(AnRun *r,const char *name,unsigned depth);
AnImage *anima_output_projection(AnRun *r,const char *name,AnImage *x,AnPanelRead *ahead);
void anima_self_qkv(AnRun *r,const char *prefix,AnImage *x,AnImage **q,AnImage **k,AnImage **v);
AnImage *anima_mlp(AnRun *r,const char *prefix,const AnImage *x);
AnImage *anima_mlp_reuse(AnRun *r,const char *prefix,AnImage *x);
#endif
