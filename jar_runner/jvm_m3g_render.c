/* JSR-184 (M3G 1.1) Software 3D Math, Rasterizer, Scene Graph Traversal, Skinning & Animation.
 * Pure freestanding C (no libm, no OpenGL): renders directly into JImage RGB565 surfaces
 * with a 16-bit depth buffer, perspective-correct texture mapping, Gouraud lighting,
 * back-face culling, near-plane clipping, alpha blending, and keyframe/skeletal animation. */
#include "jvm_m3g.h"
#include "jvm_nat.h"

#define M3G_PI 3.14159265358979323846f
#define M3G_DEG2RAD (M3G_PI / 180.0f)

/* ---------------- Freestanding Float Math ---------------- */
static float fabsf_m(float x) { return x < 0.0f ? -x : x; }

float m3g_sqrtf(float x)
{
    if (x <= 0.0f) return 0.0f;
    float g = x > 1.0f ? x * 0.5f : 1.0f;
    for (int i = 0; i < 16; i++) g = 0.5f * (g + x / g);
    return g;
}

float m3g_sinf(float x)
{
    const float two_pi = 6.28318530717958647692f;
    const float pi = M3G_PI;
    if (x > pi || x < -pi) {
        s32 k = (s32)(x / two_pi);
        x -= (float)k * two_pi;
        if (x > pi) x -= two_pi;
        if (x < -pi) x += two_pi;
    }
    int neg = 0;
    if (x < 0.0f) { x = -x; neg = 1; }
    if (x > pi * 0.5f) x = pi - x;
    float x2 = x * x;
    float r = x * (1.0f - x2 * (0.16666667f - x2 * (0.0083333310f - x2 * (0.0001984090f - x2 * 2.7526e-6f))));
    return neg ? -r : r;
}

float m3g_cosf(float x) { return m3g_sinf(x + M3G_PI * 0.5f); }

float m3g_tanf(float x)
{
    float c = m3g_cosf(x);
    if (fabsf_m(c) < 1e-7f) return c >= 0.0f ? 1e7f : -1e7f;
    return m3g_sinf(x) / c;
}

float m3g_acosf(float x)
{
    if (x >= 1.0f) return 0.0f;
    if (x <= -1.0f) return M3G_PI;
    int neg = x < 0.0f;
    float ax = neg ? -x : x;
    float r = m3g_sqrtf(1.0f - ax) * (1.5707288f - ax * (0.2121144f - ax * (0.0742610f - ax * 0.0187293f)));
    return neg ? M3G_PI - r : r;
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* ---------------- 4x4 Row-Major Matrix & Quaternion Math ---------------- */
void m3g_mat_ident(M3gMat4 *m)
{
    jr_mset(m->m, 0, sizeof(m->m));
    m->m[0] = m->m[5] = m->m[10] = m->m[15] = 1.0f;
}

void m3g_mat_mul(M3gMat4 *out, const M3gMat4 *a, const M3gMat4 *b)
{
    M3gMat4 r;
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            r.m[i * 4 + j] =
                a->m[i * 4 + 0] * b->m[0 * 4 + j] +
                a->m[i * 4 + 1] * b->m[1 * 4 + j] +
                a->m[i * 4 + 2] * b->m[2 * 4 + j] +
                a->m[i * 4 + 3] * b->m[3 * 4 + j];
        }
    }
    *out = r;
}

void m3g_mat_transpose(M3gMat4 *out, const M3gMat4 *in)
{
    M3gMat4 r;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            r.m[i * 4 + j] = in->m[j * 4 + i];
    *out = r;
}

int m3g_mat_invert(M3gMat4 *out, const M3gMat4 *in)
{
    const float *m = in->m;
    float inv[16];
    inv[0]  =  m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4]  = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8]  =  m[4]*m[9]*m[15]  - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14]  + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
    inv[1]  = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5]  =  m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9]  = -m[0]*m[9]*m[15]  + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13] =  m[0]*m[9]*m[14]  - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
    inv[2]  =  m[1]*m[6]*m[15]  - m[1]*m[7]*m[14]  - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7]  - m[13]*m[3]*m[6];
    inv[6]  = -m[0]*m[6]*m[15]  + m[0]*m[7]*m[14]  + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7]  + m[12]*m[3]*m[6];
    inv[10] =  m[0]*m[5]*m[15]  - m[0]*m[7]*m[13]  - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7]  - m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14]  + m[0]*m[6]*m[13]  + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6]  + m[12]*m[2]*m[5];
    inv[3]  = -m[1]*m[6]*m[11]  + m[1]*m[7]*m[10]  + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7]   + m[9]*m[3]*m[6];
    inv[7]  =  m[0]*m[6]*m[11]  - m[0]*m[7]*m[10]  - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7]   - m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11]  + m[0]*m[7]*m[9]   + m[4]*m[1]*m[11] - m[4]*m[3]*m[9]  - m[8]*m[1]*m[7]   + m[8]*m[3]*m[5];
    inv[15] =  m[0]*m[5]*m[10]  - m[0]*m[6]*m[9]   - m[4]*m[1]*m[10] + m[4]*m[2]*m[9]  + m[8]*m[1]*m[6]   - m[8]*m[2]*m[5];
    float det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
    if (fabsf_m(det) < 1e-12f) return 0;
    float idet = 1.0f / det;
    for (int i = 0; i < 16; i++) out->m[i] = inv[i] * idet;
    return 1;
}

void m3g_mat_translate(M3gMat4 *m, float x, float y, float z)
{
    M3gMat4 t;
    m3g_mat_ident(&t);
    t.m[3] = x; t.m[7] = y; t.m[11] = z;
    m3g_mat_mul(m, m, &t);
}

void m3g_mat_scale(M3gMat4 *m, float x, float y, float z)
{
    M3gMat4 s;
    m3g_mat_ident(&s);
    s.m[0] = x; s.m[5] = y; s.m[10] = z;
    m3g_mat_mul(m, m, &s);
}

void m3g_quat_from_axis(float *q, float deg, float ax, float ay, float az)
{
    float len = m3g_sqrtf(ax * ax + ay * ay + az * az);
    if (len < 1e-7f) { q[0] = q[1] = q[2] = 0.0f; q[3] = 1.0f; return; }
    float half = deg * M3G_DEG2RAD * 0.5f;
    float s = m3g_sinf(half) / len;
    q[0] = ax * s; q[1] = ay * s; q[2] = az * s; q[3] = m3g_cosf(half);
}

void m3g_quat_mul(float *out, const float *a, const float *b)
{
    float r[4];
    r[0] = a[3]*b[0] + a[0]*b[3] + a[1]*b[2] - a[2]*b[1];
    r[1] = a[3]*b[1] - a[0]*b[2] + a[1]*b[3] + a[2]*b[0];
    r[2] = a[3]*b[2] + a[0]*b[1] - a[1]*b[0] + a[2]*b[3];
    r[3] = a[3]*b[3] - a[0]*b[0] - a[1]*b[1] - a[2]*b[2];
    float len = m3g_sqrtf(r[0]*r[0] + r[1]*r[1] + r[2]*r[2] + r[3]*r[3]);
    if (len > 1e-7f) { float inv = 1.0f / len; for (int i = 0; i < 4; i++) out[i] = r[i] * inv; }
    else { out[0] = out[1] = out[2] = 0.0f; out[3] = 1.0f; }
}

void m3g_quat_slerp(float *out, const float *a, const float *b, float t)
{
    float dot = a[0]*b[0] + a[1]*b[1] + a[2]*b[2] + a[3]*b[3];
    float bx = b[0], by = b[1], bz = b[2], bw = b[3];
    if (dot < 0.0f) { dot = -dot; bx = -bx; by = -by; bz = -bz; bw = -bw; }
    float wa, wb;
    if (dot > 0.9995f) {
        wa = 1.0f - t; wb = t;
    } else {
        float th = m3g_acosf(clampf(dot, -1.0f, 1.0f));
        float st = m3g_sinf(th);
        wa = m3g_sinf((1.0f - t) * th) / st;
        wb = m3g_sinf(t * th) / st;
    }
    out[0] = wa * a[0] + wb * bx;
    out[1] = wa * a[1] + wb * by;
    out[2] = wa * a[2] + wb * bz;
    out[3] = wa * a[3] + wb * bw;
    float len = m3g_sqrtf(out[0]*out[0] + out[1]*out[1] + out[2]*out[2] + out[3]*out[3]);
    if (len > 1e-7f) { float inv = 1.0f / len; for (int i = 0; i < 4; i++) out[i] *= inv; }
}

void m3g_mat_from_quat(M3gMat4 *m, float x, float y, float z, float w)
{
    float xx = x*x, yy = y*y, zz = z*z, xy = x*y, xz = x*z, yz = y*z, wx = w*x, wy = w*y, wz = w*z;
    m3g_mat_ident(m);
    m->m[0] = 1.0f - 2.0f*(yy + zz); m->m[1] = 2.0f*(xy - wz);        m->m[2]  = 2.0f*(xz + wy);
    m->m[4] = 2.0f*(xy + wz);        m->m[5] = 1.0f - 2.0f*(xx + zz); m->m[6]  = 2.0f*(yz - wx);
    m->m[8] = 2.0f*(xz - wy);        m->m[9] = 2.0f*(yz + wx);        m->m[10] = 1.0f - 2.0f*(xx + yy);
}

void m3g_mat_rotate(M3gMat4 *m, float deg, float ax, float ay, float az)
{
    float q[4]; M3gMat4 r;
    m3g_quat_from_axis(q, deg, ax, ay, az);
    m3g_mat_from_quat(&r, q[0], q[1], q[2], q[3]);
    m3g_mat_mul(m, m, &r);
}

void m3g_tr_compose(const M3gTransformable *tr, M3gMat4 *out)
{
    M3gMat4 r;
    m3g_mat_from_quat(&r, tr->qx, tr->qy, tr->qz, tr->qw);
    /* T * R * S */
    m3g_mat_ident(out);
    out->m[0] = r.m[0] * tr->sx; out->m[1] = r.m[1] * tr->sy; out->m[2]  = r.m[2]  * tr->sz; out->m[3]  = tr->tx;
    out->m[4] = r.m[4] * tr->sx; out->m[5] = r.m[5] * tr->sy; out->m[6]  = r.m[6]  * tr->sz; out->m[7]  = tr->ty;
    out->m[8] = r.m[8] * tr->sx; out->m[9] = r.m[9] * tr->sy; out->m[10] = r.m[10] * tr->sz; out->m[11] = tr->tz;
    if (tr->has_mat) m3g_mat_mul(out, out, &tr->mat);
}

void m3g_cam_update_proj(M3gCamera *c)
{
    if (c->proj_type == M3G_CAM_PERSPECTIVE) {
        float h = m3g_tanf(c->fovy * M3G_DEG2RAD * 0.5f);
        if (fabsf_m(h) < 1e-6f) h = 1e-6f;
        float w = h * (c->aspect > 1e-6f ? c->aspect : 1.0f);
        float d = c->far_d - c->near_d;
        if (fabsf_m(d) < 1e-6f) d = 1.0f;
        jr_mset(c->proj.m, 0, sizeof(c->proj.m));
        c->proj.m[0]  = 1.0f / w;
        c->proj.m[5]  = 1.0f / h;
        c->proj.m[10] = -(c->far_d + c->near_d) / d;
        c->proj.m[11] = -2.0f * c->near_d * c->far_d / d;
        c->proj.m[14] = -1.0f;
    } else if (c->proj_type == M3G_CAM_PARALLEL) {
        float h = c->fovy > 1e-6f ? c->fovy : 2.0f;
        float w = h * (c->aspect > 1e-6f ? c->aspect : 1.0f);
        float d = c->far_d - c->near_d;
        if (fabsf_m(d) < 1e-6f) d = 1.0f;
        m3g_mat_ident(&c->proj);
        c->proj.m[0]  = 2.0f / w;
        c->proj.m[5]  = 2.0f / h;
        c->proj.m[10] = -2.0f / d;
        c->proj.m[11] = -(c->near_d + c->far_d) / d;
    }
}

/* Compute transform from `from_r` to `to_r` via common ancestor */
int m3g_node_get_transform_to(Jvm *vm, jref from_r, jref to_r, M3gMat4 *out)
{
    jref pa[32], pb[32];
    int na = 0, nb = 0;
    for (jref r = from_r; r && na < 32; ) {
        M3gNode *n = m3g_get_node(vm, r);
        if (!n) break;
        pa[na++] = r; r = n->parent;
    }
    for (jref r = to_r; r && nb < 32; ) {
        M3gNode *n = m3g_get_node(vm, r);
        if (!n) break;
        pb[nb++] = r; r = n->parent;
    }
    if (!na || !nb || pa[na - 1] != pb[nb - 1]) return 0;
    while (na > 0 && nb > 0 && pa[na - 1] == pb[nb - 1]) { na--; nb--; }
    M3gMat4 ma, mb, mbi;
    m3g_mat_ident(&ma);
    for (int i = na - 1; i >= 0; i--) {
        M3gMat4 loc; m3g_tr_compose(&m3g_get_node(vm, pa[i])->tr, &loc);
        m3g_mat_mul(&ma, &ma, &loc);
    }
    m3g_mat_ident(&mb);
    for (int i = nb - 1; i >= 0; i--) {
        M3gMat4 loc; m3g_tr_compose(&m3g_get_node(vm, pb[i])->tr, &loc);
        m3g_mat_mul(&mb, &mb, &loc);
    }
    if (!m3g_mat_invert(&mbi, &mb)) return 0;
    m3g_mat_mul(out, &mbi, &ma);
    return 1;
}

/* ---------------- Target Surface Helper ---------------- */
static JImage *g3d_surface(Jvm *vm, M3gG3D *g3d, s32 *ox, s32 *oy, s32 *cx0, s32 *cy0, s32 *cx1, s32 *cy1)
{
    if (!g3d || !g3d->target) return 0;
    JObject *o = obj_get(vm, g3d->target);
    if (!o) return 0;
    if (o->kind == K_GFX) {
        JGfx *g = (JGfx *)ODATA(o);
        JImage *im = gfx_target(vm, g);
        if (!im) return 0;
        *ox = g->tx; *oy = g->ty;
        *cx0 = g->cx < 0 ? 0 : g->cx;
        *cy0 = g->cy < 0 ? 0 : g->cy;
        *cx1 = g->cx + g->cw > im->w ? im->w : g->cx + g->cw;
        *cy1 = g->cy + g->ch > im->h ? im->h : g->cy + g->ch;
        return im;
    }
    return 0;
}

static void g3d_ensure_zbuf(M3gG3D *g3d, u16 w, u16 h)
{
    if (g3d->zbuf && g3d->zw == w && g3d->zh == h) return;
    pal_free(g3d->zbuf);
    g3d->zbuf = (u16 *)pal_alloc((u32)w * (u32)h * 2u);
    if (g3d->zbuf) { g3d->zw = w; g3d->zh = h; jr_mset(g3d->zbuf, 0xFF, (u32)w * (u32)h * 2u); }
    else { g3d->zw = g3d->zh = 0; }
}

static inline u16 rgb888_to_565(u32 r, u32 g, u32 b)
{
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return (u16)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
}

void m3g_g3d_clear(Jvm *vm, M3gG3D *g3d, jref bg_r)
{
    s32 ox, oy, x0, y0, x1, y1;
    JImage *im = g3d_surface(vm, g3d, &ox, &oy, &x0, &y0, &x1, &y1);
    if (!im) return;
    g3d_ensure_zbuf(g3d, im->w, im->h);

    s32 vx0 = ox + g3d->vp_x, vy0 = oy + g3d->vp_y;
    s32 vx1 = vx0 + g3d->vp_w, vy1 = vy0 + g3d->vp_h;
    if (vx0 < x0) vx0 = x0;
    if (vy0 < y0) vy0 = y0;
    if (vx1 > x1) vx1 = x1;
    if (vy1 > y1) vy1 = y1;
    if (vx0 >= vx1 || vy0 >= vy1) return;

    M3gBackground *bg = (M3gBackground *)m3g_get(vm, bg_r, M3G_BACKGROUND);
    int do_color = bg ? bg->color_clear : 1;
    int do_depth = (bg ? bg->depth_clear : 1) && g3d->depth_enable;
    u32 argb = bg ? bg->color : 0x00000000u;
    u16 c565 = rgb888_to_565((argb >> 16) & 255u, (argb >> 8) & 255u, argb & 255u);
    M3gImage2D *bimg = (bg && bg->img) ? (M3gImage2D *)m3g_get(vm, bg->img, M3G_IMAGE2D) : 0;

    for (s32 y = vy0; y < vy1; y++) {
        u16 *row = im->pix + (u32)y * im->w;
        if (do_color) {
            if (bimg && bimg->pixels && bimg->w > 0 && bimg->h > 0) {
                s32 sy = (y - (oy + g3d->vp_y)) * bimg->h / (g3d->vp_h ? g3d->vp_h : 1);
                if (sy < 0) sy = 0;
                if (sy >= bimg->h) sy = bimg->h - 1;
                const u8 *sp = bimg->pixels + (u32)sy * bimg->w * 4u;
                for (s32 x = vx0; x < vx1; x++) {
                    s32 sx = (x - (ox + g3d->vp_x)) * bimg->w / (g3d->vp_w ? g3d->vp_w : 1);
                    if (sx < 0) sx = 0;
                    if (sx >= bimg->w) sx = bimg->w - 1;
                    const u8 *px = sp + (u32)sx * 4u;
                    row[x] = rgb888_to_565(px[0], px[1], px[2]);
                }
            } else {
                for (s32 x = vx0; x < vx1; x++) row[x] = c565;
            }
        }
        if (do_depth && g3d->zbuf) {
            u16 *zrow = g3d->zbuf + (u32)y * g3d->zw;
            for (s32 x = vx0; x < vx1; x++) zrow[x] = 0xFFFFu;
        }
    }
}

/* ---------------- Rasterizer Vertex & Clipping ---------------- */
typedef struct {
    float x, y, z, w;   /* clip-space -> screen-space (x, y, z_ndc, inv_w) */
    float r, g, b, a;   /* 0..255 */
    float u, v;         /* texture coords */
} RVert;

static RVert lerp_vert(const RVert *a, const RVert *b, float t)
{
    RVert o;
    o.x = a->x + (b->x - a->x) * t;
    o.y = a->y + (b->y - a->y) * t;
    o.z = a->z + (b->z - a->z) * t;
    o.w = a->w + (b->w - a->w) * t;
    o.r = a->r + (b->r - a->r) * t;
    o.g = a->g + (b->g - a->g) * t;
    o.b = a->b + (b->b - a->b) * t;
    o.a = a->a + (b->a - a->a) * t;
    o.u = a->u + (b->u - a->u) * t;
    o.v = a->v + (b->v - a->v) * t;
    return o;
}

/* Clip polygon against near plane (z >= -w, w > 1e-4) */
static int clip_near(const RVert *in, int n, RVert *out)
{
    int cnt = 0;
    for (int i = 0; i < n; i++) {
        const RVert *a = &in[i], *b = &in[(i + 1) % n];
        float da = a->z + a->w, db = b->z + b->w;
        int ina = (da >= 0.0f && a->w > 1e-4f);
        int inb = (db >= 0.0f && b->w > 1e-4f);
        if (ina) out[cnt++] = *a;
        if (ina != inb) {
            float denom = da - db;
            float t = fabsf_m(denom) > 1e-7f ? da / denom : 0.5f;
            out[cnt++] = lerp_vert(a, b, clampf(t, 0.0f, 1.0f));
        }
    }
    return cnt;
}

static inline u16 blend_pixel(u16 dst, u32 sr, u32 sg, u32 sb, u32 sa, u16 mode)
{
    if (mode == M3G_BLEND_REPLACE) return rgb888_to_565(sr, sg, sb);
    u32 dr = ((dst >> 11) & 31u) << 3;
    u32 dg = ((dst >> 5) & 63u) << 2;
    u32 db = (dst & 31u) << 3;
    u32 rr, rg, rb;
    if (mode == M3G_BLEND_ALPHA) {
        u32 ia = 255u - sa;
        rr = (sr * sa + dr * ia) >> 8;
        rg = (sg * sa + dg * ia) >> 8;
        rb = (sb * sa + db * ia) >> 8;
    } else if (mode == M3G_BLEND_ALPHA_ADD) {
        rr = dr + ((sr * sa) >> 8);
        rg = dg + ((sg * sa) >> 8);
        rb = db + ((sb * sa) >> 8);
    } else if (mode == M3G_BLEND_MODULATE) {
        rr = (sr * dr) >> 8;
        rg = (sg * dg) >> 8;
        rb = (sb * db) >> 8;
    } else { /* MODULATE_X2 */
        rr = (sr * dr) >> 7;
        rg = (sg * dg) >> 7;
        rb = (sb * db) >> 7;
    }
    return rgb888_to_565(rr, rg, rb);
}

typedef struct {
    JImage *im;
    u16 *zbuf;
    u16  zw;
    s32  x0, y0, x1, y1;
    M3gImage2D *tex_img;
    u16  tex_wrap_s, tex_wrap_t, tex_func;
    u32  tex_blend_col;
    u16  blend_mode;
    u8   depth_test, depth_write, color_write;
    u8   alpha_thresh;
} RastState;

static void rast_tri(const RastState *rs, const RVert *v0, const RVert *v1, const RVert *v2)
{
    float minxf = v0->x; if (v1->x < minxf) minxf = v1->x; if (v2->x < minxf) minxf = v2->x;
    float maxxf = v0->x; if (v1->x > maxxf) maxxf = v1->x; if (v2->x > maxxf) maxxf = v2->x;
    float minyf = v0->y; if (v1->y < minyf) minyf = v1->y; if (v2->y < minyf) minyf = v2->y;
    float maxyf = v0->y; if (v1->y > maxyf) maxyf = v1->y; if (v2->y > maxyf) maxyf = v2->y;

    s32 ix0 = (s32)minxf, iy0 = (s32)minyf, ix1 = (s32)maxxf + 1, iy1 = (s32)maxyf + 1;
    if (ix0 < rs->x0) ix0 = rs->x0;
    if (iy0 < rs->y0) iy0 = rs->y0;
    if (ix1 > rs->x1) ix1 = rs->x1;
    if (iy1 > rs->y1) iy1 = rs->y1;
    if (ix0 >= ix1 || iy0 >= iy1) return;

    float area = (v1->x - v0->x) * (v2->y - v0->y) - (v2->x - v0->x) * (v1->y - v0->y);
    if (fabsf_m(area) < 1e-4f) return;
    float inv_area = 1.0f / area;

    /* Pre-multiply u,v by inv_w (stored in v->w) for perspective-correct texturing */
    float u0w = v0->u * v0->w, u1w = v1->u * v1->w, u2w = v2->u * v2->w;
    float v0w = v0->v * v0->w, v1w = v1->v * v1->w, v2w = v2->v * v2->w;

    for (s32 y = iy0; y < iy1; y++) {
        float py = (float)y + 0.5f;
        u16 *prow = rs->im->pix + (u32)y * rs->im->w;
        u16 *zrow = rs->zbuf ? rs->zbuf + (u32)y * rs->zw : 0;
        for (s32 x = ix0; x < ix1; x++) {
            float px = (float)x + 0.5f;
            float w0 = ((v1->x - px) * (v2->y - py) - (v2->x - px) * (v1->y - py)) * inv_area;
            float w1 = ((v2->x - px) * (v0->y - py) - (v0->x - px) * (v2->y - py)) * inv_area;
            float w2 = 1.0f - w0 - w1;
            if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;

            float z = w0 * v0->z + w1 * v1->z + w2 * v2->z;
            if (z < 0.0f || z > 1.0f) continue;
            u16 z16 = (u16)(z * 65535.0f);
            if (rs->depth_test && zrow && z16 > zrow[x]) continue;

            u32 r = (u32)clampf(w0 * v0->r + w1 * v1->r + w2 * v2->r, 0.0f, 255.0f);
            u32 g = (u32)clampf(w0 * v0->g + w1 * v1->g + w2 * v2->g, 0.0f, 255.0f);
            u32 b = (u32)clampf(w0 * v0->b + w1 * v1->b + w2 * v2->b, 0.0f, 255.0f);
            u32 a = (u32)clampf(w0 * v0->a + w1 * v1->a + w2 * v2->a, 0.0f, 255.0f);

            if (rs->tex_img && rs->tex_img->pixels && rs->tex_img->w > 0 && rs->tex_img->h > 0) {
                float iw = w0 * v0->w + w1 * v1->w + w2 * v2->w;
                float u = iw > 1e-7f ? (w0 * u0w + w1 * u1w + w2 * u2w) / iw : 0.0f;
                float v = iw > 1e-7f ? (w0 * v0w + w1 * v1w + w2 * v2w) / iw : 0.0f;
                if (rs->tex_wrap_s == M3G_TEX_WRAP_REPEAT) { u -= (float)(s32)u; if (u < 0.0f) u += 1.0f; }
                else u = clampf(u, 0.0f, 0.9999f);
                if (rs->tex_wrap_t == M3G_TEX_WRAP_REPEAT) { v -= (float)(s32)v; if (v < 0.0f) v += 1.0f; }
                else v = clampf(v, 0.0f, 0.9999f);
                s32 tx = (s32)(u * (float)rs->tex_img->w);
                s32 ty = (s32)(v * (float)rs->tex_img->h);
                if (tx < 0) tx = 0;
                if (tx >= rs->tex_img->w) tx = rs->tex_img->w - 1;
                if (ty < 0) ty = 0;
                if (ty >= rs->tex_img->h) ty = rs->tex_img->h - 1;
                const u8 *tp = rs->tex_img->pixels + ((u32)ty * rs->tex_img->w + (u32)tx) * 4u;
                u32 tr = tp[0], tg = tp[1], tb = tp[2], ta = tp[3];
                if (rs->tex_func == M3G_TEX_FUNC_REPLACE) { r = tr; g = tg; b = tb; a = ta; }
                else if (rs->tex_func == M3G_TEX_FUNC_ADD) { r += tr; g += tg; b += tb; a = (a * ta) >> 8; }
                else if (rs->tex_func == M3G_TEX_FUNC_DECAL) {
                    u32 ita = 255u - ta;
                    r = (tr * ta + r * ita) >> 8;
                    g = (tg * ta + g * ita) >> 8;
                    b = (tb * ta + b * ita) >> 8;
                } else { /* MODULATE / BLEND */
                    r = (r * tr) >> 8; g = (g * tg) >> 8; b = (b * tb) >> 8; a = (a * ta) >> 8;
                }
            }

            if (rs->alpha_thresh > 0 && a < rs->alpha_thresh) continue;
            if (rs->depth_write && zrow) zrow[x] = z16;
            if (rs->color_write) prow[x] = blend_pixel(prow[x], r, g, b, a, rs->blend_mode);
        }
    }
}

/* ---------------- Vertex Decoding & Lighting ---------------- */
static void va_read3(const M3gVertexArray *va, u32 idx, float *x, float *y, float *z)
{
    if (!va || !va->data || idx >= va->num_verts) { *x = *y = *z = 0.0f; return; }
    u32 off = idx * va->num_comps;
    if (va->comp_size == 1) {
        const s8 *p = (const s8 *)va->data + off;
        *x = (float)p[0]; *y = va->num_comps > 1 ? (float)p[1] : 0.0f; *z = va->num_comps > 2 ? (float)p[2] : 0.0f;
    } else {
        const s16 *p = (const s16 *)va->data + off;
        *x = (float)p[0]; *y = va->num_comps > 1 ? (float)p[1] : 0.0f; *z = va->num_comps > 2 ? (float)p[2] : 0.0f;
    }
}

static void va_read_color(const M3gVertexArray *va, u32 idx, float *r, float *g, float *b, float *a)
{
    if (!va || !va->data || idx >= va->num_verts) { *r = *g = *b = *a = 255.0f; return; }
    const u8 *p = (const u8 *)va->data + idx * va->num_comps;
    *r = (float)p[0]; *g = (float)p[1]; *b = (float)p[2];
    *a = va->num_comps >= 4 ? (float)p[3] : 255.0f;
}

static void mat_mul_vec3(const M3gMat4 *m, float x, float y, float z, float *ox, float *oy, float *oz, float *ow)
{
    *ox = m->m[0]*x + m->m[1]*y + m->m[2]*z  + m->m[3];
    *oy = m->m[4]*x + m->m[5]*y + m->m[6]*z  + m->m[7];
    *oz = m->m[8]*x + m->m[9]*y + m->m[10]*z + m->m[11];
    *ow = m->m[12]*x + m->m[13]*y + m->m[14]*z + m->m[15];
}

static void mat_mul_dir3(const M3gMat4 *m, float x, float y, float z, float *ox, float *oy, float *oz)
{
    *ox = m->m[0]*x + m->m[1]*y + m->m[2]*z;
    *oy = m->m[4]*x + m->m[5]*y + m->m[6]*z;
    *oz = m->m[8]*x + m->m[9]*y + m->m[10]*z;
}

static void shade_vertex(Jvm *vm, const M3gG3D *g3d, const M3gMaterial *mat, const M3gMat4 *mv,
                         float ex, float ey, float ez, float nx, float ny, float nz,
                         float vr, float vg, float vb, float va, float *or_, float *og, float *ob, float *oa)
{
    if (!mat) { *or_ = vr; *og = vg; *ob = vb; *oa = va; return; }
    float mar = mat->vertex_color_track ? vr / 255.0f : (float)((mat->ambient >> 16) & 255u) / 255.0f;
    float mag = mat->vertex_color_track ? vg / 255.0f : (float)((mat->ambient >> 8) & 255u) / 255.0f;
    float mab = mat->vertex_color_track ? vb / 255.0f : (float)(mat->ambient & 255u) / 255.0f;

    float mdr = mat->vertex_color_track ? vr / 255.0f : (float)((mat->diffuse >> 16) & 255u) / 255.0f;
    float mdg = mat->vertex_color_track ? vg / 255.0f : (float)((mat->diffuse >> 8) & 255u) / 255.0f;
    float mdb = mat->vertex_color_track ? vb / 255.0f : (float)(mat->diffuse & 255u) / 255.0f;
    float mda = mat->vertex_color_track ? va : (float)((mat->diffuse >> 24) & 255u);

    float cr = (float)((mat->emissive >> 16) & 255u);
    float cg = (float)((mat->emissive >> 8) & 255u);
    float cb = (float)(mat->emissive & 255u);

    float enx, eny, enz;
    mat_mul_dir3(mv, nx, ny, nz, &enx, &eny, &enz);
    float nlen = m3g_sqrtf(enx*enx + eny*eny + enz*enz);
    if (nlen > 1e-6f) { float inv = 1.0f / nlen; enx *= inv; eny *= inv; enz *= inv; }

    for (u8 i = 0; i < g3d->light_cnt; i++) {
        M3gLight *L = (M3gLight *)m3g_get(vm, g3d->lights[i], M3G_LIGHT);
        if (!L) continue;
        float lr = (float)((L->color >> 16) & 255u) * L->intensity;
        float lg = (float)((L->color >> 8) & 255u) * L->intensity;
        float lb = (float)(L->color & 255u) * L->intensity;
        if (L->mode == M3G_LIGHT_AMBIENT) {
            cr += mar * lr; cg += mag * lg; cb += mab * lb;
        } else {
            float lx, ly, lz, att = 1.0f;
            if (L->mode == M3G_LIGHT_DIRECTIONAL) {
                /* JSR-184 directional light shines along local -Z, so to-light dir is +Z */
                lx = g3d->light_tr[i].m[2]; ly = g3d->light_tr[i].m[6]; lz = g3d->light_tr[i].m[10];
                float ll = m3g_sqrtf(lx*lx + ly*ly + lz*lz);
                if (ll > 1e-6f) { float inv = 1.0f / ll; lx *= inv; ly *= inv; lz *= inv; }
            } else {
                lx = g3d->light_tr[i].m[3] - ex;
                ly = g3d->light_tr[i].m[7] - ey;
                lz = g3d->light_tr[i].m[11] - ez;
                float d = m3g_sqrtf(lx*lx + ly*ly + lz*lz);
                if (d > 1e-6f) { float inv = 1.0f / d; lx *= inv; ly *= inv; lz *= inv; }
                float denom = L->atten_const + L->atten_lin * d + L->atten_quad * d * d;
                att = denom > 1e-6f ? 1.0f / denom : 1.0f;
            }
            float ndotl = enx*lx + eny*ly + enz*lz;
            if (ndotl > 0.0f) {
                cr += mdr * lr * ndotl * att;
                cg += mdg * lg * ndotl * att;
                cb += mdb * lb * ndotl * att;
            }
        }
    }
    *or_ = clampf(cr, 0.0f, 255.0f);
    *og  = clampf(cg, 0.0f, 255.0f);
    *ob  = clampf(cb, 0.0f, 255.0f);
    *oa  = clampf(mda, 0.0f, 255.0f);
}

/* ---------------- Render VertexBuffer + IndexBuffer + Appearance ---------------- */
static void render_submesh_internal(Jvm *vm, M3gG3D *g3d, M3gVertexBuffer *vb, M3gIndexBuffer *ib,
                                    M3gAppearance *app, const M3gMat4 *model_tr, const M3gSkinnedMesh *sk)
{
    if (!vb || !ib || !ib->indices || ib->tri_cnt == 0) return;
    M3gVertexArray *pos_va = (M3gVertexArray *)m3g_get(vm, vb->positions, M3G_VERTEXARRAY);
    if (!pos_va || !pos_va->data) return;

    s32 ox, oy, cx0, cy0, cx1, cy1;
    JImage *im = g3d_surface(vm, g3d, &ox, &oy, &cx0, &cy0, &cx1, &cy1);
    if (!im) return;
    g3d_ensure_zbuf(g3d, im->w, im->h);

    M3gCamera *cam = (M3gCamera *)m3g_get(vm, g3d->cam, M3G_CAMERA);
    M3gMat4 view_mat, mv, mvp;
    if (cam) {
        if (!m3g_mat_invert(&view_mat, &g3d->cam_tr)) m3g_mat_ident(&view_mat);
        m3g_mat_mul(&mv, &view_mat, model_tr);
        m3g_mat_mul(&mvp, &cam->proj, &mv);
    } else {
        mv = *model_tr;
        mvp = *model_tr;
    }

    M3gPolygonMode *pm = (app && app->pm) ? (M3gPolygonMode *)m3g_get(vm, app->pm, M3G_POLYGONMODE) : 0;
    M3gCompositingMode *cm = (app && app->cm) ? (M3gCompositingMode *)m3g_get(vm, app->cm, M3G_COMPOSITINGMODE) : 0;
    M3gMaterial *mat = (app && app->mat) ? (M3gMaterial *)m3g_get(vm, app->mat, M3G_MATERIAL) : 0;
    M3gTexture2D *tex = (app && app->tex[0]) ? (M3gTexture2D *)m3g_get(vm, app->tex[0], M3G_TEXTURE2D) : 0;
    M3gImage2D *timg = (tex && tex->img) ? (M3gImage2D *)m3g_get(vm, tex->img, M3G_IMAGE2D) : 0;
    M3gVertexArray *norm_va = vb->normals ? (M3gVertexArray *)m3g_get(vm, vb->normals, M3G_VERTEXARRAY) : 0;
    M3gVertexArray *col_va = vb->colors ? (M3gVertexArray *)m3g_get(vm, vb->colors, M3G_VERTEXARRAY) : 0;
    M3gVertexArray *tex_va = vb->texcoords[0] ? (M3gVertexArray *)m3g_get(vm, vb->texcoords[0], M3G_VERTEXARRAY) : 0;
    M3gMat4 tex_mat;
    if (tex) m3g_tr_compose(&tex->tr, &tex_mat);

    RastState rs;
    rs.im = im; rs.zbuf = g3d->zbuf; rs.zw = g3d->zw;
    rs.x0 = ox + g3d->vp_x; if (rs.x0 < cx0) rs.x0 = cx0;
    rs.y0 = oy + g3d->vp_y; if (rs.y0 < cy0) rs.y0 = cy0;
    rs.x1 = ox + g3d->vp_x + g3d->vp_w; if (rs.x1 > cx1) rs.x1 = cx1;
    rs.y1 = oy + g3d->vp_y + g3d->vp_h; if (rs.y1 > cy1) rs.y1 = cy1;
    rs.tex_img = timg;
    rs.tex_wrap_s = tex ? tex->wrap_s : M3G_TEX_WRAP_REPEAT;
    rs.tex_wrap_t = tex ? tex->wrap_t : M3G_TEX_WRAP_REPEAT;
    rs.tex_func = tex ? tex->blending : M3G_TEX_FUNC_MODULATE;
    rs.tex_blend_col = tex ? tex->blend_color : 0;
    rs.blend_mode = cm ? cm->blending : M3G_BLEND_REPLACE;
    rs.depth_test = (cm ? cm->depth_test : 1) && g3d->depth_enable;
    rs.depth_write = (cm ? cm->depth_write : 1) && g3d->depth_enable;
    rs.color_write = cm ? cm->color_write : 1;
    rs.alpha_thresh = cm ? (u8)(clampf(cm->alpha_thresh, 0.0f, 1.0f) * 255.0f) : 0;

    u16 cull = pm ? pm->culling : M3G_CULL_BACK;
    u16 wind = pm ? pm->winding : M3G_WINDING_CCW;
    float vpx = (float)(ox + g3d->vp_x), vpy = (float)(oy + g3d->vp_y);
    float vpw2 = (float)g3d->vp_w * 0.5f, vph2 = (float)g3d->vp_h * 0.5f;

    float def_a = (float)((vb->default_color >> 24) & 255u);
    float def_r = (float)((vb->default_color >> 16) & 255u);
    float def_g = (float)((vb->default_color >> 8) & 255u);
    float def_b = (float)(vb->default_color & 255u);

    /* Optional bone skinning matrices */
    M3gMat4 bone_mats[32];
    u16 nbones = 0;
    if (sk && sk->skeleton && sk->bone_cnt > 0) {
        nbones = sk->bone_cnt < 32 ? sk->bone_cnt : 32;
        for (u16 bi = 0; bi < nbones; bi++) {
            M3gMat4 cur_to_root;
            if (m3g_node_get_transform_to(vm, sk->bones[bi].bone, sk->skeleton, &cur_to_root)) {
                m3g_mat_mul(&bone_mats[bi], &cur_to_root, &sk->bones[bi].bind_inv);
            } else {
                m3g_mat_ident(&bone_mats[bi]);
            }
        }
    }

    for (u32 ti = 0; ti < ib->tri_cnt; ti++) {
        RVert tri[3];
        for (int k = 0; k < 3; k++) {
            u32 vi = ib->indices[ti * 3 + k];
            float lx, ly, lz;
            va_read3(pos_va, vi, &lx, &ly, &lz);
            lx = lx * vb->pos_scale + vb->pos_bias[0];
            ly = ly * vb->pos_scale + vb->pos_bias[1];
            lz = lz * vb->pos_scale + vb->pos_bias[2];

            if (nbones > 0) {
                float sx = 0.0f, sy = 0.0f, sz = 0.0f, wsum = 0.0f;
                for (u16 bi = 0; bi < nbones; bi++) {
                    const M3gBoneLink *bl = &sk->bones[bi];
                    if ((s32)vi >= bl->first_v && (s32)vi < bl->first_v + bl->num_v && bl->weight > 0) {
                        float bx, by, bz, bw;
                        mat_mul_vec3(&bone_mats[bi], lx, ly, lz, &bx, &by, &bz, &bw);
                        float wt = (float)bl->weight;
                        sx += bx * wt; sy += by * wt; sz += bz * wt; wsum += wt;
                    }
                }
                if (wsum > 0.0f) { float inv = 1.0f / wsum; lx = sx * inv; ly = sy * inv; lz = sz * inv; }
            }

            float ex, ey, ez, ew;
            mat_mul_vec3(&mv, lx, ly, lz, &ex, &ey, &ez, &ew);
            mat_mul_vec3(&mvp, lx, ly, lz, &tri[k].x, &tri[k].y, &tri[k].z, &tri[k].w);

            float vr = def_r, vg = def_g, vb_ = def_b, va_ = def_a;
            if (col_va) va_read_color(col_va, vi, &vr, &vg, &vb_, &va_);
            float nx = 0.0f, ny = 0.0f, nz = 1.0f;
            if (norm_va) va_read3(norm_va, vi, &nx, &ny, &nz);
            shade_vertex(vm, g3d, mat, &mv, ex, ey, ez, nx, ny, nz, vr, vg, vb_, va_,
                         &tri[k].r, &tri[k].g, &tri[k].b, &tri[k].a);

            if (tex_va) {
                float u, v, w;
                va_read3(tex_va, vi, &u, &v, &w);
                u = u * vb->tex_scale[0] + vb->tex_bias[0][0];
                v = v * vb->tex_scale[0] + vb->tex_bias[0][1];
                if (tex) {
                    float tu, tv, tz, tw;
                    mat_mul_vec3(&tex_mat, u, v, 0.0f, &tu, &tv, &tz, &tw);
                    u = tu; v = tv;
                }
                tri[k].u = u; tri[k].v = v;
            } else {
                tri[k].u = 0.0f; tri[k].v = 0.0f;
            }
        }

        RVert clipped[6];
        int nclip = clip_near(tri, 3, clipped);
        if (nclip < 3) continue;

        /* Perspective divide & viewport map */
        for (int i = 0; i < nclip; i++) {
            float iw = fabsf_m(clipped[i].w) > 1e-6f ? 1.0f / clipped[i].w : 1.0f;
            clipped[i].x = vpx + (clipped[i].x * iw + 1.0f) * vpw2;
            clipped[i].y = vpy + (1.0f - clipped[i].y * iw) * vph2;
            clipped[i].z = (clipped[i].z * iw + 1.0f) * 0.5f;
            clipped[i].w = iw;
        }

        for (int i = 1; i + 1 < nclip; i++) {
            const RVert *a = &clipped[0], *b = &clipped[i], *c = &clipped[i + 1];
            /* Screen-space signed area (Y-down: CCW in NDC has negative screen cross product) */
            float cross = (b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y);
            int front = (wind == M3G_WINDING_CCW) ? (cross < 0.0f) : (cross > 0.0f);
            if (cull == M3G_CULL_BACK && !front) continue;
            if (cull == M3G_CULL_FRONT && front) continue;
            rast_tri(&rs, a, b, c);
        }
    }
}

void m3g_g3d_render_vb(Jvm *vm, M3gG3D *g3d, jref vb_r, jref ib_r, jref app_r, const M3gMat4 *tr, s32 scope)
{
    (void)scope;
    M3gMat4 id;
    if (!tr) { m3g_mat_ident(&id); tr = &id; }
    M3gVertexBuffer *vb = (M3gVertexBuffer *)m3g_get(vm, vb_r, M3G_VERTEXBUFFER);
    M3gIndexBuffer *ib = (M3gIndexBuffer *)m3g_get(vm, ib_r, M3G_INDEXBUFFER);
    M3gAppearance *app = (M3gAppearance *)m3g_get(vm, app_r, M3G_APPEARANCE);
    render_submesh_internal(vm, g3d, vb, ib, app, tr, 0);
}

/* ---------------- Scene Graph Traversal ---------------- */
static void collect_lights(Jvm *vm, M3gG3D *g3d, jref node_r, const M3gMat4 *parent_tr, const M3gMat4 *view_mat)
{
    M3gNode *n = m3g_get_node(vm, node_r);
    if (!n || !n->render_enable) return;
    M3gMat4 loc, cur;
    m3g_tr_compose(&n->tr, &loc);
    m3g_mat_mul(&cur, parent_tr, &loc);
    if (n->tr.base.type == M3G_LIGHT && g3d->light_cnt < M3G_MAX_LIGHTS) {
        g3d->lights[g3d->light_cnt] = node_r;
        m3g_mat_mul(&g3d->light_tr[g3d->light_cnt], view_mat, &cur);
        g3d->light_cnt++;
    } else if (n->tr.base.type == M3G_GROUP || n->tr.base.type == M3G_WORLD) {
        M3gGroup *g = (M3gGroup *)n;
        for (u16 i = 0; i < g->child_cnt; i++) collect_lights(vm, g3d, g->children[i], &cur, view_mat);
    }
}

static void render_node_rec(Jvm *vm, M3gG3D *g3d, jref node_r, const M3gMat4 *parent_tr)
{
    M3gNode *n = m3g_get_node(vm, node_r);
    if (!n || !n->render_enable) return;
    M3gMat4 loc, cur;
    m3g_tr_compose(&n->tr, &loc);
    m3g_mat_mul(&cur, parent_tr, &loc);

    u8 ty = n->tr.base.type;
    if (ty == M3G_GROUP || ty == M3G_WORLD) {
        M3gGroup *g = (M3gGroup *)n;
        for (u16 i = 0; i < g->child_cnt; i++) render_node_rec(vm, g3d, g->children[i], &cur);
    } else if (ty == M3G_MESH || ty == M3G_SKINNEDMESH || ty == M3G_MORPHINGMESH) {
        M3gMesh *m = (M3gMesh *)n;
        M3gVertexBuffer *vb = (M3gVertexBuffer *)m3g_get(vm, m->vb, M3G_VERTEXBUFFER);
        const M3gSkinnedMesh *sk = (ty == M3G_SKINNEDMESH) ? (const M3gSkinnedMesh *)m : 0;
        for (u16 i = 0; i < m->submesh_cnt; i++) {
            M3gIndexBuffer *ib = (M3gIndexBuffer *)m3g_get(vm, m->ib[i], M3G_INDEXBUFFER);
            M3gAppearance *app = (M3gAppearance *)m3g_get(vm, m->app[i], M3G_APPEARANCE);
            render_submesh_internal(vm, g3d, vb, ib, app, &cur, sk);
        }
    }
}

void m3g_g3d_render_node(Jvm *vm, M3gG3D *g3d, jref node_r, const M3gMat4 *tr)
{
    M3gMat4 id;
    if (!tr) { m3g_mat_ident(&id); tr = &id; }
    render_node_rec(vm, g3d, node_r, tr);
}

void m3g_g3d_render_world(Jvm *vm, M3gG3D *g3d, jref world_r)
{
    M3gWorld *w = (M3gWorld *)m3g_get(vm, world_r, M3G_WORLD);
    if (!w) return;
    m3g_g3d_clear(vm, g3d, w->bg);
    if (w->active_cam) {
        g3d->cam = w->active_cam;
        if (!m3g_node_get_transform_to(vm, w->active_cam, world_r, &g3d->cam_tr))
            m3g_mat_ident(&g3d->cam_tr);
    }
    M3gMat4 id, view_mat;
    m3g_mat_ident(&id);
    if (!m3g_mat_invert(&view_mat, &g3d->cam_tr)) m3g_mat_ident(&view_mat);
    g3d->light_cnt = 0;
    collect_lights(vm, g3d, world_r, &id, &view_mat);
    render_node_rec(vm, g3d, world_r, &id);
}

/* ---------------- Keyframe & Skeletal Animation ---------------- */
static void sample_kf(const M3gKeyframeSeq *ks, float seq_time, float *out)
{
    if (!ks || !ks->num_kf || !ks->times || !ks->values) return;
    s32 first = ks->valid_first, last = ks->valid_last;
    if (first < 0) first = 0;
    if (last >= ks->num_kf) last = ks->num_kf - 1;
    if (first > last) return;

    float t = seq_time;
    if (ks->repeat == M3G_KF_LOOP && ks->duration > 0) {
        float dur = (float)ks->duration;
        t = t - (float)(s32)(t / dur) * dur;
        if (t < 0.0f) t += dur;
    }

    s32 i0 = first, i1 = first;
    float alpha = 0.0f;
    if (t <= (float)ks->times[first]) {
        i0 = i1 = first;
    } else if (t >= (float)ks->times[last]) {
        i0 = i1 = last;
    } else {
        for (s32 i = first; i < last; i++) {
            if (t >= (float)ks->times[i] && t <= (float)ks->times[i + 1]) {
                i0 = i; i1 = i + 1;
                float dt = (float)(ks->times[i1] - ks->times[i0]);
                alpha = dt > 1e-6f ? (t - (float)ks->times[i0]) / dt : 0.0f;
                break;
            }
        }
    }

    const float *v0 = ks->values + i0 * ks->num_comps;
    const float *v1 = ks->values + i1 * ks->num_comps;
    if (ks->interp == M3G_KF_STEP || i0 == i1) {
        for (u8 c = 0; c < ks->num_comps; c++) out[c] = v0[c];
    } else if ((ks->interp == M3G_KF_SLERP || ks->interp == M3G_KF_SQUAD) && ks->num_comps == 4) {
        m3g_quat_slerp(out, v0, v1, alpha);
    } else {
        for (u8 c = 0; c < ks->num_comps; c++) out[c] = v0[c] + (v1[c] - v0[c]) * alpha;
    }
}

static void apply_track(Jvm *vm, M3gObj3D *obj, const M3gAnimTrack *tr, s32 world_time)
{
    M3gKeyframeSeq *ks = (M3gKeyframeSeq *)m3g_get(vm, tr->seq, M3G_KEYFRAMESEQ);
    if (!ks) return;
    M3gAnimCtrl *ac = tr->ctrl ? (M3gAnimCtrl *)m3g_get(vm, tr->ctrl, M3G_ANIMCTRL) : 0;
    float seq_t = (float)world_time;
    if (ac) {
        if (ac->weight <= 0.0f) return;
        if (ac->active_start < ac->active_end && (world_time < ac->active_start || world_time >= ac->active_end)) return;
        seq_t = ac->ref_seq_time + ac->speed * (float)(world_time - ac->ref_world_time);
    }
    float val[8];
    jr_mset(val, 0, sizeof(val));
    sample_kf(ks, seq_t, val);

    u8 ty = obj->type;
    int is_tr = (ty == M3G_TEXTURE2D || ty == M3G_NODE || ty == M3G_CAMERA || ty == M3G_LIGHT ||
                 ty == M3G_SPRITE3D || ty == M3G_MESH || ty == M3G_SKINNEDMESH || ty == M3G_MORPHINGMESH ||
                 ty == M3G_GROUP || ty == M3G_WORLD);
    if (is_tr) {
        M3gTransformable *t = (M3gTransformable *)obj;
        if (tr->prop == M3G_ANIM_TRANSLATION && ks->num_comps >= 3) {
            t->tx = val[0]; t->ty = val[1]; t->tz = val[2];
        } else if (tr->prop == M3G_ANIM_ORIENTATION && ks->num_comps >= 4) {
            t->qx = val[0]; t->qy = val[1]; t->qz = val[2]; t->qw = val[3];
        } else if (tr->prop == M3G_ANIM_SCALE) {
            t->sx = val[0];
            t->sy = ks->num_comps >= 2 ? val[1] : val[0];
            t->sz = ks->num_comps >= 3 ? val[2] : val[0];
        }
    }
    if (ty >= M3G_NODE) {
        M3gNode *n = (M3gNode *)obj;
        if (tr->prop == M3G_ANIM_ALPHA) n->alpha_factor = clampf(val[0], 0.0f, 1.0f);
        else if (tr->prop == M3G_ANIM_VISIBILITY) n->render_enable = val[0] >= 0.5f ? 1 : 0;
        else if (tr->prop == M3G_ANIM_PICKABILITY) n->pick_enable = val[0] >= 0.5f ? 1 : 0;
    }
    if (ty == M3G_CAMERA) {
        M3gCamera *c = (M3gCamera *)obj;
        if (tr->prop == M3G_ANIM_FIELD_OF_VIEW) { c->fovy = val[0]; m3g_cam_update_proj(c); }
        else if (tr->prop == M3G_ANIM_NEAR_DISTANCE) { c->near_d = val[0]; m3g_cam_update_proj(c); }
        else if (tr->prop == M3G_ANIM_FAR_DISTANCE) { c->far_d = val[0]; m3g_cam_update_proj(c); }
    } else if (ty == M3G_LIGHT) {
        M3gLight *L = (M3gLight *)obj;
        if (tr->prop == M3G_ANIM_INTENSITY) L->intensity = val[0];
        else if (tr->prop == M3G_ANIM_COLOR && ks->num_comps >= 3) {
            u32 r = (u32)clampf(val[0] * 255.0f, 0.0f, 255.0f);
            u32 g = (u32)clampf(val[1] * 255.0f, 0.0f, 255.0f);
            u32 b = (u32)clampf(val[2] * 255.0f, 0.0f, 255.0f);
            L->color = (r << 16) | (g << 8) | b;
        }
    } else if (ty == M3G_MATERIAL) {
        M3gMaterial *m = (M3gMaterial *)obj;
        if (tr->prop == M3G_ANIM_SHININESS) m->shininess = clampf(val[0], 0.0f, 128.0f);
        else if (tr->prop == M3G_ANIM_DIFFUSE_COLOR && ks->num_comps >= 3) {
            u32 r = (u32)clampf(val[0] * 255.0f, 0.0f, 255.0f);
            u32 g = (u32)clampf(val[1] * 255.0f, 0.0f, 255.0f);
            u32 b = (u32)clampf(val[2] * 255.0f, 0.0f, 255.0f);
            m->diffuse = (m->diffuse & 0xFF000000u) | (r << 16) | (g << 8) | b;
        } else if (tr->prop == M3G_ANIM_ALPHA) {
            u32 a = (u32)clampf(val[0] * 255.0f, 0.0f, 255.0f);
            m->diffuse = (m->diffuse & 0x00FFFFFFu) | (a << 24);
        }
    }
}

s32 m3g_animate_obj(Jvm *vm, jref obj_r, s32 world_time)
{
    M3gObj3D *o = m3g_get_obj3d(vm, obj_r);
    if (!o) return 0;
    for (u16 i = 0; i < o->track_cnt; i++) {
        M3gAnimTrack *tr = (M3gAnimTrack *)m3g_get(vm, o->tracks[i], M3G_ANIMTRACK);
        if (tr) apply_track(vm, o, tr, world_time);
    }
    u8 ty = o->type;
    if (ty == M3G_GROUP || ty == M3G_WORLD) {
        M3gGroup *g = (M3gGroup *)o;
        for (u16 i = 0; i < g->child_cnt; i++) m3g_animate_obj(vm, g->children[i], world_time);
        if (ty == M3G_WORLD) {
            M3gWorld *w = (M3gWorld *)o;
            if (w->bg) m3g_animate_obj(vm, w->bg, world_time);
        }
    } else if (ty == M3G_MESH || ty == M3G_SKINNEDMESH || ty == M3G_MORPHINGMESH) {
        M3gMesh *m = (M3gMesh *)o;
        if (m->vb) m3g_animate_obj(vm, m->vb, world_time);
        for (u16 i = 0; i < m->submesh_cnt; i++) {
            if (m->app[i]) m3g_animate_obj(vm, m->app[i], world_time);
        }
        if (ty == M3G_SKINNEDMESH) {
            M3gSkinnedMesh *sk = (M3gSkinnedMesh *)o;
            if (sk->skeleton) m3g_animate_obj(vm, sk->skeleton, world_time);
        }
    } else if (ty == M3G_APPEARANCE) {
        M3gAppearance *a = (M3gAppearance *)o;
        if (a->mat) m3g_animate_obj(vm, a->mat, world_time);
        if (a->fog) m3g_animate_obj(vm, a->fog, world_time);
        for (int i = 0; i < M3G_MAX_TEX_UNITS; i++) if (a->tex[i]) m3g_animate_obj(vm, a->tex[i], world_time);
    }
    return 0;
}
