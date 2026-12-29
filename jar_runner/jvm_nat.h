/* Shared declarations for native-method implementation files. */
#ifndef JVM_NAT_H
#define JVM_NAT_H

#include "jvm.h"

#define NAT(n) int n(Jvm *vm __attribute__((unused)), JThread *t __attribute__((unused)), s32 *a __attribute__((unused)))

void *arr_data(Jvm *vm, jref r, u32 *len, u8 *et);
int   nat_npe(Jvm *vm, JThread *t);
int   nat_oob(Jvm *vm, JThread *t);
u32   fmt_int(s64 v, u32 radix, char *out);
jref  obj_to_string(Jvm *vm, jref r);
jref  stream_new_buf(Jvm *vm, u8 *buf, u32 len);
u8   *res_load(Jvm *vm, JClass *c, jref name, u32 *len);

/* jvm_png.c */
int   png_decode(const u8 *data, u32 len, JImage *out);

/* jvm_gfx.c */
void  gfx_fill_rect(JImage *im, const JGfx *g, s32 x, s32 y, s32 w, s32 h);
void  gfx_line(JImage *im, const JGfx *g, s32 x0, s32 y0, s32 x1, s32 y1);
void  gfx_fill_tri(JImage *im, const JGfx *g, s32 x1, s32 y1, s32 x2, s32 y2, s32 x3, s32 y3);
void  gfx_arc(JImage *im, const JGfx *g, s32 x, s32 y, s32 w, s32 h, s32 sa, s32 aa, int fill);
void  gfx_round_rect(JImage *im, const JGfx *g, s32 x, s32 y, s32 w, s32 h, s32 aw, s32 ah, int fill);
void  gfx_blit(JImage *dst, const JGfx *g, const JImage *src, s32 sx, s32 sy, s32 w, s32 h, s32 tr, s32 dx, s32 dy);
void  gfx_rgb(JImage *dst, const JGfx *g, const u32 *rgb, s32 off, s32 scan, s32 x, s32 y, s32 w, s32 h, int alpha);
void  gfx_text(JImage *im, const JGfx *g, const u16 *s, u32 n, s32 x, s32 y, s32 anchor, const JFont *f);
s32   font_height(const JFont *f);
s32   font_width(const JFont *f, const u16 *s, u32 n);
s32   font_baseline(const JFont *f);

#endif
