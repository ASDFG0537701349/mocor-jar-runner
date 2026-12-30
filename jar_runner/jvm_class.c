/* Class loader: parses .class files streamed out of the JAR, links inheritance, lays out
 * instance/static fields (long = 2 slots, reference bitmaps for the GC), resolves constant-pool
 * references lazily and builds synthetic classes for the MIDP/CLDC library. */
#include "jvm.h"

static u16 be16(const u8 *p) { return (u16)(((u16)p[0] << 8) | p[1]); }
static u32 be32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }

/* ---- library class catalogue: name, super index, object kind, hidden slots (bit0 = ref) ---- */
typedef struct { const char *name; s8 super; u8 kind; u8 hidden; u8 flags; } LibCls;

enum {
    L_OBJECT, L_THROWABLE, L_EXCEPTION, L_ERROR, L_RTE, L_IOOBE, L_IOE, L_RSE, L_IAE, L_VME,
    L_DISPLAYABLE, L_CANVAS, L_INPUTSTREAM, L_OUTPUTSTREAM, L_VECTOR, L_NUMBER, L_SCREEN, L_LAYER, L_ITEM,
    L_M3G_OBJ3D, L_M3G_TR, L_M3G_NODE, L_M3G_GROUP, L_M3G_MESH, L_M3G_IB
};

static const LibCls lib_classes[] = {
    /* fixed indices (enum above) */
    { "java/lang/Object", -1, K_INST, 0, 0 },
    { "java/lang/Throwable", L_OBJECT, K_INST, 1, 0 },
    { "java/lang/Exception", L_THROWABLE, K_INST, 0, 0 },
    { "java/lang/Error", L_THROWABLE, K_INST, 0, 0 },
    { "java/lang/RuntimeException", L_EXCEPTION, K_INST, 0, 0 },
    { "java/lang/IndexOutOfBoundsException", L_RTE, K_INST, 0, 0 },
    { "java/io/IOException", L_EXCEPTION, K_INST, 0, 0 },
    { "javax/microedition/rms/RecordStoreException", L_EXCEPTION, K_INST, 0, 0 },
    { "java/lang/IllegalArgumentException", L_RTE, K_INST, 0, 0 },
    { "java/lang/VirtualMachineError", L_ERROR, K_INST, 0, 0 },
    { "javax/microedition/lcdui/Displayable", L_OBJECT, K_INST, DS, 0 },
    { "javax/microedition/lcdui/Canvas", L_DISPLAYABLE, K_INST, 0, 0 },
    { "java/io/InputStream", L_OBJECT, K_IS, 0, 0 },
    { "java/io/OutputStream", L_OBJECT, K_SB, 0, 0 },
    { "java/util/Vector", L_OBJECT, K_VEC, 0, 0 },
    { "java/lang/Number", L_OBJECT, K_BOX, 0, 0 },
    { "javax/microedition/lcdui/Screen", L_DISPLAYABLE, K_INST, 0, 0 },
    { "javax/microedition/lcdui/game/Layer", L_OBJECT, K_INST, 5, 0 },
    { "javax/microedition/lcdui/Item", L_OBJECT, K_INST, 5, 0 },
    { "javax/microedition/m3g/Object3D", L_OBJECT, K_M3G, 0, 0 },
    { "javax/microedition/m3g/Transformable", L_M3G_OBJ3D, K_M3G, 0, 0 },
    { "javax/microedition/m3g/Node", L_M3G_TR, K_M3G, 0, 0 },
    { "javax/microedition/m3g/Group", L_M3G_NODE, K_M3G, 0, 0 },
    { "javax/microedition/m3g/Mesh", L_M3G_NODE, K_M3G, 0, 0 },
    { "javax/microedition/m3g/IndexBuffer", L_M3G_OBJ3D, K_M3G, 0, 0 },
    /* the rest */
    { "java/lang/String", L_OBJECT, K_STR, 0, 0 },
    { "java/lang/StringBuffer", L_OBJECT, K_SB, 0, 0 },
    { "java/lang/Class", L_OBJECT, K_CLASS, 0, 0 },
    { "java/lang/Thread", L_OBJECT, K_INST, 1, 0 },
    { "java/lang/Runnable", L_OBJECT, K_INST, 0, CF_IFACE },
    { "java/lang/Integer", L_NUMBER, K_BOX, 0, 0 },
    { "java/lang/Long", L_NUMBER, K_BOX, 0, 0 },
    { "java/lang/Short", L_NUMBER, K_BOX, 0, 0 },
    { "java/lang/Byte", L_NUMBER, K_BOX, 0, 0 },
    { "java/lang/Character", L_OBJECT, K_BOX, 0, 0 },
    { "java/lang/Boolean", L_OBJECT, K_BOX, 0, 0 },
    { "java/util/Random", L_OBJECT, K_RAND, 0, 0 },
    { "java/util/Date", L_OBJECT, K_RAND, 0, 0 },
    { "java/util/Calendar", L_OBJECT, K_INST, 8, 0 },
    { "java/util/TimeZone", L_OBJECT, K_INST, 1, 0 },
    { "java/util/Hashtable", L_OBJECT, K_HASH, 0, 0 },
    { "java/util/Stack", L_VECTOR, K_VEC, 0, 0 },
    { "java/util/Timer", L_OBJECT, K_INST, 0, 0 },
    { "java/util/TimerTask", L_OBJECT, K_INST, 0, 0 },
    { "java/util/Enumeration", L_OBJECT, K_ENUM, 0, CF_IFACE },
    { "java/io/ByteArrayInputStream", L_INPUTSTREAM, K_IS, 0, 0 },
    { "java/io/DataInputStream", L_INPUTSTREAM, K_IS, 0, 0 },
    { "java/io/ByteArrayOutputStream", L_OUTPUTSTREAM, K_SB, 0, 0 },
    { "java/io/DataOutputStream", L_OUTPUTSTREAM, K_SB, 0, 0 },
    { "java/lang/ArithmeticException", L_RTE, K_INST, 0, 0 },
    { "java/lang/ArrayIndexOutOfBoundsException", L_IOOBE, K_INST, 0, 0 },
    { "java/lang/StringIndexOutOfBoundsException", L_IOOBE, K_INST, 0, 0 },
    { "java/lang/NullPointerException", L_RTE, K_INST, 0, 0 },
    { "java/lang/ClassCastException", L_RTE, K_INST, 0, 0 },
    { "java/lang/NegativeArraySizeException", L_RTE, K_INST, 0, 0 },
    { "java/lang/ArrayStoreException", L_RTE, K_INST, 0, 0 },
    { "java/lang/IllegalStateException", L_RTE, K_INST, 0, 0 },
    { "java/lang/NumberFormatException", L_IAE, K_INST, 0, 0 },
    { "java/lang/SecurityException", L_RTE, K_INST, 0, 0 },
    { "java/lang/InterruptedException", L_EXCEPTION, K_INST, 0, 0 },
    { "java/lang/ClassNotFoundException", L_EXCEPTION, K_INST, 0, 0 },
    { "java/lang/InstantiationException", L_EXCEPTION, K_INST, 0, 0 },
    { "java/lang/IllegalAccessException", L_EXCEPTION, K_INST, 0, 0 },
    { "java/lang/OutOfMemoryError", L_VME, K_INST, 0, 0 },
    { "java/lang/StackOverflowError", L_VME, K_INST, 0, 0 },
    { "java/util/NoSuchElementException", L_RTE, K_INST, 0, 0 },
    { "java/util/EmptyStackException", L_RTE, K_INST, 0, 0 },
    { "java/io/EOFException", L_IOE, K_INST, 0, 0 },
    { "java/io/UnsupportedEncodingException", L_IOE, K_INST, 0, 0 },
    { "javax/microedition/rms/RecordStoreNotFoundException", L_RSE, K_INST, 0, 0 },
    { "javax/microedition/rms/InvalidRecordIDException", L_RSE, K_INST, 0, 0 },
    { "javax/microedition/rms/RecordStoreFullException", L_RSE, K_INST, 0, 0 },
    { "javax/microedition/rms/RecordStoreNotOpenException", L_RSE, K_INST, 0, 0 },
    { "javax/microedition/media/MediaException", L_EXCEPTION, K_INST, 0, 0 },
    { "javax/microedition/midlet/MIDletStateChangeException", L_EXCEPTION, K_INST, 0, 0 },
    { "javax/microedition/lcdui/game/GameCanvas", L_CANVAS, K_INST, 1, 0 },
    { "javax/microedition/lcdui/game/Sprite", L_LAYER, K_INST, 12, 0 },
    { "javax/microedition/lcdui/game/TiledLayer", L_LAYER, K_INST, 8, 0 },
    { "javax/microedition/lcdui/game/LayerManager", L_OBJECT, K_INST, 5, 0 },
    { "com/nokia/mid/ui/FullCanvas", L_CANVAS, K_INST, 0, 0 },
    { "com/nokia/mid/sound/Sound", L_OBJECT, K_INST, 2, 0 },
    { "javax/microedition/lcdui/Graphics", L_OBJECT, K_GFX, 0, 0 },
    { "javax/microedition/lcdui/Image", L_OBJECT, K_IMG, 0, 0 },
    { "javax/microedition/lcdui/Font", L_OBJECT, K_FONT, 0, 0 },
    { "javax/microedition/lcdui/Form", L_SCREEN, K_INST, 3, 0 },
    { "javax/microedition/lcdui/Alert", L_SCREEN, K_INST, 4, 0 },
    { "javax/microedition/lcdui/List", L_SCREEN, K_INST, 4, 0 },
    { "javax/microedition/lcdui/TextBox", L_SCREEN, K_INST, 3, 0 },
    { "javax/microedition/lcdui/Command", L_OBJECT, K_INST, 4, 0 },
    { "javax/microedition/lcdui/Ticker", L_OBJECT, K_INST, 1, 0 },
    { "javax/microedition/lcdui/StringItem", L_ITEM, K_INST, 1, 0 },
    { "javax/microedition/lcdui/ImageItem", L_ITEM, K_INST, 2, 0 },
    { "javax/microedition/lcdui/TextField", L_ITEM, K_INST, 3, 0 },
    { "javax/microedition/lcdui/ChoiceGroup", L_ITEM, K_INST, 4, 0 },
    { "javax/microedition/lcdui/Gauge", L_ITEM, K_INST, 3, 0 },
    { "javax/microedition/lcdui/Spacer", L_ITEM, K_INST, 0, 0 },
    { "jr/El", L_OBJECT, K_INST, 3, 0 },
    { "javax/microedition/rms/RecordStore", L_OBJECT, K_RS, 0, 0 },
    { "javax/microedition/media/Player", L_OBJECT, K_PLAYER, 0, CF_IFACE },
    /* JSR-184 Mobile 3D Graphics (M3G 1.1) */
    { "javax/microedition/m3g/Graphics3D", L_OBJECT, K_M3G, 0, 0 },
    { "javax/microedition/m3g/Transform", L_OBJECT, K_M3G, 0, 0 },
    { "javax/microedition/m3g/Loader", L_OBJECT, K_INST, 0, 0 },
    { "javax/microedition/m3g/RayIntersection", L_OBJECT, K_M3G, 0, 0 },
    { "javax/microedition/m3g/Appearance", L_M3G_OBJ3D, K_M3G, 0, 0 },
    { "javax/microedition/m3g/Material", L_M3G_OBJ3D, K_M3G, 0, 0 },
    { "javax/microedition/m3g/PolygonMode", L_M3G_OBJ3D, K_M3G, 0, 0 },
    { "javax/microedition/m3g/CompositingMode", L_M3G_OBJ3D, K_M3G, 0, 0 },
    { "javax/microedition/m3g/Fog", L_M3G_OBJ3D, K_M3G, 0, 0 },
    { "javax/microedition/m3g/Image2D", L_M3G_OBJ3D, K_M3G, 0, 0 },
    { "javax/microedition/m3g/Background", L_M3G_OBJ3D, K_M3G, 0, 0 },
    { "javax/microedition/m3g/VertexArray", L_M3G_OBJ3D, K_M3G, 0, 0 },
    { "javax/microedition/m3g/VertexBuffer", L_M3G_OBJ3D, K_M3G, 0, 0 },
    { "javax/microedition/m3g/TriangleStripArray", L_M3G_IB, K_M3G, 0, 0 },
    { "javax/microedition/m3g/KeyframeSequence", L_M3G_OBJ3D, K_M3G, 0, 0 },
    { "javax/microedition/m3g/AnimationController", L_M3G_OBJ3D, K_M3G, 0, 0 },
    { "javax/microedition/m3g/AnimationTrack", L_M3G_OBJ3D, K_M3G, 0, 0 },
    { "javax/microedition/m3g/Texture2D", L_M3G_TR, K_M3G, 0, 0 },
    { "javax/microedition/m3g/Camera", L_M3G_NODE, K_M3G, 0, 0 },
    { "javax/microedition/m3g/Light", L_M3G_NODE, K_M3G, 0, 0 },
    { "javax/microedition/m3g/Sprite3D", L_M3G_NODE, K_M3G, 0, 0 },
    { "javax/microedition/m3g/SkinnedMesh", L_M3G_MESH, K_M3G, 0, 0 },
    { "javax/microedition/m3g/MorphingMesh", L_M3G_MESH, K_M3G, 0, 0 },
    { "javax/microedition/m3g/World", L_M3G_GROUP, K_M3G, 0, 0 },
};
#define LIB_CNT ((u32)(sizeof(lib_classes) / sizeof(lib_classes[0])))

static JClass *add_class(Jvm *vm, JClass *c)
{
    if (vm->cls_cnt == vm->cls_cap) {
        u32 nc = vm->cls_cap ? vm->cls_cap * 2u : 64u;
        JClass **n = (JClass **)jr_zalloc(nc * (u32)sizeof(JClass *));
        if (!n) return 0;
        if (vm->classes) { jr_mcpy(n, vm->classes, vm->cls_cnt * (u32)sizeof(JClass *)); pal_free(vm->classes); }
        vm->classes = n; vm->cls_cap = nc;
    }
    vm->classes[vm->cls_cnt++] = c;
    return c;
}

static char *dup_name(const char *s, u32 n)
{
    char *d = (char *)pal_alloc(n + 1);
    if (d) { jr_mcpy(d, s, n); d[n] = 0; }
    return d;
}

static void inherit_layout(JClass *c)
{
    JClass *s = c->super;
    c->inst_slots = s ? s->inst_slots : 0;
}

static int alloc_maps(JClass *c, u16 extra_inst)
{
    u32 words = ((u32)c->inst_slots + extra_inst + 31u) / 32u + 1u;
    c->ref_map = (u32 *)jr_zalloc(words * 4u);
    if (!c->ref_map) return 0;
    if (c->super && c->super->ref_map) jr_mcpy(c->ref_map, c->super->ref_map, (((u32)c->super->inst_slots + 31u) / 32u) * 4u);
    return 1;
}

/* packages a game can depend on that this VM does not have (3D, network, vendor extensions) */
static int api_missing(const char *n, u32 l)
{
    static const char pk[][24] = { "javax/microedition/io/", "javax/wireless/", "javax/bluetooth/",
        "com/mascotcapsule/", "com/siemens/", "com/samsung/", "com/motorola/", "com/vodafone/", "com/sprintpcs/",
        "com/jblend/", "com/sonyericsson/", "com/lge/", "com/nttdocomo/", "javax/microedition/pim/" };
    for (u32 i = 0; i < sizeof(pk) / sizeof(pk[0]); i++) {
        u32 k = jr_strlen(pk[i]);
        if (l > k && !jr_mcmp(n, pk[i], k)) return 1;
    }
    return 0;
}

static JClass *make_lib(Jvm *vm, const char *name, u32 nlen)
{
    const LibCls *lc = 0;
    u32 li = 0;
    for (li = 0; li < LIB_CNT; li++) {
        if (jr_strlen(lib_classes[li].name) == nlen && !jr_mcmp(lib_classes[li].name, name, nlen)) { lc = &lib_classes[li]; break; }
    }
    if (!lc && !vm->missing[0] && api_missing(name, nlen)) {
        u32 n = nlen < sizeof(vm->missing) - 1 ? nlen : (u32)sizeof(vm->missing) - 1;
        jr_mcpy(vm->missing, name, n); vm->missing[n] = 0;
        JLOG("API not implemented: %s\n", vm->missing);
    }
    JClass *sup = 0;
    if (lc && lc->super >= 0) sup = cls_find_z(vm, lib_classes[(u32)lc->super].name);
    else if (!lc || li != L_OBJECT) sup = vm->cls_object ? vm->cls_object : cls_find_z(vm, "java/lang/Object");
    JClass *c = (JClass *)jr_zalloc(sizeof(JClass));
    if (!c) return 0;
    c->name = dup_name(name, nlen); c->nlen = (u16)nlen;
    c->flags = CF_LIB | CF_LINKED | CF_INITED | (lc ? lc->flags : 0);
    if (name[0] == '[') c->flags |= CF_INITED;
    c->kind = lc ? lc->kind : (sup ? sup->kind : K_INST);
    if (c->kind == K_INST && sup && sup->kind != K_INST) c->kind = sup->kind;
    c->super = sup;
    inherit_layout(c);
    u16 hid = lc ? lc->hidden : 0;
    if (!c->name || !alloc_maps(c, hid)) { pal_free(c->name); pal_free(c); return 0; }
    for (u16 i = 0; i < hid; i++) {
        c->ref_map[c->inst_slots / 32u] |= 1u << (c->inst_slots % 32u);
        c->inst_slots++;
    }
    return add_class(vm, c);
}

static int is_ref_desc(u8 ch) { return ch == 'L' || ch == '['; }

static void set_ref(u32 *map, u16 slot) { map[slot / 32u] |= 1u << (slot % 32u); }

static JClass *load_class(Jvm *vm, const char *name, u32 nlen)
{
    char path[160];
    if (nlen + 7 > sizeof(path)) return 0;
    jr_mcpy(path, name, nlen);
    jr_mcpy(path + nlen, ".class", 7);
    int ei = jar_find(&vm->jar, path, nlen + 6);
    if (ei < 0) return 0;
    u32 len = 0;
    u8 *raw = jar_extract_idx(&vm->jar, ei, &len);
    if (!raw) return 0;
    if (len < 24 || be32(raw) != 0xCAFEBABEu) { pal_free(raw); return 0; }

    JClass *c = (JClass *)jr_zalloc(sizeof(JClass));
    if (!c) { pal_free(raw); return 0; }
    c->raw = raw; c->raw_len = len;
    c->name = dup_name(name, nlen); c->nlen = (u16)nlen;
    c->kind = K_INST;

    u32 pos = 8;
    u16 cpc = be16(raw + pos); pos += 2;
    c->cp_cnt = cpc;
    c->cp = (CpEntry *)jr_zalloc((u32)cpc * (u32)sizeof(CpEntry));
    if (!c->cp || !c->name) goto fail;
    for (u16 i = 1; i < cpc; i++) {
        if (pos >= len) goto fail;
        CpEntry *e = &c->cp[i];
        u8 tag = raw[pos++];
        e->tag = tag;
        switch (tag) {
            case 1: e->a = be16(raw + pos); e->v = pos + 2; pos += 2u + e->a; break;
            case 3: case 4: e->v = be32(raw + pos); pos += 4; break;
            case 5: case 6:
                e->v = be32(raw + pos);
                if (i + 1 < cpc) c->cp[i + 1].v = be32(raw + pos + 4);
                pos += 8; i++;
                break;
            case 7: case 8: e->a = be16(raw + pos); pos += 2; break;
            case 9: case 10: case 11: case 12: e->a = be16(raw + pos); e->b = be16(raw + pos + 2); pos += 4; break;
            default: goto fail;
        }
    }
    if (pos + 8 > len) goto fail;
    c->access = be16(raw + pos);
    if (c->access & 0x0200) c->flags |= CF_IFACE;
    u16 super_i = be16(raw + pos + 4);
    pos += 6;
    if (super_i) {
        u16 sl; const u8 *sn = cp_utf(c, c->cp[super_i].a, &sl);
        c->super = sn ? cls_find(vm, (const char *)sn, sl) : 0;
        if (!c->super) goto fail;
    } else {
        c->super = vm->cls_object;
    }
    u16 icnt = be16(raw + pos); pos += 2;
    if (icnt) {
        c->ifaces = (JClass **)jr_zalloc((u32)icnt * (u32)sizeof(JClass *));
        if (!c->ifaces) goto fail;
        for (u16 i = 0; i < icnt; i++) {
            u16 ci = be16(raw + pos + 2u * i), il;
            const u8 *in = cp_utf(c, c->cp[ci].a, &il);
            JClass *ic = in ? cls_find(vm, (const char *)in, il) : 0;
            if (ic) c->ifaces[c->iface_cnt++] = ic;
        }
        pos += 2u * icnt;
    }

    /* fields: first pass counts, second assigns slots */
    u16 fcnt = be16(raw + pos); pos += 2;
    c->fields = (JField *)jr_zalloc((u32)(fcnt ? fcnt : 1) * (u32)sizeof(JField));
    if (!c->fields) goto fail;
    inherit_layout(c);
    u32 fpos = pos;
    u16 own_inst = 0;
    for (u16 i = 0; i < fcnt; i++) {
        if (fpos + 8 > len) goto fail;
        u16 acc = be16(raw + fpos), di = be16(raw + fpos + 4), ac = be16(raw + fpos + 6);
        u16 dl; const u8 *d = cp_utf(c, di, &dl);
        u16 w = (d && (d[0] == 'J' || d[0] == 'D')) ? 2 : 1;
        if (acc & 0x0008) c->static_slots = (u16)(c->static_slots + w); else own_inst = (u16)(own_inst + w);
        fpos += 8;
        for (u16 a = 0; a < ac; a++) { if (fpos + 6 > len) goto fail; fpos += 6u + be32(raw + fpos + 2); }
    }
    if (!alloc_maps(c, own_inst)) goto fail;
    c->statics = (s32 *)jr_zalloc((u32)(c->static_slots + 1) * 4u);
    c->sref_map = (u32 *)jr_zalloc(((u32)c->static_slots / 32u + 1u) * 4u);
    if (!c->statics || !c->sref_map) goto fail;
    u16 sslot = 0;
    for (u16 i = 0; i < fcnt; i++) {
        u16 acc = be16(raw + pos), ni = be16(raw + pos + 2), di = be16(raw + pos + 4), ac = be16(raw + pos + 6);
        JField *f = &c->fields[c->field_cnt++];
        f->access = acc;
        f->name = cp_utf(c, ni, &f->nlen);
        f->desc = cp_utf(c, di, &f->dlen);
        u16 w = (f->desc && (f->desc[0] == 'J' || f->desc[0] == 'D')) ? 2 : 1;
        int isref = f->desc && is_ref_desc(f->desc[0]);
        if (acc & 0x0008) {
            f->slot = sslot; sslot = (u16)(sslot + w);
            if (isref) set_ref(c->sref_map, f->slot);
        } else {
            f->slot = c->inst_slots; c->inst_slots = (u16)(c->inst_slots + w);
            if (isref) set_ref(c->ref_map, f->slot);
        }
        pos += 8;
        for (u16 a = 0; a < ac; a++) {
            u16 an = be16(raw + pos); u32 al = be32(raw + pos + 2);
            u16 anl; const u8 *as = cp_utf(c, an, &anl);
            if ((acc & 0x0008) && as && jr_streq_n(as, anl, "ConstantValue") && al == 2) {
                u16 vi = be16(raw + pos + 6);
                if (vi < cpc) {
                    CpEntry *ve = &c->cp[vi];
                    if (ve->tag == 3 || ve->tag == 4) c->statics[f->slot] = (s32)ve->v;
                    else if ((ve->tag == 5 || ve->tag == 6) && vi + 1 < cpc) { c->statics[f->slot] = (s32)c->cp[vi + 1].v; c->statics[f->slot + 1] = (s32)ve->v; }
                    else if (ve->tag == 8) f->cv = vi; /* String: materialised in cls_init */
                }
            }
            pos += 6u + al;
        }
    }

    /* methods */
    if (pos + 2 > len) goto fail;
    u16 mcnt = be16(raw + pos); pos += 2;
    c->methods = (JMethod *)jr_zalloc((u32)(mcnt ? mcnt : 1) * (u32)sizeof(JMethod));
    if (!c->methods) goto fail;
    for (u16 i = 0; i < mcnt; i++) {
        if (pos + 8 > len) goto fail;
        JMethod *m = &c->methods[c->method_cnt++];
        m->cls = c;
        m->access = be16(raw + pos);
        m->name = cp_utf(c, be16(raw + pos + 2), &m->nlen);
        m->desc = cp_utf(c, be16(raw + pos + 4), &m->dlen);
        u16 ac = be16(raw + pos + 6);
        pos += 8;
        if (!m->name || !m->desc) goto fail;
        m->nd_hash = nd_hash(m->name, m->nlen, m->desc, m->dlen);
        m->arg_slots = (u16)(desc_slots(m->desc, m->dlen, &m->ret_slots) + ((m->access & 0x0008) ? 0 : 1));
        for (u16 a = 0; a < ac; a++) {
            if (pos + 6 > len) goto fail;
            u16 an = be16(raw + pos); u32 al = be32(raw + pos + 2);
            u16 anl; const u8 *as = cp_utf(c, an, &anl);
            if (as && jr_streq_n(as, anl, "Code") && pos + 14 <= len) {
                m->max_stack = be16(raw + pos + 6);
                m->max_locals = be16(raw + pos + 8);
                m->code_len = be32(raw + pos + 10);
                m->code = raw + pos + 14;
                u32 ep = pos + 14 + m->code_len;
                if (ep + 2 <= len) { m->exc_cnt = be16(raw + ep); m->exc = raw + ep + 2; }
            }
            pos += 6u + al;
        }
    }
    c->flags |= CF_LINKED;
    return add_class(vm, c);
fail:
    JLOG("class load failed: %.*s\n", (int)nlen, name);
    pal_free(c->cp); pal_free(c->fields); pal_free(c->methods); pal_free(c->ifaces);
    pal_free(c->ref_map); pal_free(c->statics); pal_free(c->sref_map); pal_free(c->name);
    pal_free(c); pal_free(raw);
    return 0;
}

JClass *cls_find(Jvm *vm, const char *name, u32 nlen)
{
    for (u32 i = 0; i < vm->cls_cnt; i++) {
        JClass *c = vm->classes[i];
        if (c->nlen == nlen && !jr_mcmp(c->name, name, nlen)) return c;
    }
    if (nlen && name[0] != '[') {
        JClass *c = load_class(vm, name, nlen);
        if (c) return c;
        /* the class is in the JAR but could not be loaded (out of memory / corrupt): a stub would make
         * the game silently do nothing, so flag the VM as failed instead */
        char path[160];
        if (nlen + 7 <= sizeof(path)) {
            jr_mcpy(path, name, nlen);
            jr_mcpy(path + nlen, ".class", 7);
            int ei = jar_find(&vm->jar, path, nlen + 6);
            if (ei >= 0) {
                gc_run(vm);                      /* out of memory? free the garbage and try once more */
                c = load_class(vm, name, nlen);
                if (c) return c;
                void *probe = pal_alloc(vm->jar.ent[ei].usize * 3u);
                vm->err_code = probe ? JE_CORRUPT : JE_NOMEM;
                pal_free(probe);
                vm->fatal = 1;
                return 0;
            }
        }
    }
    return make_lib(vm, name, nlen);
}

JClass *cls_find_z(Jvm *vm, const char *name) { return cls_find(vm, name, jr_strlen(name)); }

int cls_is_sub(const JClass *c, const JClass *base)
{
    for (const JClass *k = c; k; k = k->super) {
        if (k == base) return 1;
        for (u16 i = 0; i < k->iface_cnt; i++) if (cls_is_sub(k->ifaces[i], base)) return 1;
    }
    return 0;
}

const u8 *cp_utf(const JClass *c, u16 idx, u16 *len)
{
    if (!idx || idx >= c->cp_cnt || c->cp[idx].tag != 1) { *len = 0; return 0; }
    *len = c->cp[idx].a;
    return c->raw + c->cp[idx].v;
}

u32 nd_hash(const u8 *n, u16 nl, const u8 *d, u16 dl)
{
    return jr_hash(d, dl, jr_hash(n, nl, JR_FNV_INIT));
}

int desc_slots(const u8 *d, u16 dl, u8 *ret_slots)
{
    int n = 0; u16 i = 1;
    while (i < dl && d[i] != ')') {
        u8 ch = d[i];
        if (ch == 'J' || ch == 'D') { n += 2; i++; continue; }
        while (i < dl && d[i] == '[') i++;
        if (i < dl && d[i] == 'L') while (i < dl && d[i] != ';') i++;
        i++; n++;
    }
    if (ret_slots) {
        u8 r = (i + 1 < dl) ? d[i + 1] : 'V';
        *ret_slots = (u8)(r == 'V' ? 0 : (r == 'J' || r == 'D') ? 2 : 1);
    }
    return n;
}

JMethod *cls_method(const JClass *c, const char *name, const char *desc)
{
    u32 nl = jr_strlen(name), dl = desc ? jr_strlen(desc) : 0;
    for (u16 i = 0; i < c->method_cnt; i++) {
        const JMethod *m = &c->methods[i];
        if (m->nlen == nl && !jr_mcmp(m->name, name, nl) && (!desc || (m->dlen == dl && !jr_mcmp(m->desc, desc, dl))))
            return (JMethod *)m;
    }
    return 0;
}

JMethod *cls_vmethod(const JClass *c, const u8 *name, u16 nlen, const u8 *desc, u16 dlen, u32 hash)
{
    for (const JClass *k = c; k; k = k->super) {
        for (u16 i = 0; i < k->method_cnt; i++) {
            const JMethod *m = &k->methods[i];
            if (m->nd_hash == hash && m->nlen == nlen && m->dlen == dlen &&
                !jr_mcmp(m->name, name, nlen) && !jr_mcmp(m->desc, desc, dlen)) return (JMethod *)m;
        }
    }
    return 0;
}

NativeFn native_lookup(const u8 *cn, u16 cl, const u8 *mn, u16 ml, const u8 *dn, u16 dl)
{
    u32 h = jr_hash(cn, cl, JR_FNV_INIT);
    h = jr_hash((const u8 *)".", 1, h);
    h = jr_hash(mn, ml, h);
    h = jr_hash(dn, dl, h);
    u32 lo = 0, hi = jr_natives_cnt;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2u;
        if (jr_natives[mid].hash == h) return jr_natives[mid].fn;
        if (jr_natives[mid].hash < h) lo = mid + 1; else hi = mid;
    }
    return 0;
}

JClass *res_class(Jvm *vm, JClass *c, u16 idx)
{
    if (!idx || idx >= c->cp_cnt) return 0;
    CpEntry *e = &c->cp[idx];
    if (e->rs) return (JClass *)e->p;
    u16 l; const u8 *n = cp_utf(c, e->a, &l);
    JClass *r = n ? cls_find(vm, (const char *)n, l) : 0;
    if (r) { e->p = r; e->rs = 1; }
    return r;
}

/* Field: e->p = owner class, e->v = slot, e->x = type char | 0x100 static */
int res_field(Jvm *vm, JClass *c, u16 idx)
{
    if (!idx || idx >= c->cp_cnt) return 0;
    CpEntry *e = &c->cp[idx];
    if (e->rs) return 1;
    JClass *oc = res_class(vm, c, e->a);
    if (!oc || e->b >= c->cp_cnt) return 0;
    CpEntry *nt = &c->cp[e->b];
    u16 nl, dl;
    const u8 *n = cp_utf(c, nt->a, &nl), *d = cp_utf(c, nt->b, &dl);
    if (!n || !d) return 0;
    for (JClass *k = oc; k; k = k->super) {
        for (u16 i = 0; i < k->field_cnt; i++) {
            JField *f = &k->fields[i];
            if (f->nlen == nl && f->dlen == dl && !jr_mcmp(f->name, n, nl) && !jr_mcmp(f->desc, d, dl)) {
                e->p = k; e->v = f->slot;
                e->x = (u16)(d[0] | ((f->access & 0x0008) ? 0x100 : 0));
                e->rs = 1;
                return 1;
            }
        }
        for (u16 j = 0; j < k->iface_cnt; j++) { /* interface constants */
            JClass *ik = k->ifaces[j];
            for (u16 i = 0; i < ik->field_cnt; i++) {
                JField *f = &ik->fields[i];
                if (f->nlen == nl && !jr_mcmp(f->name, n, nl)) {
                    e->p = ik; e->v = f->slot; e->x = (u16)(d[0] | 0x100); e->rs = 1;
                    return 1;
                }
            }
        }
    }
    if (oc->flags & CF_LIB) {
        /* library static (e.g. System.out): one shared 2-slot area per library class */
        if (!oc->statics) {
            oc->statics = (s32 *)jr_zalloc(8);
            oc->sref_map = (u32 *)jr_zalloc(4);
            if (!oc->statics || !oc->sref_map) return 0;
            oc->static_slots = 2;
            oc->sref_map[0] = 1;
        }
        if (!oc->statics[0] && jr_streq_n(d, dl, "Ljava/io/PrintStream;"))
            oc->statics[0] = inst_new(vm, cls_find_z(vm, "java/io/PrintStream"));
        if (!oc->statics[0]) oc->statics[0] = lib_static(vm, oc, d, dl);   /* List.SELECT_COMMAND ... */
        e->p = oc; e->v = 0; e->x = (u16)(d[0] | 0x100); e->rs = 1;
        return 1;
    }
    JLOG("unresolved field %.*s.%.*s\n", (int)oc->nlen, oc->name, (int)nl, n);
    return 0;
}

NativeFn lib_native(const JClass *k, const u8 *n, u16 nl, const u8 *d, u16 dl)
{
    for (; k; k = k->super) {
        if (k->flags & CF_LIB) {
            NativeFn f = native_lookup((const u8 *)k->name, k->nlen, n, nl, d, dl);
            if (f) return f;
        }
        for (u16 i = 0; i < k->iface_cnt; i++) {
            if (k->ifaces[i]->flags & CF_LIB) {
                NativeFn f = native_lookup((const u8 *)k->ifaces[i]->name, k->ifaces[i]->nlen, n, nl, d, dl);
                if (f) return f;
            }
        }
    }
    return 0;
}

JMRef *res_method(Jvm *vm, JClass *c, u16 idx)
{
    if (!idx || idx >= c->cp_cnt) return 0;
    CpEntry *e = &c->cp[idx];
    if (e->rs) return (JMRef *)e->p;
    JClass *rc = res_class(vm, c, e->a);
    if (!rc || e->b >= c->cp_cnt) return 0;
    CpEntry *nt = &c->cp[e->b];
    JMRef *r = (JMRef *)jr_zalloc(sizeof(JMRef));
    if (!r) return 0;
    r->name = cp_utf(c, nt->a, &r->nlen);
    r->desc = cp_utf(c, nt->b, &r->dlen);
    if (!r->name || !r->desc) { pal_free(r); return 0; }
    r->nd_hash = nd_hash(r->name, r->nlen, r->desc, r->dlen);
    r->ref_cls = rc;
    r->m = cls_vmethod(rc, r->name, r->nlen, r->desc, r->dlen, r->nd_hash);
    if (!r->m && (rc->flags & CF_IFACE)) {
        for (u16 i = 0; i < rc->iface_cnt && !r->m; i++)
            r->m = cls_vmethod(rc->ifaces[i], r->name, r->nlen, r->desc, r->dlen, r->nd_hash);
    }
    if (!r->m) r->nf = lib_native(rc, r->name, r->nlen, r->desc, r->dlen);
    r->arg_slots = (u16)desc_slots(r->desc, r->dlen, &r->ret_slots);
    e->p = r; e->rs = 1;
    if (!r->m && !r->nf) JLOG("missing native %.*s.%.*s%.*s\n", (int)rc->nlen, rc->name, (int)r->nlen, r->name, (int)r->dlen, r->desc);
    return r;
}

/* Ensure class is initialised. Returns 1 if ready, 0 if <clinit> frames were pushed. */
int cls_init(Jvm *vm, JThread *t, JClass *c)
{
    if (!c || (c->flags & CF_INITED)) return 1;
    c->flags |= CF_INITED;
    for (u16 i = 0; i < c->field_cnt; i++) {
        JField *f = &c->fields[i];
        if (!f->cv || !(f->access & 0x0008)) continue;
        u16 sl; const u8 *sv = cp_utf(c, c->cp[f->cv].a, &sl);
        if (sv) c->statics[f->slot] = str_from_utf8(vm, sv, sl);
    }
    int pushed = 0;
    JMethod *ci = cls_method(c, "<clinit>", "()V");
    if (ci && ci->code) { if (thr_push(vm, t, ci, 0, 0)) pushed = 1; }
    if (c->super && !(c->super->flags & CF_INITED)) {
        if (!cls_init(vm, t, c->super)) pushed = 1;
    }
    return pushed ? 0 : 1;
}

void cls_free_all(Jvm *vm)
{
    for (u32 i = 0; i < vm->cls_cnt; i++) {
        JClass *c = vm->classes[i];
        if (c->cp) {
            for (u16 k = 1; k < c->cp_cnt; k++)
                if ((c->cp[k].tag == 10 || c->cp[k].tag == 11) && c->cp[k].rs) pal_free(c->cp[k].p);
        }
        pal_free(c->cp); pal_free(c->fields); pal_free(c->methods); pal_free(c->ifaces);
        pal_free(c->ref_map); pal_free(c->statics); pal_free(c->sref_map); pal_free(c->name);
        pal_free(c->raw); pal_free(c);
    }
    pal_free(vm->classes);
    vm->classes = 0; vm->cls_cnt = vm->cls_cap = 0;
}
