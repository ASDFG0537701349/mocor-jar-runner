/* Compact CLDC 1.0/1.1 + MIDP 2.0 virtual machine for Mocor RTOS (and the macOS test host).
 * References are 32-bit handles into an object table, so the core runs identically on the
 * 32-bit ARM target and on a 64-bit host. All state lives on the heap (zero .data/.bss). */
#ifndef JVM_H
#define JVM_H

#include "jr_pal.h"
#include "jar_zip.h"

#define JR_SCREEN_W      240
#define JR_SCREEN_H      320
#define JR_STACK_SLOTS   6144u   /* per green thread */
#define JR_MAX_FRAMES    128
#define JR_SLICE_STEPS   20000u  /* bytecodes per scheduling quantum */
#define JR_TICK_WALL     22u     /* ms of VM work per host tick */
#define JR_SYNC_WALL     120u    /* ms a synchronous callback may block the host */
#define JR_GC_TRIGGER    (128u * 1024u)
#define JR_KEYQ          16
#define JR_KP            8

typedef s32 jref;   /* 0 = null; otherwise index into Jvm.objs */
struct Jvm;
struct JThread;
struct JClass;

/* Return value of a native: >=0 number of result slots, or one of: */
#define JN_EXC    (-1)  /* exception pending in thread */
#define JN_YIELD  (-2)  /* result already stored; thread must yield (sleep/wait/yield) */
typedef int (*NativeFn)(struct Jvm *vm, struct JThread *t, s32 *args);

typedef struct { u32 hash; NativeFn fn; } JNativeEnt;

/* ---------- objects ---------- */
enum {
    K_INST = 1, K_ARR, K_STR, K_SB, K_HASH, K_VEC, K_RAND, K_BOX, K_IMG, K_GFX, K_FONT,
    K_IS, K_RS, K_PLAYER, K_CLASS, K_ENUM, K_M3G
};
/* array element types (JVM newarray codes) + reference */
enum { T_BOOLEAN = 4, T_CHAR = 5, T_FLOAT = 6, T_DOUBLE = 7, T_BYTE = 8, T_SHORT = 9, T_INT = 10, T_LONG = 11, T_REF = 12 };

typedef struct JObject {
    struct JClass *cls;
    u8  kind;
    u8  mark;
    u8  etype;   /* arrays: element type; K_BOX: 'I','J','C','Z','B','S' */
    u8  dims;    /* arrays: dimensions of the element type (for checkcast of Object[][]) */
    u32 len;     /* instance slots / array length / string length */
} JObject;
#define ODATA(o) ((void *)((JObject *)(o) + 1))

typedef struct { u16 *buf; u32 cap; jref inner; } JSb;  /* K_SB: StringBuffer (u16) or byte OutputStream (u8), len = count */
typedef struct { jref *keys, *vals; u32 cap, cnt; } JHash; /* K_HASH */
typedef struct { jref *data; u32 cap; } JVec;           /* K_VEC, len = size */
typedef struct { jref src; u32 pos; jref owner; } JEnum; /* K_ENUM (owner: RecordStore for RecordEnumeration) */
typedef struct {                                        /* K_IS (all InputStreams) */
    jref inner;       /* DataInputStream -> wrapped stream */
    jref arr;         /* ByteArrayInputStream -> backing byte[] (kept alive) */
    u8  *buf;         /* resource streams own their buffer */
    u32  off, len, pos, mark;
} JStream;

/* ---------- classes ---------- */
typedef struct JMethod {
    struct JClass *cls;
    const u8 *name, *desc;
    u16 nlen, dlen;
    u32 nd_hash;      /* hash(name) ^ desc, for lookup */
    u16 access;
    u16 max_stack, max_locals;
    u16 arg_slots;    /* including 'this' */
    u8  ret_slots;
    u8  pad;
    const u8 *code;
    u32 code_len;
    const u8 *exc;
    u16 exc_cnt;
} JMethod;

typedef struct {
    const u8 *name, *desc;
    u16 nlen, dlen;
    u16 access;
    u16 slot;
    u16 cv;           /* ConstantValue cp index (String constants are materialised at init) */
} JField;

typedef struct JMRef {   /* resolved method reference */
    JMethod *m;          /* direct target (static/special/private) or declaration */
    NativeFn nf;         /* library method */
    const u8 *name, *desc;
    u16 nlen, dlen;
    u32 nd_hash;
    u16 arg_slots;
    u8  ret_slots;
    u8  virt;            /* needs receiver-class dispatch */
    struct JClass *ic_cls;   /* inline cache */
    JMethod *ic_m;
    NativeFn ic_nf;
    struct JClass *ref_cls;
} JMRef;

typedef struct {
    u8  tag;
    u8  rs;      /* resolved? */
    u16 a, b;
    u16 x;       /* field: type char; */
    u32 v;       /* utf: offset in raw; int: value; string: handle; field: slot */
    void *p;     /* class: JClass*; field: owner JClass*; method: JMRef* */
} CpEntry;

#define CF_LIB        0x01  /* synthetic library class (no bytecode) */
#define CF_IFACE      0x02
#define CF_INITED     0x04
#define CF_INITING    0x08
#define CF_LINKED     0x10

typedef struct JClass {
    char *name;
    u16 nlen;
    u8  flags;
    u8  kind;              /* object kind for 'new' (library classes) */
    struct JClass *super;
    struct JClass **ifaces;
    u16 iface_cnt;
    u16 access;
    u8 *raw;
    u32 raw_len;
    u16 cp_cnt;
    CpEntry *cp;
    u16 method_cnt;
    JMethod *methods;
    u16 field_cnt;
    JField *fields;
    u16 inst_slots;        /* including superclasses */
    u16 static_slots;
    u32 *ref_map;          /* instance reference slot bitmap */
    s32 *statics;
    u32 *sref_map;
    jref class_obj;
    struct JThread *init_thread;
} JClass;

/* ---------- threads ---------- */
typedef struct {
    JMethod *m;
    u32 pc;
    s32 *locals;
    s32 *sp;     /* operand stack top (next free) */
    s32 *base;   /* operand stack base */
} JFrame;

enum { TS_RUN = 0, TS_SLEEP, TS_WAIT, TS_DEAD };

typedef struct JThread {
    struct JThread *next;
    jref obj;          /* java.lang.Thread object (0 for system/callback threads) */
    u8   state;
    u8   is_cb;        /* callback thread: run synchronously */
    u8   yield;
    u8   pad;
    u32  wake_at;
    jref wait_obj;
    jref exc;
    s32 *stack;
    s32 *stack_end;
    JFrame frames[JR_MAX_FRAMES];
    s32  fp;           /* index of current frame, -1 = finished */
    s32  min_fp;       /* callback base frame */
    s32  paint_fp;     /* frame index of a running Canvas.paint, -1 = none */
} JThread;

/* ---------- graphics ---------- */
typedef struct {
    u16 w, h;
    u8  is_mutable;
    u8  has_alpha;     /* 1 = alpha plane present */
    u16 *pix;          /* RGB565 */
    u8  *alpha;        /* 0..255 or NULL (opaque) */
} JImage;

typedef struct {
    jref img;          /* 0 = screen */
    s32 tx, ty;
    s32 cx, cy, cw, ch;  /* clip, absolute surface coordinates */
    u32 rgb;
    u16 c565;
    u8  stroke;
    u8  alpha;         /* 0..255 (255 = opaque; used by DirectGraphics ARGB) */
    jref font;
} JGfx;

typedef struct {
    u8 face, style, size, pad;
} JFont;

typedef struct { jref listener; s32 state; s32 loops; s32 volume; } JPlayer;

/* ---------- RMS ---------- */
typedef struct JRec { struct JRec *next; u32 id, len; u8 data[]; } JRec;
typedef struct {
    char name[36];
    u32 next_id;
    u32 count;
    u32 version;
    JRec *recs;
    u16 path[160];
    u8 open;
} JStore;

/* ---------- VM ---------- */
typedef struct Jvm {
    JarArchive jar;
    u16 jar_path[160];
    u32 jar_plen;

    JClass **classes;
    u32 cls_cnt, cls_cap;

    JObject **objs;
    u32 obj_cap, obj_hint, obj_live;
    u32 alloc_since_gc;
    u8  gc_request;
    u8  running;
    u8  screen_dirty;
    u32 frame_no;        /* frames presented so far */
    u16 kp_key[JR_KP];   /* keys pressed whose release is still pending (quick-tap guard) */
    u32 kp_frame[JR_KP], kp_time[JR_KP];
    u8  repaint_pending;
    u8  painting;        /* a paint() is still running: the frame is not complete yet */
    u32 paint_t0;        /* clock_ms when it started */
    u8  hidden;          /* host window not in focus (hideNotify sent) */
    u8  asked_size;      /* game called getWidth/getHeight: it adapts to 240x320 */
    u8  view_lock;       /* view size decided for good */
    u16 view_w, view_h;  /* fixed-size game area to scale up (0 = native 240x320) */
    u16 seen_w, seen_h;  /* extent of everything drawn so far */
    u16 view_frames;     /* frames checked */

    JThread *threads;
    JThread *cur;
    JThread *spare;      /* recycled thread */

    jref midlet;
    jref display;
    jref current;        /* current Displayable */
    jref screen_gfx;     /* Graphics for Canvas.paint */
    jref m3g_g3d;        /* Graphics3D singleton */
    jref sys_strings[4];
    JClass *cls_object, *cls_string, *cls_class, *cls_thread, *cls_canvas, *cls_gamecanvas, *cls_throwable;

    JImage screen;
    u32 key_state, key_latch;
    u16 keyq[JR_KEYQ];
    u8  kq_head, kq_tail;
    u8  shown;
    u8  fullscreen;

    jref evq[16];        /* deferred events: callSerially runnables / player END_OF_MEDIA */
    u8   evq_kind[16];
    u32  evq_n;

    struct { jref timer, task; u32 next_ms, period_ms; u8 active; } timers[16];

    jref tmp_roots[8];
    u32  tmp_n;

    s64  epoch_ms;       /* wall clock base for currentTimeMillis */
    u32  clock_ms;       /* VM time, advanced by the host each tick */
    u64  rng;
    u32  steps_total;
    u8   fatal;          /* uncaught VirtualMachineError / NoClassDefFoundError: host should stop */

    JStore *stores[4];

    void *host;          /* platform back-pointer */
    u8   err_code;       /* JE_* */
    u8   uncaught;       /* some thread died of an exception */
    char err_what[48];   /* exception class or missing API */
    char missing[48];    /* first library class the game wants and we do not implement */

    /* high-level UI (jvm_screen.c) */
    u8   cmd_menu, cmd_sel;   /* command menu open / selected line */
    u8   ed_mode;             /* 0 abc, 1 ABC, 2 123, 3 Hebrew */
    u8   ed_idx;              /* multi-tap position */
    s32  ed_key;
    u32  ed_time;
    s32  scr_scroll;
    jref alert_next;
    u32  alert_at;            /* clock_ms at which the alert closes, 0 = stays */
} Jvm;

enum { JE_NONE, JE_CORRUPT, JE_NOMEM, JE_MISSING, JE_CRASH };
typedef struct { u8 code; char what[48]; } JErr;
#define DS 4   /* hidden slots of Displayable: commands, listener, title, ticker */

/* ---------- jvm_class.c ---------- */
JClass  *cls_find(Jvm *vm, const char *name, u32 nlen);       /* loads if needed */
JClass  *cls_find_z(Jvm *vm, const char *name);
int      cls_is_sub(const JClass *c, const JClass *base);
JMethod *cls_method(const JClass *c, const char *name, const char *desc); /* own methods only */
JMethod *cls_vmethod(const JClass *c, const u8 *name, u16 nlen, const u8 *desc, u16 dlen, u32 hash);
int      cls_init(Jvm *vm, JThread *t, JClass *c);   /* 1 = ready, 0 = <clinit> frame pushed, -1 = error */
const u8 *cp_utf(const JClass *c, u16 idx, u16 *len);
int      res_field(Jvm *vm, JClass *c, u16 idx);
JMRef   *res_method(Jvm *vm, JClass *c, u16 idx);
JClass  *res_class(Jvm *vm, JClass *c, u16 idx);
u32      nd_hash(const u8 *n, u16 nl, const u8 *d, u16 dl);
NativeFn native_lookup(const u8 *cn, u16 cl, const u8 *mn, u16 ml, const u8 *dn, u16 dl);
NativeFn lib_native(const JClass *k, const u8 *n, u16 nl, const u8 *d, u16 dl);
int      desc_slots(const u8 *d, u16 dl, u8 *ret_slots);
void     cls_free_all(Jvm *vm);

/* ---------- jvm_heap.c ---------- */
JObject *obj_get(Jvm *vm, jref r);
jref     obj_new(Jvm *vm, JClass *cls, u8 kind, u32 payload);
jref     inst_new(Jvm *vm, JClass *cls);
jref     arr_new(Jvm *vm, u8 etype, u32 len, JClass *ecls, u8 dims);
u32      arr_esize(u8 etype);
void     heap_note(Jvm *vm, u32 bytes);
jref     str_new(Jvm *vm, const u16 *chars, u32 len);
jref     str_from_utf8(Jvm *vm, const u8 *s, u32 n);
jref     str_from_ascii(Jvm *vm, const char *s);
u16     *str_chars(Jvm *vm, jref s, u32 *len);
int      str_to_ascii(Jvm *vm, jref s, char *out, u32 cap);
int      obj_replace(Jvm *vm, jref r, JObject *nobj);
void     gc_run(Jvm *vm);
void     heap_free_all(Jvm *vm);
void     tmp_push(Jvm *vm, jref r);
void     tmp_pop(Jvm *vm, u32 n);
JClass  *sys_class(Jvm *vm, const char *name);

/* ---------- jvm_interp.c ---------- */
JThread *thr_new(Jvm *vm, jref obj);
void     thr_free(Jvm *vm, JThread *t);
int      thr_push(Jvm *vm, JThread *t, JMethod *m, const s32 *args, u32 nargs);
void     thr_run(Jvm *vm, JThread *t, u32 steps);
int      vm_throw(Jvm *vm, JThread *t, const char *cls, const char *msg);
int      vm_call(Jvm *vm, jref obj, const char *name, const char *desc, const s32 *args, u32 nargs);
int      vm_paint(Jvm *vm, jref canvas, jref gfx);
void     paint_done(Jvm *vm, JThread *t);
int      vm_call_static(Jvm *vm, JClass *c, const char *name, const char *desc);
void     vm_schedule(Jvm *vm, u32 max_steps);
u32      vm_now(Jvm *vm);

/* ---------- jvm_lcdui.c / jvm_gfx.c ---------- */
JImage  *img_of(Jvm *vm, jref r);
jref     img_new(Jvm *vm, u32 w, u32 h, int is_mutable, int with_alpha);
jref     gfx_new(Jvm *vm, jref img);
JImage  *gfx_target(Jvm *vm, JGfx *g);
void     ui_key(Jvm *vm, s32 jkey, int pressed);
void     ui_tick(Jvm *vm);

/* ---------- jvm_screen.c: commands, Form, List, TextBox, Alert ---------- */
int      scr_is_screen(Jvm *vm);              /* current Displayable is a Screen (drawn by scr_render) */
int      scr_visible(Jvm *vm);                /* scr_render has something to draw (screen, command menu or softkeys) */
void     scr_render(Jvm *vm);
u16      scr_key_char(u32 digit, u32 mode, u32 idx, u32 *cnt);   /* multi-tap letters; mode 0 abc, 1 ABC, 2 123, 3 Hebrew */
s32      scr_softbar(Jvm *vm, jref r);
int      scr_key(Jvm *vm, s32 k);             /* key press; 1 = consumed */
void     scr_tick(Jvm *vm);
void     scr_shown(Jvm *vm, jref prev);       /* Display.setCurrent changed the screen */
jref     lib_static(Jvm *vm, JClass *c, const u8 *desc, u16 dl);

/* ---------- jvm_rms.c ---------- */
void     rms_close_all(Jvm *vm);

/* ---------- public API (jvm_interp.c) ---------- */
Jvm *jvm_create(const u16 *jar_path, void *host, JErr *err);
void jvm_error(const Jvm *vm, JErr *out);
void jvm_destroy(Jvm *vm);
void jvm_tick(Jvm *vm, u32 elapsed_ms, u32 max_steps); /* advance clock, deliver events, run threads */
void jvm_key(Jvm *vm, s32 java_key, int pressed);
void jvm_focus(Jvm *vm, int shown);
void jvm_view_update(Jvm *vm);       /* call once per presented frame: detects fixed 176x208 / 128x160 games */   /* host window lost/regained focus: hideNotify / showNotify */
u32  jvm_next_wake(Jvm *vm); /* ms until a thread or event needs the VM (0 = now, 0xFFFFFFFF = nothing) */

extern const JNativeEnt jr_natives[];
extern const u32 jr_natives_cnt;

static inline s64 jl_get(const s32 *p) { return (s64)(((u64)(u32)p[1] << 32) | (u32)p[0]); }
static inline void jl_set(s32 *p, s64 v) { p[0] = (s32)(u32)(u64)v; p[1] = (s32)(u32)((u64)v >> 32); }

#ifdef JR_HOST
void jr_logf(const char *fmt, ...);
#define JLOG(...) jr_logf(__VA_ARGS__)
#else
#define JLOG(...) do { } while (0)
#endif

#endif
