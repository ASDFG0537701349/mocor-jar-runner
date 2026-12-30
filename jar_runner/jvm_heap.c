/* Object heap: 32-bit handle table, compact typed arrays, strings and a mark-sweep collector.
 * Heap objects are traced precisely (class reference bitmaps, typed arrays); thread stacks are
 * scanned conservatively. Collection only happens at scheduler safe points or on allocation
 * failure (natives keep extra live handles in vm->tmp_roots). */
#include "jvm.h"
#include "jvm_m3g.h"

JObject *obj_get(Jvm *vm, jref r)
{
    if (r <= 0 || (u32)r >= vm->obj_cap) return 0;
    return vm->objs[r];
}

void tmp_push(Jvm *vm, jref r) { if (vm->tmp_n < 8) vm->tmp_roots[vm->tmp_n++] = r; }
void tmp_pop(Jvm *vm, u32 n) { vm->tmp_n = vm->tmp_n > n ? vm->tmp_n - n : 0; }

JClass *sys_class(Jvm *vm, const char *name) { return cls_find_z(vm, name); }

static int grow_table(Jvm *vm)
{
    u32 nc = vm->obj_cap ? vm->obj_cap * 2u : 1024u;
    JObject **n = (JObject **)jr_zalloc(nc * (u32)sizeof(JObject *));
    if (!n) return 0;
    if (vm->objs) { jr_mcpy(n, vm->objs, vm->obj_cap * (u32)sizeof(JObject *)); pal_free(vm->objs); }
    vm->objs = n;
    vm->obj_hint = vm->obj_cap ? vm->obj_cap : 1;
    vm->obj_cap = nc;
    return 1;
}

static jref take_handle(Jvm *vm)
{
    for (int pass = 0; pass < 3; pass++) {
        for (u32 i = vm->obj_hint; i < vm->obj_cap; i++) if (!vm->objs[i]) { vm->obj_hint = i + 1; return (jref)i; }
        for (u32 i = 1; i < vm->obj_hint && i < vm->obj_cap; i++) if (!vm->objs[i]) { vm->obj_hint = i + 1; return (jref)i; }
        /* Reclaim dead handles via GC before growing the table (prevents OOM on low-RAM phones) */
        if (pass == 0 && vm->obj_cap) { gc_run(vm); continue; }
        if (!grow_table(vm)) return 0;
    }
    return 0;
}

/* Buffers allocated outside heap_alloc (image pixels, string builders) count toward the GC trigger too:
 * games that create images every frame (Gameloft sprites) otherwise pile up megabytes of garbage. */
void heap_note(Jvm *vm, u32 bytes)
{
    vm->alloc_since_gc += bytes;
    if (vm->alloc_since_gc > JR_GC_TRIGGER) vm->gc_request = 1;
}

static void *heap_alloc(Jvm *vm, u32 size)
{
    void *p = pal_alloc(size);
    if (!p) {
        gc_run(vm);
        p = pal_alloc(size);
    }
    if (p) {
        jr_mset(p, 0, size);
        vm->alloc_since_gc += size;
        if (vm->alloc_since_gc > JR_GC_TRIGGER) vm->gc_request = 1;
    }
    return p;
}

jref obj_new(Jvm *vm, JClass *cls, u8 kind, u32 payload)
{
    jref h = take_handle(vm);
    if (!h) return 0;
    JObject *o = (JObject *)heap_alloc(vm, (u32)sizeof(JObject) + payload);
    if (!o) return 0;
    o->cls = cls; o->kind = kind;
    vm->objs[h] = o;
    vm->obj_live++;
    return h;
}

static u32 kind_payload(u8 kind, const JClass *c)
{
    switch (kind) {
        case K_SB: return sizeof(JSb);
        case K_HASH: return sizeof(JHash);
        case K_VEC: return sizeof(JVec);
        case K_RAND: case K_BOX: return 8;
        case K_IMG: return sizeof(JImage);
        case K_GFX: return sizeof(JGfx);
        case K_FONT: return sizeof(JFont);
        case K_IS: return sizeof(JStream);
        case K_RS: return sizeof(void *);
        case K_PLAYER: return sizeof(JPlayer);
        case K_CLASS: return sizeof(void *);
        case K_ENUM: return sizeof(JEnum);
        case K_M3G: return 16; /* >= sizeof(JM3gObj) on 32- and 64-bit */
        case K_STR: return 0;
        default: return (u32)c->inst_slots * 4u;
    }
}

jref inst_new(Jvm *vm, JClass *cls)
{
    if (!cls) return 0;
    u8 kind = (cls->flags & CF_LIB) ? cls->kind : K_INST;
    jref r = obj_new(vm, cls, kind, kind_payload(kind, cls));
    JObject *o = obj_get(vm, r);
    if (o && kind == K_INST) o->len = cls->inst_slots;
    return r;
}

u32 arr_esize(u8 et)
{
    switch (et) {
        case T_BOOLEAN: case T_BYTE: return 1;
        case T_CHAR: case T_SHORT: return 2;
        case T_LONG: case T_DOUBLE: return 8;
        default: return 4;
    }
}

jref arr_new(Jvm *vm, u8 etype, u32 len, JClass *ecls, u8 dims)
{
    u32 es = arr_esize(etype);
    if (len > (0x7FFFFFF0u / es)) return 0;
    jref r = obj_new(vm, ecls, K_ARR, len * es);
    JObject *o = obj_get(vm, r);
    if (o) { o->etype = etype; o->len = len; o->dims = dims; }
    return r;
}

jref str_new(Jvm *vm, const u16 *chars, u32 len)
{
    jref r = obj_new(vm, vm->cls_string, K_STR, len * 2u);
    JObject *o = obj_get(vm, r);
    if (!o) return 0;
    o->len = len;
    if (chars && len) jr_mcpy(ODATA(o), chars, len * 2u);
    return r;
}

jref str_from_utf8(Jvm *vm, const u8 *s, u32 n)
{
    u32 cnt = 0;
    for (u32 i = 0; i < n; cnt++) {
        u8 c = s[i];
        i += (c < 0x80) ? 1u : ((c & 0xE0) == 0xC0) ? 2u : 3u;
    }
    jref r = str_new(vm, 0, cnt);
    JObject *o = obj_get(vm, r);
    if (!o) return 0;
    u16 *d = (u16 *)ODATA(o);
    u32 k = 0;
    for (u32 i = 0; i < n && k < cnt; k++) {
        u8 c = s[i];
        if (c < 0x80) { d[k] = c; i++; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < n) { d[k] = (u16)(((c & 0x1F) << 6) | (s[i + 1] & 0x3F)); i += 2; }
        else if (i + 2 < n) { d[k] = (u16)(((c & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F)); i += 3; }
        else { d[k] = '?'; i = n; }
    }
    return r;
}

jref str_from_ascii(Jvm *vm, const char *s)
{
    return str_from_utf8(vm, (const u8 *)s, jr_strlen(s));
}

u16 *str_chars(Jvm *vm, jref s, u32 *len)
{
    JObject *o = obj_get(vm, s);
    if (!o || o->kind != K_STR) { *len = 0; return 0; }
    *len = o->len;
    return (u16 *)ODATA(o);
}

int str_to_ascii(Jvm *vm, jref s, char *out, u32 cap)
{
    u32 n; u16 *c = str_chars(vm, s, &n);
    if (!c || !cap) { if (cap) out[0] = 0; return 0; }
    u32 k = 0;
    for (u32 i = 0; i < n && k + 1 < cap; i++) out[k++] = (char)(c[i] < 0x80 ? c[i] : '_');
    out[k] = 0;
    return (int)k;
}

static void free_ext(JObject *o)
{
    switch (o->kind) {
        case K_SB: pal_free(((JSb *)ODATA(o))->buf); break;
        case K_HASH: pal_free(((JHash *)ODATA(o))->keys); pal_free(((JHash *)ODATA(o))->vals); break;
        case K_VEC: pal_free(((JVec *)ODATA(o))->data); break;
        case K_IS: pal_free(((JStream *)ODATA(o))->buf); break;
        case K_IMG: pal_free(((JImage *)ODATA(o))->pix); pal_free(((JImage *)ODATA(o))->alpha); break;
        case K_M3G: m3g_free_obj(o); break;
        default: break;
    }
}

/* Swap the object behind a handle (used by String/<init> style constructors). */
int obj_replace(Jvm *vm, jref r, JObject *nobj)
{
    JObject *o = obj_get(vm, r);
    if (!o || !nobj) return 0;
    free_ext(o);
    pal_free(o);
    vm->objs[r] = nobj;
    return 1;
}

/* ---------------- mark & sweep ---------------- */
typedef struct {
    jref st[256];
    u32 n;
    u8 overflow;
} MarkCtx;

static void mark_ref(Jvm *vm, MarkCtx *mc, s32 r)
{
    if (r <= 0 || (u32)r >= vm->obj_cap) return;
    JObject *o = vm->objs[r];
    if (!o || o->mark) return;
    o->mark = 1;
    if (o->kind == K_STR || o->kind == K_IMG || o->kind == K_FONT || o->kind == K_BOX || o->kind == K_RAND ||
        o->kind == K_CLASS || o->kind == K_RS || (o->kind == K_ARR && o->etype != T_REF)) return;
    if (mc->n < 256) mc->st[mc->n++] = r; else mc->overflow = 1;
}

static void mark_ref_cb(Jvm *vm, void *mc, s32 r) { mark_ref(vm, (MarkCtx *)mc, r); }

static void mark_children(Jvm *vm, MarkCtx *mc, JObject *o)
{
    void *d = ODATA(o);
    switch (o->kind) {
        case K_INST: {
            const u32 *map = o->cls ? o->cls->ref_map : 0;
            const s32 *f = (const s32 *)d;
            if (!map) break;
            for (u32 i = 0; i < o->len; i++) if (map[i / 32u] & (1u << (i % 32u))) mark_ref(vm, mc, f[i]);
            break;
        }
        case K_ARR: {
            const s32 *e = (const s32 *)d;
            if (o->etype == T_REF) for (u32 i = 0; i < o->len; i++) mark_ref(vm, mc, e[i]);
            break;
        }
        case K_SB: mark_ref(vm, mc, ((JSb *)d)->inner); break;
        case K_HASH: {
            JHash *h = (JHash *)d;
            for (u32 i = 0; i < h->cnt; i++) { mark_ref(vm, mc, h->keys[i]); mark_ref(vm, mc, h->vals[i]); }
            break;
        }
        case K_VEC: {
            JVec *v = (JVec *)d;
            for (u32 i = 0; i < o->len; i++) mark_ref(vm, mc, v->data[i]);
            break;
        }
        case K_ENUM: mark_ref(vm, mc, ((JEnum *)d)->src); mark_ref(vm, mc, ((JEnum *)d)->owner); break;
        case K_IS: mark_ref(vm, mc, ((JStream *)d)->inner); mark_ref(vm, mc, ((JStream *)d)->arr); break;
        case K_GFX: mark_ref(vm, mc, ((JGfx *)d)->img); mark_ref(vm, mc, ((JGfx *)d)->font); break;
        case K_PLAYER: mark_ref(vm, mc, ((JPlayer *)d)->listener); break;
        case K_M3G: m3g_mark_children(vm, mark_ref_cb, mc, o); break;
        default: break;
    }
}

static void drain(Jvm *vm, MarkCtx *mc)
{
    for (u32 passes = 0; passes < 64; passes++) {
        while (mc->n) {
            JObject *o = vm->objs[mc->st[--mc->n]];
            if (o) mark_children(vm, mc, o);
        }
        if (!mc->overflow) return;
        mc->overflow = 0;
        for (u32 i = 1; i < vm->obj_cap; i++) {
            JObject *o = vm->objs[i];
            if (o && o->mark) mark_children(vm, mc, o);
            while (mc->n > 200) { JObject *q = vm->objs[mc->st[--mc->n]]; if (q) mark_children(vm, mc, q); }
        }
    }
}

static void mark_range(Jvm *vm, MarkCtx *mc, const s32 *a, const s32 *b)
{
    for (; a < b; a++) {
        mark_ref(vm, mc, *a);
        if (mc->n > 200) drain(vm, mc);
    }
}

void gc_run(Jvm *vm)
{
    MarkCtx *mc = (MarkCtx *)pal_alloc(sizeof(MarkCtx));
    if (!mc) return;
    mc->n = 0; mc->overflow = 0;
    for (JThread *t = vm->threads; t; t = t->next) {
        mark_ref(vm, mc, t->obj); mark_ref(vm, mc, t->wait_obj); mark_ref(vm, mc, t->exc);
        if (t->fp >= 0) {
            JFrame *top = &t->frames[t->fp];
            const s32 *end = top->base + (top->m ? top->m->max_stack : 0) + 2;
            if (end > t->stack_end) end = t->stack_end;
            mark_range(vm, mc, t->stack, end);
        }
        drain(vm, mc);
    }
    for (u32 i = 0; i < vm->cls_cnt; i++) {
        JClass *c = vm->classes[i];
        mark_ref(vm, mc, c->class_obj);
        for (u16 s = 0; s < c->static_slots; s++) if (c->sref_map[s / 32u] & (1u << (s % 32u))) mark_ref(vm, mc, c->statics[s]);
        for (u16 k = 1; k < c->cp_cnt; k++) if (c->cp[k].tag == 8 && c->cp[k].rs) mark_ref(vm, mc, (s32)c->cp[k].v);
        drain(vm, mc);
    }
    mark_ref(vm, mc, vm->midlet); mark_ref(vm, mc, vm->display); mark_ref(vm, mc, vm->current);
    mark_ref(vm, mc, vm->screen_gfx); mark_ref(vm, mc, vm->m3g_g3d); mark_ref(vm, mc, vm->alert_next);
    for (u32 i = 0; i < 4; i++) mark_ref(vm, mc, vm->sys_strings[i]);
    for (u32 i = 0; i < vm->tmp_n; i++) mark_ref(vm, mc, vm->tmp_roots[i]);
    for (u32 i = 0; i < vm->evq_n; i++) mark_ref(vm, mc, vm->evq[i]);
    for (u32 i = 0; i < 16; i++) if (vm->timers[i].active) { mark_ref(vm, mc, vm->timers[i].timer); mark_ref(vm, mc, vm->timers[i].task); }
    drain(vm, mc);
    pal_free(mc);

    for (u32 i = 1; i < vm->obj_cap; i++) {
        JObject *o = vm->objs[i];
        if (!o) continue;
        if (o->mark) { o->mark = 0; continue; }
        free_ext(o);
        pal_free(o);
        vm->objs[i] = 0;
        vm->obj_live--;
    }
    vm->obj_hint = 1;
    vm->alloc_since_gc = 0;
    vm->gc_request = 0;
}

void heap_free_all(Jvm *vm)
{
    for (u32 i = 1; i < vm->obj_cap; i++) {
        JObject *o = vm->objs[i];
        if (o) { free_ext(o); pal_free(o); }
    }
    pal_free(vm->objs);
    vm->objs = 0; vm->obj_cap = 0; vm->obj_live = 0;
}
