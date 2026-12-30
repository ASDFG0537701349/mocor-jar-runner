/* CLDC library natives: java.lang (Object, String, StringBuffer, boxes, Math, System, Thread,
 * Throwable, Class, Runtime), java.util (Random, Hashtable, Vector/Stack, Enumeration) and
 * java.io (InputStream family incl. resource streams, Data/ByteArray streams, PrintStream). */
#include "jvm_nat.h"

/* ---------------- helpers ---------------- */
void *arr_data(Jvm *vm, jref r, u32 *len, u8 *et)
{
    JObject *o = obj_get(vm, r);
    if (!o || o->kind != K_ARR) { if (len) *len = 0; return 0; }
    if (len) *len = o->len;
    if (et) *et = o->etype;
    return ODATA(o);
}

int nat_npe(Jvm *vm, JThread *t) { return vm_throw(vm, t, "java/lang/NullPointerException", 0); }
int nat_oob(Jvm *vm, JThread *t) { return vm_throw(vm, t, "java/lang/ArrayIndexOutOfBoundsException", 0); }

u32 fmt_int(s64 v, u32 radix, char *out)
{
    char tmp[72];
    u32 n = 0, k = 0;
    int neg = v < 0;
    u64 u = neg ? (u64)0 - (u64)v : (u64)v;
    do { u32 d = (u32)(u % radix); tmp[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); u /= radix; } while (u);
    if (neg) out[k++] = '-';
    while (n) out[k++] = tmp[--n];
    out[k] = 0;
    return k;
}

static jref str_from_int(Jvm *vm, s64 v, u32 radix)
{
    char b[72];
    fmt_int(v, radix, b);
    return str_from_ascii(vm, b);
}

static int str_eq(Jvm *vm, jref x, jref y)
{
    if (x == y) return 1;
    u32 l1, l2;
    u16 *a = str_chars(vm, x, &l1), *b = str_chars(vm, y, &l2);
    return a && b && l1 == l2 && !jr_mcmp(a, b, l1 * 2u);
}

static s32 str_hash(Jvm *vm, jref s)
{
    u32 n; u16 *c = str_chars(vm, s, &n);
    u32 h = 0;
    for (u32 i = 0; i < n; i++) h = h * 31u + c[i];
    return (s32)h;
}

static int obj_equals(Jvm *vm, jref x, jref y)
{
    if (x == y) return 1;
    JObject *a = obj_get(vm, x), *b = obj_get(vm, y);
    if (!a || !b || a->kind != b->kind) return 0;
    if (a->kind == K_STR) return str_eq(vm, x, y);
    if (a->kind == K_BOX) return a->cls == b->cls && jl_get((s32 *)ODATA(a)) == jl_get((s32 *)ODATA(b));
    return 0;
}

static s32 obj_hash(Jvm *vm, jref r)
{
    JObject *o = obj_get(vm, r);
    if (!o) return 0;
    if (o->kind == K_STR) return str_hash(vm, r);
    if (o->kind == K_BOX) return ((s32 *)ODATA(o))[0];
    return r * 31 + 7;
}

/* Converts any object to a String handle (for StringBuffer.append(Object), valueOf, toString) */
jref obj_to_string(Jvm *vm, jref r)
{
    JObject *o = obj_get(vm, r);
    if (!o) return str_from_ascii(vm, "null");
    if (o->kind == K_STR) return r;
    if (o->kind == K_BOX) {
        s64 v = jl_get((s32 *)ODATA(o));
        u8 bt = o->etype;
        if (bt == 'C') { u16 ch = (u16)v; return str_new(vm, &ch, 1); }
        if (bt == 'Z') return str_from_ascii(vm, v ? "true" : "false");
        return str_from_int(vm, v, 10);
    }
    if (o->kind == K_SB && o->cls && o->cls->name[5] == 'l') return str_new(vm, ((JSb *)ODATA(o))->buf, o->len);
    char b[96];
    u32 k = 0;
    const char *cn = o->cls ? o->cls->name : "Object";
    while (cn[k] && k < 60) { b[k] = cn[k] == '/' ? '.' : cn[k]; k++; }
    b[k++] = '@';
    fmt_int(r, 16, b + k);
    if (o->kind == K_INST && o->cls && cls_is_sub(o->cls, vm->cls_throwable) && o->len) {
        jref msg = ((s32 *)ODATA(o))[0];
        u32 ml; u16 *mc = str_chars(vm, msg, &ml);
        if (mc) {
            k = 0;
            while (cn[k] && k < 60) { b[k] = cn[k] == '/' ? '.' : cn[k]; k++; }
            b[k++] = ':'; b[k++] = ' ';
            for (u32 i = 0; i < ml && k < 94; i++) b[k++] = (char)(mc[i] < 128 ? mc[i] : '?');
            b[k] = 0;
        }
    }
    return str_from_ascii(vm, b);
}

/* ---------------- java.lang.Object ---------------- */
NAT(n_nop) { return 0; }
NAT(n_ret0) { a[0] = 0; return 1; }
NAT(n_ret1) { a[0] = 1; return 1; }
NAT(n_retm1) { a[0] = -1; return 1; }
NAT(n_ret0l) { a[0] = 0; a[1] = 0; return 2; }
NAT(n_retthis) { return 1; }
NAT(n_obj_hash) { a[0] = obj_hash(vm, a[0]); return 1; }
NAT(n_ident_hash) { a[0] = a[0] * 31 + 7; return 1; }
NAT(n_obj_equals) { a[0] = obj_equals(vm, a[0], a[1]); return 1; }
NAT(n_obj_tostring) { a[0] = obj_to_string(vm, a[0]); return 1; }

static jref class_obj(Jvm *vm, JClass *c)
{
    if (!c) return 0;
    if (!c->class_obj) {
        c->class_obj = obj_new(vm, vm->cls_class, K_CLASS, sizeof(void *));
        JObject *o = obj_get(vm, c->class_obj);
        if (o) *(JClass **)ODATA(o) = c;
    }
    return c->class_obj;
}

NAT(n_obj_getclass)
{
    JObject *o = obj_get(vm, a[0]);
    a[0] = class_obj(vm, o && o->cls ? o->cls : vm->cls_object);
    return 1;
}

NAT(n_obj_wait)
{
    t->state = TS_WAIT;
    t->wait_obj = a[0];
    t->wake_at = 0;
    return JN_YIELD;
}

NAT(n_obj_wait_j)
{
    s64 ms = jl_get(a + 1);
    t->state = TS_WAIT;
    t->wait_obj = a[0];
    t->wake_at = ms > 0 ? vm_now(vm) + (u32)ms : 0;
    if (!t->wake_at && ms > 0) t->wake_at = 1;
    return JN_YIELD;
}

static void notify(Jvm *vm, jref o, int all)
{
    for (JThread *x = vm->threads; x; x = x->next) {
        if (x->state == TS_WAIT && x->wait_obj == o) {
            x->state = TS_RUN; x->wait_obj = 0;
            if (!all) return;
        }
    }
}
NAT(n_obj_notify) { notify(vm, a[0], 0); return 0; }
NAT(n_obj_notifyall) { notify(vm, a[0], 1); return 0; }

/* ---------------- java.lang.Class ---------------- */
static JClass *class_of_obj(Jvm *vm, jref r)
{
    JObject *o = obj_get(vm, r);
    return (o && o->kind == K_CLASS) ? *(JClass **)ODATA(o) : 0;
}

jref stream_new_buf(Jvm *vm, u8 *buf, u32 len)
{
    jref r = obj_new(vm, cls_find_z(vm, "java/io/InputStream"), K_IS, sizeof(JStream));
    JObject *o = obj_get(vm, r);
    if (!o) { pal_free(buf); return 0; }
    JStream *s = (JStream *)ODATA(o);
    s->buf = buf; s->len = len;
    return r;
}

/* Resolve a resource name (relative to class package unless absolute) and extract it. */
u8 *res_load(Jvm *vm, JClass *c, jref name, u32 *len)
{
    char path[160];
    u32 n; u16 *ch = str_chars(vm, name, &n);
    if (!ch) return 0;
    u32 k = 0;
    if (n && ch[0] == '/') { ch++; n--; }
    else if (c) {
        u32 slash = 0;
        for (u32 i = 0; i < c->nlen; i++) if (c->name[i] == '/') slash = i + 1;
        for (u32 i = 0; i < slash && k < 100; i++) path[k++] = c->name[i];
    }
    for (u32 i = 0; i < n && k + 1 < sizeof(path); i++) path[k++] = (char)ch[i];
    path[k] = 0;
    int ei = jar_find(&vm->jar, path, k);
    if (ei < 0) { JLOG("resource not found: %s\n", path); return 0; }
    return jar_extract_idx(&vm->jar, ei, len);
}

NAT(n_class_getres)
{
    u32 len = 0;
    u8 *buf = res_load(vm, class_of_obj(vm, a[0]), a[1], &len);
    a[0] = buf ? stream_new_buf(vm, buf, len) : 0;
    return 1;
}

NAT(n_class_getname)
{
    JClass *c = class_of_obj(vm, a[0]);
    char b[100]; u32 k = 0;
    if (c) for (; k < c->nlen && k < 99; k++) b[k] = c->name[k] == '/' ? '.' : c->name[k];
    b[k] = 0;
    a[0] = str_from_ascii(vm, b);
    return 1;
}

NAT(n_class_forname)
{
    char b[100];
    u32 n = (u32)str_to_ascii(vm, a[0], b, sizeof(b));
    for (u32 i = 0; i < n; i++) if (b[i] == '.') b[i] = '/';
    JClass *c = n ? cls_find(vm, b, n) : 0;
    if (!c || (c->flags & CF_LIB && !c->kind)) return vm_throw(vm, t, "java/lang/ClassNotFoundException", b);
    a[0] = class_obj(vm, c);
    return 1;
}

NAT(n_class_newinst)
{
    JClass *c = class_of_obj(vm, a[0]);
    if (!c) return nat_npe(vm, t);
    jref r = inst_new(vm, c);
    if (!r) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    a[0] = r;
    JMethod *init = cls_method(c, "<init>", "()V");
    if (init && init->code) {
        t->frames[t->fp].sp = a + 1;
        s32 arg = r;
        thr_push(vm, t, init, &arg, 1);
    }
    return 1;
}

/* ---------------- java.lang.String ---------------- */
static int str_replace_obj(Jvm *vm, jref self, const u16 *c, u32 n)
{
    jref tmp = str_new(vm, c, n);
    JObject *no = obj_get(vm, tmp);
    if (!no) return 0;
    vm->objs[tmp] = 0;
    vm->obj_live--;
    return obj_replace(vm, self, no);
}

static int str_init_bytes(Jvm *vm, JThread *t, jref self, jref arr, s32 off, s32 len, int utf8)
{
    u32 al; u8 et;
    u8 *d = (u8 *)arr_data(vm, arr, &al, &et);
    if (!d) return nat_npe(vm, t);
    if (off < 0 || len < 0 || (u32)off + (u32)len > al) return vm_throw(vm, t, "java/lang/StringIndexOutOfBoundsException", 0);
    jref tmp = utf8 ? str_from_utf8(vm, d + off, (u32)len) : str_new(vm, 0, (u32)len);
    JObject *no = obj_get(vm, tmp);
    if (!no) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    if (!utf8) { u16 *c = (u16 *)ODATA(no); d = (u8 *)arr_data(vm, arr, 0, 0); for (s32 i = 0; i < len; i++) c[i] = d[off + i]; }
    vm->objs[tmp] = 0; vm->obj_live--;
    obj_replace(vm, self, no);
    return 0;
}

static int enc_is_utf8(Jvm *vm, jref enc)
{
    char b[16];
    str_to_ascii(vm, enc, b, sizeof(b));
    return (b[0] == 'U' || b[0] == 'u') && (b[1] == 'T' || b[1] == 't');
}

NAT(n_str_init) { (void)vm; return 0; }
NAT(n_str_init_b) { u32 l; if (!arr_data(vm, a[1], &l, 0)) return nat_npe(vm, t); return str_init_bytes(vm, t, a[0], a[1], 0, (s32)l, 0); }
NAT(n_str_init_bii) { return str_init_bytes(vm, t, a[0], a[1], a[2], a[3], 0); }
NAT(n_str_init_biis) { return str_init_bytes(vm, t, a[0], a[1], a[2], a[3], enc_is_utf8(vm, a[4])); }
NAT(n_str_init_bs) { u32 l; if (!arr_data(vm, a[1], &l, 0)) return nat_npe(vm, t); return str_init_bytes(vm, t, a[0], a[1], 0, (s32)l, enc_is_utf8(vm, a[2])); }
NAT(n_str_init_c)
{
    u32 l; u16 *c = (u16 *)arr_data(vm, a[1], &l, 0);
    if (!c) return nat_npe(vm, t);
    str_replace_obj(vm, a[0], c, l);
    return 0;
}
NAT(n_str_init_cii)
{
    u32 l; u16 *c = (u16 *)arr_data(vm, a[1], &l, 0);
    if (!c) return nat_npe(vm, t);
    if (a[2] < 0 || a[3] < 0 || (u32)a[2] + (u32)a[3] > l) return nat_oob(vm, t);
    str_replace_obj(vm, a[0], c + a[2], (u32)a[3]);
    return 0;
}
NAT(n_str_init_s)
{
    u32 l; u16 *c = str_chars(vm, a[1], &l);
    if (!c) return nat_npe(vm, t);
    u16 *cp = (u16 *)pal_alloc(l * 2u + 2u);
    if (!cp) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    jr_mcpy(cp, c, l * 2u);
    str_replace_obj(vm, a[0], cp, l);
    pal_free(cp);
    return 0;
}
NAT(n_str_init_sb)
{
    JObject *o = obj_get(vm, a[1]);
    if (!o) return nat_npe(vm, t);
    u16 *cp = (u16 *)pal_alloc(o->len * 2u + 2u);
    if (!cp) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    jr_mcpy(cp, ((JSb *)ODATA(o))->buf, o->len * 2u);
    str_replace_obj(vm, a[0], cp, o->len);
    pal_free(cp);
    return 0;
}

NAT(n_str_length) { u32 l; str_chars(vm, a[0], &l); a[0] = (s32)l; return 1; }
NAT(n_str_charat)
{
    u32 l; u16 *c = str_chars(vm, a[0], &l);
    if ((u32)a[1] >= l) return vm_throw(vm, t, "java/lang/StringIndexOutOfBoundsException", 0);
    a[0] = c[a[1]];
    return 1;
}
NAT(n_str_equals) { JObject *o = obj_get(vm, a[1]); a[0] = (o && o->kind == K_STR) ? str_eq(vm, a[0], a[1]) : 0; return 1; }
static u16 lc(u16 c) { return (c >= 'A' && c <= 'Z') ? (u16)(c + 32) : c; }
static u16 uc(u16 c) { return (c >= 'a' && c <= 'z') ? (u16)(c - 32) : c; }
NAT(n_str_eqic)
{
    u32 l1, l2; u16 *x = str_chars(vm, a[0], &l1), *y = str_chars(vm, a[1], &l2);
    s32 r = y && l1 == l2;
    for (u32 i = 0; r && i < l1; i++) if (lc(x[i]) != lc(y[i])) r = 0;
    a[0] = r;
    return 1;
}
NAT(n_str_hash) { a[0] = str_hash(vm, a[0]); return 1; }
static int substr(Jvm *vm, JThread *t, s32 *a, s32 b, s32 e)
{
    u32 l; u16 *c = str_chars(vm, a[0], &l);
    if (b < 0 || e > (s32)l || b > e) return vm_throw(vm, t, "java/lang/StringIndexOutOfBoundsException", 0);
    if (b == 0 && e == (s32)l) return 1;
    u16 *cp = (u16 *)pal_alloc((u32)(e - b) * 2u + 2u);
    if (!cp) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    jr_mcpy(cp, c + b, (u32)(e - b) * 2u);
    a[0] = str_new(vm, cp, (u32)(e - b));
    pal_free(cp);
    return 1;
}
NAT(n_str_sub1) { u32 l; str_chars(vm, a[0], &l); return substr(vm, t, a, a[1], (s32)l); }
NAT(n_str_sub2) { return substr(vm, t, a, a[1], a[2]); }
static s32 idx_ch(Jvm *vm, jref s, s32 ch, s32 from)
{
    u32 l; u16 *c = str_chars(vm, s, &l);
    if (from < 0) from = 0;
    for (u32 i = (u32)from; i < l; i++) if (c[i] == (u16)ch) return (s32)i;
    return -1;
}
static s32 idx_str(Jvm *vm, jref s, jref p, s32 from)
{
    u32 l, pl; u16 *c = str_chars(vm, s, &l), *pc = str_chars(vm, p, &pl);
    if (!pc) return -1;
    if (from < 0) from = 0;
    for (u32 i = (u32)from; i + pl <= l; i++) if (!jr_mcmp(c + i, pc, pl * 2u)) return (s32)i;
    return -1;
}
NAT(n_str_idx_c) { a[0] = idx_ch(vm, a[0], a[1], 0); return 1; }
NAT(n_str_idx_ci) { a[0] = idx_ch(vm, a[0], a[1], a[2]); return 1; }
NAT(n_str_idx_s) { if (!a[1]) return nat_npe(vm, t); a[0] = idx_str(vm, a[0], a[1], 0); return 1; }
NAT(n_str_idx_si) { if (!a[1]) return nat_npe(vm, t); a[0] = idx_str(vm, a[0], a[1], a[2]); return 1; }
NAT(n_str_lidx_ci)                                         /* lastIndexOf(char, fromIndex) */
{
    u32 n = 0;
    const u16 *c = str_chars(vm, a[0], &n);
    if (!c && !a[0]) return nat_npe(vm, t);
    s32 i = a[2] < (s32)n ? a[2] : (s32)n - 1;
    while (i >= 0 && c[i] != (u16)a[1]) i--;
    a[0] = i < 0 ? -1 : i;
    return 1;
}
NAT(n_str_lidx_c)
{
    u32 l; u16 *c = str_chars(vm, a[0], &l);
    s32 r = -1;
    for (u32 i = l; i > 0; i--) if (c[i - 1] == (u16)a[1]) { r = (s32)i - 1; break; }
    a[0] = r;
    return 1;
}
NAT(n_str_startswith)
{
    u32 l, pl; u16 *c = str_chars(vm, a[0], &l), *p = str_chars(vm, a[1], &pl);
    if (!p) return nat_npe(vm, t);
    a[0] = pl <= l && !jr_mcmp(c, p, pl * 2u);
    return 1;
}
NAT(n_str_endswith)
{
    u32 l, pl; u16 *c = str_chars(vm, a[0], &l), *p = str_chars(vm, a[1], &pl);
    if (!p) return nat_npe(vm, t);
    a[0] = pl <= l && !jr_mcmp(c + l - pl, p, pl * 2u);
    return 1;
}
NAT(n_str_compareto)
{
    u32 l1, l2; u16 *x = str_chars(vm, a[0], &l1), *y = str_chars(vm, a[1], &l2);
    if (!y) return nat_npe(vm, t);
    u32 n = l1 < l2 ? l1 : l2;
    for (u32 i = 0; i < n; i++) if (x[i] != y[i]) { a[0] = (s32)x[i] - (s32)y[i]; return 1; }
    a[0] = (s32)l1 - (s32)l2;
    return 1;
}
static int str_map(Jvm *vm, JThread *t, s32 *a, int mode)
{
    u32 l; u16 *c = str_chars(vm, a[0], &l);
    u16 *cp = (u16 *)pal_alloc(l * 2u + 2u);
    if (!cp) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    u32 b = 0, e = l;
    if (mode == 2) { while (b < e && c[b] <= ' ') b++; while (e > b && c[e - 1] <= ' ') e--; }
    for (u32 i = b; i < e; i++) {
        u16 ch = c[i];
        if (mode == 0) ch = lc(ch);
        else if (mode == 1) ch = uc(ch);
        else if (mode == 3 && ch == (u16)a[1]) ch = (u16)a[2];
        cp[i - b] = ch;
    }
    a[0] = str_new(vm, cp, e - b);
    pal_free(cp);
    return 1;
}
NAT(n_str_lower) { return str_map(vm, t, a, 0); }
NAT(n_str_upper) { return str_map(vm, t, a, 1); }
NAT(n_str_trim) { return str_map(vm, t, a, 2); }
NAT(n_str_replace) { return str_map(vm, t, a, 3); }
static int str_bytes(Jvm *vm, JThread *t, s32 *a, int utf8)
{
    u32 l; u16 *c = str_chars(vm, a[0], &l);
    u32 n = 0;
    for (u32 i = 0; i < l; i++) n += (!utf8 || c[i] < 0x80) ? 1u : c[i] < 0x800 ? 2u : 3u;
    jref r = arr_new(vm, T_BYTE, n, 0, 0);
    u8 *d = (u8 *)arr_data(vm, r, 0, 0);
    if (!d) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    c = str_chars(vm, a[0], &l);
    u32 k = 0;
    for (u32 i = 0; i < l; i++) {
        u16 ch = c[i];
        if (!utf8 || ch < 0x80) d[k++] = (u8)ch;
        else if (ch < 0x800) { d[k++] = (u8)(0xC0 | (ch >> 6)); d[k++] = (u8)(0x80 | (ch & 0x3F)); }
        else { d[k++] = (u8)(0xE0 | (ch >> 12)); d[k++] = (u8)(0x80 | ((ch >> 6) & 0x3F)); d[k++] = (u8)(0x80 | (ch & 0x3F)); }
    }
    a[0] = r;
    return 1;
}
NAT(n_str_getbytes) { return str_bytes(vm, t, a, 0); }
NAT(n_str_getbytes_e) { return str_bytes(vm, t, a, enc_is_utf8(vm, a[1])); }
NAT(n_str_tochars)
{
    u32 l; str_chars(vm, a[0], &l);
    jref r = arr_new(vm, T_CHAR, l, 0, 0);
    u16 *d = (u16 *)arr_data(vm, r, 0, 0);
    if (!d) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    u16 *c = str_chars(vm, a[0], &l);
    jr_mcpy(d, c, l * 2u);
    a[0] = r;
    return 1;
}
NAT(n_str_getchars)
{
    u32 l, dl; u16 *c = str_chars(vm, a[0], &l), *d = (u16 *)arr_data(vm, a[3], &dl, 0);
    s32 b = a[1], e = a[2], o = a[4];
    if (!d) return nat_npe(vm, t);
    if (b < 0 || e > (s32)l || b > e || o < 0 || (u32)(o + e - b) > dl) return nat_oob(vm, t);
    jr_mcpy(d + o, c + b, (u32)(e - b) * 2u);
    return 0;
}
static jref concat2(Jvm *vm, jref x, jref y)
{
    u32 l1, l2; u16 *p = str_chars(vm, x, &l1); str_chars(vm, y, &l2);
    (void)p;
    jref r = str_new(vm, 0, l1 + l2);
    JObject *o = obj_get(vm, r);
    if (!o) return 0;
    u16 *a1 = str_chars(vm, x, &l1), *a2 = str_chars(vm, y, &l2);
    jr_mcpy(ODATA(o), a1, l1 * 2u);
    jr_mcpy((u16 *)ODATA(o) + l1, a2, l2 * 2u);
    return r;
}
NAT(n_str_concat) { if (!a[1]) return nat_npe(vm, t); a[0] = concat2(vm, a[0], a[1]); return 1; }
NAT(n_str_valueof_i) { a[0] = str_from_int(vm, a[0], 10); return 1; }
NAT(n_str_valueof_j) { a[0] = str_from_int(vm, jl_get(a), 10); return 1; }
NAT(n_str_valueof_c) { u16 c = (u16)a[0]; a[0] = str_new(vm, &c, 1); return 1; }
NAT(n_str_valueof_z) { a[0] = str_from_ascii(vm, a[0] ? "true" : "false"); return 1; }
NAT(n_str_valueof_o) { a[0] = obj_to_string(vm, a[0]); return 1; }
NAT(n_str_valueof_ca)
{
    u32 l; u16 *c = (u16 *)arr_data(vm, a[0], &l, 0);
    if (!c) return nat_npe(vm, t);
    u16 *cp = (u16 *)pal_alloc(l * 2u + 2u);
    if (!cp) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    jr_mcpy(cp, c, l * 2u);
    a[0] = str_new(vm, cp, l);
    pal_free(cp);
    return 1;
}

/* ---------------- StringBuffer ---------------- */
static JSb *sb_of(Jvm *vm, jref r, JObject **po)
{
    JObject *o = obj_get(vm, r);
    if (po) *po = o;
    return (o && o->kind == K_SB) ? (JSb *)ODATA(o) : 0;
}

static int sb_reserve(Jvm *vm, jref r, u32 need, u32 esz)
{
    JObject *o; JSb *s = sb_of(vm, r, &o);
    if (!s) return 0;
    if (need <= s->cap) return 1;
    u32 nc = s->cap * 2u + 16u;
    if (nc < need) nc = need;
    u8 *nb = (u8 *)pal_alloc(nc * esz);
    if (!nb) { gc_run(vm); s = sb_of(vm, r, &o); nb = (u8 *)pal_alloc(nc * esz); if (!nb) return 0; }
    heap_note(vm, nc * esz);
    if (s->buf) { jr_mcpy(nb, s->buf, o->len * esz); pal_free(s->buf); }
    s->buf = (u16 *)(void *)nb; s->cap = nc;
    return 1;
}

static int sb_add(Jvm *vm, JThread *t, jref r, const u16 *c, u32 n)
{
    JObject *o; JSb *s = sb_of(vm, r, &o);
    if (!s) return nat_npe(vm, t);
    if (!n) return 1;
    if (!sb_reserve(vm, r, o->len + n, 2)) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    s = sb_of(vm, r, &o);
    jr_mcpy(s->buf + o->len, c, n * 2u);
    o->len += n;
    return 1;
}

static int sb_add_str(Jvm *vm, JThread *t, jref r, jref str)
{
    u32 l; u16 *c = str_chars(vm, str, &l);
    if (!c) { static const u16 nul[4] = { 'n', 'u', 'l', 'l' }; return sb_add(vm, t, r, nul, 4); }
    if (str == r) return 1;
    u16 *cp = (u16 *)pal_alloc(l * 2u + 2u);
    if (!cp) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    jr_mcpy(cp, c, l * 2u);
    int rc = sb_add(vm, t, r, cp, l);
    pal_free(cp);
    return rc;
}

static int sb_add_ascii(Jvm *vm, JThread *t, jref r, const char *s)
{
    u16 b[72]; u32 n = 0;
    while (s[n] && n < 72) { b[n] = (u8)s[n]; n++; }
    return sb_add(vm, t, r, b, n);
}

NAT(n_sb_init) { (void)vm; return 0; }
NAT(n_sb_init_s) { if (!a[1]) return nat_npe(vm, t); return sb_add_str(vm, t, a[0], a[1]) < 0 ? JN_EXC : 0; }
NAT(n_sb_app_s) { return sb_add_str(vm, t, a[0], a[1]); }
NAT(n_sb_app_i) { char b[16]; fmt_int(a[1], 10, b); return sb_add_ascii(vm, t, a[0], b); }
NAT(n_sb_app_j) { char b[24]; fmt_int(jl_get(a + 1), 10, b); return sb_add_ascii(vm, t, a[0], b); }
NAT(n_sb_app_c) { u16 c = (u16)a[1]; return sb_add(vm, t, a[0], &c, 1); }
NAT(n_sb_app_z) { return sb_add_ascii(vm, t, a[0], a[1] ? "true" : "false"); }
NAT(n_sb_app_o)
{
    jref s = obj_to_string(vm, a[1]);
    tmp_push(vm, s);
    int rc = sb_add_str(vm, t, a[0], s);
    tmp_pop(vm, 1);
    return rc;
}
NAT(n_sb_app_ca)
{
    u32 l; u16 *c = (u16 *)arr_data(vm, a[1], &l, 0);
    if (!c) return nat_npe(vm, t);
    u16 *cp = (u16 *)pal_alloc(l * 2u + 2u);
    if (!cp) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    jr_mcpy(cp, c, l * 2u);
    int rc = sb_add(vm, t, a[0], cp, l);
    pal_free(cp);
    return rc;
}
NAT(n_sb_tostring)
{
    JObject *o; JSb *s = sb_of(vm, a[0], &o);
    if (!s) return nat_npe(vm, t);
    u16 *cp = (u16 *)pal_alloc(o->len * 2u + 2u);
    if (!cp) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    jr_mcpy(cp, s->buf, o->len * 2u);
    a[0] = str_new(vm, cp, o->len);
    pal_free(cp);
    return 1;
}
NAT(n_sb_length) { JObject *o = obj_get(vm, a[0]); a[0] = o ? (s32)o->len : 0; return 1; }
NAT(n_sb_charat)
{
    JObject *o; JSb *s = sb_of(vm, a[0], &o);
    if (!s || (u32)a[1] >= o->len) return vm_throw(vm, t, "java/lang/StringIndexOutOfBoundsException", 0);
    a[0] = s->buf[a[1]];
    return 1;
}
NAT(n_sb_setcharat)
{
    JObject *o; JSb *s = sb_of(vm, a[0], &o);
    if (!s || (u32)a[1] >= o->len) return vm_throw(vm, t, "java/lang/StringIndexOutOfBoundsException", 0);
    s->buf[a[1]] = (u16)a[2];
    return 0;
}
NAT(n_sb_delete)
{
    JObject *o; JSb *s = sb_of(vm, a[0], &o);
    s32 b = a[1], e = a[2];
    if (!s) return nat_npe(vm, t);
    if (e > (s32)o->len) e = (s32)o->len;
    if (b < 0 || b > e) return vm_throw(vm, t, "java/lang/StringIndexOutOfBoundsException", 0);
    for (u32 i = (u32)e; i < o->len; i++) s->buf[i - (u32)(e - b)] = s->buf[i];
    o->len -= (u32)(e - b);
    return 1;
}
NAT(n_sb_delchar) { a[2] = a[1] + 1; return n_sb_delete(vm, t, a); }
NAT(n_sb_setlength)
{
    JObject *o; JSb *s = sb_of(vm, a[0], &o);
    if (!s || a[1] < 0) return nat_npe(vm, t);
    if (!sb_reserve(vm, a[0], (u32)a[1], 2)) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    s = sb_of(vm, a[0], &o);
    for (u32 i = o->len; i < (u32)a[1]; i++) s->buf[i] = 0;
    o->len = (u32)a[1];
    return 0;
}
static int sb_insert(Jvm *vm, JThread *t, s32 *a, const u16 *c, u32 n)
{
    JObject *o; JSb *s = sb_of(vm, a[0], &o);
    if (!s) return nat_npe(vm, t);
    if (a[1] < 0 || (u32)a[1] > o->len) return vm_throw(vm, t, "java/lang/StringIndexOutOfBoundsException", 0);
    if (!sb_reserve(vm, a[0], o->len + n, 2)) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    s = sb_of(vm, a[0], &o);
    for (u32 i = o->len; i > (u32)a[1]; i--) s->buf[i - 1 + n] = s->buf[i - 1];
    jr_mcpy(s->buf + a[1], c, n * 2u);
    o->len += n;
    return 1;
}
NAT(n_sb_insert_c) { u16 c = (u16)a[2]; return sb_insert(vm, t, a, &c, 1); }
NAT(n_sb_insert_s)
{
    u32 l; u16 *c = str_chars(vm, a[2], &l);
    if (!c) return nat_npe(vm, t);
    u16 *cp = (u16 *)pal_alloc(l * 2u + 2u);
    if (!cp) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    jr_mcpy(cp, c, l * 2u);
    int rc = sb_insert(vm, t, a, cp, l);
    pal_free(cp);
    return rc;
}
NAT(n_sb_insert_i) { char b[16]; u16 w[16]; u32 n = fmt_int(a[2], 10, b); for (u32 i = 0; i < n; i++) w[i] = (u8)b[i]; return sb_insert(vm, t, a, w, n); }
NAT(n_sb_reverse)
{
    JObject *o; JSb *s = sb_of(vm, a[0], &o);
    if (!s) return nat_npe(vm, t);
    for (u32 i = 0; i < o->len / 2u; i++) { u16 x = s->buf[i]; s->buf[i] = s->buf[o->len - 1 - i]; s->buf[o->len - 1 - i] = x; }
    return 1;
}

/* ---------------- boxes ---------------- */
static int box_init(Jvm *vm, s32 *a, s64 v)
{
    JObject *o = obj_get(vm, a[0]);
    if (o) {
        jl_set((s32 *)ODATA(o), v);
        const char *n = o->cls ? o->cls->name : "";
        o->etype = (u8)(n[10] == 'C' ? 'C' : n[10] == 'B' && n[11] == 'o' ? 'Z' : n[10] == 'L' ? 'J' : 'I');
    }
    return 0;
}
NAT(n_box_init_i) { return box_init(vm, a, a[1]); }
NAT(n_box_init_j) { return box_init(vm, a, jl_get(a + 1)); }
NAT(n_box_intval) { JObject *o = obj_get(vm, a[0]); a[0] = o ? ((s32 *)ODATA(o))[0] : 0; return 1; }
NAT(n_box_byteval) { JObject *o = obj_get(vm, a[0]); a[0] = o ? (s8)((s32 *)ODATA(o))[0] : 0; return 1; }
NAT(n_box_shortval) { JObject *o = obj_get(vm, a[0]); a[0] = o ? (s16)((s32 *)ODATA(o))[0] : 0; return 1; }
NAT(n_box_charval) { JObject *o = obj_get(vm, a[0]); a[0] = o ? (u16)((s32 *)ODATA(o))[0] : 0; return 1; }
NAT(n_box_longval) { JObject *o = obj_get(vm, a[0]); s64 v = o ? jl_get((s32 *)ODATA(o)) : 0; jl_set(a, v); return 2; }
NAT(n_int_tostr_i) { a[0] = str_from_int(vm, a[0], 10); return 1; }
NAT(n_int_tostr_ii) { a[0] = str_from_int(vm, a[0], (a[1] >= 2 && a[1] <= 36) ? (u32)a[1] : 10); return 1; }
NAT(n_int_tohex) { a[0] = str_from_int(vm, (s64)(u32)a[0], 16); return 1; }
NAT(n_int_tobin) { a[0] = str_from_int(vm, (s64)(u32)a[0], 2); return 1; }
NAT(n_long_tostr) { a[0] = str_from_int(vm, jl_get(a), 10); return 1; }

static int parse_num(Jvm *vm, JThread *t, jref s, s32 radix, s64 *out)
{
    u32 l; u16 *c = str_chars(vm, s, &l);
    if (!c) return nat_npe(vm, t);
    if (radix < 2 || radix > 36) radix = 10;
    u32 i = 0; int neg = 0;
    if (l && (c[0] == '-' || c[0] == '+')) { neg = c[0] == '-'; i = 1; }
    if (i >= l) return vm_throw(vm, t, "java/lang/NumberFormatException", 0);
    s64 v = 0;
    for (; i < l; i++) {
        u16 ch = c[i];
        s32 d = (ch >= '0' && ch <= '9') ? ch - '0' : (ch >= 'a' && ch <= 'z') ? ch - 'a' + 10 : (ch >= 'A' && ch <= 'Z') ? ch - 'A' + 10 : 99;
        if (d >= radix) return vm_throw(vm, t, "java/lang/NumberFormatException", 0);
        v = v * radix + d;
    }
    *out = neg ? -v : v;
    return 0;
}
NAT(n_int_parse) { s64 v; if (parse_num(vm, t, a[0], 10, &v)) return JN_EXC; a[0] = (s32)v; return 1; }
NAT(n_int_parse_r) { s64 v; if (parse_num(vm, t, a[0], a[1], &v)) return JN_EXC; a[0] = (s32)v; return 1; }
NAT(n_long_parse) { s64 v; if (parse_num(vm, t, a[0], 10, &v)) return JN_EXC; jl_set(a, v); return 2; }
NAT(n_int_valueof)
{
    s64 v;
    if (parse_num(vm, t, a[0], 10, &v)) return JN_EXC;
    jref r = inst_new(vm, cls_find_z(vm, "java/lang/Integer"));
    JObject *o = obj_get(vm, r);
    if (o) { jl_set((s32 *)ODATA(o), (s32)v); o->etype = 'I'; }
    a[0] = r;
    return 1;
}
NAT(n_chr_isdigit) { a[0] = a[0] >= '0' && a[0] <= '9'; return 1; }
NAT(n_chr_isupper) { a[0] = a[0] >= 'A' && a[0] <= 'Z'; return 1; }
NAT(n_chr_islower) { a[0] = a[0] >= 'a' && a[0] <= 'z'; return 1; }
NAT(n_chr_tolower) { a[0] = lc((u16)a[0]); return 1; }
NAT(n_chr_toupper) { a[0] = uc((u16)a[0]); return 1; }
NAT(n_chr_digit)
{
    s32 c = a[0], r = a[1];
    s32 d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'z') ? c - 'a' + 10 : (c >= 'A' && c <= 'Z') ? c - 'A' + 10 : -1;
    a[0] = (d >= 0 && d < r) ? d : -1;
    return 1;
}

/* ---------------- Math ---------------- */
NAT(n_math_abs_i) { a[0] = a[0] < 0 ? (s32)(0u - (u32)a[0]) : a[0]; return 1; }
NAT(n_math_abs_j) { s64 v = jl_get(a); jl_set(a, v < 0 ? (s64)(0ull - (u64)v) : v); return 2; }
NAT(n_math_min_i) { a[0] = a[0] < a[1] ? a[0] : a[1]; return 1; }
NAT(n_math_max_i) { a[0] = a[0] > a[1] ? a[0] : a[1]; return 1; }
NAT(n_math_min_j) { s64 x = jl_get(a), y = jl_get(a + 2); jl_set(a, x < y ? x : y); return 2; }
NAT(n_math_max_j) { s64 x = jl_get(a), y = jl_get(a + 2); jl_set(a, x > y ? x : y); return 2; }

/* ---------------- System / Runtime ---------------- */
NAT(n_sys_time) { jl_set(a, vm->epoch_ms + (s64)vm_now(vm)); return 2; }
NAT(n_sys_gc) { vm->gc_request = 1; return 0; }
NAT(n_sys_exit) { vm->running = 0; return 0; }
NAT(n_sys_arraycopy)
{
    JObject *s = obj_get(vm, a[0]), *d = obj_get(vm, a[2]);
    s32 sp = a[1], dp = a[3], n = a[4];
    if (!s || !d) return nat_npe(vm, t);
    if (s->kind != K_ARR || d->kind != K_ARR || arr_esize(s->etype) != arr_esize(d->etype) ||
        (s->etype == T_REF) != (d->etype == T_REF))
        return vm_throw(vm, t, "java/lang/ArrayStoreException", 0);
    if (n < 0 || sp < 0 || dp < 0 || (u32)sp + (u32)n > s->len || (u32)dp + (u32)n > d->len) return nat_oob(vm, t);
    u32 es = arr_esize(s->etype), bytes = (u32)n * es;
    u8 *src = (u8 *)ODATA(s) + (u32)sp * es, *dst = (u8 *)ODATA(d) + (u32)dp * es;
    if (dst > src && dst < src + bytes) { while (bytes--) dst[bytes] = src[bytes]; }
    else jr_mcpy(dst, src, bytes);
    return 0;
}
NAT(n_sys_getprop)
{
    char k[40];
    str_to_ascii(vm, a[0], k, sizeof(k));
    const char *v = 0;
    if (jr_streq(k, "microedition.platform")) v = "Nokia6630/JRun";
    else if (jr_streq(k, "microedition.locale")) v = "en";
    else if (jr_streq(k, "microedition.configuration")) v = "CLDC-1.1";
    else if (jr_streq(k, "microedition.profiles")) v = "MIDP-2.0";
    else if (jr_streq(k, "microedition.encoding")) v = "ISO-8859-1";
    else if (jr_streq(k, "microedition.m3g.version")) v = "1.1";
    a[0] = v ? str_from_ascii(vm, v) : 0;
    return 1;
}
NAT(n_rt_get) { a[0] = inst_new(vm, cls_find_z(vm, "java/lang/Runtime")); return 1; }
NAT(n_rt_free) { jl_set(a, 1024 * 1024); return 2; }
NAT(n_rt_total) { jl_set(a, 2048 * 1024); return 2; }

/* ---------------- Thread ---------------- */
NAT(n_thr_init_r)
{
    JObject *o = obj_get(vm, a[0]);
    if (o && o->kind == K_INST && o->len) ((s32 *)ODATA(o))[0] = a[1];
    return 0;
}

static JMethod *run_target(Jvm *vm, jref thr, jref *recv)
{
    static const u8 rn[] = { 'r', 'u', 'n' }, rd[] = { '(', ')', 'V' };
    u32 h = nd_hash(rn, 3, rd, 3);
    JObject *o = obj_get(vm, thr);
    if (!o) return 0;
    JMethod *m = cls_vmethod(o->cls, rn, 3, rd, 3, h);
    if (m && m->code) { *recv = thr; return m; }
    jref r = (o->kind == K_INST && o->len) ? ((s32 *)ODATA(o))[0] : 0;
    JObject *ro = obj_get(vm, r);
    if (!ro) return 0;
    m = cls_vmethod(ro->cls, rn, 3, rd, 3, h);
    if (m && m->code) { *recv = r; return m; }
    return 0;
}

NAT(n_thr_start)
{
    jref recv = 0;
    JMethod *m = run_target(vm, a[0], &recv);
    if (!m) return 0;
    JThread *nt = thr_new(vm, a[0]);
    if (!nt) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    s32 arg = recv;
    thr_push(vm, nt, m, &arg, 1);
    return 0;
}
NAT(n_thr_run)
{
    jref recv = 0;
    JMethod *m = run_target(vm, a[0], &recv);
    if (m && recv != a[0]) {
        t->frames[t->fp].sp = a;
        s32 arg = recv;
        thr_push(vm, t, m, &arg, 1);
    }
    return 0;
}
NAT(n_thr_sleep)
{
    s64 ms = jl_get(a);
    if (ms <= 0) { t->yield = 1; return 0; }
    if (ms > 600000) ms = 600000;
    t->state = TS_SLEEP;
    t->wake_at = vm_now(vm) + (u32)ms;
    return JN_YIELD;
}
NAT(n_thr_yield) { t->yield = 1; return 0; }
NAT(n_thr_current)
{
    if (!t->obj) t->obj = inst_new(vm, vm->cls_thread);
    a[0] = t->obj;
    return 1;
}
NAT(n_thr_alive)
{
    s32 r = 0;
    for (JThread *x = vm->threads; x; x = x->next) if (x->obj == a[0] && x->state != TS_DEAD && x->fp >= 0) r = 1;
    a[0] = r;
    return 1;
}
NAT(n_thr_join)
{
    for (JThread *x = vm->threads; x; x = x->next) {
        if (x->obj == a[0] && x != t && x->state != TS_DEAD && x->fp >= 0) {
            t->frames[t->fp].pc -= 3; /* re-execute invokevirtual after waking */
            t->state = TS_SLEEP; t->wake_at = vm_now(vm) + 10;
            return JN_YIELD;
        }
    }
    return 0;
}

/* ---------------- Throwable ---------------- */
NAT(n_thw_init_s)
{
    JObject *o = obj_get(vm, a[0]);
    if (o && o->kind == K_INST && o->len) ((s32 *)ODATA(o))[0] = a[1];
    return 0;
}
NAT(n_thw_getmsg)
{
    JObject *o = obj_get(vm, a[0]);
    a[0] = (o && o->kind == K_INST && o->len) ? ((s32 *)ODATA(o))[0] : 0;
    return 1;
}
NAT(n_thw_print)
{
#ifdef JR_HOST
    char b[100];
    jref s = obj_to_string(vm, a[0]);
    str_to_ascii(vm, s, b, sizeof(b));
    JLOG("printStackTrace: %s\n", b);
#endif
    return 0;
}

/* ---------------- java.util.Random (exact JDK LCG) ---------------- */
static u64 *rnd_seed(Jvm *vm, jref r)
{
    JObject *o = obj_get(vm, r);
    return o ? (u64 *)ODATA(o) : &vm->rng;
}
static s32 rnd_next(u64 *seed, int bits)
{
    *seed = (*seed * 0x5DEECE66DULL + 0xBULL) & ((1ULL << 48) - 1);
    return (s32)(*seed >> (48 - bits));
}
NAT(n_rnd_init)
{
    vm->rng = vm->rng * 6364136223846793005ULL + 1442695040888963407ULL + vm_now(vm);
    *rnd_seed(vm, a[0]) = (vm->rng ^ 0x5DEECE66DULL) & ((1ULL << 48) - 1);
    return 0;
}
NAT(n_rnd_init_j) { *rnd_seed(vm, a[0]) = ((u64)jl_get(a + 1) ^ 0x5DEECE66DULL) & ((1ULL << 48) - 1); return 0; }
NAT(n_rnd_setseed) { return n_rnd_init_j(vm, t, a); }
NAT(n_rnd_nextint) { a[0] = rnd_next(rnd_seed(vm, a[0]), 32); return 1; }
NAT(n_rnd_nextint_n)
{
    s32 n = a[1];
    u64 *sd = rnd_seed(vm, a[0]);
    if (n <= 0) return vm_throw(vm, t, "java/lang/IllegalArgumentException", 0);
    if ((n & -n) == n) { a[0] = (s32)(((s64)n * (s64)rnd_next(sd, 31)) >> 31); return 1; }
    s32 bits, val;
    do { bits = rnd_next(sd, 31); val = bits % n; } while (bits - val + (n - 1) < 0);
    a[0] = val;
    return 1;
}
NAT(n_rnd_nextlong)
{
    u64 *sd = rnd_seed(vm, a[0]);
    s64 hi = rnd_next(sd, 32);
    s64 lo = rnd_next(sd, 32);
    jl_set(a, (s64)((u64)hi << 32) + lo);
    return 2;
}

/* ---------------- Hashtable ---------------- */
static JHash *ht_of(Jvm *vm, jref r) { JObject *o = obj_get(vm, r); return (o && o->kind == K_HASH) ? (JHash *)ODATA(o) : 0; }
static s32 ht_find(Jvm *vm, JHash *h, jref k)
{
    for (u32 i = 0; i < h->cnt; i++) if (obj_equals(vm, h->keys[i], k)) return (s32)i;
    return -1;
}
NAT(n_ht_put)
{
    JHash *h = ht_of(vm, a[0]);
    if (!h || !a[1] || !a[2]) return nat_npe(vm, t);
    s32 i = ht_find(vm, h, a[1]);
    if (i >= 0) { jref old = h->vals[i]; h->vals[i] = a[2]; a[0] = old; return 1; }
    if (h->cnt == h->cap) {
        u32 nc = h->cap ? h->cap * 2u : 8u;
        jref *nk = (jref *)pal_alloc(nc * 4u), *nv = (jref *)pal_alloc(nc * 4u);
        if (!nk || !nv) { pal_free(nk); pal_free(nv); return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0); }
        h = ht_of(vm, a[0]);
        if (h->cnt) { jr_mcpy(nk, h->keys, h->cnt * 4u); jr_mcpy(nv, h->vals, h->cnt * 4u); }
        pal_free(h->keys); pal_free(h->vals);
        h->keys = nk; h->vals = nv; h->cap = nc;
    }
    h->keys[h->cnt] = a[1]; h->vals[h->cnt] = a[2]; h->cnt++;
    a[0] = 0;
    return 1;
}
NAT(n_ht_get) { JHash *h = ht_of(vm, a[0]); s32 i = (h && a[1]) ? ht_find(vm, h, a[1]) : -1; a[0] = i >= 0 ? h->vals[i] : 0; return 1; }
NAT(n_ht_contains) { JHash *h = ht_of(vm, a[0]); a[0] = (h && a[1]) ? ht_find(vm, h, a[1]) >= 0 : 0; return 1; }
NAT(n_ht_remove)
{
    JHash *h = ht_of(vm, a[0]);
    s32 i = (h && a[1]) ? ht_find(vm, h, a[1]) : -1;
    a[0] = 0;
    if (i < 0) return 1;
    a[0] = h->vals[i];
    h->cnt--;
    h->keys[i] = h->keys[h->cnt]; h->vals[i] = h->vals[h->cnt];
    return 1;
}
NAT(n_ht_size) { JHash *h = ht_of(vm, a[0]); a[0] = h ? (s32)h->cnt : 0; return 1; }
NAT(n_ht_isempty) { JHash *h = ht_of(vm, a[0]); a[0] = !h || !h->cnt; return 1; }
NAT(n_ht_clear) { JHash *h = ht_of(vm, a[0]); if (h) h->cnt = 0; return 0; }

/* Enumerations snapshot the keys or values into a Vector-backed enumeration */
static int make_enum(Jvm *vm, JThread *t, s32 *a, int what)
{
    JObject *o = obj_get(vm, a[0]);
    if (!o) return nat_npe(vm, t);
    u32 n = (o->kind == K_HASH) ? ((JHash *)ODATA(o))->cnt : o->len;
    jref arr = arr_new(vm, T_REF, n, 0, 0);
    if (!arr && n) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    tmp_push(vm, arr);
    jref e = obj_new(vm, cls_find_z(vm, "java/util/Enumeration"), K_ENUM, sizeof(JEnum));
    tmp_pop(vm, 1);
    JObject *eo = obj_get(vm, e);
    if (!eo) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    o = obj_get(vm, a[0]);
    s32 *d = (s32 *)arr_data(vm, arr, 0, 0);
    for (u32 i = 0; i < n; i++) {
        if (o->kind == K_HASH) d[i] = what ? ((JHash *)ODATA(o))->vals[i] : ((JHash *)ODATA(o))->keys[i];
        else d[i] = ((JVec *)ODATA(o))->data[i];
    }
    ((JEnum *)ODATA(eo))->src = arr;
    a[0] = e;
    return 1;
}
NAT(n_ht_keys) { return make_enum(vm, t, a, 0); }
NAT(n_ht_elements) { return make_enum(vm, t, a, 1); }
NAT(n_enum_has)
{
    JObject *o = obj_get(vm, a[0]);
    JEnum *e = o ? (JEnum *)ODATA(o) : 0;
    u32 n = 0;
    if (e) arr_data(vm, e->src, &n, 0);
    a[0] = e && e->pos < n;
    return 1;
}
NAT(n_enum_next)
{
    JObject *o = obj_get(vm, a[0]);
    JEnum *e = o ? (JEnum *)ODATA(o) : 0;
    u32 n = 0;
    s32 *d = e ? (s32 *)arr_data(vm, e->src, &n, 0) : 0;
    if (!d || e->pos >= n) return vm_throw(vm, t, "java/util/NoSuchElementException", 0);
    a[0] = d[e->pos++];
    return 1;
}

/* ---------------- Vector / Stack ---------------- */
static JVec *vec_of(Jvm *vm, jref r, JObject **po)
{
    JObject *o = obj_get(vm, r);
    if (po) *po = o;
    return (o && o->kind == K_VEC) ? (JVec *)ODATA(o) : 0;
}
static int vec_reserve(Jvm *vm, jref r, u32 need)
{
    JObject *o; JVec *v = vec_of(vm, r, &o);
    if (!v) return 0;
    if (need <= v->cap) return 1;
    u32 nc = v->cap ? v->cap * 2u : 10u;
    if (nc < need) nc = need;
    jref *nd = (jref *)pal_alloc(nc * 4u);
    if (!nd) return 0;
    if (v->data) { jr_mcpy(nd, v->data, o->len * 4u); pal_free(v->data); }
    v->data = nd; v->cap = nc;
    return 1;
}
NAT(n_vec_add)
{
    JObject *o;
    if (!vec_of(vm, a[0], &o)) return nat_npe(vm, t);
    if (!vec_reserve(vm, a[0], o->len + 1)) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    JVec *v = vec_of(vm, a[0], &o);
    v->data[o->len++] = a[1];
    return 0;
}
NAT(n_vec_push) { jref x = a[1]; int r = n_vec_add(vm, t, a); if (r < 0) return r; a[0] = x; return 1; }
NAT(n_vec_add_z) { int r = n_vec_add(vm, t, a); if (r < 0) return r; a[0] = 1; return 1; }
NAT(n_vec_at)
{
    JObject *o; JVec *v = vec_of(vm, a[0], &o);
    if (!v || (u32)a[1] >= o->len) return nat_oob(vm, t);
    a[0] = v->data[a[1]];
    return 1;
}
NAT(n_vec_set)
{
    JObject *o; JVec *v = vec_of(vm, a[0], &o);
    if (!v || (u32)a[2] >= o->len) return nat_oob(vm, t);
    v->data[a[2]] = a[1];
    return 0;
}
NAT(n_vec_insert)
{
    JObject *o;
    if (!vec_of(vm, a[0], &o)) return nat_npe(vm, t);
    if ((u32)a[2] > o->len) return nat_oob(vm, t);
    if (!vec_reserve(vm, a[0], o->len + 1)) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    JVec *v = vec_of(vm, a[0], &o);
    for (u32 i = o->len; i > (u32)a[2]; i--) v->data[i] = v->data[i - 1];
    v->data[a[2]] = a[1];
    o->len++;
    return 0;
}
NAT(n_vec_size) { JObject *o; a[0] = vec_of(vm, a[0], &o) ? (s32)o->len : 0; return 1; }
NAT(n_vec_isempty) { JObject *o; a[0] = !vec_of(vm, a[0], &o) || !o->len; return 1; }
static void vec_remove_at(JObject *o, JVec *v, u32 i)
{
    for (u32 k = i + 1; k < o->len; k++) v->data[k - 1] = v->data[k];
    o->len--;
}
NAT(n_vec_removeat)
{
    JObject *o; JVec *v = vec_of(vm, a[0], &o);
    if (!v || (u32)a[1] >= o->len) return nat_oob(vm, t);
    vec_remove_at(o, v, (u32)a[1]);
    return 0;
}
NAT(n_vec_removeall) { JObject *o; if (vec_of(vm, a[0], &o)) o->len = 0; return 0; }
static s32 vec_index(Jvm *vm, jref r, jref x, s32 from)
{
    JObject *o; JVec *v = vec_of(vm, r, &o);
    if (!v) return -1;
    for (u32 i = from < 0 ? 0 : (u32)from; i < o->len; i++) if (v->data[i] == x || obj_equals(vm, v->data[i], x)) return (s32)i;
    return -1;
}
NAT(n_vec_indexof) { a[0] = vec_index(vm, a[0], a[1], 0); return 1; }
NAT(n_vec_indexof_i) { a[0] = vec_index(vm, a[0], a[1], a[2]); return 1; }
NAT(n_vec_contains) { a[0] = vec_index(vm, a[0], a[1], 0) >= 0; return 1; }
NAT(n_vec_removeel)
{
    s32 i = vec_index(vm, a[0], a[1], 0);
    JObject *o; JVec *v = vec_of(vm, a[0], &o);
    if (i >= 0 && v) vec_remove_at(o, v, (u32)i);
    a[0] = i >= 0;
    return 1;
}
NAT(n_vec_first)
{
    JObject *o; JVec *v = vec_of(vm, a[0], &o);
    if (!v || !o->len) return vm_throw(vm, t, "java/util/NoSuchElementException", 0);
    a[0] = v->data[0];
    return 1;
}
NAT(n_vec_last)
{
    JObject *o; JVec *v = vec_of(vm, a[0], &o);
    if (!v || !o->len) return vm_throw(vm, t, "java/util/NoSuchElementException", 0);
    a[0] = v->data[o->len - 1];
    return 1;
}
NAT(n_vec_pop)
{
    JObject *o; JVec *v = vec_of(vm, a[0], &o);
    if (!v || !o->len) return vm_throw(vm, t, "java/util/EmptyStackException", 0);
    a[0] = v->data[--o->len];
    return 1;
}
NAT(n_vec_setsize)
{
    JObject *o;
    if (!vec_of(vm, a[0], &o) || a[1] < 0) return nat_npe(vm, t);
    if (!vec_reserve(vm, a[0], (u32)a[1])) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    JVec *v = vec_of(vm, a[0], &o);
    for (u32 i = o->len; i < (u32)a[1]; i++) v->data[i] = 0;
    o->len = (u32)a[1];
    return 0;
}
NAT(n_vec_copyinto)
{
    JObject *o; JVec *v = vec_of(vm, a[0], &o);
    u32 n; s32 *d = (s32 *)arr_data(vm, a[1], &n, 0);
    if (!v || !d) return nat_npe(vm, t);
    if (n < o->len) return nat_oob(vm, t);
    jr_mcpy(d, v->data, o->len * 4u);
    return 0;
}
NAT(n_vec_elements) { return make_enum(vm, t, a, 0); }

/* ---------------- InputStream family ---------------- */
static JStream *st_of(Jvm *vm, jref r)
{
    for (int d = 0; d < 8; d++) {
        JObject *o = obj_get(vm, r);
        if (!o || o->kind != K_IS) return 0;
        JStream *s = (JStream *)ODATA(o);
        if (!s->inner) return s;
        r = s->inner;
    }
    return 0;
}
static const u8 *st_data(Jvm *vm, JStream *s)
{
    if (s->arr) { u8 *d = (u8 *)arr_data(vm, s->arr, 0, 0); return d ? d + s->off : 0; }
    return s->buf;
}
NAT(n_is_read)
{
    JStream *s = st_of(vm, a[0]);
    if (!s) return nat_npe(vm, t);
    const u8 *d = st_data(vm, s);
    a[0] = (d && s->pos < s->len) ? d[s->pos++] : -1;
    return 1;
}
static int is_read_arr(Jvm *vm, JThread *t, s32 *a, s32 off, s32 len)
{
    JStream *s = st_of(vm, a[0]);
    u32 bl; u8 *b = (u8 *)arr_data(vm, a[1], &bl, 0);
    if (!s || !b) return nat_npe(vm, t);
    if (off < 0 || len < 0 || (u32)off + (u32)len > bl) return nat_oob(vm, t);
    const u8 *d = st_data(vm, s);
    u32 av = s->len - s->pos;
    if (!len) { a[0] = 0; return 1; }
    if (!av || !d) { a[0] = -1; return 1; }
    u32 n = (u32)len < av ? (u32)len : av;
    jr_mcpy(b + off, d + s->pos, n);
    s->pos += n;
    a[0] = (s32)n;
    return 1;
}
NAT(n_is_read_b) { u32 bl; if (!arr_data(vm, a[1], &bl, 0)) return nat_npe(vm, t); return is_read_arr(vm, t, a, 0, (s32)bl); }
NAT(n_is_read_bii) { return is_read_arr(vm, t, a, a[2], a[3]); }
NAT(n_is_skip)
{
    JStream *s = st_of(vm, a[0]);
    s64 n = jl_get(a + 1);
    if (!s) return nat_npe(vm, t);
    u32 av = s->len - s->pos;
    if (n < 0) n = 0;
    if ((u64)n > av) n = av;
    s->pos += (u32)n;
    jl_set(a, n);
    return 2;
}
NAT(n_is_skipbytes) { JStream *s = st_of(vm, a[0]); if (!s) return nat_npe(vm, t); u32 av = s->len - s->pos, n = a[1] < 0 ? 0 : (u32)a[1]; if (n > av) n = av; s->pos += n; a[0] = (s32)n; return 1; }
NAT(n_is_avail) { JStream *s = st_of(vm, a[0]); a[0] = s ? (s32)(s->len - s->pos) : 0; return 1; }
NAT(n_is_close)
{
    JStream *s = st_of(vm, a[0]);
    if (s && s->buf) { pal_free(s->buf); s->buf = 0; s->len = s->pos = 0; }
    return 0;
}
NAT(n_is_mark) { JStream *s = st_of(vm, a[0]); if (s) s->mark = s->pos; return 0; }
NAT(n_is_reset) { JStream *s = st_of(vm, a[0]); if (s) s->pos = s->mark; return 0; }
NAT(n_bais_init)
{
    JObject *o = obj_get(vm, a[0]);
    u32 n;
    if (!arr_data(vm, a[1], &n, 0)) return nat_npe(vm, t);
    JStream *s = (JStream *)ODATA(o);
    s->arr = a[1]; s->off = 0; s->len = n;
    return 0;
}
NAT(n_bais_init_ii)
{
    JObject *o = obj_get(vm, a[0]);
    u32 n;
    if (!arr_data(vm, a[1], &n, 0)) return nat_npe(vm, t);
    s32 off = a[2], len = a[3];
    if (off < 0) off = 0;
    if ((u32)off > n) off = (s32)n;
    if (len < 0 || (u32)off + (u32)len > n) len = (s32)(n - (u32)off);
    JStream *s = (JStream *)ODATA(o);
    s->arr = a[1]; s->off = (u32)off; s->len = (u32)len;
    return 0;
}
NAT(n_dis_init) { JObject *o = obj_get(vm, a[0]); ((JStream *)ODATA(o))->inner = a[1]; return 0; }

static int dis_bytes(Jvm *vm, JThread *t, jref r, u8 *out, u32 n)
{
    JStream *s = st_of(vm, r);
    if (!s) return nat_npe(vm, t);
    const u8 *d = st_data(vm, s);
    if (!d || s->len - s->pos < n) { s->pos = s->len; return vm_throw(vm, t, "java/io/EOFException", 0); }
    jr_mcpy(out, d + s->pos, n);
    s->pos += n;
    return 0;
}
NAT(n_dis_byte) { u8 b[1]; if (dis_bytes(vm, t, a[0], b, 1)) return JN_EXC; a[0] = (s8)b[0]; return 1; }
NAT(n_dis_ubyte) { u8 b[1]; if (dis_bytes(vm, t, a[0], b, 1)) return JN_EXC; a[0] = b[0]; return 1; }
NAT(n_dis_bool) { u8 b[1]; if (dis_bytes(vm, t, a[0], b, 1)) return JN_EXC; a[0] = b[0] != 0; return 1; }
NAT(n_dis_short) { u8 b[2]; if (dis_bytes(vm, t, a[0], b, 2)) return JN_EXC; a[0] = (s16)((b[0] << 8) | b[1]); return 1; }
NAT(n_dis_ushort) { u8 b[2]; if (dis_bytes(vm, t, a[0], b, 2)) return JN_EXC; a[0] = (b[0] << 8) | b[1]; return 1; }
NAT(n_dis_int)
{
    u8 b[4];
    if (dis_bytes(vm, t, a[0], b, 4)) return JN_EXC;
    a[0] = (s32)(((u32)b[0] << 24) | ((u32)b[1] << 16) | ((u32)b[2] << 8) | b[3]);
    return 1;
}
NAT(n_dis_long)
{
    u8 b[8];
    if (dis_bytes(vm, t, a[0], b, 8)) return JN_EXC;
    u64 v = 0;
    for (int i = 0; i < 8; i++) v = (v << 8) | b[i];
    jl_set(a, (s64)v);
    return 2;
}
NAT(n_dis_readfully)
{
    u32 bl; u8 *b = (u8 *)arr_data(vm, a[1], &bl, 0);
    if (!b) return nat_npe(vm, t);
    u8 *tmp = (u8 *)pal_alloc(bl + 1);
    if (!tmp) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    int rc = dis_bytes(vm, t, a[0], tmp, bl);
    if (!rc) jr_mcpy(arr_data(vm, a[1], 0, 0), tmp, bl);
    pal_free(tmp);
    return rc ? JN_EXC : 0;
}
NAT(n_dis_readfully_ii)
{
    u32 bl; u8 *b = (u8 *)arr_data(vm, a[1], &bl, 0);
    if (!b) return nat_npe(vm, t);
    if (a[2] < 0 || a[3] < 0 || (u32)a[2] + (u32)a[3] > bl) return nat_oob(vm, t);
    return dis_bytes(vm, t, a[0], b + a[2], (u32)a[3]) ? JN_EXC : 0;
}
NAT(n_dis_utf)
{
    u8 b[2];
    if (dis_bytes(vm, t, a[0], b, 2)) return JN_EXC;
    u32 n = ((u32)b[0] << 8) | b[1];
    JStream *s = st_of(vm, a[0]);
    const u8 *d = st_data(vm, s);
    if (!d || s->len - s->pos < n) return vm_throw(vm, t, "java/io/EOFException", 0);
    u8 *tmp = (u8 *)pal_alloc(n + 1);
    if (!tmp) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    jr_mcpy(tmp, d + s->pos, n);
    s->pos += n;
    a[0] = str_from_utf8(vm, tmp, n);
    pal_free(tmp);
    return 1;
}

/* ---------------- ByteArrayOutputStream / DataOutputStream ---------------- */
static jref os_target(Jvm *vm, jref r)
{
    for (int d = 0; d < 8; d++) {
        JObject *o = obj_get(vm, r);
        if (!o || o->kind != K_SB) return 0;
        if (!((JSb *)ODATA(o))->inner) return r;
        r = ((JSb *)ODATA(o))->inner;
    }
    return 0;
}
static int os_put(Jvm *vm, JThread *t, jref r, const u8 *p, u32 n)
{
    jref tg = os_target(vm, r);
    if (!tg) return nat_npe(vm, t);
    JObject *o = obj_get(vm, tg);
    if (!sb_reserve(vm, tg, o->len + n, 1)) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    o = obj_get(vm, tg);
    JSb *s = (JSb *)ODATA(o);
    jr_mcpy((u8 *)(void *)s->buf + o->len, p, n);
    o->len += n;
    return 0;
}
NAT(n_dos_init) { JObject *o = obj_get(vm, a[0]); ((JSb *)ODATA(o))->inner = a[1]; return 0; }
NAT(n_os_write) { u8 b = (u8)a[1]; return os_put(vm, t, a[0], &b, 1) ? JN_EXC : 0; }
NAT(n_os_write_bii)
{
    u32 bl; u8 *b = (u8 *)arr_data(vm, a[1], &bl, 0);
    if (!b) return nat_npe(vm, t);
    if (a[2] < 0 || a[3] < 0 || (u32)a[2] + (u32)a[3] > bl) return nat_oob(vm, t);
    u8 *tmp = (u8 *)pal_alloc((u32)a[3] + 1);
    if (!tmp) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    jr_mcpy(tmp, b + a[2], (u32)a[3]);
    int rc = os_put(vm, t, a[0], tmp, (u32)a[3]);
    pal_free(tmp);
    return rc ? JN_EXC : 0;
}
NAT(n_os_write_b) { u32 bl; if (!arr_data(vm, a[1], &bl, 0)) return nat_npe(vm, t); a[2] = 0; a[3] = (s32)bl; return n_os_write_bii(vm, t, a); }
NAT(n_dos_short) { u8 b[2] = { (u8)(a[1] >> 8), (u8)a[1] }; return os_put(vm, t, a[0], b, 2) ? JN_EXC : 0; }
NAT(n_dos_int) { u8 b[4] = { (u8)(a[1] >> 24), (u8)(a[1] >> 16), (u8)(a[1] >> 8), (u8)a[1] }; return os_put(vm, t, a[0], b, 4) ? JN_EXC : 0; }
NAT(n_dos_long)
{
    u64 v = (u64)jl_get(a + 1);
    u8 b[8];
    for (int i = 7; i >= 0; i--) { b[i] = (u8)v; v >>= 8; }
    return os_put(vm, t, a[0], b, 8) ? JN_EXC : 0;
}
NAT(n_dos_bool) { u8 b = a[1] ? 1 : 0; return os_put(vm, t, a[0], &b, 1) ? JN_EXC : 0; }
NAT(n_dos_utf)
{
    u32 l; u16 *c = str_chars(vm, a[1], &l);
    if (!c) return nat_npe(vm, t);
    u8 *tmp = (u8 *)pal_alloc(l * 3u + 2u);
    if (!tmp) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    u32 k = 2;
    for (u32 i = 0; i < l; i++) {
        u16 ch = c[i];
        if (ch && ch < 0x80) tmp[k++] = (u8)ch;
        else if (ch < 0x800) { tmp[k++] = (u8)(0xC0 | (ch >> 6)); tmp[k++] = (u8)(0x80 | (ch & 0x3F)); }
        else { tmp[k++] = (u8)(0xE0 | (ch >> 12)); tmp[k++] = (u8)(0x80 | ((ch >> 6) & 0x3F)); tmp[k++] = (u8)(0x80 | (ch & 0x3F)); }
    }
    tmp[0] = (u8)((k - 2) >> 8); tmp[1] = (u8)(k - 2);
    int rc = os_put(vm, t, a[0], tmp, k);
    pal_free(tmp);
    return rc ? JN_EXC : 0;
}
NAT(n_baos_tobytes)
{
    jref tg = os_target(vm, a[0]);
    JObject *o = obj_get(vm, tg);
    if (!o) return nat_npe(vm, t);
    jref r = arr_new(vm, T_BYTE, o->len, 0, 0);
    u8 *d = (u8 *)arr_data(vm, r, 0, 0);
    if (!d) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    o = obj_get(vm, tg);
    jr_mcpy(d, ((JSb *)ODATA(o))->buf, o->len);
    a[0] = r;
    return 1;
}
NAT(n_baos_size) { JObject *o = obj_get(vm, os_target(vm, a[0])); a[0] = o ? (s32)o->len : 0; return 1; }
NAT(n_baos_reset) { JObject *o = obj_get(vm, os_target(vm, a[0])); if (o) o->len = 0; return 0; }

/* ---------------- PrintStream ---------------- */
NAT(n_ps_println_s)
{
#ifdef JR_HOST
    char b[200];
    jref s = obj_to_string(vm, a[1]);
    str_to_ascii(vm, s, b, sizeof(b));
    JLOG("[out] %s\n", b);
#endif
    return 0;
}
NAT(n_ps_println_i)
{
#ifdef JR_HOST
    JLOG("[out] %d\n", (int)a[1]);
#endif
    return 0;
}
NAT(n_sys_out) { a[0] = inst_new(vm, cls_find_z(vm, "java/io/PrintStream")); return 1; }

/* ---------------- Timer / TimerTask ---------------- */
static void timer_add(Jvm *vm, jref timer, jref task, s64 delay_ms, s64 period_ms)
{
    if (!task) return;
    if (delay_ms < 0) delay_ms = 0;
    if (delay_ms > 600000) delay_ms = 600000;
    if (period_ms < 0) period_ms = 0;
    if (period_ms > 600000) period_ms = 600000;
    for (u32 i = 0; i < 16; i++) {
        if (!vm->timers[i].active) {
            vm->timers[i].timer = timer;
            vm->timers[i].task = task;
            vm->timers[i].next_ms = vm_now(vm) + (u32)delay_ms;
            vm->timers[i].period_ms = (u32)period_ms;
            vm->timers[i].active = 1;
            return;
        }
    }
}
static s64 date_delay(Jvm *vm, jref date_ref)
{
    JObject *o = obj_get(vm, date_ref);
    if (!o || o->kind != K_RAND) return 0;
    s64 target;
    jr_mcpy(&target, ODATA(o), 8);
    s64 now = vm->epoch_ms + (s64)vm->clock_ms;
    return target > now ? (target - now) : 0;
}
NAT(n_timer_cancel)   { for (u32 i = 0; i < 16; i++) if (vm->timers[i].timer == a[0]) vm->timers[i].active = 0; return 0; }
NAT(n_timer_sched_l)  { timer_add(vm, a[0], a[1], jl_get(a + 2), 0); return 0; }
NAT(n_timer_sched_ll) { timer_add(vm, a[0], a[1], jl_get(a + 2), jl_get(a + 4)); return 0; }
NAT(n_timer_sched_d)  { timer_add(vm, a[0], a[1], date_delay(vm, a[2]), 0); return 0; }
NAT(n_timer_sched_dl) { timer_add(vm, a[0], a[1], date_delay(vm, a[2]), jl_get(a + 3)); return 0; }
NAT(n_ttask_cancel)
{
    int had = 0;
    for (u32 i = 0; i < 16; i++) if (vm->timers[i].active && vm->timers[i].task == a[0]) { vm->timers[i].active = 0; had = 1; }
    a[0] = had;
    return 1;
}
NAT(n_ttask_time) { jl_set(a, vm->epoch_ms + (s64)vm->clock_ms); return 2; }
