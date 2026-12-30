/* JSR-184 (M3G 1.1) Native Methods, Object Lifecycle & GC Integration. */
#include "jvm_m3g.h"
#include "jvm_nat.h"

typedef union { s32 i; float f; } M3gFU;
static inline float s2f(s32 v) { M3gFU u; u.i = v; return u.f; }
static inline s32   f2s(float f) { M3gFU u; u.f = f; return u.i; }

/* ---------------- Allocation, Casting & GC ---------------- */
jref m3g_new_obj(Jvm *vm, const char *cls_name, u8 type, u32 struct_size)
{
    JClass *c = cls_find_z(vm, cls_name);
    if (!c) return 0;
    jref r = obj_new(vm, c, K_M3G, sizeof(JM3gObj));
    JObject *o = obj_get(vm, r);
    if (!o) return 0;
    void *p = jr_zalloc(struct_size);
    if (!p) return 0;
    JM3gObj *w = (JM3gObj *)ODATA(o);
    w->type = type;
    w->ptr = p;
    heap_note(vm, struct_size);
    return r;
}

static JM3gObj *m3g_wrap(Jvm *vm, jref r)
{
    JObject *o = obj_get(vm, r);
    return (o && o->kind == K_M3G) ? (JM3gObj *)ODATA(o) : 0;
}

static void *m3g_ensure(Jvm *vm, jref r, u8 type, u32 struct_size)
{
    JM3gObj *w = m3g_wrap(vm, r);
    if (!w) return 0;
    if (!w->ptr) {
        w->ptr = jr_zalloc(struct_size);
        w->type = type;
        heap_note(vm, struct_size);
    }
    return w->ptr;
}

void *m3g_get(Jvm *vm, jref r, u8 expected_type)
{
    JM3gObj *w = m3g_wrap(vm, r);
    if (!w || !w->ptr) return 0;
    if (expected_type && w->type != expected_type) return 0;
    return w->ptr;
}

M3gObj3D *m3g_get_obj3d(Jvm *vm, jref r)
{
    JM3gObj *w = m3g_wrap(vm, r);
    if (!w || !w->ptr || w->type < M3G_OBJ3D) return 0;
    return (M3gObj3D *)w->ptr;
}

M3gTransformable *m3g_get_tr(Jvm *vm, jref r)
{
    JM3gObj *w = m3g_wrap(vm, r);
    if (!w || !w->ptr || w->type < M3G_TEXTURE2D) return 0;
    return (M3gTransformable *)w->ptr;
}

M3gNode *m3g_get_node(Jvm *vm, jref r)
{
    JM3gObj *w = m3g_wrap(vm, r);
    if (!w || !w->ptr || w->type < M3G_NODE) return 0;
    return (M3gNode *)w->ptr;
}

M3gGroup *m3g_get_group(Jvm *vm, jref r)
{
    JM3gObj *w = m3g_wrap(vm, r);
    if (!w || !w->ptr || (w->type != M3G_GROUP && w->type != M3G_WORLD)) return 0;
    return (M3gGroup *)w->ptr;
}

M3gMesh *m3g_get_mesh(Jvm *vm, jref r)
{
    JM3gObj *w = m3g_wrap(vm, r);
    if (!w || !w->ptr || (w->type != M3G_MESH && w->type != M3G_SKINNEDMESH && w->type != M3G_MORPHINGMESH)) return 0;
    return (M3gMesh *)w->ptr;
}

void m3g_init_obj3d(M3gObj3D *o, u8 type) { o->type = type; }

void m3g_init_tr(M3gTransformable *t, u8 type)
{
    m3g_init_obj3d(&t->base, type);
    t->sx = t->sy = t->sz = 1.0f;
    t->qw = 1.0f;
    m3g_mat_ident(&t->mat);
}

void m3g_init_node(M3gNode *n, u8 type)
{
    m3g_init_tr(&n->tr, type);
    n->scope = -1;
    n->alpha_factor = 1.0f;
    n->render_enable = 1;
    n->pick_enable = 1;
}

void m3g_group_add(M3gGroup *g, jref child)
{
    if (g->child_cnt == g->child_cap) {
        u16 nc = g->child_cap ? (u16)(g->child_cap * 2u) : 8u;
        jref *n = (jref *)pal_alloc((u32)nc * sizeof(jref));
        if (!n) return;
        if (g->children) { jr_mcpy(n, g->children, (u32)g->child_cnt * sizeof(jref)); pal_free(g->children); }
        g->children = n; g->child_cap = nc;
    }
    g->children[g->child_cnt++] = child;
}

void m3g_obj3d_add_track(M3gObj3D *o, jref track)
{
    if (o->track_cnt == o->track_cap) {
        u16 nc = o->track_cap ? (u16)(o->track_cap * 2u) : 4u;
        jref *n = (jref *)pal_alloc((u32)nc * sizeof(jref));
        if (!n) return;
        if (o->tracks) { jr_mcpy(n, o->tracks, (u32)o->track_cnt * sizeof(jref)); pal_free(o->tracks); }
        o->tracks = n; o->track_cap = nc;
    }
    o->tracks[o->track_cnt++] = track;
}

void m3g_ib_build_tris(M3gIndexBuffer *ib)
{
    pal_free(ib->indices);
    ib->indices = 0; ib->tri_cnt = 0;
    if (!ib->strip_lens || ib->strip_cnt == 0) return;
    u32 total_tris = 0;
    for (u32 s = 0; s < ib->strip_cnt; s++)
        if (ib->strip_lens[s] >= 3) total_tris += (u32)(ib->strip_lens[s] - 2);
    if (!total_tris) return;
    ib->indices = (u16 *)pal_alloc(total_tris * 3u * sizeof(u16));
    if (!ib->indices) return;
    u32 pos = 0, out = 0;
    for (u32 s = 0; s < ib->strip_cnt; s++) {
        s32 slen = ib->strip_lens[s];
        for (s32 k = 0; k + 2 < slen; k++) {
            u32 i0 = pos + (u32)k, i1 = i0 + 1u, i2 = i0 + 2u;
            u16 v0 = ib->raw_idx ? (u16)ib->raw_idx[i0 < ib->raw_idx_cnt ? i0 : 0] : (u16)(ib->first_index + (s32)i0);
            u16 v1 = ib->raw_idx ? (u16)ib->raw_idx[i1 < ib->raw_idx_cnt ? i1 : 0] : (u16)(ib->first_index + (s32)i1);
            u16 v2 = ib->raw_idx ? (u16)ib->raw_idx[i2 < ib->raw_idx_cnt ? i2 : 0] : (u16)(ib->first_index + (s32)i2);
            if (k & 1) { ib->indices[out++] = v0; ib->indices[out++] = v2; ib->indices[out++] = v1; }
            else       { ib->indices[out++] = v0; ib->indices[out++] = v1; ib->indices[out++] = v2; }
        }
        pos += (u32)slen;
    }
    ib->tri_cnt = total_tris;
}

/* GC mark hook */
void m3g_mark_children(Jvm *vm, void (*mark_fn)(Jvm *, void *, s32), void *mc, JObject *o)
{
    JM3gObj *w = (JM3gObj *)ODATA(o);
    if (!w->ptr) return;
    u8 ty = w->type;
    if (ty == M3G_G3D) {
        M3gG3D *g = (M3gG3D *)w->ptr;
        mark_fn(vm, mc, g->target);
        mark_fn(vm, mc, g->cam);
        for (u8 i = 0; i < g->light_cnt; i++) mark_fn(vm, mc, g->lights[i]);
        return;
    }
    if (ty == M3G_RAYINTERSECT) { mark_fn(vm, mc, ((M3gRayIntersect *)w->ptr)->node); return; }
    if (ty < M3G_OBJ3D) return;

    M3gObj3D *o3 = (M3gObj3D *)w->ptr;
    mark_fn(vm, mc, o3->user_obj);
    for (u16 i = 0; i < o3->track_cnt; i++) mark_fn(vm, mc, o3->tracks[i]);

    if (ty >= M3G_NODE) {
        M3gNode *n = (M3gNode *)w->ptr;
        mark_fn(vm, mc, n->parent);
        mark_fn(vm, mc, n->z_ref);
        mark_fn(vm, mc, n->y_ref);
    }
    switch (ty) {
        case M3G_APPEARANCE: {
            M3gAppearance *a = (M3gAppearance *)w->ptr;
            mark_fn(vm, mc, a->pm); mark_fn(vm, mc, a->cm); mark_fn(vm, mc, a->mat); mark_fn(vm, mc, a->fog);
            for (int i = 0; i < M3G_MAX_TEX_UNITS; i++) mark_fn(vm, mc, a->tex[i]);
            break;
        }
        case M3G_BACKGROUND: mark_fn(vm, mc, ((M3gBackground *)w->ptr)->img); break;
        case M3G_TEXTURE2D: mark_fn(vm, mc, ((M3gTexture2D *)w->ptr)->img); break;
        case M3G_VERTEXBUFFER: {
            M3gVertexBuffer *vb = (M3gVertexBuffer *)w->ptr;
            mark_fn(vm, mc, vb->positions); mark_fn(vm, mc, vb->normals); mark_fn(vm, mc, vb->colors);
            for (int i = 0; i < M3G_MAX_TEX_UNITS; i++) mark_fn(vm, mc, vb->texcoords[i]);
            break;
        }
        case M3G_ANIMTRACK: {
            M3gAnimTrack *at = (M3gAnimTrack *)w->ptr;
            mark_fn(vm, mc, at->seq); mark_fn(vm, mc, at->ctrl);
            break;
        }
        case M3G_GROUP:
        case M3G_WORLD: {
            M3gGroup *g = (M3gGroup *)w->ptr;
            for (u16 i = 0; i < g->child_cnt; i++) mark_fn(vm, mc, g->children[i]);
            if (ty == M3G_WORLD) {
                M3gWorld *wd = (M3gWorld *)w->ptr;
                mark_fn(vm, mc, wd->active_cam); mark_fn(vm, mc, wd->bg);
            }
            break;
        }
        case M3G_MESH:
        case M3G_SKINNEDMESH:
        case M3G_MORPHINGMESH: {
            M3gMesh *m = (M3gMesh *)w->ptr;
            mark_fn(vm, mc, m->vb);
            for (u16 i = 0; i < m->submesh_cnt; i++) {
                if (m->ib) mark_fn(vm, mc, m->ib[i]);
                if (m->app) mark_fn(vm, mc, m->app[i]);
            }
            if (ty == M3G_SKINNEDMESH) {
                M3gSkinnedMesh *sk = (M3gSkinnedMesh *)w->ptr;
                mark_fn(vm, mc, sk->skeleton);
                for (u16 i = 0; i < sk->bone_cnt; i++) mark_fn(vm, mc, sk->bones[i].bone);
            } else if (ty == M3G_MORPHINGMESH) {
                M3gMorphingMesh *mm = (M3gMorphingMesh *)w->ptr;
                for (u16 i = 0; i < mm->target_cnt; i++) mark_fn(vm, mc, mm->targets[i]);
            }
            break;
        }
        case M3G_SPRITE3D: {
            M3gSprite3D *sp = (M3gSprite3D *)w->ptr;
            mark_fn(vm, mc, sp->img); mark_fn(vm, mc, sp->app);
            break;
        }
        default: break;
    }
}

void m3g_free_obj(JObject *o)
{
    JM3gObj *w = (JM3gObj *)ODATA(o);
    if (!w->ptr) return;
    u8 ty = w->type;
    if (ty == M3G_G3D) { pal_free(((M3gG3D *)w->ptr)->zbuf); }
    else if (ty >= M3G_OBJ3D) {
        pal_free(((M3gObj3D *)w->ptr)->tracks);
        if (ty == M3G_IMAGE2D) pal_free(((M3gImage2D *)w->ptr)->pixels);
        else if (ty == M3G_VERTEXARRAY) pal_free(((M3gVertexArray *)w->ptr)->data);
        else if (ty == M3G_INDEXBUFFER) {
            M3gIndexBuffer *ib = (M3gIndexBuffer *)w->ptr;
            pal_free(ib->indices); pal_free(ib->raw_idx); pal_free(ib->strip_lens);
        } else if (ty == M3G_GROUP || ty == M3G_WORLD) {
            pal_free(((M3gGroup *)w->ptr)->children);
        } else if (ty == M3G_MESH || ty == M3G_SKINNEDMESH || ty == M3G_MORPHINGMESH) {
            M3gMesh *m = (M3gMesh *)w->ptr;
            pal_free(m->ib); pal_free(m->app);
            if (ty == M3G_SKINNEDMESH) pal_free(((M3gSkinnedMesh *)w->ptr)->bones);
            else if (ty == M3G_MORPHINGMESH) {
                pal_free(((M3gMorphingMesh *)w->ptr)->targets);
                pal_free(((M3gMorphingMesh *)w->ptr)->weights);
            }
        } else if (ty == M3G_KEYFRAMESEQ) {
            M3gKeyframeSeq *ks = (M3gKeyframeSeq *)w->ptr;
            pal_free(ks->times); pal_free(ks->values);
        }
    }
    pal_free(w->ptr);
    w->ptr = 0;
}

/* ==================== Graphics3D ==================== */
NAT(n_m3g_g3d_get)
{
    if (!vm->m3g_g3d) {
        jref r = m3g_new_obj(vm, "javax/microedition/m3g/Graphics3D", M3G_G3D, sizeof(M3gG3D));
        M3gG3D *g = (M3gG3D *)m3g_get(vm, r, M3G_G3D);
        if (g) {
            g->vp_w = JR_SCREEN_W; g->vp_h = JR_SCREEN_H;
            g->depth_near = 0.0f; g->depth_far = 1.0f;
            g->depth_enable = 1;
            m3g_mat_ident(&g->cam_tr);
        }
        vm->m3g_g3d = r;
    }
    a[0] = vm->m3g_g3d;
    return 1;
}
NAT(n_m3g_g3d_bind2)
{
    M3gG3D *g = (M3gG3D *)m3g_get(vm, a[0], M3G_G3D);
    if (!g) return nat_npe(vm, t);
    if (!a[1]) return nat_npe(vm, t);
    g->target = a[1];
    g->depth_enable = 1;
    g->hints = 0;
    JObject *to = obj_get(vm, a[1]);
    if (to && to->kind == K_GFX) {
        JGfx *gx = (JGfx *)ODATA(to);
        JImage *im = gfx_target(vm, gx);
        if (im) { g->vp_x = 0; g->vp_y = 0; g->vp_w = im->w; g->vp_h = im->h; }
    }
    return 0;
}
NAT(n_m3g_g3d_bind4)
{
    M3gG3D *g = (M3gG3D *)m3g_get(vm, a[0], M3G_G3D);
    if (!g || !a[1]) return nat_npe(vm, t);
    g->target = a[1];
    g->depth_enable = a[2] ? 1 : 0;
    g->hints = a[3];
    JObject *to = obj_get(vm, a[1]);
    if (to && to->kind == K_GFX) {
        JGfx *gx = (JGfx *)ODATA(to);
        JImage *im = gfx_target(vm, gx);
        if (im) { g->vp_x = 0; g->vp_y = 0; g->vp_w = im->w; g->vp_h = im->h; }
    }
    return 0;
}
NAT(n_m3g_g3d_release)
{
    M3gG3D *g = (M3gG3D *)m3g_get(vm, a[0], M3G_G3D);
    if (g) g->target = 0;
    return 0;
}
NAT(n_m3g_g3d_setvp)
{
    M3gG3D *g = (M3gG3D *)m3g_get(vm, a[0], M3G_G3D);
    if (g && a[3] > 0 && a[4] > 0) { g->vp_x = a[1]; g->vp_y = a[2]; g->vp_w = a[3]; g->vp_h = a[4]; }
    return 0;
}
NAT(n_m3g_g3d_vpx) { M3gG3D *g = (M3gG3D *)m3g_get(vm, a[0], M3G_G3D); a[0] = g ? g->vp_x : 0; return 1; }
NAT(n_m3g_g3d_vpy) { M3gG3D *g = (M3gG3D *)m3g_get(vm, a[0], M3G_G3D); a[0] = g ? g->vp_y : 0; return 1; }
NAT(n_m3g_g3d_vpw) { M3gG3D *g = (M3gG3D *)m3g_get(vm, a[0], M3G_G3D); a[0] = g ? g->vp_w : 0; return 1; }
NAT(n_m3g_g3d_vph) { M3gG3D *g = (M3gG3D *)m3g_get(vm, a[0], M3G_G3D); a[0] = g ? g->vp_h : 0; return 1; }
NAT(n_m3g_g3d_depthrange)
{
    M3gG3D *g = (M3gG3D *)m3g_get(vm, a[0], M3G_G3D);
    if (g) { g->depth_near = s2f(a[1]); g->depth_far = s2f(a[2]); }
    return 0;
}
NAT(n_m3g_g3d_clear)
{
    M3gG3D *g = (M3gG3D *)m3g_get(vm, a[0], M3G_G3D);
    if (g) m3g_g3d_clear(vm, g, a[1]);
    return 0;
}
NAT(n_m3g_g3d_setcam)
{
    M3gG3D *g = (M3gG3D *)m3g_get(vm, a[0], M3G_G3D);
    if (!g) return 0;
    g->cam = a[1];
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[2], M3G_TRANSFORM);
    if (tr) g->cam_tr = tr->mat; else m3g_mat_ident(&g->cam_tr);
    return 0;
}
NAT(n_m3g_g3d_addlight)
{
    M3gG3D *g = (M3gG3D *)m3g_get(vm, a[0], M3G_G3D);
    if (!g || !a[1]) return nat_npe(vm, t);
    if (g->light_cnt >= M3G_MAX_LIGHTS) { a[0] = M3G_MAX_LIGHTS - 1; return 1; }
    u8 idx = g->light_cnt++;
    g->lights[idx] = a[1];
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[2], M3G_TRANSFORM);
    if (tr) g->light_tr[idx] = tr->mat; else m3g_mat_ident(&g->light_tr[idx]);
    a[0] = idx;
    return 1;
}
NAT(n_m3g_g3d_resetlights)
{
    M3gG3D *g = (M3gG3D *)m3g_get(vm, a[0], M3G_G3D);
    if (g) g->light_cnt = 0;
    return 0;
}
NAT(n_m3g_g3d_render_w)
{
    M3gG3D *g = (M3gG3D *)m3g_get(vm, a[0], M3G_G3D);
    if (g && a[1]) m3g_g3d_render_world(vm, g, a[1]);
    return 0;
}
NAT(n_m3g_g3d_render_n)
{
    M3gG3D *g = (M3gG3D *)m3g_get(vm, a[0], M3G_G3D);
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[2], M3G_TRANSFORM);
    if (g && a[1]) m3g_g3d_render_node(vm, g, a[1], tr ? &tr->mat : 0);
    return 0;
}
NAT(n_m3g_g3d_render_vb)
{
    M3gG3D *g = (M3gG3D *)m3g_get(vm, a[0], M3G_G3D);
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[4], M3G_TRANSFORM);
    if (g) m3g_g3d_render_vb(vm, g, a[1], a[2], a[3], tr ? &tr->mat : 0, -1);
    return 0;
}
NAT(n_m3g_g3d_render_vbs)
{
    M3gG3D *g = (M3gG3D *)m3g_get(vm, a[0], M3G_G3D);
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[4], M3G_TRANSFORM);
    if (g) m3g_g3d_render_vb(vm, g, a[1], a[2], a[3], tr ? &tr->mat : 0, a[5]);
    return 0;
}
NAT(n_m3g_g3d_props)
{
    /* Return Hashtable with standard JSR-184 capability properties */
    jref h = obj_new(vm, cls_find_z(vm, "java/util/Hashtable"), K_HASH, sizeof(JHash));
    a[0] = h;
    return 1;
}

/* ==================== Transform ==================== */
NAT(n_m3g_tr_init)
{
    M3gTransform *tr = (M3gTransform *)m3g_ensure(vm, a[0], M3G_TRANSFORM, sizeof(M3gTransform));
    if (tr) m3g_mat_ident(&tr->mat);
    return 0;
}
NAT(n_m3g_tr_init_copy)
{
    M3gTransform *tr = (M3gTransform *)m3g_ensure(vm, a[0], M3G_TRANSFORM, sizeof(M3gTransform));
    M3gTransform *src = (M3gTransform *)m3g_get(vm, a[1], M3G_TRANSFORM);
    if (tr) { if (src) tr->mat = src->mat; else m3g_mat_ident(&tr->mat); }
    return 0;
}
NAT(n_m3g_tr_ident)
{
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[0], M3G_TRANSFORM);
    if (tr) m3g_mat_ident(&tr->mat);
    return 0;
}
NAT(n_m3g_tr_set_arr)
{
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[0], M3G_TRANSFORM);
    u32 n = 0; float *f = (float *)arr_data(vm, a[1], &n, 0);
    if (tr && f && n >= 16) jr_mcpy(tr->mat.m, f, 16 * sizeof(float));
    return 0;
}
NAT(n_m3g_tr_set_tr)
{
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[0], M3G_TRANSFORM);
    M3gTransform *src = (M3gTransform *)m3g_get(vm, a[1], M3G_TRANSFORM);
    if (tr && src) tr->mat = src->mat;
    return 0;
}
NAT(n_m3g_tr_get)
{
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[0], M3G_TRANSFORM);
    u32 n = 0; float *f = (float *)arr_data(vm, a[1], &n, 0);
    if (tr && f && n >= 16) jr_mcpy(f, tr->mat.m, 16 * sizeof(float));
    return 0;
}
NAT(n_m3g_tr_invert)
{
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[0], M3G_TRANSFORM);
    if (tr) m3g_mat_invert(&tr->mat, &tr->mat);
    return 0;
}
NAT(n_m3g_tr_transpose)
{
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[0], M3G_TRANSFORM);
    if (tr) m3g_mat_transpose(&tr->mat, &tr->mat);
    return 0;
}
NAT(n_m3g_tr_postmul)
{
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[0], M3G_TRANSFORM);
    M3gTransform *o = (M3gTransform *)m3g_get(vm, a[1], M3G_TRANSFORM);
    if (tr && o) m3g_mat_mul(&tr->mat, &tr->mat, &o->mat);
    return 0;
}
NAT(n_m3g_tr_postrot)
{
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[0], M3G_TRANSFORM);
    if (tr) m3g_mat_rotate(&tr->mat, s2f(a[1]), s2f(a[2]), s2f(a[3]), s2f(a[4]));
    return 0;
}
NAT(n_m3g_tr_postrotq)
{
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[0], M3G_TRANSFORM);
    if (tr) { M3gMat4 r; m3g_mat_from_quat(&r, s2f(a[1]), s2f(a[2]), s2f(a[3]), s2f(a[4])); m3g_mat_mul(&tr->mat, &tr->mat, &r); }
    return 0;
}
NAT(n_m3g_tr_postscale)
{
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[0], M3G_TRANSFORM);
    if (tr) m3g_mat_scale(&tr->mat, s2f(a[1]), s2f(a[2]), s2f(a[3]));
    return 0;
}
NAT(n_m3g_tr_posttrans)
{
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[0], M3G_TRANSFORM);
    if (tr) m3g_mat_translate(&tr->mat, s2f(a[1]), s2f(a[2]), s2f(a[3]));
    return 0;
}
NAT(n_m3g_tr_transform_f)
{
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[0], M3G_TRANSFORM);
    u32 n = 0; float *v = (float *)arr_data(vm, a[1], &n, 0);
    if (!tr || !v) return 0;
    const float *m = tr->mat.m;
    for (u32 i = 0; i + 3 < n; i += 4) {
        float x = v[i], y = v[i+1], z = v[i+2], w = v[i+3];
        v[i]   = m[0]*x + m[1]*y + m[2]*z  + m[3]*w;
        v[i+1] = m[4]*x + m[5]*y + m[6]*z  + m[7]*w;
        v[i+2] = m[8]*x + m[9]*y + m[10]*z + m[11]*w;
        v[i+3] = m[12]*x + m[13]*y + m[14]*z + m[15]*w;
    }
    return 0;
}

/* ==================== Object3D ==================== */
NAT(n_m3g_o3d_setuid) { M3gObj3D *o = m3g_get_obj3d(vm, a[0]); if (o) o->user_id = a[1]; return 0; }
NAT(n_m3g_o3d_getuid) { M3gObj3D *o = m3g_get_obj3d(vm, a[0]); a[0] = o ? o->user_id : 0; return 1; }
NAT(n_m3g_o3d_setuobj) { M3gObj3D *o = m3g_get_obj3d(vm, a[0]); if (o) o->user_obj = a[1]; return 0; }
NAT(n_m3g_o3d_getuobj) { M3gObj3D *o = m3g_get_obj3d(vm, a[0]); a[0] = o ? o->user_obj : 0; return 1; }
NAT(n_m3g_o3d_animate) { a[0] = m3g_animate_obj(vm, a[0], a[1]); return 1; }
NAT(n_m3g_o3d_addtrack)
{
    M3gObj3D *o = m3g_get_obj3d(vm, a[0]);
    if (o && a[1]) m3g_obj3d_add_track(o, a[1]);
    return 0;
}
NAT(n_m3g_o3d_trackcnt) { M3gObj3D *o = m3g_get_obj3d(vm, a[0]); a[0] = o ? o->track_cnt : 0; return 1; }
NAT(n_m3g_o3d_gettrack)
{
    M3gObj3D *o = m3g_get_obj3d(vm, a[0]);
    a[0] = (o && a[1] >= 0 && (u32)a[1] < o->track_cnt) ? o->tracks[a[1]] : 0;
    return 1;
}
static jref find_uid_rec(Jvm *vm, jref r, s32 uid)
{
    M3gObj3D *o = m3g_get_obj3d(vm, r);
    if (!o) return 0;
    if (o->user_id == uid) return r;
    if (o->type == M3G_GROUP || o->type == M3G_WORLD) {
        M3gGroup *g = (M3gGroup *)o;
        for (u16 i = 0; i < g->child_cnt; i++) {
            jref f = find_uid_rec(vm, g->children[i], uid);
            if (f) return f;
        }
    }
    return 0;
}
NAT(n_m3g_o3d_find) { a[0] = find_uid_rec(vm, a[0], a[1]); return 1; }

/* ==================== Transformable ==================== */
NAT(n_m3g_trb_settrans)
{
    M3gTransformable *tr = m3g_get_tr(vm, a[0]);
    if (tr) { tr->tx = s2f(a[1]); tr->ty = s2f(a[2]); tr->tz = s2f(a[3]); }
    return 0;
}
NAT(n_m3g_trb_trans)
{
    M3gTransformable *tr = m3g_get_tr(vm, a[0]);
    if (tr) { tr->tx += s2f(a[1]); tr->ty += s2f(a[2]); tr->tz += s2f(a[3]); }
    return 0;
}
NAT(n_m3g_trb_gettrans)
{
    M3gTransformable *tr = m3g_get_tr(vm, a[0]);
    u32 n = 0; float *f = (float *)arr_data(vm, a[1], &n, 0);
    if (tr && f && n >= 3) { f[0] = tr->tx; f[1] = tr->ty; f[2] = tr->tz; }
    return 0;
}
NAT(n_m3g_trb_setscale)
{
    M3gTransformable *tr = m3g_get_tr(vm, a[0]);
    if (tr) { tr->sx = s2f(a[1]); tr->sy = s2f(a[2]); tr->sz = s2f(a[3]); }
    return 0;
}
NAT(n_m3g_trb_scale)
{
    M3gTransformable *tr = m3g_get_tr(vm, a[0]);
    if (tr) { tr->sx *= s2f(a[1]); tr->sy *= s2f(a[2]); tr->sz *= s2f(a[3]); }
    return 0;
}
NAT(n_m3g_trb_getscale)
{
    M3gTransformable *tr = m3g_get_tr(vm, a[0]);
    u32 n = 0; float *f = (float *)arr_data(vm, a[1], &n, 0);
    if (tr && f && n >= 3) { f[0] = tr->sx; f[1] = tr->sy; f[2] = tr->sz; }
    return 0;
}
NAT(n_m3g_trb_setorient)
{
    M3gTransformable *tr = m3g_get_tr(vm, a[0]);
    if (tr) { float q[4]; m3g_quat_from_axis(q, s2f(a[1]), s2f(a[2]), s2f(a[3]), s2f(a[4])); tr->qx = q[0]; tr->qy = q[1]; tr->qz = q[2]; tr->qw = q[3]; }
    return 0;
}
NAT(n_m3g_trb_postrot)
{
    M3gTransformable *tr = m3g_get_tr(vm, a[0]);
    if (tr) {
        float cur[4] = { tr->qx, tr->qy, tr->qz, tr->qw }, dq[4], out[4];
        m3g_quat_from_axis(dq, s2f(a[1]), s2f(a[2]), s2f(a[3]), s2f(a[4]));
        m3g_quat_mul(out, cur, dq);
        tr->qx = out[0]; tr->qy = out[1]; tr->qz = out[2]; tr->qw = out[3];
    }
    return 0;
}
NAT(n_m3g_trb_prerot)
{
    M3gTransformable *tr = m3g_get_tr(vm, a[0]);
    if (tr) {
        float cur[4] = { tr->qx, tr->qy, tr->qz, tr->qw }, dq[4], out[4];
        m3g_quat_from_axis(dq, s2f(a[1]), s2f(a[2]), s2f(a[3]), s2f(a[4]));
        m3g_quat_mul(out, dq, cur);
        tr->qx = out[0]; tr->qy = out[1]; tr->qz = out[2]; tr->qw = out[3];
    }
    return 0;
}
NAT(n_m3g_trb_settr)
{
    M3gTransformable *tr = m3g_get_tr(vm, a[0]);
    M3gTransform *src = (M3gTransform *)m3g_get(vm, a[1], M3G_TRANSFORM);
    if (tr) {
        if (src) { tr->mat = src->mat; tr->has_mat = 1; }
        else { m3g_mat_ident(&tr->mat); tr->has_mat = 0; }
    }
    return 0;
}
NAT(n_m3g_trb_getcomp)
{
    M3gTransformable *tr = m3g_get_tr(vm, a[0]);
    M3gTransform *dst = (M3gTransform *)m3g_get(vm, a[1], M3G_TRANSFORM);
    if (tr && dst) m3g_tr_compose(tr, &dst->mat);
    return 0;
}

/* ==================== Node / Group / World ==================== */
NAT(n_m3g_node_setren) { M3gNode *n = m3g_get_node(vm, a[0]); if (n) n->render_enable = a[1] ? 1 : 0; return 0; }
NAT(n_m3g_node_isren)  { M3gNode *n = m3g_get_node(vm, a[0]); a[0] = n ? n->render_enable : 0; return 1; }
NAT(n_m3g_node_setpick) { M3gNode *n = m3g_get_node(vm, a[0]); if (n) n->pick_enable = a[1] ? 1 : 0; return 0; }
NAT(n_m3g_node_ispick)  { M3gNode *n = m3g_get_node(vm, a[0]); a[0] = n ? n->pick_enable : 0; return 1; }
NAT(n_m3g_node_setalpha) { M3gNode *n = m3g_get_node(vm, a[0]); if (n) n->alpha_factor = s2f(a[1]); return 0; }
NAT(n_m3g_node_getalpha) { M3gNode *n = m3g_get_node(vm, a[0]); a[0] = f2s(n ? n->alpha_factor : 1.0f); return 1; }
NAT(n_m3g_node_setscope) { M3gNode *n = m3g_get_node(vm, a[0]); if (n) n->scope = a[1]; return 0; }
NAT(n_m3g_node_getscope) { M3gNode *n = m3g_get_node(vm, a[0]); a[0] = n ? n->scope : -1; return 1; }
NAT(n_m3g_node_parent)   { M3gNode *n = m3g_get_node(vm, a[0]); a[0] = n ? n->parent : 0; return 1; }
NAT(n_m3g_node_gettrto)
{
    M3gTransform *dst = (M3gTransform *)m3g_get(vm, a[2], M3G_TRANSFORM);
    a[0] = (dst && m3g_node_get_transform_to(vm, a[0], a[1], &dst->mat)) ? 1 : 0;
    return 1;
}

NAT(n_m3g_grp_init)
{
    M3gGroup *g = (M3gGroup *)m3g_ensure(vm, a[0], M3G_GROUP, sizeof(M3gGroup));
    if (g) m3g_init_node(&g->node, M3G_GROUP);
    return 0;
}
NAT(n_m3g_grp_add)
{
    M3gGroup *g = m3g_get_group(vm, a[0]);
    M3gNode *cn = m3g_get_node(vm, a[1]);
    if (!g || !cn) return nat_npe(vm, t);
    m3g_group_add(g, a[1]);
    cn->parent = a[0];
    return 0;
}
NAT(n_m3g_grp_rem)
{
    M3gGroup *g = m3g_get_group(vm, a[0]);
    if (!g) return 0;
    for (u16 i = 0; i < g->child_cnt; i++) {
        if (g->children[i] == a[1]) {
            M3gNode *cn = m3g_get_node(vm, a[1]);
            if (cn) cn->parent = 0;
            for (u16 j = i + 1; j < g->child_cnt; j++) g->children[j - 1] = g->children[j];
            g->child_cnt--;
            break;
        }
    }
    return 0;
}
NAT(n_m3g_grp_cnt) { M3gGroup *g = m3g_get_group(vm, a[0]); a[0] = g ? g->child_cnt : 0; return 1; }
NAT(n_m3g_grp_get) { M3gGroup *g = m3g_get_group(vm, a[0]); a[0] = (g && a[1] >= 0 && (u32)a[1] < g->child_cnt) ? g->children[a[1]] : 0; return 1; }

NAT(n_m3g_world_init)
{
    M3gWorld *w = (M3gWorld *)m3g_ensure(vm, a[0], M3G_WORLD, sizeof(M3gWorld));
    if (w) m3g_init_node(&w->grp.node, M3G_WORLD);
    return 0;
}
NAT(n_m3g_world_setcam) { M3gWorld *w = (M3gWorld *)m3g_get(vm, a[0], M3G_WORLD); if (w) w->active_cam = a[1]; return 0; }
NAT(n_m3g_world_getcam) { M3gWorld *w = (M3gWorld *)m3g_get(vm, a[0], M3G_WORLD); a[0] = w ? w->active_cam : 0; return 1; }
NAT(n_m3g_world_setbg)  { M3gWorld *w = (M3gWorld *)m3g_get(vm, a[0], M3G_WORLD); if (w) w->bg = a[1]; return 0; }
NAT(n_m3g_world_getbg)  { M3gWorld *w = (M3gWorld *)m3g_get(vm, a[0], M3G_WORLD); a[0] = w ? w->bg : 0; return 1; }

/* ==================== Camera ==================== */
NAT(n_m3g_cam_init)
{
    M3gCamera *c = (M3gCamera *)m3g_ensure(vm, a[0], M3G_CAMERA, sizeof(M3gCamera));
    if (c) { m3g_init_node(&c->node, M3G_CAMERA); c->proj_type = M3G_CAM_GENERIC; m3g_mat_ident(&c->proj); }
    return 0;
}
NAT(n_m3g_cam_persp)
{
    M3gCamera *c = (M3gCamera *)m3g_get(vm, a[0], M3G_CAMERA);
    if (c) { c->proj_type = M3G_CAM_PERSPECTIVE; c->fovy = s2f(a[1]); c->aspect = s2f(a[2]); c->near_d = s2f(a[3]); c->far_d = s2f(a[4]); m3g_cam_update_proj(c); }
    return 0;
}
NAT(n_m3g_cam_parallel)
{
    M3gCamera *c = (M3gCamera *)m3g_get(vm, a[0], M3G_CAMERA);
    if (c) { c->proj_type = M3G_CAM_PARALLEL; c->fovy = s2f(a[1]); c->aspect = s2f(a[2]); c->near_d = s2f(a[3]); c->far_d = s2f(a[4]); m3g_cam_update_proj(c); }
    return 0;
}
NAT(n_m3g_cam_generic)
{
    M3gCamera *c = (M3gCamera *)m3g_get(vm, a[0], M3G_CAMERA);
    M3gTransform *tr = (M3gTransform *)m3g_get(vm, a[1], M3G_TRANSFORM);
    if (c && tr) { c->proj_type = M3G_CAM_GENERIC; c->proj = tr->mat; }
    return 0;
}
NAT(n_m3g_cam_getproj_tr)
{
    M3gCamera *c = (M3gCamera *)m3g_get(vm, a[0], M3G_CAMERA);
    M3gTransform *dst = (M3gTransform *)m3g_get(vm, a[1], M3G_TRANSFORM);
    if (c && dst) dst->mat = c->proj;
    a[0] = c ? c->proj_type : M3G_CAM_GENERIC;
    return 1;
}

/* ==================== Light ==================== */
NAT(n_m3g_light_init)
{
    M3gLight *L = (M3gLight *)m3g_ensure(vm, a[0], M3G_LIGHT, sizeof(M3gLight));
    if (L) {
        m3g_init_node(&L->node, M3G_LIGHT);
        L->mode = M3G_LIGHT_DIRECTIONAL; L->color = 0xFFFFFFu; L->intensity = 1.0f;
        L->atten_const = 1.0f; L->spot_angle = 45.0f;
    }
    return 0;
}
NAT(n_m3g_light_setmode)  { M3gLight *L = (M3gLight *)m3g_get(vm, a[0], M3G_LIGHT); if (L) L->mode = (u16)a[1]; return 0; }
NAT(n_m3g_light_getmode)  { M3gLight *L = (M3gLight *)m3g_get(vm, a[0], M3G_LIGHT); a[0] = L ? L->mode : M3G_LIGHT_DIRECTIONAL; return 1; }
NAT(n_m3g_light_setcol)   { M3gLight *L = (M3gLight *)m3g_get(vm, a[0], M3G_LIGHT); if (L) L->color = (u32)a[1] & 0xFFFFFFu; return 0; }
NAT(n_m3g_light_getcol)   { M3gLight *L = (M3gLight *)m3g_get(vm, a[0], M3G_LIGHT); a[0] = L ? (s32)L->color : 0; return 1; }
NAT(n_m3g_light_setint)   { M3gLight *L = (M3gLight *)m3g_get(vm, a[0], M3G_LIGHT); if (L) L->intensity = s2f(a[1]); return 0; }
NAT(n_m3g_light_getint)   { M3gLight *L = (M3gLight *)m3g_get(vm, a[0], M3G_LIGHT); a[0] = f2s(L ? L->intensity : 1.0f); return 1; }
NAT(n_m3g_light_setatt)   { M3gLight *L = (M3gLight *)m3g_get(vm, a[0], M3G_LIGHT); if (L) { L->atten_const = s2f(a[1]); L->atten_lin = s2f(a[2]); L->atten_quad = s2f(a[3]); } return 0; }
NAT(n_m3g_light_setspot)  { M3gLight *L = (M3gLight *)m3g_get(vm, a[0], M3G_LIGHT); if (L) L->spot_angle = s2f(a[1]); return 0; }
NAT(n_m3g_light_setexp)   { M3gLight *L = (M3gLight *)m3g_get(vm, a[0], M3G_LIGHT); if (L) L->spot_exp = s2f(a[1]); return 0; }

/* ==================== VertexArray / VertexBuffer / TriangleStripArray ==================== */
NAT(n_m3g_va_init)
{
    M3gVertexArray *va = (M3gVertexArray *)m3g_ensure(vm, a[0], M3G_VERTEXARRAY, sizeof(M3gVertexArray));
    if (!va) return 0;
    m3g_init_obj3d(&va->base, M3G_VERTEXARRAY);
    va->num_verts = (u16)a[1]; va->num_comps = (u8)a[2]; va->comp_size = (u8)a[3];
    u32 bytes = (u32)va->num_verts * va->num_comps * va->comp_size;
    if (bytes > 0) { va->data = jr_zalloc(bytes); heap_note(vm, bytes); }
    return 0;
}
NAT(n_m3g_va_set_b)
{
    M3gVertexArray *va = (M3gVertexArray *)m3g_get(vm, a[0], M3G_VERTEXARRAY);
    u32 n = 0; s8 *src = (s8 *)arr_data(vm, a[3], &n, 0);
    if (!va || !va->data || !src || va->comp_size != 1) return 0;
    u32 fv = (u32)a[1], cnt = (u32)a[2] * va->num_comps;
    if (fv + (u32)a[2] > va->num_verts || cnt > n) return 0;
    jr_mcpy((s8 *)va->data + fv * va->num_comps, src, cnt);
    return 0;
}
NAT(n_m3g_va_set_s)
{
    M3gVertexArray *va = (M3gVertexArray *)m3g_get(vm, a[0], M3G_VERTEXARRAY);
    u32 n = 0; s16 *src = (s16 *)arr_data(vm, a[3], &n, 0);
    if (!va || !va->data || !src || va->comp_size != 2) return 0;
    u32 fv = (u32)a[1], cnt = (u32)a[2] * va->num_comps;
    if (fv + (u32)a[2] > va->num_verts || cnt > n) return 0;
    jr_mcpy((s16 *)va->data + fv * va->num_comps, src, cnt * 2u);
    return 0;
}
NAT(n_m3g_va_vcnt) { M3gVertexArray *va = (M3gVertexArray *)m3g_get(vm, a[0], M3G_VERTEXARRAY); a[0] = va ? va->num_verts : 0; return 1; }

NAT(n_m3g_vb_init)
{
    M3gVertexBuffer *vb = (M3gVertexBuffer *)m3g_ensure(vm, a[0], M3G_VERTEXBUFFER, sizeof(M3gVertexBuffer));
    if (vb) { m3g_init_obj3d(&vb->base, M3G_VERTEXBUFFER); vb->pos_scale = 1.0f; vb->default_color = 0xFFFFFFFFu; }
    return 0;
}
NAT(n_m3g_vb_setpos)
{
    M3gVertexBuffer *vb = (M3gVertexBuffer *)m3g_get(vm, a[0], M3G_VERTEXBUFFER);
    if (!vb) return 0;
    vb->positions = a[1]; vb->pos_scale = s2f(a[2]);
    u32 n = 0; float *b = (float *)arr_data(vm, a[3], &n, 0);
    if (b && n >= 3) { vb->pos_bias[0] = b[0]; vb->pos_bias[1] = b[1]; vb->pos_bias[2] = b[2]; }
    else { vb->pos_bias[0] = vb->pos_bias[1] = vb->pos_bias[2] = 0.0f; }
    return 0;
}
NAT(n_m3g_vb_setnorm) { M3gVertexBuffer *vb = (M3gVertexBuffer *)m3g_get(vm, a[0], M3G_VERTEXBUFFER); if (vb) vb->normals = a[1]; return 0; }
NAT(n_m3g_vb_setcol)  { M3gVertexBuffer *vb = (M3gVertexBuffer *)m3g_get(vm, a[0], M3G_VERTEXBUFFER); if (vb) vb->colors = a[1]; return 0; }
NAT(n_m3g_vb_setdefc) { M3gVertexBuffer *vb = (M3gVertexBuffer *)m3g_get(vm, a[0], M3G_VERTEXBUFFER); if (vb) vb->default_color = (u32)a[1]; return 0; }
NAT(n_m3g_vb_settex)
{
    M3gVertexBuffer *vb = (M3gVertexBuffer *)m3g_get(vm, a[0], M3G_VERTEXBUFFER);
    if (!vb || a[1] < 0 || a[1] >= M3G_MAX_TEX_UNITS) return 0;
    int idx = a[1];
    vb->texcoords[idx] = a[2]; vb->tex_scale[idx] = s2f(a[3]);
    u32 n = 0; float *b = (float *)arr_data(vm, a[4], &n, 0);
    if (b && n >= 2) { vb->tex_bias[idx][0] = b[0]; vb->tex_bias[idx][1] = b[1]; vb->tex_bias[idx][2] = n >= 3 ? b[2] : 0.0f; }
    else { vb->tex_bias[idx][0] = vb->tex_bias[idx][1] = vb->tex_bias[idx][2] = 0.0f; }
    return 0;
}
NAT(n_m3g_vb_vcnt)
{
    M3gVertexBuffer *vb = (M3gVertexBuffer *)m3g_get(vm, a[0], M3G_VERTEXBUFFER);
    M3gVertexArray *va = (vb && vb->positions) ? (M3gVertexArray *)m3g_get(vm, vb->positions, M3G_VERTEXARRAY) : 0;
    a[0] = va ? va->num_verts : 0;
    return 1;
}

NAT(n_m3g_tsa_init_exp)
{
    M3gIndexBuffer *ib = (M3gIndexBuffer *)m3g_ensure(vm, a[0], M3G_INDEXBUFFER, sizeof(M3gIndexBuffer));
    if (!ib) return 0;
    m3g_init_obj3d(&ib->base, M3G_INDEXBUFFER);
    u32 ni = 0, ns = 0;
    s32 *idx = (s32 *)arr_data(vm, a[1], &ni, 0);
    s32 *sl = (s32 *)arr_data(vm, a[2], &ns, 0);
    if (!idx || !sl) return nat_npe(vm, t);
    ib->raw_idx_cnt = ni;
    ib->raw_idx = (s32 *)pal_alloc(ni * sizeof(s32));
    if (ib->raw_idx) jr_mcpy(ib->raw_idx, idx, ni * sizeof(s32));
    ib->strip_cnt = ns;
    ib->strip_lens = (s32 *)pal_alloc(ns * sizeof(s32));
    if (ib->strip_lens) jr_mcpy(ib->strip_lens, sl, ns * sizeof(s32));
    m3g_ib_build_tris(ib);
    return 0;
}
NAT(n_m3g_tsa_init_imp)
{
    M3gIndexBuffer *ib = (M3gIndexBuffer *)m3g_ensure(vm, a[0], M3G_INDEXBUFFER, sizeof(M3gIndexBuffer));
    if (!ib) return 0;
    m3g_init_obj3d(&ib->base, M3G_INDEXBUFFER);
    u32 ns = 0; s32 *sl = (s32 *)arr_data(vm, a[2], &ns, 0);
    if (!sl) return nat_npe(vm, t);
    ib->first_index = a[1];
    ib->strip_cnt = ns;
    ib->strip_lens = (s32 *)pal_alloc(ns * sizeof(s32));
    if (ib->strip_lens) jr_mcpy(ib->strip_lens, sl, ns * sizeof(s32));
    m3g_ib_build_tris(ib);
    return 0;
}
NAT(n_m3g_ib_cnt) { M3gIndexBuffer *ib = (M3gIndexBuffer *)m3g_get(vm, a[0], M3G_INDEXBUFFER); a[0] = ib ? (s32)(ib->tri_cnt * 3u) : 0; return 1; }

/* ==================== Appearance / Material / PolygonMode / CompositingMode / Fog / Background ==================== */
NAT(n_m3g_app_init) { M3gAppearance *ap = (M3gAppearance *)m3g_ensure(vm, a[0], M3G_APPEARANCE, sizeof(M3gAppearance)); if (ap) m3g_init_obj3d(&ap->base, M3G_APPEARANCE); return 0; }
NAT(n_m3g_app_setmat) { M3gAppearance *ap = (M3gAppearance *)m3g_get(vm, a[0], M3G_APPEARANCE); if (ap) ap->mat = a[1]; return 0; }
NAT(n_m3g_app_getmat) { M3gAppearance *ap = (M3gAppearance *)m3g_get(vm, a[0], M3G_APPEARANCE); a[0] = ap ? ap->mat : 0; return 1; }
NAT(n_m3g_app_setpm)  { M3gAppearance *ap = (M3gAppearance *)m3g_get(vm, a[0], M3G_APPEARANCE); if (ap) ap->pm = a[1]; return 0; }
NAT(n_m3g_app_getpm)  { M3gAppearance *ap = (M3gAppearance *)m3g_get(vm, a[0], M3G_APPEARANCE); a[0] = ap ? ap->pm : 0; return 1; }
NAT(n_m3g_app_setcm)  { M3gAppearance *ap = (M3gAppearance *)m3g_get(vm, a[0], M3G_APPEARANCE); if (ap) ap->cm = a[1]; return 0; }
NAT(n_m3g_app_getcm)  { M3gAppearance *ap = (M3gAppearance *)m3g_get(vm, a[0], M3G_APPEARANCE); a[0] = ap ? ap->cm : 0; return 1; }
NAT(n_m3g_app_setfog) { M3gAppearance *ap = (M3gAppearance *)m3g_get(vm, a[0], M3G_APPEARANCE); if (ap) ap->fog = a[1]; return 0; }
NAT(n_m3g_app_settex) { M3gAppearance *ap = (M3gAppearance *)m3g_get(vm, a[0], M3G_APPEARANCE); if (ap && a[1] >= 0 && a[1] < M3G_MAX_TEX_UNITS) ap->tex[a[1]] = a[2]; return 0; }
NAT(n_m3g_app_gettex) { M3gAppearance *ap = (M3gAppearance *)m3g_get(vm, a[0], M3G_APPEARANCE); a[0] = (ap && a[1] >= 0 && a[1] < M3G_MAX_TEX_UNITS) ? ap->tex[a[1]] : 0; return 1; }
NAT(n_m3g_app_setlay) { M3gAppearance *ap = (M3gAppearance *)m3g_get(vm, a[0], M3G_APPEARANCE); if (ap) ap->layer = a[1]; return 0; }

NAT(n_m3g_mat_init)
{
    M3gMaterial *m = (M3gMaterial *)m3g_ensure(vm, a[0], M3G_MATERIAL, sizeof(M3gMaterial));
    if (m) { m3g_init_obj3d(&m->base, M3G_MATERIAL); m->ambient = 0x333333u; m->diffuse = 0xFFCCCCCCu; }
    return 0;
}
NAT(n_m3g_mat_setcol)
{
    M3gMaterial *m = (M3gMaterial *)m3g_get(vm, a[0], M3G_MATERIAL);
    if (!m) return 0;
    s32 tgt = a[1]; u32 col = (u32)a[2];
    if (tgt & M3G_MAT_AMBIENT)  m->ambient  = col & 0xFFFFFFu;
    if (tgt & M3G_MAT_DIFFUSE)  m->diffuse  = col;
    if (tgt & M3G_MAT_EMISSIVE) m->emissive = col & 0xFFFFFFu;
    if (tgt & M3G_MAT_SPECULAR) m->specular = col & 0xFFFFFFu;
    return 0;
}
NAT(n_m3g_mat_getcol)
{
    M3gMaterial *m = (M3gMaterial *)m3g_get(vm, a[0], M3G_MATERIAL);
    if (!m) { a[0] = 0; return 1; }
    if (a[1] == M3G_MAT_AMBIENT) a[0] = (s32)m->ambient;
    else if (a[1] == M3G_MAT_DIFFUSE) a[0] = (s32)m->diffuse;
    else if (a[1] == M3G_MAT_EMISSIVE) a[0] = (s32)m->emissive;
    else a[0] = (s32)m->specular;
    return 1;
}
NAT(n_m3g_mat_setshin) { M3gMaterial *m = (M3gMaterial *)m3g_get(vm, a[0], M3G_MATERIAL); if (m) m->shininess = s2f(a[1]); return 0; }
NAT(n_m3g_mat_setvct)  { M3gMaterial *m = (M3gMaterial *)m3g_get(vm, a[0], M3G_MATERIAL); if (m) m->vertex_color_track = a[1] ? 1 : 0; return 0; }

NAT(n_m3g_pm_init)
{
    M3gPolygonMode *pm = (M3gPolygonMode *)m3g_ensure(vm, a[0], M3G_POLYGONMODE, sizeof(M3gPolygonMode));
    if (pm) { m3g_init_obj3d(&pm->base, M3G_POLYGONMODE); pm->culling = M3G_CULL_BACK; pm->winding = M3G_WINDING_CCW; pm->shading = M3G_SHADE_SMOOTH; }
    return 0;
}
NAT(n_m3g_pm_setcull)  { M3gPolygonMode *pm = (M3gPolygonMode *)m3g_get(vm, a[0], M3G_POLYGONMODE); if (pm) pm->culling = (u16)a[1]; return 0; }
NAT(n_m3g_pm_setwind)  { M3gPolygonMode *pm = (M3gPolygonMode *)m3g_get(vm, a[0], M3G_POLYGONMODE); if (pm) pm->winding = (u16)a[1]; return 0; }
NAT(n_m3g_pm_setshade) { M3gPolygonMode *pm = (M3gPolygonMode *)m3g_get(vm, a[0], M3G_POLYGONMODE); if (pm) pm->shading = (u16)a[1]; return 0; }
NAT(n_m3g_pm_set2side) { M3gPolygonMode *pm = (M3gPolygonMode *)m3g_get(vm, a[0], M3G_POLYGONMODE); if (pm) pm->two_sided = a[1] ? 1 : 0; return 0; }
NAT(n_m3g_pm_setpersp) { M3gPolygonMode *pm = (M3gPolygonMode *)m3g_get(vm, a[0], M3G_POLYGONMODE); if (pm) pm->persp_corr = a[1] ? 1 : 0; return 0; }

NAT(n_m3g_cm_init)
{
    M3gCompositingMode *cm = (M3gCompositingMode *)m3g_ensure(vm, a[0], M3G_COMPOSITINGMODE, sizeof(M3gCompositingMode));
    if (cm) { m3g_init_obj3d(&cm->base, M3G_COMPOSITINGMODE); cm->blending = M3G_BLEND_REPLACE; cm->depth_test = cm->depth_write = cm->color_write = cm->alpha_write = 1; }
    return 0;
}
NAT(n_m3g_cm_setblend) { M3gCompositingMode *cm = (M3gCompositingMode *)m3g_get(vm, a[0], M3G_COMPOSITINGMODE); if (cm) cm->blending = (u16)a[1]; return 0; }
NAT(n_m3g_cm_setathr)  { M3gCompositingMode *cm = (M3gCompositingMode *)m3g_get(vm, a[0], M3G_COMPOSITINGMODE); if (cm) cm->alpha_thresh = s2f(a[1]); return 0; }
NAT(n_m3g_cm_setdtest) { M3gCompositingMode *cm = (M3gCompositingMode *)m3g_get(vm, a[0], M3G_COMPOSITINGMODE); if (cm) cm->depth_test = a[1] ? 1 : 0; return 0; }
NAT(n_m3g_cm_setdwr)   { M3gCompositingMode *cm = (M3gCompositingMode *)m3g_get(vm, a[0], M3G_COMPOSITINGMODE); if (cm) cm->depth_write = a[1] ? 1 : 0; return 0; }
NAT(n_m3g_cm_setcwr)   { M3gCompositingMode *cm = (M3gCompositingMode *)m3g_get(vm, a[0], M3G_COMPOSITINGMODE); if (cm) cm->color_write = a[1] ? 1 : 0; return 0; }

NAT(n_m3g_bg_init)
{
    M3gBackground *bg = (M3gBackground *)m3g_ensure(vm, a[0], M3G_BACKGROUND, sizeof(M3gBackground));
    if (bg) { m3g_init_obj3d(&bg->base, M3G_BACKGROUND); bg->color_clear = bg->depth_clear = 1; bg->mode_x = bg->mode_y = M3G_BG_BORDER; }
    return 0;
}
NAT(n_m3g_bg_setcol)  { M3gBackground *bg = (M3gBackground *)m3g_get(vm, a[0], M3G_BACKGROUND); if (bg) bg->color = (u32)a[1]; return 0; }
NAT(n_m3g_bg_getcol)  { M3gBackground *bg = (M3gBackground *)m3g_get(vm, a[0], M3G_BACKGROUND); a[0] = bg ? (s32)bg->color : 0; return 1; }
NAT(n_m3g_bg_setimg)  { M3gBackground *bg = (M3gBackground *)m3g_get(vm, a[0], M3G_BACKGROUND); if (bg) bg->img = a[1]; return 0; }
NAT(n_m3g_bg_setcc)   { M3gBackground *bg = (M3gBackground *)m3g_get(vm, a[0], M3G_BACKGROUND); if (bg) bg->color_clear = a[1] ? 1 : 0; return 0; }
NAT(n_m3g_bg_setdc)   { M3gBackground *bg = (M3gBackground *)m3g_get(vm, a[0], M3G_BACKGROUND); if (bg) bg->depth_clear = a[1] ? 1 : 0; return 0; }

/* ==================== Image2D & Texture2D ==================== */
NAT(n_m3g_img2d_init_obj)
{
    M3gImage2D *im = (M3gImage2D *)m3g_ensure(vm, a[0], M3G_IMAGE2D, sizeof(M3gImage2D));
    if (!im) return 0;
    m3g_init_obj3d(&im->base, M3G_IMAGE2D);
    im->format = (u16)a[1];
    JImage *src = img_of(vm, a[2]);
    if (!src) return nat_npe(vm, t);
    im->w = src->w; im->h = src->h;
    u32 npix = (u32)im->w * (u32)im->h;
    im->pixels = (u8 *)pal_alloc(npix * 4u);
    if (im->pixels) {
        heap_note(vm, npix * 4u);
        for (u32 i = 0; i < npix; i++) {
            u16 c = src->pix[i];
            u32 rr = (c >> 11) & 31u, gg = (c >> 5) & 63u, bb = c & 31u;
            im->pixels[i * 4 + 0] = (u8)((rr << 3) | (rr >> 2));
            im->pixels[i * 4 + 1] = (u8)((gg << 2) | (gg >> 4));
            im->pixels[i * 4 + 2] = (u8)((bb << 3) | (bb >> 2));
            im->pixels[i * 4 + 3] = (im->format == M3G_IMG_RGBA && src->alpha) ? src->alpha[i] : 255u;
        }
    }
    return 0;
}
NAT(n_m3g_img2d_init_wh)
{
    M3gImage2D *im = (M3gImage2D *)m3g_ensure(vm, a[0], M3G_IMAGE2D, sizeof(M3gImage2D));
    if (!im) return 0;
    m3g_init_obj3d(&im->base, M3G_IMAGE2D);
    im->format = (u16)a[1]; im->w = (u16)a[2]; im->h = (u16)a[3]; im->is_mutable = 1;
    u32 npix = (u32)im->w * (u32)im->h;
    if (npix > 0 && im->w <= 1024 && im->h <= 1024) { im->pixels = (u8 *)jr_zalloc(npix * 4u); heap_note(vm, npix * 4u); }
    return 0;
}
NAT(n_m3g_img2d_init_bytes)
{
    M3gImage2D *im = (M3gImage2D *)m3g_ensure(vm, a[0], M3G_IMAGE2D, sizeof(M3gImage2D));
    if (!im) return 0;
    m3g_init_obj3d(&im->base, M3G_IMAGE2D);
    im->format = (u16)a[1]; im->w = (u16)a[2]; im->h = (u16)a[3];
    u32 n = 0; const u8 *src = (const u8 *)arr_data(vm, a[4], &n, 0);
    u32 npix = (u32)im->w * (u32)im->h;
    if (!src || !npix || im->w > 1024 || im->h > 1024) return 0;
    im->pixels = (u8 *)pal_alloc(npix * 4u);
    if (!im->pixels) return 0;
    heap_note(vm, npix * 4u);
    u32 bpp = (im->format == M3G_IMG_RGBA) ? 4u : (im->format == M3G_IMG_RGB) ? 3u : (im->format == M3G_IMG_LUMINANCE_ALPHA) ? 2u : 1u;
    for (u32 i = 0; i < npix && (i + 1) * bpp <= n; i++) {
        const u8 *s = src + i * bpp; u8 *d = im->pixels + i * 4u;
        if (im->format == M3G_IMG_RGBA) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3]; }
        else if (im->format == M3G_IMG_RGB) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255; }
        else if (im->format == M3G_IMG_LUMINANCE_ALPHA) { d[0] = d[1] = d[2] = s[0]; d[3] = s[1]; }
        else if (im->format == M3G_IMG_ALPHA) { d[0] = d[1] = d[2] = 255; d[3] = s[0]; }
        else { d[0] = d[1] = d[2] = s[0]; d[3] = 255; }
    }
    return 0;
}
NAT(n_m3g_img2d_w) { M3gImage2D *im = (M3gImage2D *)m3g_get(vm, a[0], M3G_IMAGE2D); a[0] = im ? im->w : 0; return 1; }
NAT(n_m3g_img2d_h) { M3gImage2D *im = (M3gImage2D *)m3g_get(vm, a[0], M3G_IMAGE2D); a[0] = im ? im->h : 0; return 1; }

NAT(n_m3g_tex_init)
{
    M3gTexture2D *tx = (M3gTexture2D *)m3g_ensure(vm, a[0], M3G_TEXTURE2D, sizeof(M3gTexture2D));
    if (tx) {
        m3g_init_tr(&tx->tr, M3G_TEXTURE2D);
        tx->img = a[1]; tx->wrap_s = tx->wrap_t = M3G_TEX_WRAP_REPEAT;
        tx->blending = M3G_TEX_FUNC_MODULATE; tx->img_filter = M3G_TEX_FILTER_NEAREST; tx->level_filter = M3G_TEX_FILTER_BASE;
    }
    return 0;
}
NAT(n_m3g_tex_setwrap)  { M3gTexture2D *tx = (M3gTexture2D *)m3g_get(vm, a[0], M3G_TEXTURE2D); if (tx) { tx->wrap_s = (u16)a[1]; tx->wrap_t = (u16)a[2]; } return 0; }
NAT(n_m3g_tex_setfilt)  { M3gTexture2D *tx = (M3gTexture2D *)m3g_get(vm, a[0], M3G_TEXTURE2D); if (tx) { tx->level_filter = (u16)a[1]; tx->img_filter = (u16)a[2]; } return 0; }
NAT(n_m3g_tex_setblend) { M3gTexture2D *tx = (M3gTexture2D *)m3g_get(vm, a[0], M3G_TEXTURE2D); if (tx) tx->blending = (u16)a[1]; return 0; }
NAT(n_m3g_tex_setimg)   { M3gTexture2D *tx = (M3gTexture2D *)m3g_get(vm, a[0], M3G_TEXTURE2D); if (tx) tx->img = a[1]; return 0; }
NAT(n_m3g_tex_getimg)   { M3gTexture2D *tx = (M3gTexture2D *)m3g_get(vm, a[0], M3G_TEXTURE2D); a[0] = tx ? tx->img : 0; return 1; }

/* ==================== Mesh & SkinnedMesh ==================== */
NAT(n_m3g_mesh_init1)
{
    M3gMesh *m = (M3gMesh *)m3g_ensure(vm, a[0], M3G_MESH, sizeof(M3gMesh));
    if (!m) return 0;
    m3g_init_node(&m->node, M3G_MESH);
    m->vb = a[1]; m->submesh_cnt = 1;
    m->ib = (jref *)jr_zalloc(sizeof(jref)); m->app = (jref *)jr_zalloc(sizeof(jref));
    if (m->ib) m->ib[0] = a[2];
    if (m->app) m->app[0] = a[3];
    return 0;
}
NAT(n_m3g_mesh_init_arr)
{
    M3gMesh *m = (M3gMesh *)m3g_ensure(vm, a[0], M3G_MESH, sizeof(M3gMesh));
    if (!m) return 0;
    m3g_init_node(&m->node, M3G_MESH);
    m->vb = a[1];
    u32 ni = 0, na = 0;
    s32 *ibs = (s32 *)arr_data(vm, a[2], &ni, 0);
    s32 *aps = (s32 *)arr_data(vm, a[3], &na, 0);
    if (!ibs) return nat_npe(vm, t);
    m->submesh_cnt = (u16)ni;
    m->ib = (jref *)jr_zalloc(ni * sizeof(jref));
    m->app = (jref *)jr_zalloc(ni * sizeof(jref));
    for (u32 i = 0; i < ni; i++) {
        if (m->ib) m->ib[i] = ibs[i];
        if (m->app) m->app[i] = (aps && i < na) ? aps[i] : 0;
    }
    return 0;
}
NAT(n_m3g_mesh_getvb)  { M3gMesh *m = m3g_get_mesh(vm, a[0]); a[0] = m ? m->vb : 0; return 1; }
NAT(n_m3g_mesh_subcnt) { M3gMesh *m = m3g_get_mesh(vm, a[0]); a[0] = m ? m->submesh_cnt : 0; return 1; }
NAT(n_m3g_mesh_getib)  { M3gMesh *m = m3g_get_mesh(vm, a[0]); a[0] = (m && m->ib && a[1] >= 0 && (u32)a[1] < m->submesh_cnt) ? m->ib[a[1]] : 0; return 1; }
NAT(n_m3g_mesh_getapp) { M3gMesh *m = m3g_get_mesh(vm, a[0]); a[0] = (m && m->app && a[1] >= 0 && (u32)a[1] < m->submesh_cnt) ? m->app[a[1]] : 0; return 1; }
NAT(n_m3g_mesh_setapp) { M3gMesh *m = m3g_get_mesh(vm, a[0]); if (m && m->app && a[1] >= 0 && (u32)a[1] < m->submesh_cnt) m->app[a[1]] = a[2]; return 0; }

NAT(n_m3g_sk_init1)
{
    M3gSkinnedMesh *sk = (M3gSkinnedMesh *)m3g_ensure(vm, a[0], M3G_SKINNEDMESH, sizeof(M3gSkinnedMesh));
    if (!sk) return 0;
    m3g_init_node(&sk->mesh.node, M3G_SKINNEDMESH);
    sk->mesh.vb = a[1]; sk->mesh.submesh_cnt = 1;
    sk->mesh.ib = (jref *)jr_zalloc(sizeof(jref)); sk->mesh.app = (jref *)jr_zalloc(sizeof(jref));
    if (sk->mesh.ib) sk->mesh.ib[0] = a[2];
    if (sk->mesh.app) sk->mesh.app[0] = a[3];
    sk->skeleton = a[4];
    return 0;
}
NAT(n_m3g_sk_addtr)
{
    M3gSkinnedMesh *sk = (M3gSkinnedMesh *)m3g_get(vm, a[0], M3G_SKINNEDMESH);
    if (!sk || !a[1]) return 0;
    if (sk->bone_cnt == sk->bone_cap) {
        u16 nc = sk->bone_cap ? (u16)(sk->bone_cap * 2u) : 8u;
        M3gBoneLink *nb = (M3gBoneLink *)pal_alloc((u32)nc * sizeof(M3gBoneLink));
        if (!nb) return 0;
        if (sk->bones) { jr_mcpy(nb, sk->bones, (u32)sk->bone_cnt * sizeof(M3gBoneLink)); pal_free(sk->bones); }
        sk->bones = nb; sk->bone_cap = nc;
    }
    M3gBoneLink *bl = &sk->bones[sk->bone_cnt++];
    jr_mset(bl, 0, sizeof(*bl));
    bl->bone = a[1]; bl->weight = a[2]; bl->first_v = a[3]; bl->num_v = a[4];
    M3gMat4 b2r;
    if (sk->skeleton && m3g_node_get_transform_to(vm, a[1], sk->skeleton, &b2r) && m3g_mat_invert(&bl->bind_inv, &b2r))
        bl->has_bind = 1;
    else m3g_mat_ident(&bl->bind_inv);
    return 0;
}
NAT(n_m3g_sk_getskel) { M3gSkinnedMesh *sk = (M3gSkinnedMesh *)m3g_get(vm, a[0], M3G_SKINNEDMESH); a[0] = sk ? sk->skeleton : 0; return 1; }

/* ==================== AnimationController / KeyframeSequence / AnimationTrack ==================== */
NAT(n_m3g_ac_init)
{
    M3gAnimCtrl *ac = (M3gAnimCtrl *)m3g_ensure(vm, a[0], M3G_ANIMCTRL, sizeof(M3gAnimCtrl));
    if (ac) { m3g_init_obj3d(&ac->base, M3G_ANIMCTRL); ac->speed = 1.0f; ac->weight = 1.0f; }
    return 0;
}
NAT(n_m3g_ac_setspd)  { M3gAnimCtrl *ac = (M3gAnimCtrl *)m3g_get(vm, a[0], M3G_ANIMCTRL); if (ac) { ac->speed = s2f(a[1]); ac->ref_world_time = a[2]; } return 0; }
NAT(n_m3g_ac_setpos)  { M3gAnimCtrl *ac = (M3gAnimCtrl *)m3g_get(vm, a[0], M3G_ANIMCTRL); if (ac) { ac->ref_seq_time = s2f(a[1]); ac->ref_world_time = a[2]; } return 0; }
NAT(n_m3g_ac_setwt)   { M3gAnimCtrl *ac = (M3gAnimCtrl *)m3g_get(vm, a[0], M3G_ANIMCTRL); if (ac) ac->weight = s2f(a[1]); return 0; }
NAT(n_m3g_ac_setact)  { M3gAnimCtrl *ac = (M3gAnimCtrl *)m3g_get(vm, a[0], M3G_ANIMCTRL); if (ac) { ac->active_start = a[1]; ac->active_end = a[2]; } return 0; }

NAT(n_m3g_kf_init)
{
    M3gKeyframeSeq *ks = (M3gKeyframeSeq *)m3g_ensure(vm, a[0], M3G_KEYFRAMESEQ, sizeof(M3gKeyframeSeq));
    if (!ks) return 0;
    m3g_init_obj3d(&ks->base, M3G_KEYFRAMESEQ);
    ks->num_kf = (u16)a[1]; ks->num_comps = (u8)a[2]; ks->interp = (u16)a[3];
    ks->repeat = M3G_KF_CONSTANT;
    ks->valid_first = 0; ks->valid_last = ks->num_kf > 0 ? ks->num_kf - 1 : 0;
    if (ks->num_kf > 0 && ks->num_comps > 0) {
        ks->times = (s32 *)jr_zalloc(ks->num_kf * sizeof(s32));
        ks->values = (float *)jr_zalloc((u32)ks->num_kf * ks->num_comps * sizeof(float));
    }
    return 0;
}
NAT(n_m3g_kf_setkf)
{
    M3gKeyframeSeq *ks = (M3gKeyframeSeq *)m3g_get(vm, a[0], M3G_KEYFRAMESEQ);
    u32 n = 0; float *v = (float *)arr_data(vm, a[3], &n, 0);
    if (!ks || !ks->times || !ks->values || !v || a[1] < 0 || a[1] >= ks->num_kf || n < ks->num_comps) return 0;
    ks->times[a[1]] = a[2];
    jr_mcpy(ks->values + (u32)a[1] * ks->num_comps, v, ks->num_comps * sizeof(float));
    return 0;
}
NAT(n_m3g_kf_setdur) { M3gKeyframeSeq *ks = (M3gKeyframeSeq *)m3g_get(vm, a[0], M3G_KEYFRAMESEQ); if (ks) ks->duration = a[1]; return 0; }
NAT(n_m3g_kf_setrep) { M3gKeyframeSeq *ks = (M3gKeyframeSeq *)m3g_get(vm, a[0], M3G_KEYFRAMESEQ); if (ks) ks->repeat = (u16)a[1]; return 0; }
NAT(n_m3g_kf_setval) { M3gKeyframeSeq *ks = (M3gKeyframeSeq *)m3g_get(vm, a[0], M3G_KEYFRAMESEQ); if (ks) { ks->valid_first = a[1]; ks->valid_last = a[2]; } return 0; }

NAT(n_m3g_at_init)
{
    M3gAnimTrack *at = (M3gAnimTrack *)m3g_ensure(vm, a[0], M3G_ANIMTRACK, sizeof(M3gAnimTrack));
    if (at) { m3g_init_obj3d(&at->base, M3G_ANIMTRACK); at->seq = a[1]; at->prop = (u16)a[2]; }
    return 0;
}
NAT(n_m3g_at_setctrl) { M3gAnimTrack *at = (M3gAnimTrack *)m3g_get(vm, a[0], M3G_ANIMTRACK); if (at) at->ctrl = a[1]; return 0; }
NAT(n_m3g_at_getctrl) { M3gAnimTrack *at = (M3gAnimTrack *)m3g_get(vm, a[0], M3G_ANIMTRACK); a[0] = at ? at->ctrl : 0; return 1; }
NAT(n_m3g_at_getseq)  { M3gAnimTrack *at = (M3gAnimTrack *)m3g_get(vm, a[0], M3G_ANIMTRACK); a[0] = at ? at->seq : 0; return 1; }

/* ==================== Loader ==================== */
NAT(n_m3g_load_str)
{
    char path[160];
    str_to_ascii(vm, a[0], path, sizeof(path));
    const char *p = path[0] == '/' ? path + 1 : path;
    u32 len = 0;
    u8 *data = jar_extract(&vm->jar, p, &len);
    if (!data) return vm_throw(vm, t, "java/io/IOException", path);
    jref res = m3g_load_bytes(vm, data, len);
    pal_free(data);
    if (!res) return vm_throw(vm, t, "java/io/IOException", path);
    a[0] = res;
    return 1;
}
NAT(n_m3g_load_bytes)
{
    u32 n = 0; const u8 *d = (const u8 *)arr_data(vm, a[0], &n, 0);
    s32 off = a[1];
    if (!d) return nat_npe(vm, t);
    if (off < 0 || (u32)off >= n) return vm_throw(vm, t, "java/lang/IndexOutOfBoundsException", 0);
    jref res = m3g_load_bytes(vm, d + off, n - (u32)off);
    if (!res) return vm_throw(vm, t, "java/io/IOException", "bad m3g");
    a[0] = res;
    return 1;
}
