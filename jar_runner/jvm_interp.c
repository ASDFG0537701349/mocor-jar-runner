/* Bytecode interpreter, exception unwinding, green-thread scheduler and VM lifecycle.
 * Non-recursive: Java calls push frames on the thread's own slot stack, so any thread can be
 * suspended between two bytecodes (sleep/wait/yield or end of its time slice). */
#include "jvm.h"

static u16 be16(const u8 *p) { return (u16)(((u16)p[0] << 8) | p[1]); }
static s32 be16s(const u8 *p) { return (s32)(s16)be16(p); }
static s32 be32s(const u8 *p) { return (s32)(((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]); }

#ifndef JR_NO_FLOAT
typedef union { s32 i; float f; } FU;
typedef union { s64 l; double d; } DU;
static float  s2f(s32 v) { FU u; u.i = v; return u.f; }
static s32    f2s(float f) { FU u; u.f = f; return u.i; }
static double l2d_bits(s64 v) { DU u; u.l = v; return u.d; }
static s64    d2l_bits(double d) { DU u; u.d = d; return u.l; }
static s32 f2i_j(double f)
{
    if (f != f) return 0;
    if (f >= 2147483647.0) return 0x7FFFFFFF;
    if (f <= -2147483648.0) return (s32)0x80000000u;
    return (s32)f;
}
static s64 f2l_j(double f)
{
    if (f != f) return 0;
    if (f >= 9223372036854775807.0) return (s64)0x7FFFFFFFFFFFFFFFull;
    if (f <= -9223372036854775808.0) return (s64)0x8000000000000000ull;
    return (s64)f;
}
static double jfmod(double a, double b)
{
    if (b == 0.0 || a != a || b != b) return 0.0 / 0.0;
    double q = a / b;
    s64 qi = (q > 9.0e18 || q < -9.0e18) ? 0 : (s64)q;
    return a - (double)qi * b;
}
static s32 fcmp(double a, double b, s32 nan) { return (a != a || b != b) ? nan : (a > b) ? 1 : (a < b) ? -1 : 0; }
#endif

u32 vm_now(Jvm *vm) { return vm->clock_ms; }

/* ---------------- threads ---------------- */
JThread *thr_new(Jvm *vm, jref obj)
{
    JThread *t = vm->spare;
    if (t) vm->spare = 0;
    else {
        t = (JThread *)pal_alloc(sizeof(JThread));
        if (!t) return 0;
        t->stack = (s32 *)pal_alloc(JR_STACK_SLOTS * 4u);
        if (!t->stack) { pal_free(t); return 0; }
    }
    s32 *st = t->stack;
    jr_mset(t, 0, sizeof(JThread));
    t->stack = st;
    jr_mset(st, 0, JR_STACK_SLOTS * 4u);
    t->stack_end = st + JR_STACK_SLOTS;
    t->fp = -1;
    t->paint_fp = -1;
    t->obj = obj;
    t->next = vm->threads;
    vm->threads = t;
    return t;
}

/* Canvas.paint returned (or died): only now is the frame complete and may be shown */
void paint_done(Jvm *vm, JThread *t)
{
    t->paint_fp = -1;
    vm->painting = 0;
    vm->screen_dirty = 1;
    vm->frame_no++;
}

void thr_free(Jvm *vm, JThread *t)
{
    if (t->paint_fp >= 0) paint_done(vm, t);
    JThread **pp = &vm->threads;
    while (*pp && *pp != t) pp = &(*pp)->next;
    if (*pp) *pp = t->next;
    if (vm->cur == t) vm->cur = 0;
    if (!vm->spare) { vm->spare = t; return; }
    pal_free(t->stack);
    pal_free(t);
}

int thr_push(Jvm *vm, JThread *t, JMethod *m, const s32 *args, u32 nargs)
{
    (void)vm;
    if (!m || !m->code || t->fp + 1 >= JR_MAX_FRAMES) return 0;
    s32 *loc = (t->fp >= 0) ? t->frames[t->fp].sp : t->stack;
    if (loc + m->max_locals + m->max_stack + 2 > t->stack_end) return 0;
    for (u32 i = 0; i < nargs; i++) loc[i] = args[i];
    for (u32 i = nargs; i < m->max_locals; i++) loc[i] = 0;
    JFrame *f = &t->frames[++t->fp];
    f->m = m; f->pc = 0;
    f->locals = loc;
    f->base = loc + m->max_locals;
    f->sp = f->base;
    return 1;
}

int vm_throw(Jvm *vm, JThread *t, const char *cname, const char *msg)
{
    JClass *c = cls_find_z(vm, cname);
    jref e = c ? inst_new(vm, c) : 0;
    if (e && msg) {
        tmp_push(vm, e);
        jref s = str_from_ascii(vm, msg);
        tmp_pop(vm, 1);
        JObject *o = obj_get(vm, e);
        if (o && o->len) ((s32 *)ODATA(o))[0] = s;
    }
    if (!e) e = vm->sys_strings[3]; /* preallocated fallback (OOM) */
    t->exc = e;
    return JN_EXC;
}

/* Find a handler for t->exc; returns 1 if execution can resume in some frame. */
static int unwind(Jvm *vm, JThread *t, int first_exact)
{
    JObject *eo = obj_get(vm, t->exc);
    JClass *ec = eo ? eo->cls : 0;
    int exact = first_exact;
    while (t->fp >= t->min_fp && t->fp >= 0) {
        JFrame *f = &t->frames[t->fp];
        JMethod *m = f->m;
        u32 pc = exact ? f->pc : f->pc - 1;
        exact = 0;
        for (u16 i = 0; i < m->exc_cnt; i++) {
            const u8 *e = m->exc + 8u * i;
            u32 s = be16(e), en = be16(e + 2), h = be16(e + 4);
            u16 ct = be16(e + 6);
            if (pc < s || pc >= en) continue;
            if (ct) {
                JClass *cc = res_class(vm, m->cls, ct);
                if (!cc || !ec || !cls_is_sub(ec, cc)) continue;
            }
            f->sp = f->base;
            *f->sp++ = t->exc;
            f->pc = h;
            t->exc = 0;
            return 1;
        }
        t->fp--;
        if (t->fp < t->paint_fp) paint_done(vm, t);
    }
    vm->uncaught = 1;
    /* an Error the game cannot recover from (OOM, or missing class on the only live thread): tell the host */
    for (JClass *c = ec; c; c = c->super) {
        if (jr_streq(c->name, "java/lang/VirtualMachineError")) vm->fatal = 1;
        else if (jr_streq(c->name, "java/lang/NoClassDefFoundError")) {
            /* Only fatal if no other runnable thread exists (background sound/vendor threads can die safely) */
            int others = 0;
            for (JThread *ot = vm->threads; ot; ot = ot->next)
                if (ot != t && ot->state != TS_DEAD && ot->fp >= 0) { others = 1; break; }
            if (!others) vm->fatal = 1;
        }
    }
    if (!vm->err_code || vm->fatal) {
        int oom = ec && jr_streq(ec->name, "java/lang/OutOfMemoryError");
        const char *w = oom ? "" : vm->missing[0] ? vm->missing : ec ? ec->name : "?";
        u32 n = jr_strlen(w), from = 0;
        if (!vm->missing[0]) for (u32 i = 0; i < n; i++) if (w[i] == '/') from = i + 1;   /* short exception name */
        vm->err_code = oom ? JE_NOMEM : vm->missing[0] ? JE_MISSING : JE_CRASH;
        n -= from; if (n > sizeof(vm->err_what) - 1) n = sizeof(vm->err_what) - 1;
        jr_mcpy(vm->err_what, w + from, n); vm->err_what[n] = 0;
    }
#ifdef JR_HOST
    {
        char msg[64] = "";
        JObject *o = obj_get(vm, t->exc);
        if (o && o->kind == K_INST && o->len) str_to_ascii(vm, ((s32 *)ODATA(o))[0], msg, sizeof(msg));
        JLOG("uncaught %s: %s\n", ec ? ec->name : "?", msg);
    }
#endif
    return 0;
}

static jref multi_new(Jvm *vm, JClass *ac, const u8 *desc, u32 dl, const s32 *counts, u32 dims)
{
    /* desc points at "[[..X" for this level */
    if (counts[0] < 0) return -1;
    u32 n = (u32)counts[0];
    if (dims == 1 || dl < 2) {
        u8 ch = desc[1];
        u8 et = ch == 'Z' ? T_BOOLEAN : ch == 'B' ? T_BYTE : ch == 'C' ? T_CHAR : ch == 'S' ? T_SHORT :
                ch == 'I' ? T_INT : ch == 'J' ? T_LONG : ch == 'F' ? T_FLOAT : ch == 'D' ? T_DOUBLE : T_REF;
        return arr_new(vm, et, n, ac, 0);
    }
    jref outer = arr_new(vm, T_REF, n, ac, (u8)(dims - 1));
    if (!outer) return 0;
    tmp_push(vm, outer);
    for (u32 i = 0; i < n; i++) {
        jref in = multi_new(vm, ac, desc + 1, dl - 1, counts + 1, dims - 1);
        if (in <= 0) { tmp_pop(vm, 1); return in; }
        JObject *o = obj_get(vm, outer);
        ((s32 *)ODATA(o))[i] = in;
    }
    tmp_pop(vm, 1);
    return outer;
}

static int inst_of(Jvm *vm, jref r, JClass *t)
{
    JObject *o = obj_get(vm, r);
    if (!o || !t) return 0;
    if (o->kind == K_ARR) return t->name[0] == '[' || t == vm->cls_object;
    if (!o->cls) return t == vm->cls_object;
    return cls_is_sub(o->cls, t);
}

#ifndef JR_NO_FLOAT
/* float/double bytecodes, out of line: keeps thr_run small enough for one firmware cave */
static s32 *float_op(u8 op, s32 *sp)
{
    switch (op) {
        case 0x62: sp--; sp[-1] = f2s(s2f(sp[-1]) + s2f(sp[0])); break;
        case 0x66: sp--; sp[-1] = f2s(s2f(sp[-1]) - s2f(sp[0])); break;
        case 0x6A: sp--; sp[-1] = f2s(s2f(sp[-1]) * s2f(sp[0])); break;
        case 0x6E: sp--; sp[-1] = f2s(s2f(sp[-1]) / s2f(sp[0])); break;
        case 0x72: sp--; sp[-1] = f2s((float)jfmod(s2f(sp[-1]), s2f(sp[0]))); break;
        case 0x76: sp[-1] ^= (s32)0x80000000u; break;
        case 0x63: sp -= 2; jl_set(sp - 2, d2l_bits(l2d_bits(jl_get(sp - 2)) + l2d_bits(jl_get(sp)))); break;
        case 0x67: sp -= 2; jl_set(sp - 2, d2l_bits(l2d_bits(jl_get(sp - 2)) - l2d_bits(jl_get(sp)))); break;
        case 0x6B: sp -= 2; jl_set(sp - 2, d2l_bits(l2d_bits(jl_get(sp - 2)) * l2d_bits(jl_get(sp)))); break;
        case 0x6F: sp -= 2; jl_set(sp - 2, d2l_bits(l2d_bits(jl_get(sp - 2)) / l2d_bits(jl_get(sp)))); break;
        case 0x73: sp -= 2; jl_set(sp - 2, d2l_bits(jfmod(l2d_bits(jl_get(sp - 2)), l2d_bits(jl_get(sp))))); break;
        case 0x77: sp[-1] ^= (s32)0x80000000u; break;
        case 0x86: sp[-1] = f2s((float)sp[-1]); break;
        case 0x87: { s32 v = sp[-1]; jl_set(sp - 1, d2l_bits((double)v)); sp++; break; }
        case 0x89: sp--; sp[-1] = f2s((float)jl_get(sp - 1)); break;
        case 0x8A: jl_set(sp - 2, d2l_bits((double)jl_get(sp - 2))); break;
        case 0x8B: sp[-1] = f2i_j(s2f(sp[-1])); break;
        case 0x8C: { float f = s2f(sp[-1]); jl_set(sp - 1, f2l_j(f)); sp++; break; }
        case 0x8D: { float f = s2f(sp[-1]); jl_set(sp - 1, d2l_bits((double)f)); sp++; break; }
        case 0x8E: { double d = l2d_bits(jl_get(sp - 2)); sp--; sp[-1] = f2i_j(d); break; }
        case 0x8F: jl_set(sp - 2, f2l_j(l2d_bits(jl_get(sp - 2)))); break;
        case 0x90: { double d = l2d_bits(jl_get(sp - 2)); sp--; sp[-1] = f2s((float)d); break; }
        case 0x95: case 0x96: { float b = s2f(sp[-1]), a = s2f(sp[-2]); sp -= 2; *sp++ = fcmp(a, b, op == 0x95 ? -1 : 1); break; }
        case 0x97: case 0x98: { double b = l2d_bits(jl_get(sp - 2)), a = l2d_bits(jl_get(sp - 4)); sp -= 4; *sp++ = fcmp(a, b, op == 0x97 ? -1 : 1); break; }
        default: break;
    }
    return sp;
}
#endif

#define SAVE()  do { fr->pc = (u32)(ip - code); fr->sp = sp; } while (0)
#define LOAD()  do { fr = &t->frames[t->fp]; m = fr->m; cls = m->cls; code = m->code; ip = code + fr->pc; \
                     sp = fr->sp; lv = fr->locals; } while (0)
#define THROW(name) do { fr->pc = op_pc; fr->sp = sp; vm_throw(vm, t, name, 0); goto exception; } while (0)
#define RET() do { vm->steps_total += budget - steps - 1; return; } while (0)
/* handle -> object, inlined: this is on every array and field access */
#define OBJ(r) ((u32)(r) < vm->obj_cap ? vm->objs[(u32)(r)] : 0)
#define op_pc ((u32)(op_ip - code))
#define BRANCH(off) do { ip = op_ip + (off); } while (0)
/* hot instructions jump straight to the next handler */
#define NEXT() do { if (!steps) goto slice_end; steps--; op_ip = ip; op = *ip++; goto *jump[op]; } while (0)

#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("O2,no-gcse,no-tree-loop-distribute-patterns,no-tree-pre,no-align-functions,no-align-loops,no-align-jumps,no-align-labels")))
#endif
void thr_run(Jvm *vm, JThread *t, u32 steps)
{
    /* threaded dispatch: GCC turned the 200-way switch into a tree of compares */
#define J(l) &&l
    static const void *const jump[256] = {
        J(L_00), J(L_01), J(L_02), J(L_03), J(L_04), J(L_05), J(L_06), J(L_07),
        J(L_08), J(L_09), J(L_0A), J(L_0B), J(L_0C), J(L_0D), J(L_0E), J(L_0F),
        J(L_10), J(L_11), J(L_12), J(L_13), J(L_14), J(L_15), J(L_16), J(L_17),
        J(L_18), J(L_19), J(L_1A), J(L_1B), J(L_1C), J(L_1D), J(L_1E), J(L_1F),
        J(L_20), J(L_21), J(L_22), J(L_23), J(L_24), J(L_25), J(L_26), J(L_27),
        J(L_28), J(L_29), J(L_2A), J(L_2B), J(L_2C), J(L_2D), J(L_2E), J(L_2F),
        J(L_30), J(L_31), J(L_32), J(L_33), J(L_34), J(L_35), J(L_36), J(L_37),
        J(L_38), J(L_39), J(L_3A), J(L_3B), J(L_3C), J(L_3D), J(L_3E), J(L_3F),
        J(L_40), J(L_41), J(L_42), J(L_43), J(L_44), J(L_45), J(L_46), J(L_47),
        J(L_48), J(L_49), J(L_4A), J(L_4B), J(L_4C), J(L_4D), J(L_4E), J(L_4F),
        J(L_50), J(L_51), J(L_52), J(L_53), J(L_54), J(L_55), J(L_56), J(L_57),
        J(L_58), J(L_59), J(L_5A), J(L_5B), J(L_5C), J(L_5D), J(L_5E), J(L_5F),
        J(L_60), J(L_61), J(L_62), J(L_63), J(L_64), J(L_65), J(L_66), J(L_67),
        J(L_68), J(L_69), J(L_6A), J(L_6B), J(L_6C), J(L_6D), J(L_6E), J(L_6F),
        J(L_70), J(L_71), J(L_72), J(L_73), J(L_74), J(L_75), J(L_76), J(L_77),
        J(L_78), J(L_79), J(L_7A), J(L_7B), J(L_7C), J(L_7D), J(L_7E), J(L_7F),
        J(L_80), J(L_81), J(L_82), J(L_83), J(L_84), J(L_85), J(L_86), J(L_87),
        J(L_88), J(L_89), J(L_8A), J(L_8B), J(L_8C), J(L_8D), J(L_8E), J(L_8F),
        J(L_90), J(L_91), J(L_92), J(L_93), J(L_94), J(L_95), J(L_96), J(L_97),
        J(L_98), J(L_99), J(L_9A), J(L_9B), J(L_9C), J(L_9D), J(L_9E), J(L_9F),
        J(L_A0), J(L_A1), J(L_A2), J(L_A3), J(L_A4), J(L_A5), J(L_A6), J(L_A7),
        J(L_A8), J(L_A9), J(L_AA), J(L_AB), J(L_AC), J(L_AD), J(L_AE), J(L_AF),
        J(L_B0), J(L_B1), J(L_B2), J(L_B3), J(L_B4), J(L_B5), J(L_B6), J(L_B7),
        J(L_B8), J(L_B9), J(L_bad), J(L_BB), J(L_BC), J(L_BD), J(L_BE), J(L_BF),
        J(L_C0), J(L_C1), J(L_C2), J(L_C3), J(L_C4), J(L_C5), J(L_C6), J(L_C7),
        J(L_C8), J(L_C9), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad),
        J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad),
        J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad),
        J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad),
        J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad),
        J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad),
        J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad), J(L_bad),
    };
#undef J
    if (t->fp < 0) return;
    u32 budget = steps;
    JFrame *fr; JMethod *m; JClass *cls; const u8 *code; const u8 *ip; s32 *sp; s32 *lv;
    const u8 *op_ip = 0;    /* start of the current instruction */
    u8 op;
    if (t->exc) { if (!unwind(vm, t, 1)) { t->state = TS_DEAD; RET(); } }
    LOAD();
    while (steps--) {
        op_ip = ip;
        op = *ip++;
        goto *jump[op];
        do {
        L_00: break;
        L_01: *sp++ = 0; break;
        L_02: L_03: L_04: L_05: L_06: L_07: L_08: *sp++ = (s32)op - 3; break;
        L_09: L_0A: jl_set(sp, op - 0x09); sp += 2; break;
#ifndef JR_NO_FLOAT
        L_0B: L_0C: L_0D: *sp++ = f2s((float)(op - 0x0B)); break;
        L_0E: L_0F: jl_set(sp, d2l_bits((double)(op - 0x0E))); sp += 2; break;
#endif
        L_10: *sp++ = (s32)(s8)*ip++; NEXT();
        L_11: *sp++ = be16s(ip); ip += 2; break;
        L_12: L_13: {
            u16 idx = (op == 0x12) ? *ip++ : be16(ip);
            if (op == 0x13) ip += 2;
            CpEntry *e = (idx < cls->cp_cnt) ? &cls->cp[idx] : 0;
            s32 v = 0;
            if (e && (e->tag == 3 || e->tag == 4)) v = (s32)e->v;
            else if (e && e->tag == 8) {
                if (!e->rs) {
                    u16 l; const u8 *s = cp_utf(cls, e->a, &l);
                    SAVE();
                    e->v = (u32)str_from_utf8(vm, s ? s : (const u8 *)"", l);
                    e->rs = 1;
                }
                v = (s32)e->v;
            } else if (e && e->tag == 7) {
                v = 0;
            }
            *sp++ = v;
            break;
        }
        L_14: {
            u16 idx = be16(ip); ip += 2;
            if (idx + 1 < cls->cp_cnt) { sp[0] = (s32)cls->cp[idx + 1].v; sp[1] = (s32)cls->cp[idx].v; }
            else { sp[0] = sp[1] = 0; }
            sp += 2;
            break;
        }
        L_15: L_17: L_19: *sp++ = lv[*ip++]; NEXT();
        L_16: L_18: { u8 i = *ip++; sp[0] = lv[i]; sp[1] = lv[i + 1]; sp += 2; break; }
        L_1A: L_22: L_2A: *sp++ = lv[0]; NEXT();
        L_1B: L_23: L_2B: *sp++ = lv[1]; NEXT();
        L_1C: L_24: L_2C: *sp++ = lv[2]; NEXT();
        L_1D: L_25: L_2D: *sp++ = lv[3]; NEXT();
        L_1E: L_1F: L_20: L_21: sp[0] = lv[op - 0x1E]; sp[1] = lv[op - 0x1E + 1]; sp += 2; break;
        L_26: L_27: L_28: L_29: sp[0] = lv[op - 0x26]; sp[1] = lv[op - 0x26 + 1]; sp += 2; break;

        /* array loads */
#define ALOAD(expr) do { s32 idx = sp[-1]; JObject *a = OBJ(sp[-2]); \
        if (!a) goto npe; \
        if ((u32)idx >= a->len) goto aioobe; \
        void *d = ODATA(a); sp--; sp[-1] = (expr); } while (0)
        L_2E: L_30: L_32: ALOAD(((s32 *)d)[idx]); break;
        L_33: ALOAD(((s8 *)d)[idx]); break;
        L_34: ALOAD(((u16 *)d)[idx]); break;
        L_35: ALOAD(((s16 *)d)[idx]); break;
        L_2F: L_31: {
            s32 idx = sp[-1]; JObject *a = OBJ(sp[-2]);
            if (!a) goto npe;
            if ((u32)idx >= a->len) goto aioobe;
            const s32 *p = (const s32 *)ODATA(a) + 2 * idx;
            sp[-2] = p[0]; sp[-1] = p[1];
            break;
        }
        L_36: L_38: L_3A: lv[*ip++] = *--sp; break;
        L_37: L_39: { u8 i = *ip++; sp -= 2; lv[i] = sp[0]; lv[i + 1] = sp[1]; break; }
        L_3B: L_3C: L_3D: L_3E: lv[op - 0x3B] = *--sp; break;
        L_3F: L_40: L_41: L_42: sp -= 2; lv[op - 0x3F] = sp[0]; lv[op - 0x3F + 1] = sp[1]; break;
        L_43: L_44: L_45: L_46: lv[op - 0x43] = *--sp; break;
        L_47: L_48: L_49: L_4A: sp -= 2; lv[op - 0x47] = sp[0]; lv[op - 0x47 + 1] = sp[1]; break;
        L_4B: L_4C: L_4D: L_4E: lv[op - 0x4B] = *--sp; break;

        /* array stores */
        L_50: L_52: {
            s32 idx = sp[-3]; JObject *a = OBJ(sp[-4]);
            if (!a) goto npe;
            if ((u32)idx >= a->len) goto aioobe;
            s32 *p = (s32 *)ODATA(a) + 2 * idx;
            p[0] = sp[-2]; p[1] = sp[-1];
            sp -= 4;
            break;
        }
#define ASTORE(T) do { s32 idx = sp[-2]; JObject *a = OBJ(sp[-3]); \
        if (!a) goto npe; \
        if ((u32)idx >= a->len) goto aioobe; \
        ((T *)ODATA(a))[idx] = (T)sp[-1]; sp -= 3; } while (0)
        L_4F: L_51: L_53: ASTORE(s32); break;
        L_54: ASTORE(s8); break;
        L_55: L_56: ASTORE(u16); break;
        L_57: sp--; break;
        L_58: sp -= 2; break;
        L_59: sp[0] = sp[-1]; sp++; break;
        L_5A: { s32 v1 = sp[-1], v2 = sp[-2]; sp[-2] = v1; sp[-1] = v2; sp[0] = v1; sp++; break; }
        L_5B: { s32 v1 = sp[-1], v2 = sp[-2], v3 = sp[-3]; sp[-3] = v1; sp[-2] = v3; sp[-1] = v2; sp[0] = v1; sp++; break; }
        L_5C: sp[0] = sp[-2]; sp[1] = sp[-1]; sp += 2; break;
        L_5D: { s32 v1 = sp[-1], v2 = sp[-2], v3 = sp[-3];
                     sp[-3] = v2; sp[-2] = v1; sp[-1] = v3; sp[0] = v2; sp[1] = v1; sp += 2; break; }
        L_5E: { s32 v1 = sp[-1], v2 = sp[-2], v3 = sp[-3], v4 = sp[-4];
                     sp[-4] = v2; sp[-3] = v1; sp[-2] = v4; sp[-1] = v3; sp[0] = v2; sp[1] = v1; sp += 2; break; }
        L_5F: { s32 v = sp[-1]; sp[-1] = sp[-2]; sp[-2] = v; break; }

        /* int arithmetic */
        L_60: sp--; sp[-1] = (s32)((u32)sp[-1] + (u32)sp[0]); NEXT();
        L_64: sp--; sp[-1] = (s32)((u32)sp[-1] - (u32)sp[0]); break;
        L_68: sp--; sp[-1] = (s32)((u32)sp[-1] * (u32)sp[0]); break;
        L_6C: L_70: {
            s32 b = sp[-1], a = sp[-2];
            if (!b) THROW("java/lang/ArithmeticException");
            sp--;
            if (b == -1) sp[-1] = (op == 0x6C) ? (s32)(0u - (u32)a) : 0;
            else sp[-1] = (op == 0x6C) ? a / b : a % b;
            break;
        }
        L_74: sp[-1] = (s32)(0u - (u32)sp[-1]); break;
        L_78: sp--; sp[-1] = (s32)((u32)sp[-1] << (sp[0] & 31)); break;
        L_7A: sp--; sp[-1] = sp[-1] >> (sp[0] & 31); break;
        L_7C: sp--; sp[-1] = (s32)((u32)sp[-1] >> (sp[0] & 31)); break;
        L_7E: sp--; sp[-1] &= sp[0]; NEXT();
        L_80: sp--; sp[-1] |= sp[0]; break;
        L_82: sp--; sp[-1] ^= sp[0]; break;

        /* long arithmetic */
        L_61: sp -= 2; jl_set(sp - 2, (s64)((u64)jl_get(sp - 2) + (u64)jl_get(sp))); break;
        L_65: sp -= 2; jl_set(sp - 2, (s64)((u64)jl_get(sp - 2) - (u64)jl_get(sp))); break;
        L_69: sp -= 2; jl_set(sp - 2, (s64)((u64)jl_get(sp - 2) * (u64)jl_get(sp))); break;
        L_6D: L_71: {
            s64 b = jl_get(sp - 2), a = jl_get(sp - 4);
            if (!b) THROW("java/lang/ArithmeticException");
            sp -= 2;
            if (b == -1) jl_set(sp - 2, (op == 0x6D) ? (s64)(0ull - (u64)a) : 0);
            else jl_set(sp - 2, (op == 0x6D) ? a / b : a % b);
            break;
        }
        L_75: jl_set(sp - 2, (s64)(0ull - (u64)jl_get(sp - 2))); break;
        L_79: { s32 s = *--sp; jl_set(sp - 2, (s64)((u64)jl_get(sp - 2) << (s & 63))); break; }
        L_7B: { s32 s = *--sp; jl_set(sp - 2, jl_get(sp - 2) >> (s & 63)); break; }
        L_7D: { s32 s = *--sp; jl_set(sp - 2, (s64)((u64)jl_get(sp - 2) >> (s & 63))); break; }
        L_7F: sp -= 2; sp[-2] &= sp[0]; sp[-1] &= sp[1]; break;
        L_81: sp -= 2; sp[-2] |= sp[0]; sp[-1] |= sp[1]; break;
        L_83: sp -= 2; sp[-2] ^= sp[0]; sp[-1] ^= sp[1]; break;
        L_94: { s64 b = jl_get(sp - 2), a = jl_get(sp - 4); sp -= 4; *sp++ = a > b ? 1 : a < b ? -1 : 0; break; }

#ifndef JR_NO_FLOAT
        L_62: L_66: L_6A: L_6E: L_72: L_76: L_63: L_67: L_6B: L_6F:
        L_73: L_77: L_86: L_87: L_89: L_8A: L_8B: L_8C: L_8D: L_8E:
        L_8F: L_90: L_95: L_96: L_97: L_98: sp = float_op(op, sp); break;
#endif
        L_84: lv[ip[0]] += (s32)(s8)ip[1]; ip += 2; NEXT();
        L_85: { s32 v = sp[-1]; jl_set(sp - 1, (s64)v); sp++; break; }
        L_88: sp--; break; /* l2i: low word already at sp-1 */
        L_91: sp[-1] = (s32)(s8)sp[-1]; break;
        L_92: sp[-1] = (s32)(u16)sp[-1]; break;
        L_93: sp[-1] = (s32)(s16)sp[-1]; break;

        /* branches */
#define IF1(c) do { s32 v = *--sp; if (c) BRANCH(be16s(ip)); else ip += 2; } while (0)
#define IF2(c) do { s32 b = sp[-1], a = sp[-2]; sp -= 2; if (c) BRANCH(be16s(ip)); else ip += 2; } while (0)
        L_99: L_C6: IF1(v == 0); break;
        L_9A: L_C7: IF1(v != 0); break;
        L_9B: IF1(v < 0); break;
        L_9C: IF1(v >= 0); break;
        L_9D: IF1(v > 0); break;
        L_9E: IF1(v <= 0); break;
        L_9F: L_A5: IF2(a == b); break;
        L_A0: L_A6: IF2(a != b); break;
        L_A1: IF2(a < b); break;
        L_A2: IF2(a >= b); break;
        L_A3: IF2(a > b); break;
        L_A4: IF2(a <= b); break;
        L_A7: BRANCH(be16s(ip)); break;
        L_C8: BRANCH(be32s(ip)); break;
        L_A8: *sp++ = (s32)(op_pc + 3); BRANCH(be16s(ip)); break;
        L_C9: *sp++ = (s32)(op_pc + 5); BRANCH(be32s(ip)); break;
        L_A9: ip = code + lv[*ip]; break;
        L_AA: {
            const u8 *p = code + ((op_pc + 4u) & ~3u);
            s32 def = be32s(p), lo = be32s(p + 4), hi = be32s(p + 8), k = *--sp;
            if (k < lo || k > hi) BRANCH(def); else BRANCH(be32s(p + 12 + 4 * (k - lo)));
            break;
        }
        L_AB: {
            const u8 *p = code + ((op_pc + 4u) & ~3u);
            s32 def = be32s(p), n = be32s(p + 4), k = *--sp, lo = 0, hi = n - 1, off = def;
            while (lo <= hi) {
                s32 mid = (lo + hi) >> 1, key = be32s(p + 8 + 8 * mid);
                if (key == k) { off = be32s(p + 12 + 8 * mid); break; }
                if (key < k) lo = mid + 1; else hi = mid - 1;
            }
            BRANCH(off);
            break;
        }

        /* returns */
        L_AC: L_AD: L_AE: L_AF: L_B0: L_B1: {
            u32 n = (op == 0xB1) ? 0 : (op == 0xAD || op == 0xAF) ? 2 : 1;
            s32 r0 = n ? sp[-(s32)n] : 0, r1 = (n == 2) ? sp[-1] : 0;
            s32 *dst = fr->locals;
            t->fp--;
            if (t->fp < t->min_fp || t->fp < 0) {
                if (t->fp < t->paint_fp) paint_done(vm, t);
                t->stack[0] = r0; t->stack[1] = r1;
                if (t->fp < 0) t->state = TS_DEAD;
                RET();
            }
            LOAD();
            sp = dst;
            if (n) *sp++ = r0;
            if (n == 2) *sp++ = r1;
            if (t->fp < t->paint_fp) { paint_done(vm, t); SAVE(); RET(); }   /* show the frame before drawing on */
            break;
        }

        /* fields */
        L_B2: L_B3: L_B4: L_B5: {
            u16 idx = be16(ip);
            CpEntry *e = &cls->cp[idx];
            if (!e->rs) { SAVE(); if (!res_field(vm, cls, idx)) THROW("java/lang/NoSuchFieldError"); }
            u8 ty = (u8)e->x;
            u32 two = (ty == 'J' || ty == 'D');
            s32 *slot;
            if (op <= 0xB3) {
                JClass *oc = (JClass *)e->p;
                if (!(oc->flags & CF_INITED)) {
                    fr->pc = op_pc; fr->sp = sp;
                    if (!cls_init(vm, t, oc)) { LOAD(); break; }
                }
                slot = oc->statics + e->v;
                ip += 2;
                if (op == 0xB2) { *sp++ = slot[0]; if (two) *sp++ = slot[1]; }
                else if (two) { sp -= 2; slot[0] = sp[0]; slot[1] = sp[1]; }
                else slot[0] = *--sp;
            } else if (op == 0xB4) {
                JObject *o = OBJ(sp[-1]);
                if (!o) goto npe;
                ip += 2;
                if (o->kind != K_INST || e->v + two >= o->len) { sp[-1] = 0; if (two) *sp++ = 0; break; }
                slot = (s32 *)ODATA(o) + e->v;
                sp[-1] = slot[0];
                if (two) *sp++ = slot[1];
            } else {
                JObject *o = OBJ(sp[-2 - (s32)two]);
                if (!o) goto npe;
                ip += 2;
                sp -= 2 + two;
                if (o->kind != K_INST || e->v + two >= o->len) break;
                slot = (s32 *)ODATA(o) + e->v;
                slot[0] = sp[1];
                if (two) slot[1] = sp[2];
            }
            break;
        }

        /* invocations */
        L_B6: L_B7: L_B8: L_B9: {
            u16 idx = be16(ip);
            JMRef *r;
            if (cls->cp[idx].rs) r = (JMRef *)cls->cp[idx].p;
            else { SAVE(); r = res_method(vm, cls, idx); }
            if (!r) THROW("java/lang/NoSuchMethodError");
            u32 nargs = r->arg_slots + (op == 0xB8 ? 0u : 1u);
            s32 *args = sp - nargs;
            JMethod *tm = 0;
            NativeFn nf = 0;
            if (op == 0xB8) {
                tm = r->m; nf = r->nf;
                if (tm && !(tm->cls->flags & CF_INITED)) {
                    fr->pc = op_pc; fr->sp = sp;
                    if (!cls_init(vm, t, tm->cls)) { LOAD(); break; }
                }
            } else {
                JObject *o = obj_get(vm, args[0]);
                if (!o) THROW("java/lang/NullPointerException");
                if (op == 0xB7) { tm = r->m; nf = r->nf; }
                else {
                    JClass *oc = o->cls;
                    if (oc == r->ic_cls && r->ic_cls) { tm = r->ic_m; nf = r->ic_nf; }
                    else {
                        tm = (oc && !(oc->flags & CF_LIB)) ? cls_vmethod(oc, r->name, r->nlen, r->desc, r->dlen, r->nd_hash) : 0;
                        if (tm && !tm->code) tm = 0;
                        if (!tm) {
                            nf = oc ? lib_native(oc, r->name, r->nlen, r->desc, r->dlen) : 0;
                            if (!nf) nf = r->nf;
                        }
                        r->ic_cls = oc; r->ic_m = tm; r->ic_nf = nf;
                    }
                }
            }
            ip += (op == 0xB9) ? 4 : 2;
            if (tm && tm->code) {
                if (t->fp + 1 >= JR_MAX_FRAMES || args + tm->max_locals + tm->max_stack + 2 > t->stack_end)
                    THROW("java/lang/StackOverflowError");
                fr->sp = args;
                fr->pc = (u32)(ip - code);
                JFrame *nf2 = &t->frames[++t->fp];
                nf2->m = tm; nf2->pc = 0;
                nf2->locals = args;
                for (u32 i = nargs; i < tm->max_locals; i++) args[i] = 0;
                nf2->base = args + tm->max_locals;
                nf2->sp = nf2->base;
                LOAD();
                break;
            }
            if (nf) {
                fr->sp = sp; fr->pc = (u32)(ip - code);
                vm->cur = t;
                s32 caller_fp = t->fp;
                int rc = nf(vm, t, args);
                if (rc == JN_EXC) { t->fp = caller_fp; fr->pc = op_pc; goto exception; }
                if (t->fp != caller_fp) { /* native pushed a Java frame (paint, <init>, run) */
                    fr->sp = args + (rc > 0 ? rc : 0);
                    LOAD();
                    break;
                }
                if (rc == JN_YIELD) {
                    fr->sp = args + r->ret_slots;
                    LOAD();
                    RET();
                }
                sp = args + rc;
                if (t->yield || t->state != TS_RUN) { SAVE(); RET(); }
                break;
            }
            sp = args;
            for (u32 i = 0; i < r->ret_slots; i++) *sp++ = 0;
            break;
        }

        /* objects */
        L_BB: {
            u16 idx = be16(ip);
            SAVE();
            JClass *c = res_class(vm, cls, idx);
            if (!c) THROW("java/lang/NoClassDefFoundError");
            if (!(c->flags & CF_INITED)) {
                fr->pc = op_pc;
                if (!cls_init(vm, t, c)) { LOAD(); break; }
            }
            jref r = inst_new(vm, c);
            if (!r) THROW("java/lang/OutOfMemoryError");
            ip += 2;
            *sp++ = r;
            break;
        }
        L_BC: {
            u8 et = *ip;
            s32 n = sp[-1];
            if (n < 0) THROW("java/lang/NegativeArraySizeException");
            SAVE();
            jref r = arr_new(vm, et, (u32)n, 0, 0);
            if (!r) THROW("java/lang/OutOfMemoryError");
            ip++;
            sp[-1] = r;
            break;
        }
        L_BD: {
            u16 idx = be16(ip);
            s32 n = sp[-1];
            if (n < 0) THROW("java/lang/NegativeArraySizeException");
            SAVE();
            JClass *ec = res_class(vm, cls, idx);
            u8 dims = (ec && ec->name[0] == '[') ? 1 : 0;
            jref r = arr_new(vm, T_REF, (u32)n, ec, dims);
            if (!r) THROW("java/lang/OutOfMemoryError");
            ip += 2;
            sp[-1] = r;
            break;
        }
        L_C5: {
            u16 idx = be16(ip);
            u8 dims = ip[2];
            SAVE();
            JClass *ac = res_class(vm, cls, idx);
            if (!ac) THROW("java/lang/NoClassDefFoundError");
            sp -= dims;
            for (u32 i = 0; i < dims; i++) if (sp[i] < 0) THROW("java/lang/NegativeArraySizeException");
            jref r = multi_new(vm, ac, (const u8 *)ac->name, ac->nlen, sp, dims);
            if (r <= 0) THROW("java/lang/OutOfMemoryError");
            ip += 3;
            *sp++ = r;
            break;
        }
        L_BE: {
            JObject *o = obj_get(vm, sp[-1]);
            if (!o) THROW("java/lang/NullPointerException");
            sp[-1] = (s32)o->len;
            break;
        }
        L_BF: {
            s32 ex = sp[-1];
            if (!ex) THROW("java/lang/NullPointerException");
            t->exc = ex;
            fr->pc = op_pc; fr->sp = sp;
            goto exception;
        }
        L_C0: L_C1: {
            u16 idx = be16(ip);
            s32 ref = sp[-1];
            JClass *tc;
            if (cls->cp[idx].rs) tc = (JClass *)cls->cp[idx].p;
            else { SAVE(); tc = res_class(vm, cls, idx); }
            ip += 2;
            if (op == 0xC1) { sp[-1] = ref ? inst_of(vm, ref, tc) : 0; break; }
            if (ref && tc && !(tc->flags & CF_LIB) && !inst_of(vm, ref, tc)) { ip -= 2; THROW("java/lang/ClassCastException"); }
            break;
        }
        L_C2: L_C3: {
            s32 ref = *--sp;
            if (!ref) THROW("java/lang/NullPointerException");
            break;
        }
        L_C4: {
            u8 op2 = *ip++;
            u16 i = be16(ip); ip += 2;
            switch (op2) {
                case 0x15: case 0x17: case 0x19: *sp++ = lv[i]; break;
                case 0x16: case 0x18: sp[0] = lv[i]; sp[1] = lv[i + 1]; sp += 2; break;
                case 0x36: case 0x38: case 0x3A: lv[i] = *--sp; break;
                case 0x37: case 0x39: sp -= 2; lv[i] = sp[0]; lv[i + 1] = sp[1]; break;
                case 0x84: lv[i] += be16s(ip); ip += 2; break;
                case 0xA9: ip = code + lv[i]; break;
                default: THROW("java/lang/VerifyError");
            }
            break;
        }
        L_bad:
            JLOG("unsupported opcode 0x%02x in %s.%.*s\n", op, cls->name, (int)m->nlen, m->name);
            THROW("java/lang/VerifyError");
        } while (0);
        continue;
npe:    THROW("java/lang/NullPointerException");
aioobe: THROW("java/lang/ArrayIndexOutOfBoundsException");
exception:
        if (!unwind(vm, t, 1)) { t->state = TS_DEAD; t->fp = -1; RET(); }
        LOAD();
        continue;
    }
slice_end:
    SAVE();
    vm->steps_total += budget;
}
#undef op_pc

/* ---------------- calls from the host side ---------------- */
static int run_sync(Jvm *vm, JThread *t)
{
    u32 guard = 0, t0 = pal_ticks();
    while (t->state == TS_RUN && t->fp >= 0 && guard++ < 60) {
        t->yield = 0;
        thr_run(vm, t, JR_SLICE_STEPS);
        if (pal_ticks() - t0 >= JR_SYNC_WALL) break; /* hard wall-clock guard: never freeze Mocor MMI */
    }
    if (t->fp >= 0 && t->state != TS_DEAD) { t->is_cb = 0; return 1; } /* deferred: runs as a normal thread */
    thr_free(vm, t);
    return 1;
}

static int call_ex(Jvm *vm, jref obj, const char *name, const char *desc, const s32 *args, u32 nargs, int paint)
{
    JObject *o = obj_get(vm, obj);
    if (!o || !o->cls) return 0;
    u32 nl = jr_strlen(name), dl = jr_strlen(desc);
    JMethod *m = cls_vmethod(o->cls, (const u8 *)name, (u16)nl, (const u8 *)desc, (u16)dl,
                             nd_hash((const u8 *)name, (u16)nl, (const u8 *)desc, (u16)dl));
    if (!m || !m->code) return 0;
    JThread *t = thr_new(vm, 0);
    if (!t) return 0;
    t->is_cb = 1;
    s32 a[8];
    a[0] = obj;
    for (u32 i = 0; i < nargs && i < 7; i++) a[i + 1] = args[i];
    if (!thr_push(vm, t, m, a, nargs + 1)) { thr_free(vm, t); return 0; }
    if (paint) { t->paint_fp = 0; vm->painting = 1; vm->paint_t0 = vm->clock_ms; }
    return run_sync(vm, t);
}

int vm_call(Jvm *vm, jref obj, const char *name, const char *desc, const s32 *args, u32 nargs)
{
    return call_ex(vm, obj, name, desc, args, nargs, 0);
}

int vm_paint(Jvm *vm, jref canvas, jref gfx)
{
    return call_ex(vm, canvas, "paint", "(Ljavax/microedition/lcdui/Graphics;)V", &gfx, 1, 1);
}

int vm_call_static(Jvm *vm, JClass *c, const char *name, const char *desc)
{
    JMethod *m = cls_method(c, name, desc);
    JThread *t = thr_new(vm, 0);
    if (!t) return 0;
    if (m && m->code) thr_push(vm, t, m, 0, 0);
    cls_init(vm, t, c);
    if (t->fp < 0) { thr_free(vm, t); return 1; }
    return run_sync(vm, t);
}

/* ---------------- scheduler ---------------- */
void vm_schedule(Jvm *vm, u32 max_steps)
{
    u32 start = vm->steps_total, idle_rounds = 0, wall0 = pal_ticks();
    for (;;) {
        int ran = 0, busy = 0;   /* busy: a thread ran and did not yield */
        u32 now = vm_now(vm);
        for (u32 ti = 0; ti < 16; ti++) {
            if (!vm->timers[ti].active) continue;
            if ((s32)(now - vm->timers[ti].next_ms) < 0) continue;
            jref task = vm->timers[ti].task;
            if (vm->timers[ti].period_ms) vm->timers[ti].next_ms = now + vm->timers[ti].period_ms;
            else vm->timers[ti].active = 0;
            JObject *to = obj_get(vm, task);
            if (to && to->cls) {
                JMethod *rm = cls_method(to->cls, "run", "()V");
                if (rm && rm->code) {
                    JThread *nt = thr_new(vm, 0);
                    if (nt) { s32 arg = task; thr_push(vm, nt, rm, &arg, 1); }
                }
            }
        }
        for (JThread *t = vm->threads; t; t = t->next) {
            if (t->state == TS_SLEEP && (s32)(now - t->wake_at) >= 0) t->state = TS_RUN;
            if (t->state == TS_WAIT && t->wake_at && (s32)(now - t->wake_at) >= 0) { t->state = TS_RUN; t->wait_obj = 0; }
            if (t->state != TS_RUN || t->fp < 0) continue;
            vm->cur = t;
            t->yield = 0;
            thr_run(vm, t, JR_SLICE_STEPS);
            ran = 1;
            if (!t->yield) busy = 1;
            if (!vm->running) break;
            if (vm->screen_dirty) break;     /* a frame is complete: nobody may draw over it before it is shown */
            if (pal_ticks() - wall0 >= JR_TICK_WALL) break; /* hard wall-clock cap: keep phone responsive */
        }
        vm->cur = 0;
        for (JThread *t = vm->threads, *n; t; t = n) {
            n = t->next;
            if (t->state == TS_DEAD || t->fp < 0) thr_free(vm, t);
        }
        if (vm->gc_request) gc_run(vm);
        if (!ran || !vm->running) break;
        if (pal_ticks() - wall0 >= JR_TICK_WALL) break;
        /* Every thread that ran yielded (Thread.yield / sleep(0) busy-wait on currentTimeMillis, e.g.
         * Gameloft "while (now - f < 66) Thread.yield()"): VM time cannot advance inside a tick, so spinning
         * here only burns the budget. Return to the host; the next tick comes a few ms later. */
        if (busy) idle_rounds = 0;
        else if (++idle_rounds >= 3) break;   /* a single yield (Diamond Rush: once per loop) keeps running */
        if (vm->steps_total - start >= max_steps) break;
        if (vm->screen_dirty) break; /* a frame is ready: let the host present it */
    }
}

/* ---------------- lifecycle ---------------- */
void jvm_error(const Jvm *vm, JErr *out)
{
    jr_mset(out, 0, sizeof(*out));
    out->code = vm->err_code ? vm->err_code : JE_CRASH;
    jr_mcpy(out->what, vm->err_what, sizeof(out->what));
}

static Jvm *create_fail(Jvm *vm, JErr *err, u8 code)
{
    if (code) { vm->err_code = code; vm->err_what[0] = 0; }
    jvm_error(vm, err);
    jvm_destroy(vm);
    return 0;
}

Jvm *jvm_create(const u16 *jar_path, void *host, JErr *err)
{
    Jvm *vm = (Jvm *)jr_zalloc(sizeof(Jvm));
    jr_mset(err, 0, sizeof(*err));
    if (!vm) { err->code = JE_NOMEM; return 0; }
    vm->host = host;
    vm->epoch_ms = jr_now_utc();
    if (!vm->epoch_ms) vm->epoch_ms = 1167609600000LL; /* clock not set: 2007-01-01 */
    vm->rng = 0x5DEECE66DULL ^ (u64)(uintptr_t)vm;
    u32 n = 0;
    while (jar_path[n] && n < 159) { vm->jar_path[n] = jar_path[n]; n++; }
    vm->jar_path[n] = 0; vm->jar_plen = n;
    if (!jar_open(jar_path, &vm->jar)) return create_fail(vm, err, vm->jar.nomem ? JE_NOMEM : JE_CORRUPT);

    vm->screen.w = JR_SCREEN_W; vm->screen.h = JR_SCREEN_H; vm->screen.is_mutable = 1;
    vm->screen.pix = (u16 *)jr_zalloc(JR_SCREEN_W * JR_SCREEN_H * 2u);
    if (!vm->screen.pix) return create_fail(vm, err, JE_NOMEM);

    vm->cls_object = cls_find_z(vm, "java/lang/Object");
    vm->cls_string = cls_find_z(vm, "java/lang/String");
    vm->cls_class = cls_find_z(vm, "java/lang/Class");
    vm->cls_thread = cls_find_z(vm, "java/lang/Thread");
    vm->cls_throwable = cls_find_z(vm, "java/lang/Throwable");
    vm->cls_canvas = cls_find_z(vm, "javax/microedition/lcdui/Canvas");
    vm->cls_gamecanvas = cls_find_z(vm, "javax/microedition/lcdui/game/GameCanvas");
    vm->sys_strings[3] = inst_new(vm, cls_find_z(vm, "java/lang/OutOfMemoryError"));
    vm->running = 1;

    const char *mc = vm->jar.midlet_class[0] ? vm->jar.midlet_class : "Main";
    JClass *c = cls_find_z(vm, mc);
    if (!c || (c->flags & CF_LIB)) { JLOG("main class %s not found\n", mc); return create_fail(vm, err, vm->err_code ? 0 : JE_CORRUPT); }

    /* new MIDlet(): run <clinit> chain then <init> on one synchronous thread */
    vm->midlet = inst_new(vm, c);
    JThread *t = vm->midlet && vm->sys_strings[3] ? thr_new(vm, 0) : 0;
    if (!t) return create_fail(vm, err, JE_NOMEM);
    t->is_cb = 1;
    JMethod *init = cls_method(c, "<init>", "()V");
    s32 a0 = vm->midlet;
    if (init) thr_push(vm, t, init, &a0, 1);
    cls_init(vm, t, c);
    if (t->fp >= 0) run_sync(vm, t); else thr_free(vm, t);
    if (!vm->fatal) vm_call(vm, vm->midlet, "startApp", "()V", 0, 0);
    if (vm->fatal) return create_fail(vm, err, 0);
    return vm;
}

void jvm_destroy(Jvm *vm)
{
    if (!vm) return;
    if (vm->midlet && vm->running) {
        s32 a = 1;
        vm->running = 0;
        (void)a;
    }
    rms_close_all(vm);
    while (vm->threads) {
        JThread *t = vm->threads;
        vm->threads = t->next;
        pal_free(t->stack); pal_free(t);
    }
    if (vm->spare) { pal_free(vm->spare->stack); pal_free(vm->spare); }
    heap_free_all(vm);
    cls_free_all(vm);
    jar_close(&vm->jar);
    pal_free(vm->screen.pix);
    pal_free(vm);
}

void jvm_tick(Jvm *vm, u32 elapsed_ms, u32 max_steps)
{
    if (!vm || !vm->running) return;
    vm->clock_ms += elapsed_ms;
    ui_tick(vm);
    vm_schedule(vm, max_steps);
    if (vm->painting && vm->clock_ms - vm->paint_t0 > 1500u) {   /* very slow paint: show progress anyway */
        vm->paint_t0 = vm->clock_ms;
        vm->screen_dirty = 1;
    }
    if (vm->uncaught && !vm->current && !vm->threads) vm->fatal = 1; /* died before showing anything */
}

u32 jvm_next_wake(Jvm *vm)
{
    if (!vm || !vm->running) return 0xFFFFFFFFu;
    if (vm->kq_head != vm->kq_tail || vm->evq_n || (vm->repaint_pending && !vm->painting)) return 0;
    u32 best = 0xFFFFFFFFu, now = vm->clock_ms;
    for (JThread *t = vm->threads; t; t = t->next) {
        if (t->fp < 0 || t->state == TS_DEAD) continue;
        if (t->state == TS_RUN) return 0;
        if ((t->state == TS_SLEEP || (t->state == TS_WAIT && t->wake_at))) {
            s32 d = (s32)(t->wake_at - now);
            u32 w = d > 0 ? (u32)d : 0u;
            if (w < best) best = w;
        }
    }
    return best;
}

void jvm_key(Jvm *vm, s32 jk, int pressed)
{
    if (!vm || !vm->running) return;
    ui_key(vm, jk, pressed);
}
