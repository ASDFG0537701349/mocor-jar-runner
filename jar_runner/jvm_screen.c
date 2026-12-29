/* MIDP high-level UI: Command / softkeys on any Displayable, and the Screen family (Form, List, TextBox,
 * Alert) with their Items. The widgets live in ordinary VM objects (hidden slots, see lib_classes); this
 * file keeps their state, handles keys and draws them with the phone's own font through ui_*(). */
#include "jvm_nat.h"
#include "jar_runner.h"
#include "../theme/ui_shape.h"
UI_DEFINE_PILL(void *, ui_fill)

/* hidden slots */
#define D_CMDS 0
#define D_LISTENER 1
#define D_TITLE 2
#define D_TICKER 3
#define C_LABEL 0   /* Command */
#define C_TYPE 1
#define C_PRIO 2
#define C_LONG 3
#define F_ITEMS (DS + 0)   /* Form */
#define F_FOCUS (DS + 1)
#define F_LISTENER (DS + 2)
#define A_TEXT (DS + 0)    /* Alert */
#define A_IMG (DS + 1)
#define A_TIME (DS + 2)
#define A_TYPE (DS + 3)
#define I_LABEL 0          /* Item */
#define I_FORM 1
#define I_CMDS 2
#define I_LISTENER 3
#define I_DEFCMD 4
#define IS 5               /* first slot of an Item subclass */
#define CH_ITEMS 0         /* Choice, relative to choice_base(): List DS, ChoiceGroup IS */
#define CH_TYPE 1
#define CH_FOCUS 2
#define CH_SELCMD 3
#define T_TEXT 0           /* text, relative to text_base(): TextBox DS, TextField IS */
#define T_MAX 1
#define T_CONS 2

enum { W_NONE, W_FORM, W_LIST, W_TEXTBOX, W_ALERT, W_STRING, W_IMAGE, W_FIELD, W_CHOICE, W_GAUGE, W_SPACER };
enum { CH_EXCLUSIVE = 1, CH_MULTIPLE = 2, CH_IMPLICIT = 3, CH_POPUP = 4 };

#define MAX_CMDS 12
#define TOP_H    28
#define BOT_Y    297
#define VIEW_Y   (TOP_H + 4)
#define VIEW_H   (BOT_Y - VIEW_Y - 2)
#define ROW_H    32
#define LINE_H   20
#define FS       15

static const u16 W_OPTIONS[] = { 0x5D0,0x5E4,0x5E9,0x5E8,0x5D5,0x5D9,0x5D5,0x5EA };   /* אפשרויות */
static const u16 W_SELECT[]  = { 0x5D1,0x5D7,0x5E8 };                                 /* בחר */
static const u16 W_OKAY[]    = { 0x5D0,0x5D9,0x5E9,0x5D5,0x5E8 };                     /* אישור */
static const u16 W_CLOSE[]   = { 0x5E1,0x5D2,0x5D5,0x5E8 };                           /* סגור */
static const u16 W_EDHINT[]  = { '*',' ',0x5DE,0x5D7,0x5E7,' ',' ',' ','#',' ',0x5E9,0x5E4,0x5D4 }; /* * מחק   # שפה */
static const u16 W_HEB[]     = { 0x5D0,0x5D1,0x5D2 };                                 /* אבג */
#define WLEN(x) ((u32)(sizeof(x) / sizeof((x)[0])))

/* ---------------- object access ---------------- */
static s32 *slots(Jvm *vm, jref r, u32 min)
{
    JObject *o = obj_get(vm, r);
    return (o && o->kind == K_INST && o->len >= min) ? (s32 *)ODATA(o) : 0;
}

static int widget(Jvm *vm, jref r)
{
    static const struct { char n[12]; u8 w; } tab[] = {
        { "Form", W_FORM }, { "List", W_LIST }, { "TextBox", W_TEXTBOX }, { "Alert", W_ALERT }, { "StringItem", W_STRING },
        { "ImageItem", W_IMAGE }, { "TextField", W_FIELD }, { "ChoiceGroup", W_CHOICE }, { "Gauge", W_GAUGE }, { "Spacer", W_SPACER } };
    static const char pk[] = "javax/microedition/lcdui/";
    JObject *o = obj_get(vm, r);
    if (!o || o->kind != K_INST) return W_NONE;
    const JClass *c = o->cls;
    while (c && !(c->flags & CF_LIB)) c = c->super;
    if (!c || c->nlen <= sizeof(pk) - 1 || jr_mcmp(c->name, pk, sizeof(pk) - 1)) return W_NONE;
    for (u32 i = 0; i < sizeof(tab) / sizeof(tab[0]); i++)
        if (jr_streq(c->name + sizeof(pk) - 1, tab[i].n)) return tab[i].w;
    return W_NONE;
}

static u32 vec_len(Jvm *vm, jref v)
{
    JObject *o = obj_get(vm, v);
    return (o && o->kind == K_VEC) ? o->len : 0;
}
static jref vec_get(Jvm *vm, jref v, u32 i)
{
    JObject *o = obj_get(vm, v);
    return (o && o->kind == K_VEC && i < o->len) ? ((JVec *)ODATA(o))->data[i] : 0;
}

int n_vec_insert(Jvm *vm, JThread *t, s32 *a);
int n_vec_set(Jvm *vm, JThread *t, s32 *a);
int n_vec_removeat(Jvm *vm, JThread *t, s32 *a);

/* put x at position i (i < 0: append) of the Vector held in slot s of object r; creates the Vector if needed */
static int vec_put(Jvm *vm, JThread *t, jref r, u32 s, jref x, s32 i)
{
    s32 *f = slots(vm, r, s + 1);
    if (!f) return nat_npe(vm, t);
    if (!f[s]) {
        tmp_push(vm, r); tmp_push(vm, x);
        jref v = obj_new(vm, cls_find_z(vm, "java/util/Vector"), K_VEC, sizeof(JVec));
        tmp_pop(vm, 2);
        f = slots(vm, r, s + 1);
        if (!v || !f) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
        f[s] = v;
    }
    s32 b[3] = { f[s], x, i < 0 ? (s32)vec_len(vm, f[s]) : i };
    return n_vec_insert(vm, t, b);
}

static void touch(Jvm *vm) { if (scr_visible(vm)) vm->repaint_pending = 1; }

int scr_is_screen(Jvm *vm)
{
    int w = widget(vm, vm->current);
    return w >= W_FORM && w <= W_ALERT;
}

/* ---------------- commands and softkeys ---------------- */
static jref focused_item(Jvm *vm);

static u32 add_cmds(Jvm *vm, jref v, jref *out, u32 n)
{
    u32 k = vec_len(vm, v);
    for (u32 i = 0; i < k && n < MAX_CMDS; i++) {
        jref c = vec_get(vm, v, i);
        s32 *f = slots(vm, c, 4);
        if (!f) continue;
        u32 p = n;
        while (p > 0) {                                    /* stable insertion by priority */
            s32 *q = slots(vm, out[p - 1], 4);
            if (!q || q[C_PRIO] <= f[C_PRIO]) break;
            out[p] = out[p - 1]; p--;
        }
        out[p] = c; n++;
    }
    return n;
}

/* left[] = commands behind the left softkey, *right = the back/exit command */
static u32 soft_cmds(Jvm *vm, jref *left, jref *right)
{
    jref all[MAX_CMDS];
    u32 n = 0, k = 0;
    s32 *d = slots(vm, vm->current, DS);
    *right = 0;
    if (!d) return 0;
    n = add_cmds(vm, d[D_CMDS], all, 0);
    jref it = focused_item(vm);
    s32 *f = it ? slots(vm, it, IS) : 0;
    if (f) n = add_cmds(vm, f[I_CMDS], all, n);
    for (u32 i = 0; i < n; i++) {
        s32 ty = slots(vm, all[i], 4)[C_TYPE];
        if (!*right && (ty == 2 || ty == 3 || ty == 6 || ty == 7)) *right = all[i];   /* BACK CANCEL STOP EXIT */
        else left[k++] = all[i];
    }
    return k;
}

int scr_visible(Jvm *vm)
{
    if (scr_is_screen(vm) || vm->cmd_menu) return 1;
    s32 *d = slots(vm, vm->current, DS);
    return d && !vm->fullscreen && vec_len(vm, d[D_CMDS]) != 0;
}

/* Height the softkey bar takes from a Displayable that is not full screen and has commands */
s32 scr_softbar(Jvm *vm, jref r)
{
    s32 *d = slots(vm, r, DS);
    return (d && !vm->fullscreen && vec_len(vm, d[D_CMDS])) ? LCD_H - BOT_Y + 1 : 0;
}

static void dismiss_alert(Jvm *vm)
{
    jref n = vm->alert_next;
    vm->alert_at = 0;
    if (!n || widget(vm, vm->current) != W_ALERT) return;
    vm->current = n; vm->alert_next = 0; vm->shown = 0; vm->cmd_menu = 0;
    vm->scr_scroll = 0; vm->ed_key = 0;
    vm->repaint_pending = 1;
}

static void fire_cmd(Jvm *vm, jref cmd)
{
    vm->cmd_menu = 0;
    vm->repaint_pending = 1;
    if (!cmd) return;
    jref it = focused_item(vm);
    s32 *f = it ? slots(vm, it, IS) : 0;
    if (f && f[I_LISTENER]) {
        u32 n = vec_len(vm, f[I_CMDS]);
        for (u32 i = 0; i < n; i++) if (vec_get(vm, f[I_CMDS], i) == cmd) {
            s32 args[2] = { cmd, it };
            vm_call(vm, f[I_LISTENER], "commandAction", "(Ljavax/microedition/lcdui/Command;Ljavax/microedition/lcdui/Item;)V", args, 2);
            return;
        }
    }
    s32 *d = slots(vm, vm->current, DS);
    if (d && d[D_LISTENER]) {
        s32 args[2] = { cmd, vm->current };
        vm_call(vm, d[D_LISTENER], "commandAction", "(Ljavax/microedition/lcdui/Command;Ljavax/microedition/lcdui/Displayable;)V", args, 2);
    } else if (widget(vm, vm->current) == W_ALERT) dismiss_alert(vm);
}

jref lib_static(Jvm *vm, JClass *c, const u8 *desc, u16 dl)
{
    (void)c;
    if (!jr_streq_n(desc, dl, "Ljavax/microedition/lcdui/Command;")) return 0;
    jref r = inst_new(vm, cls_find_z(vm, "javax/microedition/lcdui/Command"));
    s32 *f = slots(vm, r, 4);
    if (f) f[C_TYPE] = 4;                  /* List.SELECT_COMMAND / Alert.DISMISS_COMMAND */
    return r;
}

static jref select_command(Jvm *vm)
{
    JClass *c = cls_find_z(vm, "javax/microedition/lcdui/List");
    if (!c) return 0;
    if (!c->statics) {
        c->statics = (s32 *)jr_zalloc(8);
        c->sref_map = (u32 *)jr_zalloc(4);
        if (!c->statics || !c->sref_map) return 0;
        c->static_slots = 2; c->sref_map[0] = 1;
    }
    static const char d[] = "Ljavax/microedition/lcdui/Command;";
    if (!c->statics[0]) { jref r = lib_static(vm, c, (const u8 *)d, sizeof(d) - 1); c->statics[0] = r; }
    return c->statics[0];
}

void scr_shown(Jvm *vm, jref prev)
{
    int w = widget(vm, vm->current);
    vm->cmd_menu = 0; vm->scr_scroll = 0; vm->ed_key = 0; vm->ed_mode = 0;
    vm->alert_at = 0;
    if (w == W_ALERT) {
        s32 *f = slots(vm, vm->current, DS + 4);
        if (widget(vm, prev) != W_ALERT) vm->alert_next = prev;
        if (f && f[A_TIME] > 0) vm->alert_at = (vm->clock_ms + (u32)f[A_TIME]) | 1u;
    }
}

/* ---------------- text ---------------- */
static u32 char_w(u16 c)
{
    if (c == ' ' || c == 'i' || c == 'l' || c == 'j' || c == '.' || c == ',' || c == ':' || c == ';' || c == '!' || c == '\'' || c == '|') return 5;
    if (c == 'm' || c == 'w' || c == 'M' || c == 'W' || c == '@') return 14;
    if (c >= 'A' && c <= 'Z') return 11;
    if (c >= 0x590 && c < 0x600) return 9;
    return c < 0x600 ? 9 : 15;
}

static int is_rtl(const u16 *s, u32 n)
{
    for (u32 i = 0; i < n; i++) {
        if (s[i] >= 0x590 && s[i] < 0x700) return 1;
        if ((s[i] | 32) >= 'a' && (s[i] | 32) <= 'z') return 0;
    }
    return 0;
}

/* length of the next display line of s; *next = where the following line starts */
static u32 wrap(const u16 *s, u32 n, u32 maxw, u32 *next)
{
    u32 w = 0, sp = 0;
    for (u32 i = 0; i < n; i++) {
        if (s[i] == '\n' || s[i] == '\r') { *next = i + 1; if (s[i] == '\r' && i + 1 < n && s[i + 1] == '\n') (*next)++; return i; }
        if (s[i] == ' ') sp = i;
        w += char_w(s[i]);
        if (w > maxw && i) {
            if (sp) { *next = sp + 1; return sp; }
            *next = i; return i;
        }
    }
    *next = n;
    return n;
}

static void put_text(Jvm *vm, s32 x, s32 y, s32 w, s32 h, const u16 *s, u32 n, u16 col, u32 font, int center)
{
    if (n) ui_text(vm->host, x, y, w, h, s, n, col, font, center ? ALIGN_CENTER_VMID : is_rtl(s, n) ? ALIGN_RIGHT_VMID : ALIGN_LEFT_VMID);
}

static void put_str(Jvm *vm, s32 x, s32 y, s32 w, s32 h, jref r, u16 col, u32 font, int center)
{
    u32 n = 0; const u16 *s = str_chars(vm, r, &n);
    if (s) put_text(vm, x, y, w, h, s, n, col, font, center);
}

/* wrapped paragraph; returns its height. Lines outside the view are measured but not drawn */
static s32 para(Jvm *vm, s32 y, jref r, u16 col, int draw, int center)
{
    u32 n = 0; const u16 *s = str_chars(vm, r, &n);
    s32 h = 0;
    while (s && n) {
        u32 nx, k = wrap(s, n, LCD_W - 24, &nx);
        if (draw && y + h >= VIEW_Y && y + h + LINE_H <= VIEW_Y + VIEW_H) put_text(vm, 8, y + h, LCD_W - 16, LINE_H, s, k, col, FS, center);
        h += LINE_H; s += nx; n -= nx;
    }
    return h;
}

/* ---------------- Choice (List, ChoiceGroup) ---------------- */
static u32 choice_base(int w) { return w == W_LIST ? DS : IS; }
static s32 *choice(Jvm *vm, jref r)
{
    int w = widget(vm, r);
    if (w != W_LIST && w != W_CHOICE) return 0;
    s32 *f = slots(vm, r, choice_base(w) + 4);
    return f ? f + choice_base(w) : 0;
}
static s32 *el(Jvm *vm, const s32 *c, u32 i) { return slots(vm, vec_get(vm, c[CH_ITEMS], i), 3); }

static void choice_select(Jvm *vm, s32 *c, u32 i, int on)
{
    u32 n = vec_len(vm, c[CH_ITEMS]);
    if (i >= n) return;
    if (c[CH_TYPE] == CH_MULTIPLE) { s32 *e = el(vm, c, i); if (e) e[2] = on; return; }
    if (!on) return;
    for (u32 k = 0; k < n; k++) { s32 *e = el(vm, c, k); if (e) e[2] = (k == i); }
    if (c[CH_TYPE] == CH_IMPLICIT) c[CH_FOCUS] = (s32)i;
}

static void draw_row(Jvm *vm, s32 y, const s32 *c, u32 i, int hi)
{
    s32 *e = el(vm, c, i);
    if (!e || y < VIEW_Y || y + ROW_H > VIEW_Y + VIEW_H) return;
    if (hi) pill(vm->host, 2, y, LCD_W - 10, ROW_H - 2, JR_CARD_HI, 2);
    u32 n = 0; const u16 *s = str_chars(vm, e[0], &n);
    int rtl = s && is_rtl(s, n);
    s32 x = 10, w = LCD_W - 28;
    if (c[CH_TYPE] != CH_IMPLICIT) {                       /* check mark box */
        s32 bx = rtl ? LCD_W - 30 : 10;
        ui_fill(vm->host, bx, y + 8, 14, 14, hi ? JR_INK_HI : JR_SUB);
        ui_fill(vm->host, bx + 2, y + 10, 10, 10, JR_BG);
        if (e[2]) ui_fill(vm->host, bx + 4, y + 12, 6, 6, JR_ACCENT);
        w -= 22; if (!rtl) x += 22;
    }
    JImage *im = img_of(vm, e[1]);
    if (im) {
        s32 iw = im->w < 24 ? im->w : 24;
        ui_image(vm->host, rtl ? x + w - iw : x, y + 3, 24, 24, im);
        w -= 28; if (!rtl) x += 28;
    }
    if (s) put_text(vm, x, y, w, ROW_H - 2, s, n, hi ? JR_INK_HI : JR_INK, FS, 0);
}

/* ---------------- editable text (TextBox, TextField) ---------------- */
static s32 *textual(Jvm *vm, jref r)
{
    int w = widget(vm, r);
    if (w == W_TEXTBOX) { s32 *f = slots(vm, r, DS + 3); return f ? f + DS : 0; }
    if (w == W_FIELD) { s32 *f = slots(vm, r, IS + 3); return f ? f + IS : 0; }
    return 0;
}

static jref edit_target(Jvm *vm)
{
    int w = widget(vm, vm->current);
    if (w == W_TEXTBOX) return vm->current;
    jref it = focused_item(vm);
    return widget(vm, it) == W_FIELD ? it : 0;
}

static int digits_only(s32 cons) { s32 k = cons & 0xFFFF; return k == 2 || k == 3 || k == 5; }

static const u16 *key_letters(u32 d, u32 mode, u32 *n)
{
    static const char lat[10][10] = { " 0", ".,?!'-@:1", "abc2", "def3", "ghi4", "jkl5", "mno6", "pqrs7", "tuv8", "wxyz9" };
    static const u16 heb[8][7] = { { 0x5D3,0x5D4,0x5D5,'2' }, { 0x5D0,0x5D1,0x5D2,'3' }, { 0x5DE,0x5DD,0x5E0,0x5DF,'4' },
        { 0x5D9,0x5DB,0x5DA,0x5DC,'5' }, { 0x5D6,0x5D7,0x5D8,'6' }, { 0x5E8,0x5E9,0x5EA,'7' }, { 0x5E6,0x5E5,0x5E7,'8' }, { 0x5E1,0x5E2,0x5E4,0x5E3,'9' } };
    if (mode == 3 && d >= 2) { u32 k = 0; while (k < 7 && heb[d - 2][k]) k++; *n = k; return heb[d - 2]; }
    *n = jr_strlen(lat[d]);
    return 0;
}

u16 scr_key_char(u32 d, u32 mode, u32 idx, u32 *cnt)
{
    static const char lat[10][10] = { " 0", ".,?!'-@:1", "abc2", "def3", "ghi4", "jkl5", "mno6", "pqrs7", "tuv8", "wxyz9" };
    if (mode == 2) { *cnt = 1; return (u16)('0' + d); }
    const u16 *h = key_letters(d, mode, cnt);
    if (h) return h[idx % *cnt];
    char c = lat[d][idx % *cnt];
    return (u16)((mode == 1 && c >= 'a' && c <= 'z') ? c - 32 : c);
}

static int edit_key(Jvm *vm, jref r, s32 k)
{
    s32 *f = textual(vm, r);
    if (!f || (f[T_CONS] & 0x20000)) return 0;             /* UNEDITABLE */
    int dig = digits_only(f[T_CONS]);
    if (k == '#') { vm->ed_mode = dig ? 2 : (u8)((vm->ed_mode + 1) & 3); vm->ed_key = 0; vm->repaint_pending = 1; return 1; }
    if (k != '*' && !(k >= '0' && k <= '9')) return 0;
    u32 n = 0, cnt = 1; const u16 *s = str_chars(vm, f[T_TEXT], &n);
    u32 keep = n, add = 0; u16 ch = 0;
    if (k == '*') { if (!n) return 1; keep = n - 1; vm->ed_key = 0; }
    else {
        u32 mode = dig ? 2 : vm->ed_mode;
        if (vm->ed_key == k && mode != 2 && n && vm->clock_ms - vm->ed_time < 900u) { vm->ed_idx++; keep = n - 1; }
        else vm->ed_idx = 0;
        ch = scr_key_char((u32)(k - '0'), mode, vm->ed_idx, &cnt);
        add = 1; vm->ed_key = k; vm->ed_time = vm->clock_ms;
        if (f[T_MAX] > 0 && keep + 1 > (u32)f[T_MAX]) { vm->ed_key = 0; return 1; }
    }
    jref ns = str_new(vm, 0, keep + add);
    u16 *d = str_chars(vm, ns, &cnt);
    f = textual(vm, r);
    s = str_chars(vm, f[T_TEXT], &n);
    if (!d) return 1;
    for (u32 i = 0; i < keep && s; i++) d[i] = s[i];
    if (add) d[keep] = ch;
    f[T_TEXT] = ns;
    vm->repaint_pending = 1;
    if (widget(vm, vm->current) == W_FORM) {
        s32 *fm = slots(vm, vm->current, DS + 3);
        if (fm && fm[F_LISTENER]) vm_call(vm, fm[F_LISTENER], "itemStateChanged", "(Ljavax/microedition/lcdui/Item;)V", &r, 1);
    }
    return 1;
}

/* ---------------- Form layout ---------------- */
typedef struct {
    int draw;
    s32 want;          /* focus index looked for */
    s32 n;             /* focusable stops seen so far */
    s32 y0, y1;        /* extent of the wanted stop, relative to the form top */
    jref item;         /* item holding it */
    u32 sub;           /* choice element inside the item */
    s32 total;         /* full height */
} FormPass;

static int stop(FormPass *p, s32 y, s32 h, jref it, u32 sub)
{
    int hit = p->n++ == p->want;
    if (hit) { p->y0 = y; p->y1 = y + h; p->item = it; p->sub = sub; }
    return hit;
}

static void form_walk(Jvm *vm, FormPass *p)
{
    s32 *fm = slots(vm, vm->current, DS + 3);
    if (!fm) return;
    u32 n = vec_len(vm, fm[F_ITEMS]);
    s32 y = 0, base = VIEW_Y - vm->scr_scroll;
    for (u32 i = 0; i < n; i++) {
        jref it = vec_get(vm, fm[F_ITEMS], i);
        int w = widget(vm, it);
        s32 *f = slots(vm, it, IS);
        if (!f) continue;
        s32 sy = y;
        int has_cmd = vec_len(vm, f[I_CMDS]) != 0;
        int own = 0;
        if (has_cmd && (w == W_STRING || w == W_IMAGE)) own = p->n == p->want;
        y += para(vm, base + y, f[I_LABEL], JR_ACCENT, p->draw, 0);
        if (w == W_STRING) y += para(vm, base + y, f[IS], own ? JR_INK_HI : JR_INK, p->draw, 0);
        else if (w == W_IMAGE) {
            JImage *im = img_of(vm, f[IS]);
            if (im) {
                if (p->draw && base + y >= VIEW_Y && base + y + im->h <= VIEW_Y + VIEW_H)
                    ui_image(vm->host, (LCD_W - (im->w < LCD_W ? im->w : LCD_W)) / 2, base + y, LCD_W, VIEW_H, im);
                y += im->h + 2;
            } else y += para(vm, base + y, f[IS + 1], JR_INK, p->draw, 0);
        } else if (w == W_FIELD) {
            int hi = stop(p, y, 28, it, 0);
            s32 *tx = textual(vm, it);
            if (tx && p->draw && base + y >= VIEW_Y && base + y + 28 <= VIEW_Y + VIEW_H) {
                ui_fill(vm->host, 6, base + y, LCD_W - 18, 26, hi ? JR_ACCENT : JR_BAR2);
                ui_fill(vm->host, 8, base + y + 2, LCD_W - 22, 22, JR_CARD);
                u16 b[34]; u32 k = 0, tn = 0; const u16 *s = str_chars(vm, tx[T_TEXT], &tn);
                u32 from = tn > 20 ? tn - 20 : 0;
                for (u32 q = from; q < tn && s; q++) b[k++] = (tx[T_CONS] & 0x10000) ? '*' : s[q];
                if (hi) b[k++] = '|';
                put_text(vm, 12, base + y + 2, LCD_W - 30, 22, b, k, JR_INK_HI, FS, 0);
            }
            y += 30;
        } else if (w == W_CHOICE) {
            s32 *c = choice(vm, it);
            u32 k = c ? vec_len(vm, c[CH_ITEMS]) : 0;
            for (u32 q = 0; q < k; q++, y += ROW_H) { int hi = stop(p, y, ROW_H, it, q); if (p->draw) draw_row(vm, base + y, c, q, hi); }
        } else if (w == W_GAUGE) {
            s32 *g = slots(vm, it, IS + 3);
            int hi = g && g[IS] ? stop(p, y, 18, it, 0) : 0;
            if (g && p->draw && base + y >= VIEW_Y && base + y + 18 <= VIEW_Y + VIEW_H) {
                s32 mx = g[IS + 1] > 0 ? g[IS + 1] : 1, v = g[IS + 2] < 0 ? 0 : g[IS + 2] > mx ? mx : g[IS + 2];
                ui_fill(vm->host, 10, base + y + 2, LCD_W - 28, 12, hi ? JR_ACCENT : JR_BAR2);
                ui_fill(vm->host, 12, base + y + 4, LCD_W - 32, 8, JR_BG);
                ui_fill(vm->host, 12, base + y + 4, (s32)((s64)(LCD_W - 32) * v / mx), 8, JR_CARD_HI);
            }
            y += 20;
        } else if (w == W_SPACER) y += 8;
        if (has_cmd && (w == W_STRING || w == W_IMAGE)) {
            int hi = stop(p, sy, y - sy, it, 0);
            if (hi && p->draw && base + sy >= VIEW_Y && base + y <= VIEW_Y + VIEW_H) ui_fill(vm->host, 2, base + sy, 3, y - sy, JR_ACCENT);
        }
        y += 4;
    }
    p->total = y;
}

static void form_find(Jvm *vm, FormPass *p)
{
    s32 *fm = slots(vm, vm->current, DS + 3);
    jr_mset(p, 0, sizeof(*p));
    p->want = fm ? fm[F_FOCUS] : 0;
    p->y0 = -1;
    form_walk(vm, p);
    if (fm && !p->item && p->n) {                          /* items were removed: focus the last stop */
        fm[F_FOCUS] = p->n - 1;
        jr_mset(p, 0, sizeof(*p)); p->want = fm[F_FOCUS]; p->y0 = -1;
        form_walk(vm, p);
    }
}

static jref focused_item(Jvm *vm)
{
    if (widget(vm, vm->current) != W_FORM) return 0;
    FormPass p; form_find(vm, &p);
    return p.item;
}

static void clamp_scroll(Jvm *vm, s32 total)
{
    s32 mx = total - VIEW_H;
    if (vm->scr_scroll > mx) vm->scr_scroll = mx;
    if (vm->scr_scroll < 0) vm->scr_scroll = 0;
}

static void form_move(Jvm *vm, s32 dir)
{
    s32 *fm = slots(vm, vm->current, DS + 3);
    if (!fm) return;
    FormPass p; form_find(vm, &p);
    s32 top = vm->scr_scroll, bot = top + VIEW_H, nf = fm[F_FOCUS] + dir;
    if (nf >= 0 && nf < p.n) {
        FormPass q; jr_mset(&q, 0, sizeof(q)); q.want = nf; q.y0 = -1;
        form_walk(vm, &q);
        if (q.y1 <= bot + 60 && q.y0 >= top - 60) {        /* the next stop is close: go there */
            fm[F_FOCUS] = nf; vm->ed_key = 0;
            if (q.y1 > bot) vm->scr_scroll = q.y1 - VIEW_H;
            if (q.y0 < vm->scr_scroll) vm->scr_scroll = q.y0;
            clamp_scroll(vm, q.total);
            return;
        }
    }
    vm->scr_scroll += dir * 60;                            /* otherwise read on */
    clamp_scroll(vm, p.total);
}

static void state_changed(Jvm *vm, jref it)
{
    s32 *fm = slots(vm, vm->current, DS + 3);
    if (fm && fm[F_LISTENER]) vm_call(vm, fm[F_LISTENER], "itemStateChanged", "(Ljavax/microedition/lcdui/Item;)V", &it, 1);
}

/* ---------------- keys ---------------- */
static void list_scroll(Jvm *vm, const s32 *c)
{
    s32 y = c[CH_FOCUS] * ROW_H, rows = (VIEW_H / ROW_H) * ROW_H;
    if (y + ROW_H > vm->scr_scroll + rows) vm->scr_scroll = y + ROW_H - rows;
    if (y < vm->scr_scroll) vm->scr_scroll = y;
}

static void screen_fire(Jvm *vm, int w)
{
    if (w == W_LIST) {
        s32 *c = choice(vm, vm->current);
        if (!c || !vec_len(vm, c[CH_ITEMS])) return;
        if (c[CH_TYPE] == CH_IMPLICIT) {
            s32 sc = c[CH_SELCMD];
            fire_cmd(vm, sc ? sc : select_command(vm));
            return;
        }
        s32 *e = el(vm, c, (u32)c[CH_FOCUS]);
        choice_select(vm, c, (u32)c[CH_FOCUS], e ? !e[2] : 1);
    } else if (w == W_ALERT) {
        jref l[MAX_CMDS], r;
        u32 n = soft_cmds(vm, l, &r);
        if (!n && !r) dismiss_alert(vm); else fire_cmd(vm, n ? l[0] : r);
    } else if (w == W_FORM) {
        FormPass p; form_find(vm, &p);
        int iw = widget(vm, p.item);
        if (iw == W_CHOICE) {
            s32 *c = choice(vm, p.item), *e = el(vm, c, p.sub);
            choice_select(vm, c, p.sub, e ? !e[2] : 1);
            state_changed(vm, p.item);
        } else if (p.item && iw != W_FIELD) {
            s32 *f = slots(vm, p.item, IS);
            jref dc = f[I_DEFCMD] ? f[I_DEFCMD] : vec_get(vm, f[I_CMDS], 0);
            if (dc) fire_cmd(vm, dc);
        }
    }
}

int scr_key(Jvm *vm, s32 k)
{
    int w = widget(vm, vm->current), screen = scr_is_screen(vm);
    jref left[MAX_CMDS], right;
    u32 n = soft_cmds(vm, left, &right);
    if (vm->cmd_menu) {
        if (!n) { vm->cmd_menu = 0; return 1; }
        if (vm->cmd_sel >= n) vm->cmd_sel = (u8)(n - 1);
        if (k == -1) vm->cmd_sel = (u8)(vm->cmd_sel ? vm->cmd_sel - 1u : n - 1u);
        else if (k == -2) vm->cmd_sel = (u8)(vm->cmd_sel + 1u < n ? vm->cmd_sel + 1 : 0);
        else if (k == -5 || k == -6) { fire_cmd(vm, left[vm->cmd_sel]); return 1; }
        else if (k == -7) vm->cmd_menu = 0;
        vm->repaint_pending = 1;
        return 1;
    }
    if (k == -6 && n) {
        if (n == 1) fire_cmd(vm, left[0]);
        else { vm->cmd_menu = 1; vm->cmd_sel = 0; vm->repaint_pending = 1; }
        return 1;
    }
    if (k == -7 && right) { fire_cmd(vm, right); return 1; }
    if (!screen) return 0;                                 /* plain Canvas key */
    vm->repaint_pending = 1;
    jref et = edit_target(vm);
    if (et && edit_key(vm, et, k)) return 1;
    if (k == -5 || k == -6) { screen_fire(vm, w); return 1; }
    s32 dir = k == -1 ? -1 : k == -2 ? 1 : 0;
    if (w == W_LIST) {
        s32 *c = choice(vm, vm->current);
        s32 cnt = c ? (s32)vec_len(vm, c[CH_ITEMS]) : 0;
        if (dir && cnt) { c[CH_FOCUS] = (c[CH_FOCUS] + dir + cnt) % cnt; list_scroll(vm, c); }
    } else if (w == W_FORM) {
        if (dir) form_move(vm, dir);
        else if (k == -3 || k == -4) {
            FormPass p; form_find(vm, &p);
            if (widget(vm, p.item) == W_GAUGE) {
                s32 *g = slots(vm, p.item, IS + 3), v = g[IS + 2] + (k == -4 ? 1 : -1);
                if (v >= 0 && v <= g[IS + 1]) { g[IS + 2] = v; state_changed(vm, p.item); }
            }
        }
    } else if (dir) {                                      /* Alert / TextBox: scroll the text */
        vm->scr_scroll += dir * LINE_H * 2;
        s32 *f = slots(vm, vm->current, DS + 1);
        clamp_scroll(vm, f ? para(vm, 0, f[DS], 0, 0, 0) + 70 : 0);
    }
    return 1;
}

void scr_tick(Jvm *vm)
{
    if (vm->alert_at && (s32)(vm->clock_ms - vm->alert_at) >= 0) {
        jref l[MAX_CMDS], r;
        u32 n = soft_cmds(vm, l, &r);
        vm->alert_at = 0;
        s32 *d = slots(vm, vm->current, DS);
        if (d && d[D_LISTENER] && (n || r)) fire_cmd(vm, n ? l[0] : r); else dismiss_alert(vm);
    }
}

/* ---------------- drawing ---------------- */
static void draw_menu(Jvm *vm, const jref *c, u32 n)
{
    s32 rows = n < 8 ? (s32)n : 8, h = rows * ROW_H + 6, y = BOT_Y - h - 2, first = vm->cmd_sel >= 8 ? vm->cmd_sel - 7 : 0;
    pill(vm->host, 10, y, LCD_W - 20, h, JR_POP, 2);
    for (s32 i = 0; i < rows; i++) {
        int hi = first + i == vm->cmd_sel;
        s32 *f = slots(vm, c[first + i], 4);
        if (hi) pill(vm->host, 14, y + 3 + i * ROW_H, LCD_W - 28, ROW_H, JR_CARD_HI, 2);
        if (f) put_str(vm, 20, y + 3 + i * ROW_H, LCD_W - 40, ROW_H, f[C_LONG] ? f[C_LONG] : f[C_LABEL], hi ? JR_INK_HI : JR_INK, 16, 0);
    }
}

void scr_render(Jvm *vm)
{
    void *h = vm->host;
    int w = widget(vm, vm->current);
    s32 *d = slots(vm, vm->current, DS);
    jref left[MAX_CMDS], right;
    if (!d) return;
    u32 n = soft_cmds(vm, left, &right);
    if (scr_is_screen(vm)) {
        ui_fill(h, 0, 0, LCD_W, LCD_H, JR_BG);
        if (w == W_LIST) {
            s32 *c = choice(vm, vm->current);
            u32 k = c ? vec_len(vm, c[CH_ITEMS]) : 0;
            for (u32 i = 0; i < k; i++) draw_row(vm, VIEW_Y + (s32)i * ROW_H - vm->scr_scroll, c, i, (s32)i == c[CH_FOCUS]);
            if ((s32)k * ROW_H > VIEW_H) {
                s32 bh = VIEW_H * (VIEW_H / ROW_H) / (s32)k;
                ui_fill(h, LCD_W - 4, VIEW_Y, 2, VIEW_H, JR_STRIP);
                ui_fill(h, LCD_W - 4, VIEW_Y + vm->scr_scroll * VIEW_H / ((s32)k * ROW_H), 2, bh, JR_ACCENT);
            }
        } else if (w == W_FORM) {
            s32 *fm = slots(vm, vm->current, DS + 3);
            FormPass p; form_find(vm, &p);
            jr_mset(&p, 0, sizeof(p)); p.draw = 1; p.want = fm ? fm[F_FOCUS] : 0;
            form_walk(vm, &p);
            if (p.total > VIEW_H) {
                ui_fill(h, LCD_W - 4, VIEW_Y, 2, VIEW_H, JR_STRIP);
                ui_fill(h, LCD_W - 4, VIEW_Y + vm->scr_scroll * VIEW_H / p.total, 2, VIEW_H * VIEW_H / p.total, JR_ACCENT);
            }
        } else if (w == W_ALERT) {
            s32 *f = slots(vm, vm->current, DS + 4), y = VIEW_Y + 20 - vm->scr_scroll;
            JImage *im = f ? img_of(vm, f[A_IMG]) : 0;
            if (im && im->h < 120) { if (y >= VIEW_Y) ui_image(h, (LCD_W - (im->w < LCD_W ? im->w : LCD_W)) / 2, y, LCD_W, 120, im); y += im->h + 10; }
            if (f) para(vm, y, f[A_TEXT], JR_INK, 1, 1);
        } else if (w == W_TEXTBOX) {
            s32 *f = textual(vm, vm->current);
            ui_fill(h, 4, VIEW_Y, LCD_W - 8, VIEW_H - 24, JR_BAR2);
            ui_fill(h, 6, VIEW_Y + 2, LCD_W - 12, VIEW_H - 28, JR_CARD);
            if (f) {
                u32 tn = 0; const u16 *s = str_chars(vm, f[T_TEXT], &tn);
                s32 th = para(vm, 0, f[T_TEXT], 0, 0, 0), y = VIEW_Y + 6 - vm->scr_scroll;
                if (th > VIEW_H - 60) y -= th - (VIEW_H - 60);
                if (f[T_CONS] & 0x10000) { u16 b[32]; u32 k = 0; while (k < tn && k < 31) b[k++] = '*'; put_text(vm, 10, y, LCD_W - 20, LINE_H, b, k, JR_INK_HI, FS, 0); }
                else para(vm, y, f[T_TEXT], JR_INK_HI, 1, 0);
                s32 cy = y + (th ? th : LINE_H) - 1;        /* underline marks the line being typed */
                if (cy > VIEW_Y && cy < VIEW_Y + VIEW_H - 28) ui_fill(h, 10, cy, LCD_W - 20, 1, JR_ACCENT);
                (void)s;
            }
            ui_text(h, 6, VIEW_Y + VIEW_H - 22, LCD_W - 12, 20, W_EDHINT, WLEN(W_EDHINT), JR_SUB, 13, ALIGN_CENTER_VMID);
        }
        ui_fill(h, 0, 0, LCD_W, TOP_H, JR_BAR);
        s32 *tk = slots(vm, d[D_TICKER], 1);
        jref ti = d[D_TITLE] ? d[D_TITLE] : tk ? tk[0] : 0;
        put_str(vm, 8, 0, LCD_W - 16, TOP_H - 2, ti, JR_INK_HI, 17, 1);
    }
    if (vm->cmd_menu && n) draw_menu(vm, left, n);
    ui_fill(h, 0, BOT_Y, LCD_W, LCD_H - BOT_Y, JR_BAR);
    s32 fh = LCD_H - BOT_Y;
    if (vm->cmd_menu) {
        ui_text(h, 8, BOT_Y, 100, fh, W_SELECT, WLEN(W_SELECT), JR_INK_HI, FS, ALIGN_LEFT_VMID);
        ui_text(h, 132, BOT_Y, 100, fh, W_CLOSE, WLEN(W_CLOSE), JR_INK_HI, FS, ALIGN_RIGHT_VMID);
        return;
    }
    u32 ln = 0; const u16 *ls = 0;
    if (n > 1) { ls = W_OPTIONS; ln = WLEN(W_OPTIONS); }
    else if (n == 1) ls = str_chars(vm, slots(vm, left[0], 4)[C_LABEL], &ln);
    else if (w == W_ALERT && !right) { ls = W_OKAY; ln = WLEN(W_OKAY); }
    else if (w == W_LIST) { ls = W_SELECT; ln = WLEN(W_SELECT); }
    if (ls && ln) ui_text(h, 6, BOT_Y, 92, fh, ls, ln, JR_INK_HI, FS, ALIGN_LEFT_VMID);
    u32 rn = 0; const u16 *rs = right ? str_chars(vm, slots(vm, right, 4)[C_LABEL], &rn) : 0;
    if (rs && rn) ui_text(h, 142, BOT_Y, 92, fh, rs, rn, JR_INK_HI, FS, ALIGN_RIGHT_VMID);
    jref et = edit_target(vm);
    if (et) {
        static const u16 modes[3][3] = { { 'a','b','c' }, { 'A','B','C' }, { '1','2','3' } };
        s32 *f = textual(vm, et);
        u32 m = f && digits_only(f[T_CONS]) ? 2 : vm->ed_mode;
        ui_text(h, 100, BOT_Y, 40, fh, m == 3 ? W_HEB : modes[m], 3, JR_ACCENT, 13, ALIGN_CENTER_VMID);
    }
}

/* ================ natives ================ */
#define OOM() vm_throw(vm, t, "java/lang/OutOfMemoryError", 0)
#define BADARG() vm_throw(vm, t, "java/lang/IllegalArgumentException", 0)
#define SELF(n) s32 *f = slots(vm, a[0], (n)); if (!f) return nat_npe(vm, t)

NAT(n_cmd_init)  { SELF(4); f[C_LABEL] = a[1]; f[C_TYPE] = a[2]; f[C_PRIO] = a[3]; return 0; }
NAT(n_cmd_init2) { SELF(4); f[C_LABEL] = a[1]; f[C_LONG] = a[2]; f[C_TYPE] = a[3]; f[C_PRIO] = a[4]; return 0; }
NAT(n_cmd_label) { SELF(4); a[0] = f[C_LABEL]; return 1; }
NAT(n_cmd_long)  { SELF(4); a[0] = f[C_LONG]; return 1; }
NAT(n_cmd_type)  { SELF(4); a[0] = f[C_TYPE]; return 1; }
NAT(n_cmd_prio)  { SELF(4); a[0] = f[C_PRIO]; return 1; }

static int cmd_add(Jvm *vm, JThread *t, jref r, u32 slot, jref cmd)
{
    s32 *f = slots(vm, r, slot + 1);
    if (!f || !cmd) return nat_npe(vm, t);
    u32 n = vec_len(vm, f[slot]);
    for (u32 i = 0; i < n; i++) if (vec_get(vm, f[slot], i) == cmd) return 0;
    int rc = vec_put(vm, t, r, slot, cmd, -1);
    touch(vm);
    return rc;
}
static int cmd_del(Jvm *vm, JThread *t, jref r, u32 slot, jref cmd)
{
    s32 *f = slots(vm, r, slot + 1);
    u32 n = f ? vec_len(vm, f[slot]) : 0;
    for (u32 i = 0; i < n; i++) if (vec_get(vm, f[slot], i) == cmd) { s32 b[2] = { f[slot], (s32)i }; vm->repaint_pending = 1; return n_vec_removeat(vm, t, b); }
    return 0;
}
NAT(n_dsp_addcmd)   { return cmd_add(vm, t, a[0], D_CMDS, a[1]); }
NAT(n_dsp_delcmd)   { return cmd_del(vm, t, a[0], D_CMDS, a[1]); }
NAT(n_dsp_listener) { SELF(DS); f[D_LISTENER] = a[1]; return 0; }
NAT(n_dsp_title)    { SELF(DS); f[D_TITLE] = a[1]; touch(vm); return 0; }
NAT(n_dsp_gettitle) { SELF(DS); a[0] = f[D_TITLE]; return 1; }
NAT(n_dsp_ticker)   { SELF(DS); f[D_TICKER] = a[1]; touch(vm); return 0; }
NAT(n_dsp_getticker){ SELF(DS); a[0] = f[D_TICKER]; return 1; }
NAT(n_tick_set)     { SELF(1); f[0] = a[1]; touch(vm); return 0; }
NAT(n_tick_get)     { SELF(1); a[0] = f[0]; return 1; }

int n_display_setcur(Jvm *vm, JThread *t, s32 *a);
NAT(n_display_setalert)
{
    if (!a[1] || !a[2]) return nat_npe(vm, t);
    n_display_setcur(vm, t, a);
    vm->alert_next = a[2];
    return 0;
}
NAT(n_display_setitem)
{
    s32 *f = slots(vm, a[1], IS);
    if (!f || !f[I_FORM]) return 0;
    s32 b[2] = { a[0], f[I_FORM] };
    n_display_setcur(vm, t, b);
    s32 *fm = slots(vm, vm->current, DS + 3);
    if (fm && widget(vm, vm->current) == W_FORM)           /* focus the item if it can take it */
        for (s32 i = 0; i < 200; i++) {
            FormPass p; jr_mset(&p, 0, sizeof(p)); p.want = i;
            form_walk(vm, &p);
            if (!p.item) break;
            if (p.item == a[1]) { fm[F_FOCUS] = i; vm->scr_scroll = p.y1 > VIEW_H ? p.y1 - VIEW_H : 0; break; }
        }
    return 0;
}

/* ---- Choice ---- */
static int ch_put(Jvm *vm, JThread *t, jref r, jref s, jref img, s32 at)
{
    tmp_push(vm, r); tmp_push(vm, s); tmp_push(vm, img);
    jref e = inst_new(vm, cls_find_z(vm, "jr/El"));
    tmp_pop(vm, 3);
    s32 *f = slots(vm, e, 3);
    if (!f) return OOM();
    f[0] = s; f[1] = img;
    int w = widget(vm, r);
    int rc = vec_put(vm, t, r, choice_base(w) + CH_ITEMS, e, at);
    if (rc < 0) return rc;
    s32 *c = choice(vm, r);
    if (c && vec_len(vm, c[CH_ITEMS]) == 1 && c[CH_TYPE] != CH_MULTIPLE) f[2] = 1;
    touch(vm);
    return 0;
}
static int ch_init(Jvm *vm, JThread *t, jref r, s32 type, jref strs, jref imgs)
{
    s32 *c = choice(vm, r);
    if (!c) return nat_npe(vm, t);
    if (type < 1 || type > 4) return BADARG();
    c[CH_TYPE] = type;
    u32 n = 0, m = 0;
    if (strs && !arr_data(vm, strs, &n, 0)) return nat_npe(vm, t);
    for (u32 i = 0; i < n; i++) {
        jref im = 0;
        if (imgs) { s32 *d = (s32 *)arr_data(vm, imgs, &m, 0); if (d && i < m) im = d[i]; }
        int rc = ch_put(vm, t, r, ((s32 *)arr_data(vm, strs, &n, 0))[i], im, -1);
        if (rc < 0) return rc;
    }
    return 0;
}
#define CHOICE() s32 *c = choice(vm, a[0]); if (!c) return nat_npe(vm, t)
#define CH_AT(i) s32 *e = el(vm, c, (u32)(i)); if (!e) return nat_oob(vm, t)
NAT(n_list_init)  { SELF(DS + 4); f[D_TITLE] = a[1]; return ch_init(vm, t, a[0], a[2], 0, 0); }
NAT(n_list_init4) { SELF(DS + 4); f[D_TITLE] = a[1]; return ch_init(vm, t, a[0], a[2], a[3], a[4]); }
NAT(n_cg_init)    { SELF(IS + 4); f[I_LABEL] = a[1]; return ch_init(vm, t, a[0], a[2], 0, 0); }
NAT(n_cg_init4)   { SELF(IS + 4); f[I_LABEL] = a[1]; return ch_init(vm, t, a[0], a[2], a[3], a[4]); }
NAT(n_ch_append)  { CHOICE(); int rc = ch_put(vm, t, a[0], a[1], a[2], -1); if (rc < 0) return rc; a[0] = (s32)vec_len(vm, c[CH_ITEMS]) - 1; return 1; }
NAT(n_ch_insert)  { CHOICE(); if ((u32)a[1] > vec_len(vm, c[CH_ITEMS])) return nat_oob(vm, t); return ch_put(vm, t, a[0], a[2], a[3], a[1]); }
NAT(n_ch_set)     { CHOICE(); CH_AT(a[1]); e[0] = a[2]; e[1] = a[3]; touch(vm); return 0; }
NAT(n_ch_delete)
{
    CHOICE();
    CH_AT(a[1]);
    int was = e[2];
    s32 b[2] = { c[CH_ITEMS], a[1] };
    n_vec_removeat(vm, t, b);
    s32 n = (s32)vec_len(vm, c[CH_ITEMS]);
    if (c[CH_FOCUS] >= n) c[CH_FOCUS] = n ? n - 1 : 0;
    if (was && c[CH_TYPE] != CH_MULTIPLE && n) choice_select(vm, c, (u32)(a[1] < n ? a[1] : n - 1), 1);
    vm->scr_scroll = 0; if (widget(vm, a[0]) == W_LIST) list_scroll(vm, c);
    touch(vm);
    return 0;
}
NAT(n_ch_clear)   { CHOICE(); c[CH_ITEMS] = 0; c[CH_FOCUS] = 0; touch(vm); return 0; }
NAT(n_ch_size)    { CHOICE(); a[0] = (s32)vec_len(vm, c[CH_ITEMS]); return 1; }
NAT(n_ch_str)     { CHOICE(); CH_AT(a[1]); a[0] = e[0]; return 1; }
NAT(n_ch_img)     { CHOICE(); CH_AT(a[1]); a[0] = e[1]; return 1; }
NAT(n_ch_issel)   { CHOICE(); CH_AT(a[1]); a[0] = c[CH_TYPE] == CH_IMPLICIT ? a[1] == c[CH_FOCUS] : e[2] != 0; return 1; }
NAT(n_ch_selidx)
{
    CHOICE();
    s32 r = -1, n = (s32)vec_len(vm, c[CH_ITEMS]);
    if (c[CH_TYPE] == CH_IMPLICIT) r = n ? c[CH_FOCUS] : -1;
    else if (c[CH_TYPE] != CH_MULTIPLE) for (s32 i = 0; i < n && r < 0; i++) { s32 *e = el(vm, c, (u32)i); if (e && e[2]) r = i; }
    a[0] = r;
    return 1;
}
NAT(n_ch_setsel)
{
    CHOICE();
    CH_AT(a[1]);
    (void)e;
    choice_select(vm, c, (u32)a[1], a[2] != 0);
    if (a[0] == vm->current && widget(vm, a[0]) == W_LIST) { if (a[2]) c[CH_FOCUS] = a[1]; list_scroll(vm, c); }
    touch(vm);
    return 0;
}
NAT(n_ch_getflags)
{
    CHOICE();
    u32 n = vec_len(vm, c[CH_ITEMS]), m = 0; s32 cnt = 0;
    u8 *d = (u8 *)arr_data(vm, a[1], &m, 0);
    if (!d) return nat_npe(vm, t);
    if (m < n) return BADARG();
    for (u32 i = 0; i < m; i++) {
        s32 *e = i < n ? el(vm, c, i) : 0;
        d[i] = e && (c[CH_TYPE] == CH_IMPLICIT ? (s32)i == c[CH_FOCUS] : e[2] != 0);
        cnt += d[i];
    }
    a[0] = cnt;
    return 1;
}
NAT(n_ch_setflags)
{
    CHOICE();
    u32 n = vec_len(vm, c[CH_ITEMS]), m = 0;
    u8 *d = (u8 *)arr_data(vm, a[1], &m, 0);
    if (!d) return nat_npe(vm, t);
    if (m < n) return BADARG();
    for (u32 i = 0; i < n; i++) if (c[CH_TYPE] == CH_MULTIPLE || d[i]) choice_select(vm, c, i, d[i]);
    touch(vm);
    return 0;
}
NAT(n_list_selcmd) { CHOICE(); c[CH_SELCMD] = a[1]; return 0; }

/* ---- Form ---- */
static int form_put(Jvm *vm, JThread *t, jref form, jref it, s32 at)
{
    s32 *f = slots(vm, it, IS);
    if (!f) return nat_npe(vm, t);
    f[I_FORM] = form;
    int rc = vec_put(vm, t, form, F_ITEMS, it, at);
    touch(vm);
    return rc;
}
static jref wrap_item(Jvm *vm, const char *cls, jref v)
{
    tmp_push(vm, v);
    jref it = inst_new(vm, cls_find_z(vm, cls));
    tmp_pop(vm, 1);
    s32 *f = slots(vm, it, IS + 1);
    if (f) f[IS] = v;
    return f ? it : 0;
}
NAT(n_form_init) { SELF(DS + 3); f[D_TITLE] = a[1]; return 0; }
NAT(n_form_init2)
{
    SELF(DS + 3);
    f[D_TITLE] = a[1];
    u32 n = 0;
    if (a[2] && !arr_data(vm, a[2], &n, 0)) return nat_npe(vm, t);
    for (u32 i = 0; i < n; i++) { int rc = form_put(vm, t, a[0], ((s32 *)arr_data(vm, a[2], &n, 0))[i], -1); if (rc < 0) return rc; }
    return 0;
}
static int form_append(Jvm *vm, JThread *t, s32 *a, jref it)
{
    if (!it) return OOM();
    int rc = form_put(vm, t, a[0], it, -1);
    if (rc < 0) return rc;
    a[0] = (s32)vec_len(vm, slots(vm, a[0], DS + 3)[F_ITEMS]) - 1;
    return 1;
}
NAT(n_form_append)  { SELF(DS + 3); (void)f; if (!a[1]) return nat_npe(vm, t); return form_append(vm, t, a, a[1]); }
NAT(n_form_appends) { SELF(DS + 3); (void)f; if (!a[1]) return nat_npe(vm, t); return form_append(vm, t, a, wrap_item(vm, "javax/microedition/lcdui/StringItem", a[1])); }
NAT(n_form_appendi) { SELF(DS + 3); (void)f; if (!a[1]) return nat_npe(vm, t); return form_append(vm, t, a, wrap_item(vm, "javax/microedition/lcdui/ImageItem", a[1])); }
NAT(n_form_insert)  { SELF(DS + 3); if ((u32)a[1] > vec_len(vm, f[F_ITEMS])) return nat_oob(vm, t); return form_put(vm, t, a[0], a[2], a[1]); }
NAT(n_form_set)
{
    SELF(DS + 3);
    s32 *it = slots(vm, a[2], IS);
    if (!it) return nat_npe(vm, t);
    if ((u32)a[1] >= vec_len(vm, f[F_ITEMS])) return nat_oob(vm, t);
    it[I_FORM] = a[0];
    s32 b[3] = { f[F_ITEMS], a[2], a[1] };
    touch(vm);
    return n_vec_set(vm, t, b);
}
NAT(n_form_delete) { SELF(DS + 3); s32 b[2] = { f[F_ITEMS], a[1] }; touch(vm); return n_vec_removeat(vm, t, b); }
NAT(n_form_clear)  { SELF(DS + 3); f[F_ITEMS] = 0; f[F_FOCUS] = 0; vm->scr_scroll = 0; touch(vm); return 0; }
NAT(n_form_get)    { SELF(DS + 3); jref r = vec_get(vm, f[F_ITEMS], (u32)a[1]); if (!r) return nat_oob(vm, t); a[0] = r; return 1; }
NAT(n_form_size)   { SELF(DS + 3); a[0] = (s32)vec_len(vm, f[F_ITEMS]); return 1; }
NAT(n_form_listener) { SELF(DS + 3); f[F_LISTENER] = a[1]; return 0; }

/* ---- Items ---- */
NAT(n_item_getlabel) { SELF(IS); a[0] = f[I_LABEL]; return 1; }
NAT(n_item_setlabel) { SELF(IS); f[I_LABEL] = a[1]; touch(vm); return 0; }
NAT(n_item_addcmd)   { return cmd_add(vm, t, a[0], I_CMDS, a[1]); }
NAT(n_item_delcmd)   { return cmd_del(vm, t, a[0], I_CMDS, a[1]); }
NAT(n_item_listener) { SELF(IS); f[I_LISTENER] = a[1]; return 0; }
NAT(n_item_defcmd)   { SELF(IS); f[I_DEFCMD] = a[1]; return a[1] ? cmd_add(vm, t, a[0], I_CMDS, a[1]) : 0; }
NAT(n_item_size)     { a[0] = LINE_H; return 1; }
/* StringItem / ImageItem: slot IS = text or image, IS+1 = alt text */
NAT(n_si_init)    { SELF(IS + 1); f[I_LABEL] = a[1]; f[IS] = a[2]; return 0; }
NAT(n_ii_init)    { SELF(IS + 2); f[I_LABEL] = a[1]; f[IS] = a[2]; f[IS + 1] = a[4]; return 0; }
NAT(n_si_get)     { SELF(IS + 1); a[0] = f[IS]; return 1; }
NAT(n_si_set)     { SELF(IS + 1); f[IS] = a[1]; touch(vm); return 0; }
NAT(n_ii_alt)     { SELF(IS + 2); a[0] = f[IS + 1]; return 1; }
NAT(n_ii_setalt)  { SELF(IS + 2); f[IS + 1] = a[1]; touch(vm); return 0; }
NAT(n_gauge_init) { SELF(IS + 3); f[I_LABEL] = a[1]; f[IS] = a[2]; f[IS + 1] = a[3]; f[IS + 2] = a[4]; return 0; }
NAT(n_gauge_get)  { SELF(IS + 3); a[0] = f[IS + 2]; return 1; }
NAT(n_gauge_set)  { SELF(IS + 3); s32 v = a[1]; if (v < 0) v = 0; if (f[IS + 1] > 0 && v > f[IS + 1]) v = f[IS + 1]; f[IS + 2] = v; touch(vm); return 0; }
NAT(n_gauge_max)  { SELF(IS + 3); a[0] = f[IS + 1]; return 1; }
NAT(n_gauge_setmax) { SELF(IS + 3); f[IS + 1] = a[1]; if (a[1] > 0 && f[IS + 2] > a[1]) f[IS + 2] = a[1]; touch(vm); return 0; }
NAT(n_gauge_inter) { SELF(IS + 3); a[0] = f[IS]; return 1; }

/* ---- TextBox / TextField ---- */
static jref empty_str(Jvm *vm) { return str_new(vm, 0, 0); }
NAT(n_txt_init)
{
    int box = widget(vm, a[0]) == W_TEXTBOX;
    if (!textual(vm, a[0])) return nat_npe(vm, t);
    if (a[3] <= 0) return BADARG();
    jref s = a[2] ? a[2] : empty_str(vm);
    s32 *f = textual(vm, a[0]);
    f[T_TEXT] = s; f[T_MAX] = a[3]; f[T_CONS] = a[4];
    slots(vm, a[0], IS)[box ? (u32)D_TITLE : (u32)I_LABEL] = a[1];
    return 0;
}
#define TEXTUAL() s32 *f = textual(vm, a[0]); if (!f) return nat_npe(vm, t)
NAT(n_txt_get)    { TEXTUAL(); a[0] = f[T_TEXT]; return 1; }
NAT(n_txt_set)    { TEXTUAL(); jref s = a[1] ? a[1] : empty_str(vm); f = textual(vm, a[0]); f[T_TEXT] = s; vm->ed_key = 0; touch(vm); return 0; }
NAT(n_txt_size)   { TEXTUAL(); u32 n = 0; str_chars(vm, f[T_TEXT], &n); a[0] = (s32)n; return 1; }
NAT(n_txt_max)    { TEXTUAL(); a[0] = f[T_MAX]; return 1; }
NAT(n_txt_setmax) { TEXTUAL(); if (a[1] <= 0) return BADARG(); f[T_MAX] = a[1]; a[0] = a[1]; return 1; }
NAT(n_txt_cons)   { TEXTUAL(); a[0] = f[T_CONS]; return 1; }
NAT(n_txt_setcons){ TEXTUAL(); f[T_CONS] = a[1]; touch(vm); return 0; }
NAT(n_txt_chars)
{
    TEXTUAL();
    u32 n = 0, m = 0; const u16 *s = str_chars(vm, f[T_TEXT], &n);
    u16 *d = (u16 *)arr_data(vm, a[1], &m, 0);
    if (!d) return nat_npe(vm, t);
    if (m < n) return nat_oob(vm, t);
    for (u32 i = 0; i < n; i++) d[i] = s[i];
    a[0] = (s32)n;
    return 1;
}
static int txt_splice(Jvm *vm, JThread *t, jref r, u32 off, u32 del, jref ins)
{
    s32 *f = textual(vm, r);
    u32 n = 0, k = 0, m = 0;
    if (!f) return nat_npe(vm, t);
    str_chars(vm, f[T_TEXT], &n);
    if (ins) str_chars(vm, ins, &k);
    if (off > n || del > n - off) return nat_oob(vm, t);
    if (n - del + k > (u32)f[T_MAX]) return BADARG();
    jref ns = str_new(vm, 0, n - del + k);
    u16 *d = str_chars(vm, ns, &m);
    if (!d) return OOM();
    f = textual(vm, r);
    const u16 *s = str_chars(vm, f[T_TEXT], &n), *q = ins ? str_chars(vm, ins, &k) : 0;
    for (u32 i = 0; i < off; i++) d[i] = s[i];
    for (u32 i = 0; i < k; i++) d[off + i] = q[i];
    for (u32 i = off + del; i < n; i++) d[i - del + k] = s[i];
    f[T_TEXT] = ns;
    touch(vm);
    return 0;
}
NAT(n_txt_insert) { if (!a[1]) return nat_npe(vm, t); return txt_splice(vm, t, a[0], (u32)a[2], 0, a[1]); }
NAT(n_txt_delete) { return txt_splice(vm, t, a[0], (u32)a[1], (u32)a[2], 0); }

/* ---- Alert ---- */
NAT(n_alert_init)  { SELF(DS + 4); f[D_TITLE] = a[1]; f[A_TIME] = 3000; return 0; }
NAT(n_alert_init4) { SELF(DS + 4); f[D_TITLE] = a[1]; f[A_TEXT] = a[2]; f[A_IMG] = a[3]; f[A_TYPE] = a[4]; f[A_TIME] = 3000; return 0; }
NAT(n_alert_settime)
{
    SELF(DS + 4);
    if (a[1] <= 0 && a[1] != -2) return BADARG();
    f[A_TIME] = a[1];
    if (a[0] == vm->current) vm->alert_at = a[1] > 0 ? (vm->clock_ms + (u32)a[1]) | 1u : 0;
    return 0;
}
NAT(n_alert_gettime) { SELF(DS + 4); a[0] = f[A_TIME]; return 1; }
NAT(n_alert_deftime) { a[0] = 3000; return 1; }
NAT(n_alert_settext) { SELF(DS + 4); f[A_TEXT] = a[1]; touch(vm); return 0; }
NAT(n_alert_gettext) { SELF(DS + 4); a[0] = f[A_TEXT]; return 1; }
NAT(n_alert_setimg)  { SELF(DS + 4); f[A_IMG] = a[1]; touch(vm); return 0; }
NAT(n_alert_getimg)  { SELF(DS + 4); a[0] = f[A_IMG]; return 1; }
