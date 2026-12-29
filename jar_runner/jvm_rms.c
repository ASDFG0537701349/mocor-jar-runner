/* javax.microedition.rms.RecordStore backed by one SFS file per store, stored next to the JAR:
 *   <jar path without .jar>.<store name>.rms
 * File format: "JRMS" u32 version, u32 next_id, u32 count, then count x { u32 id, u32 len, data }.
 * The whole store is kept in RAM while open and rewritten after every modification. */
#include "jvm_nat.h"

static void w32(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }
static u32 r32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }

static void store_path(Jvm *vm, const char *name, u16 *out, u32 cap)
{
    u32 n = vm->jar_plen, k = 0;
    if (n > 4 && vm->jar_path[n - 4] == '.') n -= 4;
    for (u32 i = 0; i < n && k + 1 < cap; i++) out[k++] = vm->jar_path[i];
    if (k + 1 < cap) out[k++] = '.';
    for (u32 i = 0; name[i] && k + 5 < cap; i++) {
        char c = name[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        out[k++] = (u16)(ok ? c : '_');
    }
    out[k++] = '.'; out[k++] = 'r'; out[k++] = 'm'; out[k++] = 's';
    out[k] = 0;
}

static void store_free_recs(JStore *s)
{
    JRec *r = s->recs;
    while (r) { JRec *n = r->next; pal_free(r); r = n; }
    s->recs = 0; s->count = 0;
}

static int store_save(JStore *s)
{
    u32 total = 16;
    for (JRec *r = s->recs; r; r = r->next) total += 8 + r->len;
    u8 *buf = (u8 *)pal_alloc(total);
    if (!buf) return 0;
    jr_mcpy(buf, "JRMS", 4);
    w32(buf + 4, s->version); w32(buf + 8, s->next_id); w32(buf + 12, s->count);
    u32 p = 16;
    for (JRec *r = s->recs; r; r = r->next) { w32(buf + p, r->id); w32(buf + p + 4, r->len); jr_mcpy(buf + p + 8, r->data, r->len); p += 8 + r->len; }
    PalFile f = pal_open_write(s->path);
    int ok = 0;
    if (f) { ok = pal_write(f, buf, total) == total; pal_close(f); }
    pal_free(buf);
    return ok;
}

static int store_load(JStore *s)
{
    PalFile f = pal_open_read(s->path);
    if (!f) return 0;
    u32 n = pal_size(f);
    u8 *buf = n >= 16 && n < (4u << 20) ? (u8 *)pal_alloc(n) : 0;
    int ok = buf && pal_read(f, buf, n) == n && !jr_mcmp(buf, "JRMS", 4);
    pal_close(f);
    if (ok) {
        s->version = r32(buf + 4); s->next_id = r32(buf + 8);
        u32 cnt = r32(buf + 12), p = 16;
        JRec **tail = &s->recs;
        for (u32 i = 0; i < cnt && p + 8 <= n; i++) {
            u32 id = r32(buf + p), len = r32(buf + p + 4);
            if (p + 8 + len > n) break;
            JRec *r = (JRec *)pal_alloc((u32)sizeof(JRec) + len + 1);
            if (!r) break;
            r->next = 0; r->id = id; r->len = len;
            jr_mcpy(r->data, buf + p + 8, len);
            *tail = r; tail = &r->next;
            s->count++;
            p += 8 + len;
        }
    }
    pal_free(buf);
    return 1; /* file exists (even if unreadable -> treat as empty) */
}

static JStore *rs_of(Jvm *vm, jref r)
{
    JObject *o = obj_get(vm, r);
    return (o && o->kind == K_RS) ? *(JStore **)ODATA(o) : 0;
}

static JRec *rec_find(JStore *s, s32 id)
{
    for (JRec *r = s->recs; r; r = r->next) if ((s32)r->id == id) return r;
    return 0;
}

void rms_close_all(Jvm *vm)
{
    for (u32 i = 0; i < 4; i++) {
        if (vm->stores[i]) { store_free_recs(vm->stores[i]); pal_free(vm->stores[i]); vm->stores[i] = 0; }
    }
}

NAT(n_rs_open)
{
    char name[33];
    if (!a[0]) return nat_npe(vm, t);
    str_to_ascii(vm, a[0], name, sizeof(name));
    if (!name[0]) return vm_throw(vm, t, "java/lang/IllegalArgumentException", 0);
    JStore *s = 0;
    s32 slot = -1;
    for (u32 i = 0; i < 4; i++) {
        if (vm->stores[i] && jr_streq(vm->stores[i]->name, name)) { s = vm->stores[i]; break; }
        if (!vm->stores[i] && slot < 0) slot = (s32)i;
    }
    if (!s) {
        if (slot < 0) return vm_throw(vm, t, "javax/microedition/rms/RecordStoreException", "too many stores");
        s = (JStore *)jr_zalloc(sizeof(JStore));
        if (!s) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
        jr_mcpy(s->name, name, jr_strlen(name) + 1);
        store_path(vm, name, s->path, 160);
        s->next_id = 1;
        if (!store_load(s)) {
            if (!a[1]) { pal_free(s); return vm_throw(vm, t, "javax/microedition/rms/RecordStoreNotFoundException", name); }
            if (!store_save(s)) { pal_free(s); return vm_throw(vm, t, "javax/microedition/rms/RecordStoreException", "create failed"); }
        }
        vm->stores[slot] = s;
    }
    s->open++;
    jref r = obj_new(vm, cls_find_z(vm, "javax/microedition/rms/RecordStore"), K_RS, sizeof(void *));
    JObject *o = obj_get(vm, r);
    if (!o) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    *(JStore **)ODATA(o) = s;
    a[0] = r;
    return 1;
}
NAT(n_rs_open3) { return n_rs_open(vm, t, a); }

static JStore *rs_check(Jvm *vm, JThread *t, jref r)
{
    JStore *s = rs_of(vm, r);
    if (!s || !s->open) { vm_throw(vm, t, "javax/microedition/rms/RecordStoreNotOpenException", 0); return 0; }
    return s;
}

NAT(n_rs_close)
{
    JStore *s = rs_check(vm, t, a[0]);
    if (!s) return JN_EXC;
    s->open--;
    return 0;
}
NAT(n_rs_numrecs) { JStore *s = rs_check(vm, t, a[0]); if (!s) return JN_EXC; a[0] = (s32)s->count; return 1; }
NAT(n_rs_nextid) { JStore *s = rs_check(vm, t, a[0]); if (!s) return JN_EXC; a[0] = (s32)s->next_id; return 1; }
NAT(n_rs_version) { JStore *s = rs_check(vm, t, a[0]); if (!s) return JN_EXC; a[0] = (s32)s->version; return 1; }
NAT(n_rs_size)
{
    JStore *s = rs_check(vm, t, a[0]);
    if (!s) return JN_EXC;
    u32 n = 16;
    for (JRec *r = s->recs; r; r = r->next) n += 8 + r->len;
    a[0] = (s32)n;
    return 1;
}
NAT(n_rs_avail) { a[0] = 256 * 1024; return 1; }
NAT(n_rs_getname) { JStore *s = rs_check(vm, t, a[0]); if (!s) return JN_EXC; a[0] = str_from_ascii(vm, s->name); return 1; }
NAT(n_rs_lastmod) { jl_set(a, vm->epoch_ms); return 2; }

NAT(n_rs_getrec)
{
    JStore *s = rs_check(vm, t, a[0]);
    if (!s) return JN_EXC;
    JRec *r = rec_find(s, a[1]);
    if (!r) return vm_throw(vm, t, "javax/microedition/rms/InvalidRecordIDException", 0);
    if (!r->len) { a[0] = 0; return 1; }
    jref arr = arr_new(vm, T_BYTE, r->len, 0, 0);
    u8 *d = (u8 *)arr_data(vm, arr, 0, 0);
    if (!d) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    jr_mcpy(d, r->data, r->len);
    a[0] = arr;
    return 1;
}
NAT(n_rs_getrec_buf)
{
    JStore *s = rs_check(vm, t, a[0]);
    if (!s) return JN_EXC;
    JRec *r = rec_find(s, a[1]);
    if (!r) return vm_throw(vm, t, "javax/microedition/rms/InvalidRecordIDException", 0);
    u32 bl; u8 *d = (u8 *)arr_data(vm, a[2], &bl, 0);
    if (!d) return nat_npe(vm, t);
    if (a[3] < 0 || (u32)a[3] + r->len > bl) return nat_oob(vm, t);
    jr_mcpy(d + a[3], r->data, r->len);
    a[0] = (s32)r->len;
    return 1;
}
NAT(n_rs_recsize)
{
    JStore *s = rs_check(vm, t, a[0]);
    if (!s) return JN_EXC;
    JRec *r = rec_find(s, a[1]);
    if (!r) return vm_throw(vm, t, "javax/microedition/rms/InvalidRecordIDException", 0);
    a[0] = (s32)r->len;
    return 1;
}

static JRec *rec_make(Jvm *vm, JThread *t, jref arr, s32 off, s32 n, u32 id)
{
    u32 bl = 0; u8 *d = arr ? (u8 *)arr_data(vm, arr, &bl, 0) : 0;
    if (n < 0 || off < 0 || (d && (u32)off + (u32)n > bl) || (!d && n)) { nat_oob(vm, t); return 0; }
    JRec *r = (JRec *)pal_alloc((u32)sizeof(JRec) + (u32)n + 1);
    if (!r) { vm_throw(vm, t, "javax/microedition/rms/RecordStoreFullException", 0); return 0; }
    r->next = 0; r->id = id; r->len = (u32)n;
    if (n) jr_mcpy(r->data, d + off, (u32)n);
    return r;
}

NAT(n_rs_addrec)
{
    JStore *s = rs_check(vm, t, a[0]);
    if (!s) return JN_EXC;
    JRec *r = rec_make(vm, t, a[1], a[2], a[3], s->next_id);
    if (!r) return JN_EXC;
    JRec **pp = &s->recs;
    while (*pp) pp = &(*pp)->next;
    *pp = r;
    s->count++; s->next_id++; s->version++;
    store_save(s);
    a[0] = (s32)r->id;
    return 1;
}
NAT(n_rs_setrec)
{
    JStore *s = rs_check(vm, t, a[0]);
    if (!s) return JN_EXC;
    JRec **pp = &s->recs;
    while (*pp && (s32)(*pp)->id != a[1]) pp = &(*pp)->next;
    if (!*pp) return vm_throw(vm, t, "javax/microedition/rms/InvalidRecordIDException", 0);
    JRec *r = rec_make(vm, t, a[2], a[3], a[4], (u32)a[1]);
    if (!r) return JN_EXC;
    r->next = (*pp)->next;
    pal_free(*pp);
    *pp = r;
    s->version++;
    store_save(s);
    return 0;
}
NAT(n_rs_delrec)
{
    JStore *s = rs_check(vm, t, a[0]);
    if (!s) return JN_EXC;
    JRec **pp = &s->recs;
    while (*pp && (s32)(*pp)->id != a[1]) pp = &(*pp)->next;
    if (!*pp) return vm_throw(vm, t, "javax/microedition/rms/InvalidRecordIDException", 0);
    JRec *r = *pp;
    *pp = r->next;
    pal_free(r);
    s->count--; s->version++;
    store_save(s);
    return 0;
}
NAT(n_rs_delete)
{
    char name[33];
    u16 path[160];
    str_to_ascii(vm, a[0], name, sizeof(name));
    for (u32 i = 0; i < 4; i++) {
        JStore *s = vm->stores[i];
        if (s && jr_streq(s->name, name)) {
            if (s->open) return vm_throw(vm, t, "javax/microedition/rms/RecordStoreException", "store open");
            store_free_recs(s); pal_free(s); vm->stores[i] = 0;
        }
    }
    store_path(vm, name, path, 160);
    if (!pal_delete(path)) return vm_throw(vm, t, "javax/microedition/rms/RecordStoreNotFoundException", name);
    return 0;
}

/* RecordEnumeration over a snapshot of record ids */
NAT(n_rs_enum)
{
    JStore *s = rs_check(vm, t, a[0]);
    if (!s) return JN_EXC;
    jref ids = arr_new(vm, T_INT, s->count, 0, 0);
    s32 *d = (s32 *)arr_data(vm, ids, 0, 0);
    if (!d && s->count) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    u32 i = 0;
    for (JRec *r = s->recs; r; r = r->next) d[i++] = (s32)r->id;
    tmp_push(vm, ids);
    jref e = obj_new(vm, cls_find_z(vm, "javax/microedition/rms/RecordEnumeration"), K_ENUM, sizeof(JEnum));
    tmp_pop(vm, 1);
    JObject *o = obj_get(vm, e);
    if (!o) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    ((JEnum *)ODATA(o))->src = ids;
    ((JEnum *)ODATA(o))->owner = a[0];
    a[0] = e;
    return 1;
}
static JEnum *re_of(Jvm *vm, jref r) { JObject *o = obj_get(vm, r); return (o && o->kind == K_ENUM) ? (JEnum *)ODATA(o) : 0; }
NAT(n_re_num) { JEnum *e = re_of(vm, a[0]); u32 n = 0; if (e) arr_data(vm, e->src, &n, 0); a[0] = (s32)n; return 1; }
NAT(n_re_hasnext) { JEnum *e = re_of(vm, a[0]); u32 n = 0; if (e) arr_data(vm, e->src, &n, 0); a[0] = e && e->pos < n; return 1; }
NAT(n_re_nextid)
{
    JEnum *e = re_of(vm, a[0]);
    u32 n = 0; s32 *d = e ? (s32 *)arr_data(vm, e->src, &n, 0) : 0;
    if (!d || e->pos >= n) return vm_throw(vm, t, "javax/microedition/rms/InvalidRecordIDException", 0);
    a[0] = d[e->pos++];
    return 1;
}
NAT(n_re_next)
{
    JEnum *e = re_of(vm, a[0]);
    u32 n = 0; s32 *d = e ? (s32 *)arr_data(vm, e->src, &n, 0) : 0;
    if (!d || e->pos >= n) return vm_throw(vm, t, "javax/microedition/rms/InvalidRecordIDException", 0);
    a[1] = d[e->pos++];
    a[0] = e->owner;
    return n_rs_getrec(vm, t, a);
}
NAT(n_re_reset) { JEnum *e = re_of(vm, a[0]); if (e) e->pos = 0; return 0; }
