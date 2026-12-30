/* JSR-184 (M3G 1.1) Binary .m3g File Loader + PNG Image2D fallback.
 * Parses uncompressed (scheme 0) and zlib-compressed (scheme 1 via jr_inflate) sections
 * and reconstructs the complete Object3D scene graph, meshes, textures, skeletons, and animations. */
#include "jvm_m3g.h"
#include "jvm_nat.h"

static const u8 M3G_SIG[12] = { 0xAB, 'J', 'S', 'R', '1', '8', '4', 0xBB, 0x0D, 0x0A, 0x1A, 0x0A };

typedef struct {
    const u8 *p;
    u32 pos, len;
} M3gRd;

static u8  rd_u8(M3gRd *r) { return r->pos < r->len ? r->p[r->pos++] : 0; }
static u16 rd_u16(M3gRd *r) { u16 a = rd_u8(r), b = rd_u8(r); return (u16)(a | (b << 8)); }
static u32 rd_u32(M3gRd *r)
{
    u32 a = rd_u8(r), b = rd_u8(r), c = rd_u8(r), d = rd_u8(r);
    return a | (b << 8) | (c << 16) | (d << 24);
}
static s32 rd_s32(M3gRd *r) { return (s32)rd_u32(r); }
static float rd_f32(M3gRd *r) { union { u32 u; float f; } v; v.u = rd_u32(r); return v.f; }
static void rd_skip(M3gRd *r, u32 n) { r->pos = (r->pos + n <= r->len) ? r->pos + n : r->len; }
static u32 rd_rgb(M3gRd *r) { u32 R = rd_u8(r), G = rd_u8(r), B = rd_u8(r); return (R << 16) | (G << 8) | B; }
static u32 rd_rgba(M3gRd *r) { u32 R = rd_u8(r), G = rd_u8(r), B = rd_u8(r), A = rd_u8(r); return (A << 24) | (R << 16) | (G << 8) | B; }

typedef struct { const u8 *p; u32 pos, len; } ZBuf;
static u32 zbuf_refill(void *ctx, u8 *buf, u32 cap)
{
    ZBuf *z = (ZBuf *)ctx;
    u32 rem = z->pos < z->len ? z->len - z->pos : 0;
    if (rem > cap) rem = cap;
    if (rem) { jr_mcpy(buf, z->p + z->pos, rem); z->pos += rem; }
    return rem;
}

typedef struct {
    jref *objs;
    u32   cnt, cap;
} ObjTab;

static void otab_push(ObjTab *t, jref r)
{
    if (t->cnt == t->cap) {
        u32 nc = t->cap ? t->cap * 2u : 64u;
        jref *n = (jref *)pal_alloc(nc * sizeof(jref));
        if (!n) return;
        if (t->objs) { jr_mcpy(n, t->objs, t->cnt * sizeof(jref)); pal_free(t->objs); }
        t->objs = n; t->cap = nc;
    }
    t->objs[t->cnt++] = r;
}

static jref otab_get(const ObjTab *t, u32 idx)
{
    if (idx == 0 || idx > t->cnt) return 0;
    return t->objs[idx - 1];
}

static void read_obj3d(M3gRd *r, const ObjTab *tab, M3gObj3D *o)
{
    o->user_id = rd_s32(r);
    u32 ntracks = rd_u32(r);
    for (u32 i = 0; i < ntracks; i++) {
        jref tr = otab_get(tab, rd_u32(r));
        if (tr) m3g_obj3d_add_track(o, tr);
    }
    u32 nparams = rd_u32(r);
    for (u32 i = 0; i < nparams; i++) {
        (void)rd_u32(r); /* paramID */
        u32 plen = rd_u32(r);
        rd_skip(r, plen);
    }
}

static void read_tr(M3gRd *r, const ObjTab *tab, M3gTransformable *t)
{
    read_obj3d(r, tab, &t->base);
    u8 has_comp = rd_u8(r);
    if (has_comp) {
        t->tx = rd_f32(r); t->ty = rd_f32(r); t->tz = rd_f32(r);
        t->sx = rd_f32(r); t->sy = rd_f32(r); t->sz = rd_f32(r);
        float ang = rd_f32(r), ax = rd_f32(r), ay = rd_f32(r), az = rd_f32(r);
        float q[4]; m3g_quat_from_axis(q, ang, ax, ay, az);
        t->qx = q[0]; t->qy = q[1]; t->qz = q[2]; t->qw = q[3];
    }
    u8 has_gen = rd_u8(r);
    if (has_gen) {
        for (int i = 0; i < 16; i++) t->mat.m[i] = rd_f32(r);
        t->has_mat = 1;
    }
}

static void read_node(M3gRd *r, const ObjTab *tab, M3gNode *n)
{
    read_tr(r, tab, &n->tr);
    n->render_enable = rd_u8(r) ? 1 : 0;
    n->pick_enable = rd_u8(r) ? 1 : 0;
    n->alpha_factor = (float)rd_u8(r) / 255.0f;
    n->scope = rd_s32(r);
    u8 has_align = rd_u8(r);
    if (has_align) {
        n->z_target = rd_u8(r);
        n->y_target = rd_u8(r);
        n->z_ref = otab_get(tab, rd_u32(r));
        n->y_ref = otab_get(tab, rd_u32(r));
    }
}

static void read_group(Jvm *vm, M3gRd *r, const ObjTab *tab, jref self_r, M3gGroup *g)
{
    read_node(r, tab, &g->node);
    u32 nch = rd_u32(r);
    for (u32 i = 0; i < nch; i++) {
        jref ch = otab_get(tab, rd_u32(r));
        if (ch) {
            m3g_group_add(g, ch);
            M3gNode *cn = m3g_get_node(vm, ch);
            if (cn) cn->parent = self_r;
        }
    }
}

static void read_mesh(M3gRd *r, const ObjTab *tab, M3gMesh *m)
{
    read_node(r, tab, &m->node);
    m->vb = otab_get(tab, rd_u32(r));
    u32 nsub = rd_u32(r);
    m->submesh_cnt = (u16)nsub;
    if (nsub > 0) {
        m->ib = (jref *)jr_zalloc(nsub * sizeof(jref));
        m->app = (jref *)jr_zalloc(nsub * sizeof(jref));
        for (u32 i = 0; i < nsub; i++) {
            jref ibr = otab_get(tab, rd_u32(r));
            jref apr = otab_get(tab, rd_u32(r));
            if (m->ib) m->ib[i] = ibr;
            if (m->app) m->app[i] = apr;
        }
    }
}

static jref parse_object(Jvm *vm, const ObjTab *tab, u8 otype, const u8 *buf, u32 len)
{
    M3gRd r = { buf, 0, len };
    switch (otype) {
        case 0: /* HeaderObject */
            return 0;
        case 1: { /* AnimationController */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/AnimationController", M3G_ANIMCTRL, sizeof(M3gAnimCtrl));
            M3gAnimCtrl *ac = (M3gAnimCtrl *)m3g_get(vm, ref, M3G_ANIMCTRL);
            if (!ac) return 0;
            m3g_init_obj3d(&ac->base, M3G_ANIMCTRL);
            read_obj3d(&r, tab, &ac->base);
            ac->speed = rd_f32(&r); ac->weight = rd_f32(&r);
            ac->active_start = rd_s32(&r); ac->active_end = rd_s32(&r);
            ac->ref_seq_time = rd_f32(&r); ac->ref_world_time = rd_s32(&r);
            return ref;
        }
        case 2: { /* AnimationTrack */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/AnimationTrack", M3G_ANIMTRACK, sizeof(M3gAnimTrack));
            M3gAnimTrack *at = (M3gAnimTrack *)m3g_get(vm, ref, M3G_ANIMTRACK);
            if (!at) return 0;
            m3g_init_obj3d(&at->base, M3G_ANIMTRACK);
            read_obj3d(&r, tab, &at->base);
            at->seq = otab_get(tab, rd_u32(&r));
            at->ctrl = otab_get(tab, rd_u32(&r));
            at->prop = (u16)rd_u32(&r);
            return ref;
        }
        case 3: { /* Appearance */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/Appearance", M3G_APPEARANCE, sizeof(M3gAppearance));
            M3gAppearance *a = (M3gAppearance *)m3g_get(vm, ref, M3G_APPEARANCE);
            if (!a) return 0;
            m3g_init_obj3d(&a->base, M3G_APPEARANCE);
            read_obj3d(&r, tab, &a->base);
            a->layer = (s8)rd_u8(&r);
            a->cm = otab_get(tab, rd_u32(&r));
            a->fog = otab_get(tab, rd_u32(&r));
            a->pm = otab_get(tab, rd_u32(&r));
            a->mat = otab_get(tab, rd_u32(&r));
            u32 ntex = rd_u32(&r);
            for (u32 i = 0; i < ntex; i++) {
                jref tr = otab_get(tab, rd_u32(&r));
                if (i < M3G_MAX_TEX_UNITS) a->tex[i] = tr;
            }
            return ref;
        }
        case 4: { /* Background */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/Background", M3G_BACKGROUND, sizeof(M3gBackground));
            M3gBackground *bg = (M3gBackground *)m3g_get(vm, ref, M3G_BACKGROUND);
            if (!bg) return 0;
            m3g_init_obj3d(&bg->base, M3G_BACKGROUND);
            read_obj3d(&r, tab, &bg->base);
            bg->color = rd_rgba(&r);
            bg->img = otab_get(tab, rd_u32(&r));
            bg->mode_x = rd_u8(&r); bg->mode_y = rd_u8(&r);
            bg->crop_x = rd_s32(&r); bg->crop_y = rd_s32(&r);
            bg->crop_w = rd_s32(&r); bg->crop_h = rd_s32(&r);
            bg->depth_clear = rd_u8(&r) ? 1 : 0;
            bg->color_clear = rd_u8(&r) ? 1 : 0;
            return ref;
        }
        case 5: { /* Camera */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/Camera", M3G_CAMERA, sizeof(M3gCamera));
            M3gCamera *c = (M3gCamera *)m3g_get(vm, ref, M3G_CAMERA);
            if (!c) return 0;
            m3g_init_node(&c->node, M3G_CAMERA);
            read_node(&r, tab, &c->node);
            c->proj_type = rd_u8(&r);
            if (c->proj_type == M3G_CAM_GENERIC) {
                for (int i = 0; i < 16; i++) c->proj.m[i] = rd_f32(&r);
            } else {
                c->fovy = rd_f32(&r); c->aspect = rd_f32(&r);
                c->near_d = rd_f32(&r); c->far_d = rd_f32(&r);
                m3g_cam_update_proj(c);
            }
            return ref;
        }
        case 6: { /* CompositingMode */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/CompositingMode", M3G_COMPOSITINGMODE, sizeof(M3gCompositingMode));
            M3gCompositingMode *cm = (M3gCompositingMode *)m3g_get(vm, ref, M3G_COMPOSITINGMODE);
            if (!cm) return 0;
            m3g_init_obj3d(&cm->base, M3G_COMPOSITINGMODE);
            read_obj3d(&r, tab, &cm->base);
            cm->depth_test = rd_u8(&r) ? 1 : 0;
            cm->depth_write = rd_u8(&r) ? 1 : 0;
            cm->color_write = rd_u8(&r) ? 1 : 0;
            cm->alpha_write = rd_u8(&r) ? 1 : 0;
            cm->blending = rd_u8(&r);
            cm->alpha_thresh = (float)rd_u8(&r) / 255.0f;
            cm->depth_off_factor = rd_f32(&r);
            cm->depth_off_units = rd_f32(&r);
            return ref;
        }
        case 7: { /* Fog */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/Fog", M3G_FOG, sizeof(M3gFog));
            M3gFog *f = (M3gFog *)m3g_get(vm, ref, M3G_FOG);
            if (!f) return 0;
            m3g_init_obj3d(&f->base, M3G_FOG);
            read_obj3d(&r, tab, &f->base);
            f->color = rd_rgb(&r);
            f->mode = rd_u8(&r);
            if (f->mode == M3G_FOG_EXPONENTIAL) f->density = rd_f32(&r);
            else { f->near_d = rd_f32(&r); f->far_d = rd_f32(&r); }
            return ref;
        }
        case 8: { /* PolygonMode */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/PolygonMode", M3G_POLYGONMODE, sizeof(M3gPolygonMode));
            M3gPolygonMode *pm = (M3gPolygonMode *)m3g_get(vm, ref, M3G_POLYGONMODE);
            if (!pm) return 0;
            m3g_init_obj3d(&pm->base, M3G_POLYGONMODE);
            read_obj3d(&r, tab, &pm->base);
            pm->culling = rd_u8(&r);
            pm->shading = rd_u8(&r);
            pm->winding = rd_u8(&r);
            pm->two_sided = rd_u8(&r) ? 1 : 0;
            pm->local_cam = rd_u8(&r) ? 1 : 0;
            pm->persp_corr = rd_u8(&r) ? 1 : 0;
            return ref;
        }
        case 9: { /* Group */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/Group", M3G_GROUP, sizeof(M3gGroup));
            M3gGroup *g = (M3gGroup *)m3g_get(vm, ref, M3G_GROUP);
            if (!g) return 0;
            m3g_init_node(&g->node, M3G_GROUP);
            read_group(vm, &r, tab, ref, g);
            return ref;
        }
        case 10: { /* Image2D */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/Image2D", M3G_IMAGE2D, sizeof(M3gImage2D));
            M3gImage2D *im = (M3gImage2D *)m3g_get(vm, ref, M3G_IMAGE2D);
            if (!im) return 0;
            m3g_init_obj3d(&im->base, M3G_IMAGE2D);
            read_obj3d(&r, tab, &im->base);
            im->format = rd_u8(&r);
            im->is_mutable = rd_u8(&r) ? 1 : 0;
            im->w = (u16)rd_u32(&r);
            im->h = (u16)rd_u32(&r);
            u32 npix = (u32)im->w * (u32)im->h;
            if (!im->is_mutable && npix > 0 && im->w <= 1024 && im->h <= 1024) {
                u32 pal_len = rd_u32(&r);
                const u8 *pal = r.p + r.pos;
                rd_skip(&r, pal_len);
                u32 pix_len = rd_u32(&r);
                const u8 *src = r.p + r.pos;
                rd_skip(&r, pix_len);
                im->pixels = (u8 *)pal_alloc(npix * 4u);
                if (im->pixels) {
                    u32 bpp = (im->format == M3G_IMG_RGBA) ? 4u : (im->format == M3G_IMG_RGB) ? 3u :
                              (im->format == M3G_IMG_LUMINANCE_ALPHA) ? 2u : 1u;
                    for (u32 i = 0; i < npix; i++) {
                        const u8 *s = pal_len > 0 ? (pal + (u32)src[i < pix_len ? i : 0] * bpp) : (src + i * bpp);
                        u8 *d = im->pixels + i * 4u;
                        if (im->format == M3G_IMG_RGBA) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3]; }
                        else if (im->format == M3G_IMG_RGB) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255; }
                        else if (im->format == M3G_IMG_LUMINANCE_ALPHA) { d[0] = d[1] = d[2] = s[0]; d[3] = s[1]; }
                        else if (im->format == M3G_IMG_ALPHA) { d[0] = d[1] = d[2] = 255; d[3] = s[0]; }
                        else { d[0] = d[1] = d[2] = s[0]; d[3] = 255; }
                    }
                }
            }
            return ref;
        }
        case 11: { /* TriangleStripArray */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/TriangleStripArray", M3G_INDEXBUFFER, sizeof(M3gIndexBuffer));
            M3gIndexBuffer *ib = (M3gIndexBuffer *)m3g_get(vm, ref, M3G_INDEXBUFFER);
            if (!ib) return 0;
            m3g_init_obj3d(&ib->base, M3G_INDEXBUFFER);
            read_obj3d(&r, tab, &ib->base);
            u8 enc = rd_u8(&r);
            if (enc == 0) ib->first_index = (s32)rd_u32(&r);
            else if (enc == 1) ib->first_index = rd_u8(&r);
            else if (enc == 2) ib->first_index = rd_u16(&r);
            else {
                u32 nidx = rd_u32(&r);
                ib->raw_idx_cnt = nidx;
                ib->raw_idx = (s32 *)pal_alloc(nidx * sizeof(s32));
                for (u32 i = 0; i < nidx; i++) {
                    s32 v = (enc == 128) ? (s32)rd_u32(&r) : (enc == 129) ? (s32)rd_u8(&r) : (s32)rd_u16(&r);
                    if (ib->raw_idx) ib->raw_idx[i] = v;
                }
            }
            u32 nst = rd_u32(&r);
            ib->strip_cnt = nst;
            ib->strip_lens = (s32 *)pal_alloc(nst * sizeof(s32));
            for (u32 i = 0; i < nst; i++) {
                s32 v = (s32)rd_u32(&r);
                if (ib->strip_lens) ib->strip_lens[i] = v;
            }
            m3g_ib_build_tris(ib);
            return ref;
        }
        case 12: { /* Light */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/Light", M3G_LIGHT, sizeof(M3gLight));
            M3gLight *L = (M3gLight *)m3g_get(vm, ref, M3G_LIGHT);
            if (!L) return 0;
            m3g_init_node(&L->node, M3G_LIGHT);
            read_node(&r, tab, &L->node);
            L->atten_const = rd_f32(&r); L->atten_lin = rd_f32(&r); L->atten_quad = rd_f32(&r);
            L->color = rd_rgb(&r);
            L->mode = rd_u8(&r);
            L->intensity = rd_f32(&r);
            L->spot_angle = rd_f32(&r);
            L->spot_exp = rd_f32(&r);
            return ref;
        }
        case 13: { /* Material */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/Material", M3G_MATERIAL, sizeof(M3gMaterial));
            M3gMaterial *m = (M3gMaterial *)m3g_get(vm, ref, M3G_MATERIAL);
            if (!m) return 0;
            m3g_init_obj3d(&m->base, M3G_MATERIAL);
            read_obj3d(&r, tab, &m->base);
            m->ambient = rd_rgb(&r);
            m->diffuse = rd_rgba(&r);
            m->emissive = rd_rgb(&r);
            m->specular = rd_rgb(&r);
            m->shininess = rd_f32(&r);
            m->vertex_color_track = rd_u8(&r) ? 1 : 0;
            return ref;
        }
        case 14: { /* Mesh */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/Mesh", M3G_MESH, sizeof(M3gMesh));
            M3gMesh *m = (M3gMesh *)m3g_get(vm, ref, M3G_MESH);
            if (!m) return 0;
            m3g_init_node(&m->node, M3G_MESH);
            read_mesh(&r, tab, m);
            return ref;
        }
        case 16: { /* SkinnedMesh */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/SkinnedMesh", M3G_SKINNEDMESH, sizeof(M3gSkinnedMesh));
            M3gSkinnedMesh *sk = (M3gSkinnedMesh *)m3g_get(vm, ref, M3G_SKINNEDMESH);
            if (!sk) return 0;
            m3g_init_node(&sk->mesh.node, M3G_SKINNEDMESH);
            read_mesh(&r, tab, &sk->mesh);
            sk->skeleton = otab_get(tab, rd_u32(&r));
            u32 nb = rd_u32(&r);
            if (nb > 0) {
                sk->bones = (M3gBoneLink *)jr_zalloc(nb * sizeof(M3gBoneLink));
                sk->bone_cap = (u16)nb;
                for (u32 i = 0; i < nb; i++) {
                    jref br = otab_get(tab, rd_u32(&r));
                    s32 fv = rd_s32(&r), nv = rd_s32(&r), wt = rd_s32(&r);
                    if (sk->bones && br) {
                        M3gBoneLink *bl = &sk->bones[sk->bone_cnt++];
                        bl->bone = br; bl->first_v = fv; bl->num_v = nv; bl->weight = wt;
                        M3gMat4 b2r;
                        if (m3g_node_get_transform_to(vm, br, sk->skeleton, &b2r) && m3g_mat_invert(&bl->bind_inv, &b2r))
                            bl->has_bind = 1;
                        else m3g_mat_ident(&bl->bind_inv);
                    }
                }
            }
            return ref;
        }
        case 17: { /* Texture2D */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/Texture2D", M3G_TEXTURE2D, sizeof(M3gTexture2D));
            M3gTexture2D *t = (M3gTexture2D *)m3g_get(vm, ref, M3G_TEXTURE2D);
            if (!t) return 0;
            m3g_init_tr(&t->tr, M3G_TEXTURE2D);
            read_tr(&r, tab, &t->tr);
            t->img = otab_get(tab, rd_u32(&r));
            t->blend_color = rd_rgb(&r);
            t->blending = rd_u8(&r);
            t->wrap_s = rd_u8(&r);
            t->wrap_t = rd_u8(&r);
            t->level_filter = rd_u8(&r);
            t->img_filter = rd_u8(&r);
            return ref;
        }
        case 19: { /* KeyframeSequence */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/KeyframeSequence", M3G_KEYFRAMESEQ, sizeof(M3gKeyframeSeq));
            M3gKeyframeSeq *ks = (M3gKeyframeSeq *)m3g_get(vm, ref, M3G_KEYFRAMESEQ);
            if (!ks) return 0;
            m3g_init_obj3d(&ks->base, M3G_KEYFRAMESEQ);
            read_obj3d(&r, tab, &ks->base);
            ks->interp = rd_u8(&r);
            ks->repeat = rd_u8(&r);
            u8 enc = rd_u8(&r);
            ks->duration = rd_s32(&r);
            ks->valid_first = rd_s32(&r);
            ks->valid_last = rd_s32(&r);
            ks->num_comps = (u8)rd_u32(&r);
            ks->num_kf = (u16)rd_u32(&r);
            if (ks->num_kf > 0 && ks->num_comps > 0 && ks->num_comps <= 8) {
                ks->times = (s32 *)jr_zalloc(ks->num_kf * sizeof(s32));
                ks->values = (float *)jr_zalloc((u32)ks->num_kf * ks->num_comps * sizeof(float));
                if (enc == 0) {
                    for (u16 i = 0; i < ks->num_kf; i++) {
                        s32 tm = rd_s32(&r);
                        if (ks->times) ks->times[i] = tm;
                        for (u8 c = 0; c < ks->num_comps; c++) {
                            float v = rd_f32(&r);
                            if (ks->values) ks->values[i * ks->num_comps + c] = v;
                        }
                    }
                } else {
                    float bias[8], scale[8];
                    for (u8 c = 0; c < ks->num_comps; c++) bias[c] = rd_f32(&r);
                    for (u8 c = 0; c < ks->num_comps; c++) scale[c] = rd_f32(&r);
                    float denom = (enc == 1) ? 255.0f : 65535.0f;
                    for (u16 i = 0; i < ks->num_kf; i++) {
                        s32 tm = rd_s32(&r);
                        if (ks->times) ks->times[i] = tm;
                        for (u8 c = 0; c < ks->num_comps; c++) {
                            float q = (enc == 1) ? (float)rd_u8(&r) : (float)rd_u16(&r);
                            if (ks->values) ks->values[i * ks->num_comps + c] = bias[c] + (q / denom) * scale[c];
                        }
                    }
                }
            }
            return ref;
        }
        case 20: { /* VertexArray */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/VertexArray", M3G_VERTEXARRAY, sizeof(M3gVertexArray));
            M3gVertexArray *va = (M3gVertexArray *)m3g_get(vm, ref, M3G_VERTEXARRAY);
            if (!va) return 0;
            m3g_init_obj3d(&va->base, M3G_VERTEXARRAY);
            read_obj3d(&r, tab, &va->base);
            va->comp_size = rd_u8(&r);
            va->num_comps = rd_u8(&r);
            u8 enc = rd_u8(&r);
            va->num_verts = rd_u16(&r);
            u32 total = (u32)va->num_verts * va->num_comps;
            if (total > 0 && (va->comp_size == 1 || va->comp_size == 2)) {
                va->data = pal_alloc(total * va->comp_size);
                if (va->data) {
                    if (va->comp_size == 1) {
                        s8 *d = (s8 *)va->data;
                        s32 acc[4]; jr_mset(acc, 0, sizeof(acc));
                        for (u16 i = 0; i < va->num_verts; i++)
                            for (u8 c = 0; c < va->num_comps; c++) {
                                s8 v = (s8)rd_u8(&r);
                                if (enc == 1) { acc[c] += v; d[i * va->num_comps + c] = (s8)acc[c]; }
                                else d[i * va->num_comps + c] = v;
                            }
                    } else {
                        s16 *d = (s16 *)va->data;
                        s32 acc[4]; jr_mset(acc, 0, sizeof(acc));
                        for (u16 i = 0; i < va->num_verts; i++)
                            for (u8 c = 0; c < va->num_comps; c++) {
                                s16 v = (s16)rd_u16(&r);
                                if (enc == 1) { acc[c] += v; d[i * va->num_comps + c] = (s16)acc[c]; }
                                else d[i * va->num_comps + c] = v;
                            }
                    }
                }
            }
            return ref;
        }
        case 21: { /* VertexBuffer */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/VertexBuffer", M3G_VERTEXBUFFER, sizeof(M3gVertexBuffer));
            M3gVertexBuffer *vb = (M3gVertexBuffer *)m3g_get(vm, ref, M3G_VERTEXBUFFER);
            if (!vb) return 0;
            m3g_init_obj3d(&vb->base, M3G_VERTEXBUFFER);
            read_obj3d(&r, tab, &vb->base);
            vb->default_color = rd_rgba(&r);
            vb->positions = otab_get(tab, rd_u32(&r));
            vb->pos_bias[0] = rd_f32(&r); vb->pos_bias[1] = rd_f32(&r); vb->pos_bias[2] = rd_f32(&r);
            vb->pos_scale = rd_f32(&r);
            vb->normals = otab_get(tab, rd_u32(&r));
            vb->colors = otab_get(tab, rd_u32(&r));
            u32 nt = rd_u32(&r);
            for (u32 i = 0; i < nt; i++) {
                jref tc = otab_get(tab, rd_u32(&r));
                float b0 = rd_f32(&r), b1 = rd_f32(&r), b2 = rd_f32(&r), sc = rd_f32(&r);
                if (i < M3G_MAX_TEX_UNITS) {
                    vb->texcoords[i] = tc; vb->tex_scale[i] = sc;
                    vb->tex_bias[i][0] = b0; vb->tex_bias[i][1] = b1; vb->tex_bias[i][2] = b2;
                }
            }
            return ref;
        }
        case 22: { /* World */
            jref ref = m3g_new_obj(vm, "javax/microedition/m3g/World", M3G_WORLD, sizeof(M3gWorld));
            M3gWorld *w = (M3gWorld *)m3g_get(vm, ref, M3G_WORLD);
            if (!w) return 0;
            m3g_init_node(&w->grp.node, M3G_WORLD);
            read_group(vm, &r, tab, ref, &w->grp);
            w->active_cam = otab_get(tab, rd_u32(&r));
            w->bg = otab_get(tab, rd_u32(&r));
            return ref;
        }
        default:
            return 0;
    }
}

jref m3g_load_bytes(Jvm *vm, const u8 *data, u32 len)
{
    if (!data || len < 12) return 0;

    /* PNG fallback: JSR-184 Loader.load() can also load PNG images as Image2D[1] */
    if (data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G') {
        JImage tmp;
        if (!png_decode(data, len, &tmp)) return 0;
        jref iref = m3g_new_obj(vm, "javax/microedition/m3g/Image2D", M3G_IMAGE2D, sizeof(M3gImage2D));
        M3gImage2D *im = (M3gImage2D *)m3g_get(vm, iref, M3G_IMAGE2D);
        if (!im) { pal_free(tmp.pix); pal_free(tmp.alpha); return 0; }
        m3g_init_obj3d(&im->base, M3G_IMAGE2D);
        im->w = tmp.w; im->h = tmp.h;
        im->format = tmp.has_alpha ? M3G_IMG_RGBA : M3G_IMG_RGB;
        u32 npix = (u32)tmp.w * (u32)tmp.h;
        im->pixels = (u8 *)pal_alloc(npix * 4u);
        if (im->pixels) {
            for (u32 i = 0; i < npix; i++) {
                u16 c = tmp.pix[i];
                u32 rr = (c >> 11) & 31u, gg = (c >> 5) & 63u, bb = c & 31u;
                im->pixels[i * 4 + 0] = (u8)((rr << 3) | (rr >> 2));
                im->pixels[i * 4 + 1] = (u8)((gg << 2) | (gg >> 4));
                im->pixels[i * 4 + 2] = (u8)((bb << 3) | (bb >> 2));
                im->pixels[i * 4 + 3] = tmp.alpha ? tmp.alpha[i] : 255u;
            }
        }
        pal_free(tmp.pix); pal_free(tmp.alpha);
        tmp_push(vm, iref);
        jref arr = arr_new(vm, T_REF, 1, cls_find_z(vm, "javax/microedition/m3g/Object3D"), 1);
        tmp_pop(vm, 1);
        s32 *ad = (s32 *)arr_data(vm, arr, 0, 0);
        if (ad) ad[0] = iref;
        return arr;
    }

    if (jr_mcmp(data, M3G_SIG, 12) != 0) return 0;

    ObjTab tab = { 0, 0, 0 };
    M3gRd r = { data, 12, len };
    while (r.pos + 9 <= r.len) {
        u8 comp = rd_u8(&r);
        u32 total_sec_len = rd_u32(&r);
        u32 uncomp_len = rd_u32(&r);
        if (total_sec_len < 13 || r.pos - 9 + total_sec_len > r.len) break;
        u32 payload_len = total_sec_len - 13u; /* minus 9-byte hdr + 4-byte adler32 */
        const u8 *sec_ptr = r.p + r.pos;
        u8 *dec_buf = 0;
        const u8 *obj_data = sec_ptr;
        u32 obj_len = payload_len;

        if (comp == 1 && payload_len > 2 && uncomp_len > 0 && uncomp_len <= 2u * 1024u * 1024u) {
            dec_buf = (u8 *)pal_alloc(uncomp_len);
            if (dec_buf) {
                /* Skip 2-byte zlib header (0x78 ...) and inflate raw deflate stream */
                ZBuf zb = { sec_ptr + 2, 0, payload_len - 2 };
                u32 got = 0;
                if (jr_inflate(zbuf_refill, &zb, dec_buf, uncomp_len, &got) || got == uncomp_len) {
                    obj_data = dec_buf;
                    obj_len = got ? got : uncomp_len;
                }
            }
        }

        M3gRd sr = { obj_data, 0, obj_len };
        while (sr.pos + 5 <= sr.len) {
            u8 otype = rd_u8(&sr);
            u32 olen = rd_u32(&sr);
            if (sr.pos + olen > sr.len) break;
            jref o = parse_object(vm, &tab, otype, sr.p + sr.pos, olen);
            otab_push(&tab, o);
            sr.pos += olen;
        }
        pal_free(dec_buf);
        r.pos += payload_len + 4u; /* +4 checksum */
    }

    /* Return all root objects (prefer World, else all non-null top-level nodes/objects) */
    u32 nroots = 0;
    for (u32 i = 0; i < tab.cnt; i++) {
        jref o = tab.objs[i];
        if (!o) continue;
        M3gNode *nd = m3g_get_node(vm, o);
        if (nd && nd->parent) continue;
        nroots++;
    }
    jref arr = arr_new(vm, T_REF, nroots, cls_find_z(vm, "javax/microedition/m3g/Object3D"), 1);
    s32 *ad = (s32 *)arr_data(vm, arr, 0, 0);
    if (ad) {
        u32 k = 0;
        for (u32 i = 0; i < tab.cnt && k < nroots; i++) {
            jref o = tab.objs[i];
            if (!o) continue;
            M3gNode *nd = m3g_get_node(vm, o);
            if (nd && nd->parent) continue;
            ad[k++] = o;
        }
    }
    pal_free(tab.objs);
    return arr;
}
