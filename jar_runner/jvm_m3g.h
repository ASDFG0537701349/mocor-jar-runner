/* JSR-184 Mobile 3D Graphics (M3G) 1.1 core types, constants, and internal API.
 * 100% freestanding C (no libm, no OpenGL) — renders directly into JImage RGB565 surfaces
 * with a 16-bit depth buffer, running identically on macOS jrhost and ARM Thumb-2 Mocor. */
#ifndef JVM_M3G_H
#define JVM_M3G_H

#include "jvm.h"

/* ---------------- JSR-184 Object Types ---------------- */
enum {
    M3G_NONE = 0,
    M3G_G3D,
    M3G_TRANSFORM,
    M3G_RAYINTERSECT,
    M3G_OBJ3D,
    M3G_APPEARANCE,
    M3G_MATERIAL,
    M3G_POLYGONMODE,
    M3G_COMPOSITINGMODE,
    M3G_FOG,
    M3G_IMAGE2D,
    M3G_BACKGROUND,
    M3G_VERTEXARRAY,
    M3G_VERTEXBUFFER,
    M3G_INDEXBUFFER,
    M3G_KEYFRAMESEQ,
    M3G_ANIMCTRL,
    M3G_ANIMTRACK,
    M3G_TEXTURE2D,
    M3G_NODE,
    M3G_CAMERA,
    M3G_LIGHT,
    M3G_SPRITE3D,
    M3G_MESH,
    M3G_SKINNEDMESH,
    M3G_MORPHINGMESH,
    M3G_GROUP,
    M3G_WORLD
};

/* ---------------- JSR-184 Specification Constants ---------------- */
/* Camera */
#define M3G_CAM_GENERIC      48
#define M3G_CAM_PARALLEL     49
#define M3G_CAM_PERSPECTIVE  50

/* Light */
#define M3G_LIGHT_AMBIENT     128
#define M3G_LIGHT_DIRECTIONAL 129
#define M3G_LIGHT_OMNI        130
#define M3G_LIGHT_SPOT        131

/* Material */
#define M3G_MAT_AMBIENT   1024
#define M3G_MAT_DIFFUSE   2048
#define M3G_MAT_EMISSIVE  4096
#define M3G_MAT_SPECULAR  8192

/* PolygonMode */
#define M3G_CULL_BACK     160
#define M3G_CULL_FRONT    161
#define M3G_CULL_NONE     162
#define M3G_SHADE_FLAT    164
#define M3G_SHADE_SMOOTH  165
#define M3G_WINDING_CCW   168
#define M3G_WINDING_CW    169

/* CompositingMode */
#define M3G_BLEND_ALPHA       64
#define M3G_BLEND_ALPHA_ADD   65
#define M3G_BLEND_MODULATE    66
#define M3G_BLEND_MODULATE_X2 67
#define M3G_BLEND_REPLACE     68

/* Image2D */
#define M3G_IMG_ALPHA           96
#define M3G_IMG_LUMINANCE       97
#define M3G_IMG_LUMINANCE_ALPHA 98
#define M3G_IMG_RGB             99
#define M3G_IMG_RGBA            100

/* Texture2D */
#define M3G_TEX_FUNC_ADD      224
#define M3G_TEX_FUNC_BLEND    225
#define M3G_TEX_FUNC_DECAL    226
#define M3G_TEX_FUNC_MODULATE 227
#define M3G_TEX_FUNC_REPLACE  228
#define M3G_TEX_WRAP_CLAMP    240
#define M3G_TEX_WRAP_REPEAT   241
#define M3G_TEX_FILTER_BASE   208
#define M3G_TEX_FILTER_LINEAR 209
#define M3G_TEX_FILTER_NEAREST 210

/* Background */
#define M3G_BG_BORDER 32
#define M3G_BG_REPEAT 33

/* Fog */
#define M3G_FOG_EXPONENTIAL 80
#define M3G_FOG_LINEAR      81

/* AnimationTrack target properties */
#define M3G_ANIM_ALPHA          256
#define M3G_ANIM_AMBIENT_COLOR  257
#define M3G_ANIM_COLOR          258
#define M3G_ANIM_CROP           259
#define M3G_ANIM_DENSITY        260
#define M3G_ANIM_DIFFUSE_COLOR  261
#define M3G_ANIM_EMISSIVE_COLOR 262
#define M3G_ANIM_FAR_DISTANCE   263
#define M3G_ANIM_FIELD_OF_VIEW  264
#define M3G_ANIM_INTENSITY      265
#define M3G_ANIM_MORPH_WEIGHTS  266
#define M3G_ANIM_NEAR_DISTANCE  267
#define M3G_ANIM_ORIENTATION    268
#define M3G_ANIM_PICKABILITY    269
#define M3G_ANIM_SCALE          270
#define M3G_ANIM_SHININESS      271
#define M3G_ANIM_SPECULAR_COLOR 272
#define M3G_ANIM_SPOT_ANGLE     273
#define M3G_ANIM_SPOT_EXPONENT  274
#define M3G_ANIM_TRANSLATION    275
#define M3G_ANIM_VISIBILITY     276

/* KeyframeSequence */
#define M3G_KF_LINEAR   176
#define M3G_KF_SLERP    177
#define M3G_KF_SPLINE   178
#define M3G_KF_SQUAD    179
#define M3G_KF_STEP     180
#define M3G_KF_CONSTANT 192
#define M3G_KF_LOOP     193

/* Graphics3D hints */
#define M3G_G3D_ANTIALIAS  2
#define M3G_G3D_DITHER     4
#define M3G_G3D_TRUE_COLOR 8
#define M3G_G3D_OVERWRITE  16

#define M3G_MAX_TEX_UNITS  2
#define M3G_MAX_LIGHTS     8

/* ---------------- 4x4 Row-Major Matrix ---------------- */
typedef struct {
    float m[16];
} M3gMat4;

/* ---------------- Base Wrapper inside JObject (K_M3G) ---------------- */
typedef struct {
    u8    type;
    void *ptr;
} JM3gObj;

/* ---------------- Base Object3D Header (embedded first in all Object3D structs) ---------------- */
typedef struct {
    u8    type;
    s32   user_id;
    jref  user_obj;
    jref *tracks;
    u16   track_cnt;
    u16   track_cap;
} M3gObj3D;

/* ---------------- Transformable Header ---------------- */
typedef struct {
    M3gObj3D base;
    float    tx, ty, tz;
    float    sx, sy, sz;
    float    qx, qy, qz, qw; /* orientation quaternion (x,y,z,w) */
    M3gMat4  mat;            /* generic transform */
    u8       has_mat;
} M3gTransformable;

/* ---------------- Node Header ---------------- */
typedef struct {
    M3gTransformable tr;
    jref  parent;
    s32   scope;
    float alpha_factor;
    u8    render_enable;
    u8    pick_enable;
    jref  z_ref, y_ref;
    u8    z_target, y_target;
} M3gNode;

/* ---------------- Concrete M3G Structs ---------------- */
typedef struct {
    M3gMat4 mat;
} M3gTransform;

typedef struct {
    jref  node;
    float dist;
    float ray[6];
    float normal[3];
    float tex_s[M3G_MAX_TEX_UNITS], tex_t[M3G_MAX_TEX_UNITS];
    s32   submesh;
} M3gRayIntersect;

typedef struct {
    M3gObj3D base;
    u32  ambient;
    u32  diffuse;
    u32  emissive;
    u32  specular;
    float shininess;
    u8   vertex_color_track;
} M3gMaterial;

typedef struct {
    M3gObj3D base;
    u16  culling;
    u16  winding;
    u16  shading;
    u8   two_sided;
    u8   local_cam;
    u8   persp_corr;
} M3gPolygonMode;

typedef struct {
    M3gObj3D base;
    u16  blending;
    float alpha_thresh;
    float depth_off_factor;
    float depth_off_units;
    u8   depth_test;
    u8   depth_write;
    u8   color_write;
    u8   alpha_write;
} M3gCompositingMode;

typedef struct {
    M3gObj3D base;
    u16  mode;
    u32  color;
    float density;
    float near_d, far_d;
} M3gFog;

typedef struct {
    M3gObj3D base;
    u16  format;
    u16  w, h;
    u8  *pixels;   /* RGBA8888 (4 bytes/pixel) for fast unified sampling */
    u8   is_mutable;
} M3gImage2D;

typedef struct {
    M3gTransformable tr;
    jref img;
    u16  wrap_s, wrap_t;
    u16  level_filter, img_filter;
    u16  blending;
    u32  blend_color;
} M3gTexture2D;

typedef struct {
    M3gObj3D base;
    s32  layer;
    jref pm;
    jref cm;
    jref mat;
    jref fog;
    jref tex[M3G_MAX_TEX_UNITS];
} M3gAppearance;

typedef struct {
    M3gObj3D base;
    u32  color;
    jref img;
    u16  mode_x, mode_y;
    s32  crop_x, crop_y, crop_w, crop_h;
    u8   color_clear;
    u8   depth_clear;
} M3gBackground;

typedef struct {
    M3gObj3D base;
    u16  num_verts;
    u8   num_comps;   /* 2, 3, or 4 */
    u8   comp_size;   /* 1 (byte) or 2 (short) */
    void *data;       /* s8* or s16* */
} M3gVertexArray;

typedef struct {
    M3gObj3D base;
    jref  positions;
    float pos_scale;
    float pos_bias[3];
    jref  normals;
    jref  colors;
    jref  texcoords[M3G_MAX_TEX_UNITS];
    float tex_scale[M3G_MAX_TEX_UNITS];
    float tex_bias[M3G_MAX_TEX_UNITS][3];
    u32   default_color; /* ARGB */
} M3gVertexBuffer;

typedef struct {
    M3gObj3D base;
    u16 *indices;     /* flattened triangle list (3 * tri_cnt) */
    u32  tri_cnt;
    /* raw strip data for getIndices() / Loader */
    s32 *raw_idx;
    u32  raw_idx_cnt;
    s32 *strip_lens;
    u32  strip_cnt;
    s32  first_index;
} M3gIndexBuffer;

typedef struct {
    M3gNode node;
    u16   proj_type;
    float fovy, aspect, near_d, far_d;
    M3gMat4 proj;
} M3gCamera;

typedef struct {
    M3gNode node;
    u16   mode;
    u32   color;
    float intensity;
    float atten_const, atten_lin, atten_quad;
    float spot_angle, spot_exp;
} M3gLight;

typedef struct {
    M3gNode node;
    jref *children;
    u16   child_cnt;
    u16   child_cap;
} M3gGroup;

typedef struct {
    M3gGroup grp;
    jref  active_cam;
    jref  bg;
} M3gWorld;

typedef struct {
    M3gNode node;
    jref  vb;
    jref *ib;
    jref *app;
    u16   submesh_cnt;
} M3gMesh;

typedef struct {
    jref  bone;
    s32   first_v;
    s32   num_v;
    s32   weight;
    M3gMat4 bind_inv;
    u8    has_bind;
} M3gBoneLink;

typedef struct {
    M3gMesh mesh;
    jref    skeleton;
    M3gBoneLink *bones;
    u16     bone_cnt;
    u16     bone_cap;
} M3gSkinnedMesh;

typedef struct {
    M3gMesh mesh;
    jref  *targets;
    float *weights;
    u16    target_cnt;
} M3gMorphingMesh;

typedef struct {
    M3gNode node;
    jref img;
    jref app;
    s32  crop_x, crop_y, crop_w, crop_h;
    u8   scaled;
} M3gSprite3D;

typedef struct {
    M3gObj3D base;
    float speed;
    float weight;
    s32   active_start, active_end;
    s32   ref_world_time;
    float ref_seq_time;
} M3gAnimCtrl;

typedef struct {
    M3gObj3D base;
    u16   interp;
    u16   repeat;
    u16   num_kf;
    u8    num_comps;
    s32   duration;
    s32   valid_first, valid_last;
    s32  *times;
    float *values;   /* num_kf * num_comps */
} M3gKeyframeSeq;

typedef struct {
    M3gObj3D base;
    jref  seq;
    jref  ctrl;
    u16   prop;
} M3gAnimTrack;

typedef struct {
    jref  target;     /* Graphics or Image2D */
    s32   vp_x, vp_y, vp_w, vp_h;
    float depth_near, depth_far;
    u8    depth_enable;
    s32   hints;
    jref  cam;
    M3gMat4 cam_tr;
    jref  lights[M3G_MAX_LIGHTS];
    M3gMat4 light_tr[M3G_MAX_LIGHTS];
    u8    light_cnt;
    u16  *zbuf;
    u16   zw, zh;
} M3gG3D;

/* ---------------- Internal API ---------------- */
/* GC & lifecycle (called from jvm_heap.c) */
void m3g_mark_children(Jvm *vm, void (*mark_fn)(Jvm *, void *, s32), void *mc, JObject *o);
void m3g_free_obj(JObject *o);

/* Helpers in jvm_m3g.c */
jref  m3g_new_obj(Jvm *vm, const char *cls_name, u8 type, u32 struct_size);
void *m3g_get(Jvm *vm, jref r, u8 expected_type);
M3gObj3D *m3g_get_obj3d(Jvm *vm, jref r);
M3gTransformable *m3g_get_tr(Jvm *vm, jref r);
M3gNode *m3g_get_node(Jvm *vm, jref r);
M3gGroup *m3g_get_group(Jvm *vm, jref r);
M3gMesh *m3g_get_mesh(Jvm *vm, jref r);
void  m3g_init_obj3d(M3gObj3D *o, u8 type);
void  m3g_init_tr(M3gTransformable *t, u8 type);
void  m3g_init_node(M3gNode *n, u8 type);
void  m3g_group_add(M3gGroup *g, jref child);
void  m3g_obj3d_add_track(M3gObj3D *o, jref track);
void  m3g_ib_build_tris(M3gIndexBuffer *ib);

/* Math & rendering in jvm_m3g_render.c */
float m3g_sqrtf(float x);
float m3g_sinf(float x);
float m3g_cosf(float x);
float m3g_tanf(float x);
float m3g_acosf(float x);

void  m3g_mat_ident(M3gMat4 *m);
void  m3g_mat_mul(M3gMat4 *out, const M3gMat4 *a, const M3gMat4 *b);
int   m3g_mat_invert(M3gMat4 *out, const M3gMat4 *in);
void  m3g_mat_transpose(M3gMat4 *out, const M3gMat4 *in);
void  m3g_mat_translate(M3gMat4 *m, float x, float y, float z);
void  m3g_mat_scale(M3gMat4 *m, float x, float y, float z);
void  m3g_mat_rotate(M3gMat4 *m, float deg, float ax, float ay, float az);
void  m3g_mat_from_quat(M3gMat4 *m, float qx, float qy, float qz, float qw);
void  m3g_quat_from_axis(float *q, float deg, float ax, float ay, float az);
void  m3g_quat_mul(float *out, const float *a, const float *b);
void  m3g_quat_slerp(float *out, const float *a, const float *b, float t);
void  m3g_tr_compose(const M3gTransformable *tr, M3gMat4 *out);
void  m3g_cam_update_proj(M3gCamera *c);
int   m3g_node_get_transform_to(Jvm *vm, jref from_r, jref to_r, M3gMat4 *out);

void  m3g_g3d_clear(Jvm *vm, M3gG3D *g3d, jref bg_r);
void  m3g_g3d_render_world(Jvm *vm, M3gG3D *g3d, jref world_r);
void  m3g_g3d_render_node(Jvm *vm, M3gG3D *g3d, jref node_r, const M3gMat4 *tr);
void  m3g_g3d_render_vb(Jvm *vm, M3gG3D *g3d, jref vb_r, jref ib_r, jref app_r, const M3gMat4 *tr, s32 scope);
s32   m3g_animate_obj(Jvm *vm, jref obj_r, s32 world_time);

/* Binary .m3g Loader in jvm_m3g_loader.c */
jref  m3g_load_bytes(Jvm *vm, const u8 *data, u32 len);

#endif
