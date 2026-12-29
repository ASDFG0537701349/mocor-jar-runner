/* Compact CLDC Java Bytecode VM & MIDP Canvas/Graphics Bridge for Mocor RTOS.
 * Parses Java .class files (0xCAFEBABE), executes CLDC bytecode with a per-frame
 * step budget (never hangs the OS), and bridges MIDP Graphics/Canvas/Display calls
 * directly to the 240x320 framebuffer. Zero writable globals. */
#include "jar_runner.h"

static u16 be16(const u8 *p) { return (u16)(((u16)p[0] << 8) | p[1]); }
static u32 be32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static s32 be16s(const u8 *p) { return (s32)(int16_t)be16(p); }

/* ---------------- Class Loader ---------------- */
static int find_or_load_class(JvmState *vm, const char *name)
{
    for (u16 i = 0; i < vm->cls_cnt; i++) {
        if (jr_streq(vm->classes[i]->name, name)) return (int)i;
    }
    if (vm->cls_cnt >= MAX_CLASSES) return -1;
    char path[72]; u32 n = jr_strlen(name);
    if (n > 62) return -1;
    jr_mcpy(path, name, n);
    path[n] = '.'; path[n+1] = 'c'; path[n+2] = 'l'; path[n+3] = 'a'; path[n+4] = 's'; path[n+5] = 's'; path[n+6] = 0;

    u32 raw_len = 0;
    u8 *raw = jar_extract(vm->jar, path, &raw_len);
    if (!raw || raw_len < 16 || be32(raw) != 0xCAFEBABEu) { if (raw) os_free(raw); return -1; }

    JClass *c = (JClass *)os_alloc(sizeof(JClass));
    if (!c) { os_free(raw); return -1; }
    jr_mset(c, 0, sizeof(JClass));
    c->raw = raw; c->raw_len = raw_len;
    jr_mcpy(c->name, name, n + 1);

    u32 pos = 8;
    u16 cpc = be16(raw + pos); pos += 2;
    c->cp_cnt = cpc < MAX_CP ? cpc : MAX_CP;
    for (u16 i = 1; i < cpc && pos < raw_len; i++) {
        u8 tag = raw[pos++];
        CpEntry *e = (i < MAX_CP) ? &c->cp[i] : 0;
        if (e) e->tag = tag;
        if (tag == 1) { /* Utf8 */
            u16 l = be16(raw + pos); pos += 2;
            if (e) { e->utf = raw + pos; e->ulen = l; }
            pos += l;
        } else if (tag == 3 || tag == 4) { /* Integer / Float */
            if (e) e->ival = (s32)be32(raw + pos);
            pos += 4;
        } else if (tag == 5 || tag == 6) { /* Long / Double (2 slots) */
            pos += 8; i++;
        } else if (tag == 7 || tag == 8) { /* Class / String */
            if (e) e->idx1 = be16(raw + pos);
            pos += 2;
        } else if (tag == 9 || tag == 10 || tag == 11 || tag == 12) { /* Field/Method/Interface/NameAndType */
            if (e) { e->idx1 = be16(raw + pos); e->idx2 = be16(raw + pos + 2); }
            pos += 4;
        } else {
            break;
        }
    }
    if (pos + 8 > raw_len) { os_free(raw); os_free(c); return -1; }
    pos += 6; /* access, this, super */
    u16 icnt = be16(raw + pos); pos += 2 + (u32)icnt * 2u;

    /* Fields */
    u16 fcnt = (pos + 2 <= raw_len) ? be16(raw + pos) : 0; pos += 2;
    for (u16 i = 0; i < fcnt && pos + 8 <= raw_len; i++) {
        u16 acc = be16(raw + pos), ni = be16(raw + pos + 2), ac = be16(raw + pos + 6);
        pos += 8;
        if (c->field_cnt < MAX_FIELDS && ni < c->cp_cnt && c->cp[ni].tag == 1) {
            JField *f = &c->fields[c->field_cnt++];
            f->access = acc; f->name = c->cp[ni].utf; f->nlen = c->cp[ni].ulen;
        }
        for (u16 a = 0; a < ac && pos + 6 <= raw_len; a++) { u32 al = be32(raw + pos + 2); pos += 6 + al; }
    }

    /* Methods */
    u16 mcnt = (pos + 2 <= raw_len) ? be16(raw + pos) : 0; pos += 2;
    for (u16 i = 0; i < mcnt && pos + 8 <= raw_len; i++) {
        u16 acc = be16(raw + pos), ni = be16(raw + pos + 2), di = be16(raw + pos + 4), ac = be16(raw + pos + 6);
        pos += 8;
        JMethod *m = (c->method_cnt < MAX_METHODS) ? &c->methods[c->method_cnt++] : 0;
        if (m) {
            m->access = acc;
            if (ni < c->cp_cnt && c->cp[ni].tag == 1) { m->name = c->cp[ni].utf; m->nlen = c->cp[ni].ulen; }
            if (di < c->cp_cnt && c->cp[di].tag == 1) { m->desc = c->cp[di].utf; m->dlen = c->cp[di].ulen; }
        }
        for (u16 a = 0; a < ac && pos + 6 <= raw_len; a++) {
            u16 ani = be16(raw + pos); u32 al = be32(raw + pos + 2);
            if (m && ani < c->cp_cnt && c->cp[ani].tag == 1 && jr_streq_n(c->cp[ani].utf, c->cp[ani].ulen, "Code") && pos + 14 <= raw_len) {
                m->max_stack  = be16(raw + pos + 6);
                m->max_locals = be16(raw + pos + 8);
                m->code_len   = be32(raw + pos + 10);
                m->code       = raw + pos + 14;
            }
            pos += 6 + al;
        }
    }
    int idx = (int)vm->cls_cnt;
    vm->classes[vm->cls_cnt++] = c;
    return idx;
}

static int find_method(const JClass *c, const char *name)
{
    for (u16 i = 0; i < c->method_cnt; i++) {
        if (c->methods[i].name && jr_streq_n(c->methods[i].name, c->methods[i].nlen, name)) return (int)i;
    }
    return -1;
}

static int find_field_idx(const JClass *c, const u8 *name, u16 nlen)
{
    for (u16 i = 0; i < c->field_cnt; i++) {
        if (c->fields[i].nlen == nlen) {
            u16 k; for (k = 0; k < nlen && c->fields[i].name[k] == name[k]; k++) {}
            if (k == nlen) return (int)i;
        }
    }
    return -1;
}

static s32 alloc_obj(JvmState *vm, u8 cls_idx)
{
    for (int i = 1; i < MAX_OBJS; i++) {
        if (!vm->objs[i].used) {
            jr_mset(&vm->objs[i], 0, sizeof(JObj));
            vm->objs[i].used = 1;
            vm->objs[i].cls_idx = cls_idx;
            return i; /* positive ref */
        }
    }
    return 0;
}

static s32 alloc_arr(JvmState *vm, u32 len)
{
    if (len > 4096) len = 4096;
    for (int i = 1; i < MAX_ARRAYS; i++) {
        if (!vm->arrays[i].used) {
            s32 *d = (s32 *)os_alloc((len ? len : 1) * 4u);
            if (!d) return 0;
            jr_mset(d, 0, (len ? len : 1) * 4u);
            vm->arrays[i].used = 1; vm->arrays[i].len = len; vm->arrays[i].data = d;
            return -(i); /* negative ref distinguishes arrays */
        }
    }
    return 0;
}

/* Count parameter slots in a JVM method descriptor "(II)V" -> 2 */
static int desc_nargs(const u8 *d, u16 dl)
{
    int n = 0; u16 i = 1;
    while (i < dl && d[i] != ')') {
        if (d[i] == 'L') { while (i < dl && d[i] != ';') i++; n++; }
        else if (d[i] == '[') { while (i < dl && d[i] == '[') i++; if (d[i] == 'L') while (i < dl && d[i] != ';') i++; n++; }
        else if (d[i] == 'J' || d[i] == 'D') n += 2;
        else n++;
        i++;
    }
    return n;
}

/* ---------------- Native MIDP / CLDC Bridge ---------------- */
static int handle_native_call(JvmState *vm, JFrame *fr, const u8 *cn, u16 cl, const u8 *mn, u16 ml, const u8 *dn, u16 dl, int is_static)
{
    int nargs = desc_nargs(dn, dl);
    int pop_n = nargs + (is_static ? 0 : 1);
    if (fr->sp < pop_n) return 1;
    s32 *args = &fr->stack[fr->sp - pop_n];
    s32 *p = is_static ? args : (args + 1);
    JarApp *app = (JarApp *)vm->app;

    /* javax/microedition/lcdui/Graphics */
    if (jr_streq_n(cn, cl, "javax/microedition/lcdui/Graphics")) {
        if (jr_streq_n(mn, ml, "setColor")) {
            if (nargs == 1) {
                u32 c = (u32)p[0];
                vm->g.color888 = c;
                vm->g.color565 = RGB565((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF);
            } else if (nargs == 3) {
                vm->g.color888 = (((u32)p[0] & 0xFF) << 16) | (((u32)p[1] & 0xFF) << 8) | ((u32)p[2] & 0xFF);
                vm->g.color565 = RGB565(p[0], p[1], p[2]);
            }
            fr->sp -= pop_n; return 1;
        }
        if (jr_streq_n(mn, ml, "fillRect") || jr_streq_n(mn, ml, "fillRoundRect")) {
            if (nargs >= 4) jr_fill(app, p[0] + vm->g.tx, p[1] + vm->g.ty, p[2], p[3], vm->g.color565);
            fr->sp -= pop_n; return 1;
        }
        if (jr_streq_n(mn, ml, "drawRect") || jr_streq_n(mn, ml, "drawRoundRect")) {
            if (nargs >= 4) {
                int x = p[0] + vm->g.tx, y = p[1] + vm->g.ty, w = p[2], h = p[3];
                jr_fill(app, x, y, w, 1, vm->g.color565);
                jr_fill(app, x, y + h, w, 1, vm->g.color565);
                jr_fill(app, x, y, 1, h, vm->g.color565);
                jr_fill(app, x + w, y, 1, h, vm->g.color565);
            }
            fr->sp -= pop_n; return 1;
        }
        if (jr_streq_n(mn, ml, "drawLine")) {
            if (nargs >= 4) jr_line(app, p[0] + vm->g.tx, p[1] + vm->g.ty, p[2] + vm->g.tx, p[3] + vm->g.ty, vm->g.color565);
            fr->sp -= pop_n; return 1;
        }
        if (jr_streq_n(mn, ml, "translate")) {
            if (nargs >= 2) { vm->g.tx += p[0]; vm->g.ty += p[1]; }
            fr->sp -= pop_n; return 1;
        }
        if (jr_streq_n(mn, ml, "getColor")) {
            fr->sp -= pop_n; fr->stack[fr->sp++] = (s32)vm->g.color888; return 1;
        }
        if (jr_streq_n(mn, ml, "drawString")) {
            /* String ref encoded as 0x10000 | (cls<<10) | cp_idx */
            if (nargs >= 3 && (p[0] & 0x10000)) {
                u32 ci = ((u32)p[0] >> 10) & 0x1Fu, ui = (u32)p[0] & 0x3FFu;
                if (ci < vm->cls_cnt && ui < vm->classes[ci]->cp_cnt && vm->classes[ci]->cp[ui].tag == 1) {
                    char tmp[48]; u16 ul = vm->classes[ci]->cp[ui].ulen;
                    if (ul > 47) ul = 47;
                    jr_mcpy(tmp, vm->classes[ci]->cp[ui].utf, ul); tmp[ul] = 0;
                    jr_atext(p[1] + vm->g.tx, p[2] + vm->g.ty, LCD_W - (p[1] + vm->g.tx), 20, tmp, vm->g.color565, 14, ALIGN_LEFT_VMID);
                }
            }
            fr->sp -= pop_n; return 1;
        }
        fr->sp -= pop_n;
        if (dl && dn[dl - 1] != 'V') fr->stack[fr->sp++] = 0;
        return 1;
    }

    /* Display.setCurrent(canvas) captures the active Canvas object! */
    if (jr_streq_n(cn, cl, "javax/microedition/lcdui/Display")) {
        if (jr_streq_n(mn, ml, "setCurrent") && nargs >= 1 && p[0] > 0 && p[0] < MAX_OBJS) {
            vm->canvas_ref = p[0];
            vm->canvas_cls = vm->objs[p[0]].cls_idx;
            vm->dirty = 1;
        }
        fr->sp -= pop_n;
        if (dl && dn[dl - 1] != 'V') fr->stack[fr->sp++] = 1;
        return 1;
    }

    /* Canvas helpers */
    if (jr_streq_n(mn, ml, "getWidth"))  { fr->sp -= pop_n; fr->stack[fr->sp++] = LCD_W; return 1; }
    if (jr_streq_n(mn, ml, "getHeight")) { fr->sp -= pop_n; fr->stack[fr->sp++] = LCD_H; return 1; }
    if (jr_streq_n(mn, ml, "repaint") || jr_streq_n(mn, ml, "serviceRepaints")) {
        vm->dirty = 1; fr->sp -= pop_n; return 1;
    }
    if (jr_streq_n(mn, ml, "getGameAction")) {
        s32 k = nargs >= 1 ? p[0] : 0, act = 0;
        if (k == -1 || k == '2') act = 1;      /* UP */
        else if (k == -2 || k == '8') act = 6; /* DOWN */
        else if (k == -3 || k == '4') act = 2; /* LEFT */
        else if (k == -4 || k == '6') act = 5; /* RIGHT */
        else if (k == -5 || k == '5') act = 8; /* FIRE */
        fr->sp -= pop_n; fr->stack[fr->sp++] = act; return 1;
    }
    if (jr_streq_n(mn, ml, "notifyDestroyed")) { vm->running = 0; fr->sp -= pop_n; return 1; }

    /* java/lang/Math, System, Random, Object */
    if (jr_streq_n(cn, cl, "java/lang/Math")) {
        s32 res = 0;
        if (jr_streq_n(mn, ml, "abs") && nargs >= 1) res = p[0] < 0 ? -p[0] : p[0];
        else if (jr_streq_n(mn, ml, "min") && nargs >= 2) res = p[0] < p[1] ? p[0] : p[1];
        else if (jr_streq_n(mn, ml, "max") && nargs >= 2) res = p[0] > p[1] ? p[0] : p[1];
        fr->sp -= pop_n; fr->stack[fr->sp++] = res; return 1;
    }
    if (jr_streq_n(cn, cl, "java/lang/System")) {
        fr->sp -= pop_n;
        if (jr_streq_n(mn, ml, "currentTimeMillis")) { fr->stack[fr->sp++] = (s32)vm->tick_ms; fr->stack[fr->sp++] = 0; }
        return 1;
    }
    if (jr_streq_n(cn, cl, "java/util/Random")) {
        fr->sp -= pop_n;
        if (jr_streq_n(mn, ml, "nextInt")) {
            u32 x = vm->rng ? vm->rng : 0x2468ACE1u;
            x ^= x << 13; x ^= x >> 17; x ^= x << 5; vm->rng = x;
            s32 v = (s32)(x & 0x7FFFFFFFu);
            if (nargs >= 1 && p[0] > 0) v %= p[0];
            fr->stack[fr->sp++] = v;
        }
        return 1;
    }
    /* Ignore unimplemented standard java/javax methods gracefully */
    if (cl > 5 && (jr_streq_n(cn, 5, "java/") || (cl > 6 && jr_streq_n(cn, 6, "javax/")))) {
        fr->sp -= pop_n;
        if (dl && dn[dl - 1] != 'V') fr->stack[fr->sp++] = 0;
        return 1;
    }
    return 0;
}

/* ---------------- Bytecode Execution Loop ---------------- */
static void jvm_exec(JvmState *vm, u8 cls_idx, u16 meth_idx, const s32 *args, int nargs)
{
    if (cls_idx >= vm->cls_cnt || meth_idx >= vm->classes[cls_idx]->method_cnt) return;
    JMethod *m0 = &vm->classes[cls_idx]->methods[meth_idx];
    if (!m0->code || !m0->code_len) return;

    vm->fp = 0;
    JFrame *fr = &vm->frames[0];
    jr_mset(fr, 0, sizeof(JFrame));
    fr->cls_idx = cls_idx; fr->meth_idx = meth_idx;
    for (int i = 0; i < nargs && i < MAX_LOCALS; i++) fr->locals[i] = args[i];

    u32 steps = 0;
    while (vm->fp >= 0 && steps < MAX_STEPS_FRAME) {
        steps++;
        fr = &vm->frames[vm->fp];
        JClass *c = vm->classes[fr->cls_idx];
        JMethod *m = &c->methods[fr->meth_idx];
        if (fr->pc >= m->code_len) { vm->fp--; continue; }
        u8 op = m->code[fr->pc++];

        switch (op) {
            case 0x00: break; /* nop */
            case 0x01: fr->stack[fr->sp++] = 0; break; /* aconst_null */
            case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07: case 0x08:
                fr->stack[fr->sp++] = (s32)op - 3; break; /* iconst_m1..5 */
            case 0x10: fr->stack[fr->sp++] = (s32)(int8_t)m->code[fr->pc++]; break; /* bipush */
            case 0x11: fr->stack[fr->sp++] = be16s(m->code + fr->pc); fr->pc += 2; break; /* sipush */
            case 0x12: case 0x13: { /* ldc / ldc_w */
                u16 idx = (op == 0x12) ? m->code[fr->pc++] : (u16)(be16(m->code + fr->pc));
                if (op == 0x13) fr->pc += 2;
                s32 val = 0;
                if (idx < c->cp_cnt) {
                    if (c->cp[idx].tag == 3) val = c->cp[idx].ival;
                    else if (c->cp[idx].tag == 8) val = (s32)(0x10000u | ((u32)fr->cls_idx << 10) | c->cp[idx].idx1);
                }
                fr->stack[fr->sp++] = val;
                break;
            }
            case 0x15: case 0x19: fr->stack[fr->sp++] = fr->locals[m->code[fr->pc++]]; break; /* iload/aload */
            case 0x1A: case 0x1B: case 0x1C: case 0x1D: fr->stack[fr->sp++] = fr->locals[op - 0x1A]; break;
            case 0x2A: case 0x2B: case 0x2C: case 0x2D: fr->stack[fr->sp++] = fr->locals[op - 0x2A]; break;
            case 0x36: case 0x3A: fr->locals[m->code[fr->pc++]] = fr->stack[--fr->sp]; break; /* istore/astore */
            case 0x3B: case 0x3C: case 0x3D: case 0x3E: fr->locals[op - 0x3B] = fr->stack[--fr->sp]; break;
            case 0x4B: case 0x4C: case 0x4D: case 0x4E: fr->locals[op - 0x4B] = fr->stack[--fr->sp]; break;
            case 0x2E: case 0x32: case 0x33: case 0x34: case 0x35: { /* iaload/aaload/baload/caload/saload */
                s32 idx = fr->stack[--fr->sp], ref = fr->stack[--fr->sp], v = 0;
                if (ref < 0 && -ref < MAX_ARRAYS && vm->arrays[-ref].used && idx >= 0 && (u32)idx < vm->arrays[-ref].len)
                    v = vm->arrays[-ref].data[idx];
                fr->stack[fr->sp++] = v; break;
            }
            case 0x4F: case 0x53: case 0x54: case 0x55: case 0x56: { /* iastore/aastore/bastore/castore/sastore */
                s32 val = fr->stack[--fr->sp], idx = fr->stack[--fr->sp], ref = fr->stack[--fr->sp];
                if (ref < 0 && -ref < MAX_ARRAYS && vm->arrays[-ref].used && idx >= 0 && (u32)idx < vm->arrays[-ref].len)
                    vm->arrays[-ref].data[idx] = val;
                break;
            }
            case 0x57: fr->sp--; break; /* pop */
            case 0x58: fr->sp -= 2; break; /* pop2 */
            case 0x59: fr->stack[fr->sp] = fr->stack[fr->sp - 1]; fr->sp++; break; /* dup */
            case 0x5F: { s32 t = fr->stack[fr->sp - 1]; fr->stack[fr->sp - 1] = fr->stack[fr->sp - 2]; fr->stack[fr->sp - 2] = t; break; }
            case 0x60: { s32 b = fr->stack[--fr->sp]; fr->stack[fr->sp - 1] += b; break; }
            case 0x64: { s32 b = fr->stack[--fr->sp]; fr->stack[fr->sp - 1] -= b; break; }
            case 0x68: { s32 b = fr->stack[--fr->sp]; fr->stack[fr->sp - 1] *= b; break; }
            case 0x6C: { s32 b = fr->stack[--fr->sp]; fr->stack[fr->sp - 1] = b ? (fr->stack[fr->sp - 1] / b) : 0; break; }
            case 0x70: { s32 b = fr->stack[--fr->sp]; fr->stack[fr->sp - 1] = b ? (fr->stack[fr->sp - 1] % b) : 0; break; }
            case 0x74: fr->stack[fr->sp - 1] = -fr->stack[fr->sp - 1]; break;
            case 0x78: { s32 b = fr->stack[--fr->sp]; fr->stack[fr->sp - 1] <<= (b & 31); break; }
            case 0x7A: { s32 b = fr->stack[--fr->sp]; fr->stack[fr->sp - 1] >>= (b & 31); break; }
            case 0x7C: { s32 b = fr->stack[--fr->sp]; fr->stack[fr->sp - 1] = (s32)((u32)fr->stack[fr->sp - 1] >> (b & 31)); break; }
            case 0x7E: { s32 b = fr->stack[--fr->sp]; fr->stack[fr->sp - 1] &= b; break; }
            case 0x80: { s32 b = fr->stack[--fr->sp]; fr->stack[fr->sp - 1] |= b; break; }
            case 0x82: { s32 b = fr->stack[--fr->sp]; fr->stack[fr->sp - 1] ^= b; break; }
            case 0x84: { u8 idx = m->code[fr->pc++]; s32 inc = (int8_t)m->code[fr->pc++]; fr->locals[idx] += inc; break; }
            case 0x99: case 0x9A: case 0x9B: case 0x9C: case 0x9D: case 0x9E: { /* ifeq..ifle */
                s32 off = be16s(m->code + fr->pc), v = fr->stack[--fr->sp];
                int ok = (op==0x99&&v==0)||(op==0x9A&&v!=0)||(op==0x9B&&v<0)||(op==0x9C&&v>=0)||(op==0x9D&&v>0)||(op==0x9E&&v<=0);
                if (ok) fr->pc = (u32)((s32)fr->pc - 1 + off); else fr->pc += 2;
                break;
            }
            case 0x9F: case 0xA0: case 0xA1: case 0xA2: case 0xA3: case 0xA4: case 0xA5: case 0xA6: {
                s32 off = be16s(m->code + fr->pc), b = fr->stack[--fr->sp], a = fr->stack[--fr->sp];
                int ok = ((op==0x9F||op==0xA5)&&a==b)||((op==0xA0||op==0xA6)&&a!=b)||(op==0xA1&&a<b)||(op==0xA2&&a>=b)||(op==0xA3&&a>b)||(op==0xA4&&a<=b);
                if (ok) fr->pc = (u32)((s32)fr->pc - 1 + off); else fr->pc += 2;
                break;
            }
            case 0xA7: { s32 off = be16s(m->code + fr->pc); fr->pc = (u32)((s32)fr->pc - 1 + off); break; }
            case 0xC6: case 0xC7: { /* ifnull / ifnonnull */
                s32 off = be16s(m->code + fr->pc), v = fr->stack[--fr->sp];
                if ((op == 0xC6 && v == 0) || (op == 0xC7 && v != 0)) fr->pc = (u32)((s32)fr->pc - 1 + off); else fr->pc += 2;
                break;
            }
            case 0xAC: case 0xB0: { /* ireturn / areturn */
                s32 ret = fr->stack[--fr->sp]; vm->fp--;
                if (vm->fp >= 0) vm->frames[vm->fp].stack[vm->frames[vm->fp].sp++] = ret;
                break;
            }
            case 0xB1: vm->fp--; break; /* return */
            case 0xB2: case 0xB3: case 0xB4: case 0xB5: { /* getstatic/putstatic/getfield/putfield */
                u16 fi = be16(m->code + fr->pc); fr->pc += 2;
                s32 val = (op == 0xB3 || op == 0xB5) ? fr->stack[--fr->sp] : 0;
                s32 ref = (op == 0xB4 || op == 0xB5) ? fr->stack[--fr->sp] : 0;
                int fidx = -1; JClass *tc = c;
                if (fi < c->cp_cnt && c->cp[fi].tag == 9) {
                    u16 ci = c->cp[fi].idx1, nti = c->cp[fi].idx2;
                    if (ci < c->cp_cnt && c->cp[ci].idx1 < c->cp_cnt) {
                        char cn[64]; u16 l = c->cp[c->cp[ci].idx1].ulen; if (l > 63) l = 63;
                        jr_mcpy(cn, c->cp[c->cp[ci].idx1].utf, l); cn[l] = 0;
                        int tci = find_or_load_class(vm, cn);
                        if (tci >= 0) tc = vm->classes[tci];
                    }
                    if (nti < c->cp_cnt && c->cp[nti].idx1 < c->cp_cnt) {
                        CpEntry *ne = &c->cp[c->cp[nti].idx1];
                        fidx = find_field_idx(tc, ne->utf, ne->ulen);
                    }
                }
                if (op == 0xB2) fr->stack[fr->sp++] = (fidx >= 0) ? tc->fields[fidx].s_val : 0;
                else if (op == 0xB3) { if (fidx >= 0) tc->fields[fidx].s_val = val; }
                else if (op == 0xB4) fr->stack[fr->sp++] = (ref > 0 && ref < MAX_OBJS && fidx >= 0 && fidx < MAX_OBJ_FIELDS) ? vm->objs[ref].fields[fidx] : 0;
                else if (op == 0xB5) { if (ref > 0 && ref < MAX_OBJS && fidx >= 0 && fidx < MAX_OBJ_FIELDS) vm->objs[ref].fields[fidx] = val; }
                break;
            }
            case 0xB6: case 0xB7: case 0xB8: case 0xB9: { /* invokevirtual/special/static/interface */
                u16 mi = be16(m->code + fr->pc); fr->pc += (op == 0xB9) ? 4 : 2;
                int is_st = (op == 0xB8);
                if (mi >= c->cp_cnt) break;
                u16 ci = c->cp[mi].idx1, nti = c->cp[mi].idx2;
                if (ci >= c->cp_cnt || nti >= c->cp_cnt) break;
                CpEntry *ce = &c->cp[c->cp[ci].idx1];
                CpEntry *me = &c->cp[c->cp[nti].idx1];
                CpEntry *de = &c->cp[c->cp[nti].idx2];
                if (handle_native_call(vm, fr, ce->utf, ce->ulen, me->utf, me->ulen, de->utf, de->ulen, is_st)) break;
                char cn[64], mn[48];
                u16 l1 = ce->ulen < 63 ? ce->ulen : 63, l2 = me->ulen < 47 ? me->ulen : 47;
                jr_mcpy(cn, ce->utf, l1); cn[l1] = 0;
                jr_mcpy(mn, me->utf, l2); mn[l2] = 0;
                int tci = find_or_load_class(vm, cn);
                int nargs_m = desc_nargs(de->utf, de->ulen) + (is_st ? 0 : 1);
                if (tci >= 0 && vm->fp + 1 < MAX_FRAMES) {
                    int tmi = find_method(vm->classes[tci], mn);
                    if (tmi >= 0 && vm->classes[tci]->methods[tmi].code) {
                        fr->sp -= nargs_m;
                        JFrame *nf = &vm->frames[++vm->fp];
                        jr_mset(nf, 0, sizeof(JFrame));
                        nf->cls_idx = (u8)tci; nf->meth_idx = (u16)tmi;
                        for (int k = 0; k < nargs_m && k < MAX_LOCALS; k++) nf->locals[k] = fr->stack[fr->sp + k];
                        break;
                    }
                }
                fr->sp -= nargs_m;
                if (de->ulen && de->utf[de->ulen - 1] != 'V') fr->stack[fr->sp++] = 0;
                break;
            }
            case 0xBB: { /* new */
                u16 ci = be16(m->code + fr->pc); fr->pc += 2;
                s32 ref = 0;
                if (ci < c->cp_cnt && c->cp[ci].idx1 < c->cp_cnt) {
                    char cn[64]; u16 l = c->cp[c->cp[ci].idx1].ulen; if (l > 63) l = 63;
                    jr_mcpy(cn, c->cp[c->cp[ci].idx1].utf, l); cn[l] = 0;
                    int tci = find_or_load_class(vm, cn);
                    ref = alloc_obj(vm, tci >= 0 ? (u8)tci : 0);
                }
                fr->stack[fr->sp++] = ref;
                break;
            }
            case 0xBC: { fr->pc++; s32 len = fr->stack[--fr->sp]; fr->stack[fr->sp++] = alloc_arr(vm, len > 0 ? (u32)len : 0); break; }
            case 0xBD: { fr->pc += 2; s32 len = fr->stack[--fr->sp]; fr->stack[fr->sp++] = alloc_arr(vm, len > 0 ? (u32)len : 0); break; }
            case 0xBE: { /* arraylength */
                s32 ref = fr->stack[--fr->sp];
                fr->stack[fr->sp++] = (ref < 0 && -ref < MAX_ARRAYS && vm->arrays[-ref].used) ? (s32)vm->arrays[-ref].len : 0;
                break;
            }
            default:
                /* Unsupported opcode: abort current frame cleanly */
                vm->fp--;
                break;
        }
    }
}

/* ---------------- Public VM Lifecycle ---------------- */
JvmState *jvm_start(JarApp *app, const u16 *jar_path)
{
    JvmState *vm = (JvmState *)os_alloc(sizeof(JvmState));
    if (!vm) return 0;
    jr_mset(vm, 0, sizeof(JvmState));
    vm->app = app;
    vm->g.color565 = 0xFFFFu;
    vm->g.color888 = 0xFFFFFFu;

    vm->jar = (JarArchive *)os_alloc(sizeof(JarArchive));
    if (!vm->jar || !jar_open_file(jar_path, vm->jar)) {
        jvm_stop(vm);
        return 0;
    }
    const char *main_cls = vm->jar->midlet_class[0] ? vm->jar->midlet_class : "Main";
    int ci = find_or_load_class(vm, main_cls);
    if (ci < 0) { jvm_stop(vm); return 0; }

    vm->midlet_ref = alloc_obj(vm, (u8)ci);
    vm->running = 1; vm->dirty = 1;
    int m_init = find_method(vm->classes[ci], "<init>");
    if (m_init >= 0) { s32 a[1] = { vm->midlet_ref }; jvm_exec(vm, (u8)ci, (u16)m_init, a, 1); }
    int m_start = find_method(vm->classes[ci], "startApp");
    if (m_start >= 0) { s32 a[1] = { vm->midlet_ref }; jvm_exec(vm, (u8)ci, (u16)m_start, a, 1); }
    /* If MIDlet itself is a Canvas, use it directly */
    if (!vm->canvas_ref && find_method(vm->classes[ci], "paint") >= 0) {
        vm->canvas_ref = vm->midlet_ref;
        vm->canvas_cls = (u8)ci;
    }
    return vm;
}

void jvm_stop(JvmState *vm)
{
    if (!vm) return;
    for (u16 i = 0; i < vm->cls_cnt; i++) {
        if (vm->classes[i]) {
            if (vm->classes[i]->raw) os_free(vm->classes[i]->raw);
            os_free(vm->classes[i]);
        }
    }
    for (int i = 0; i < MAX_ARRAYS; i++) if (vm->arrays[i].data) os_free(vm->arrays[i].data);
    if (vm->jar) { jar_close(vm->jar); os_free(vm->jar); }
    os_free(vm);
}

void jvm_paint(JvmState *vm)
{
    if (!vm || !vm->running || !vm->canvas_ref) return;
    vm->g.tx = 0; vm->g.ty = 0;
    int mp = find_method(vm->classes[vm->canvas_cls], "paint");
    if (mp >= 0) {
        s32 args[2] = { vm->canvas_ref, 1 };
        jvm_exec(vm, vm->canvas_cls, (u16)mp, args, 2);
    }
    vm->dirty = 0;
}

void jvm_key(JvmState *vm, u32 mk, int pressed)
{
    if (!vm || !vm->running || !vm->canvas_ref) return;
    s32 jk = 0;
    if (mk == KEY_UP) jk = -1;
    else if (mk == KEY_DOWN) jk = -2;
    else if (mk == KEY_LEFT) jk = -3;
    else if (mk == KEY_RIGHT) jk = -4;
    else if (mk == KEY_OK || mk == KEY_WEB) jk = -5;
    else if (mk == KEY_LSK) jk = -6;
    else if (mk == KEY_RSK) jk = -7;
    else if (mk >= KEY_0 && mk <= KEY_9) jk = (s32)('0' + (mk - KEY_0));
    else if (mk == KEY_STAR) jk = '*';
    else if (mk == KEY_HASH) jk = '#';
    else return;
    int m = find_method(vm->classes[vm->canvas_cls], pressed ? "keyPressed" : "keyReleased");
    if (m >= 0) {
        s32 args[2] = { vm->canvas_ref, jk };
        jvm_exec(vm, vm->canvas_cls, (u16)m, args, 2);
        vm->dirty = 1;
    }
}

void jvm_tick(JvmState *vm)
{
    if (!vm || !vm->running) return;
    vm->tick_ms += 50u;
    if (vm->canvas_ref) {
        int mr = find_method(vm->classes[vm->canvas_cls], "run");
        if (mr >= 0) {
            s32 a[1] = { vm->canvas_ref };
            jvm_exec(vm, vm->canvas_cls, (u16)mr, a, 1);
            vm->dirty = 1;
        }
    }
}
