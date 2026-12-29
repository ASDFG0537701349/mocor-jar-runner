/* MIDP 2.0 lcdui / game / midlet / media natives, NokiaUI extensions and the UI event pump
 * (key delivery, repaint -> paint(Graphics), callSerially, player events). */
#include "jvm_nat.h"

#define GA_UP 1
#define GA_LEFT 2
#define GA_RIGHT 5
#define GA_DOWN 6
#define GA_FIRE 8
#define GA_A 9
#define GA_B 10
#define GA_C 11
#define GA_D 12

/* ---------------- images & graphics objects ---------------- */
JImage *img_of(Jvm *vm, jref r)
{
    JObject *o = obj_get(vm, r);
    return (o && o->kind == K_IMG) ? (JImage *)ODATA(o) : 0;
}

static JGfx *gfx_of(Jvm *vm, jref r)
{
    JObject *o = obj_get(vm, r);
    return (o && o->kind == K_GFX) ? (JGfx *)ODATA(o) : 0;
}

static JFont *font_of(Jvm *vm, jref r)
{
    JObject *o = obj_get(vm, r);
    return (o && o->kind == K_FONT) ? (JFont *)ODATA(o) : 0;
}

jref img_new(Jvm *vm, u32 w, u32 h, int is_mutable, int with_alpha)
{
    if (!w || !h || w > 4096 || h > 4096) return 0;
    if (vm->gc_request) gc_run(vm);                  /* collect discarded images before taking more */
    jref r = obj_new(vm, cls_find_z(vm, "javax/microedition/lcdui/Image"), K_IMG, sizeof(JImage));
    JObject *o = obj_get(vm, r);
    if (!o) return 0;
    JImage *im = (JImage *)ODATA(o);
    im->w = (u16)w; im->h = (u16)h; im->is_mutable = (u8)is_mutable;
    im->pix = (u16 *)pal_alloc(w * h * 2u);
    if (!im->pix) { gc_run(vm); o = obj_get(vm, r); if (!o) return 0; im = (JImage *)ODATA(o); im->pix = (u16 *)pal_alloc(w * h * 2u); }
    if (with_alpha) { im->alpha = (u8 *)pal_alloc(w * h); im->has_alpha = 1; }
    if (!im->pix || (with_alpha && !im->alpha)) return 0;
    heap_note(vm, w * h * (with_alpha ? 3u : 2u));
    return r;
}

JImage *gfx_target(Jvm *vm, JGfx *g)
{
    if (!g->img) return &vm->screen;
    return img_of(vm, g->img);
}

jref gfx_new(Jvm *vm, jref img)
{
    if (img) tmp_push(vm, img);
    jref r = obj_new(vm, cls_find_z(vm, "javax/microedition/lcdui/Graphics"), K_GFX, sizeof(JGfx));
    if (img) tmp_pop(vm, 1);
    JObject *o = obj_get(vm, r);
    if (!o) return 0;
    JGfx *g = (JGfx *)ODATA(o);
    JImage *im = img ? img_of(vm, img) : &vm->screen;
    g->img = img;
    g->cw = im ? im->w : JR_SCREEN_W;
    g->ch = im ? im->h : JR_SCREEN_H;
    g->alpha = 255u;
    return r;
}

static void fill_white(JImage *im)
{
    u32 n = (u32)im->w * im->h;
    for (u32 i = 0; i < n; i++) im->pix[i] = 0xFFFFu;
}

/* ---------------- event queue ---------------- */
static void evq_push(Jvm *vm, jref r, u8 kind)
{
    if (vm->evq_n < 16) { vm->evq[vm->evq_n] = r; vm->evq_kind[vm->evq_n] = kind; vm->evq_n++; }
}

/* ---------------- key mapping ---------------- */
static s32 game_action(s32 k)
{
    switch (k) {
        case -1: case '2': return GA_UP;
        case -2: case '8': return GA_DOWN;
        case -3: case '4': return GA_LEFT;
        case -4: case '6': return GA_RIGHT;
        case -5: case '5': return GA_FIRE;
        case '7': return GA_A;
        case '9': return GA_B;
        case '*': return GA_C;
        case '#': return GA_D;
        default: return 0;
    }
}

void ui_key(Jvm *vm, s32 jk, int pressed)
{
    s32 ga = game_action(jk);
    if (ga) {
        u32 bit = 1u << ga;
        if (pressed) { vm->key_state |= bit; vm->key_latch |= bit; }
        else vm->key_state &= ~bit;
    }
    u8 n = (u8)((vm->kq_tail + 1) % JR_KEYQ);
    if (n != vm->kq_head) {
        vm->keyq[vm->kq_tail] = (u16)((jk & 0x7FFF) | (pressed ? 0x8000 : 0));
        vm->kq_tail = n;
    }
}

static void do_paint(Jvm *vm)
{
    JObject *o = obj_get(vm, vm->current);
    if (scr_is_screen(vm)) { vm->screen_dirty = 1; vm->frame_no++; return; }
    if (!o || !o->cls || !cls_is_sub(o->cls, vm->cls_canvas)) return;
    static const u8 pn[] = { 'p', 'a', 'i', 'n', 't' };
    static const char pd[] = "(Ljavax/microedition/lcdui/Graphics;)V";
    JMethod *m = cls_vmethod(o->cls, pn, 5, (const u8 *)pd, (u16)jr_strlen(pd), nd_hash(pn, 5, (const u8 *)pd, (u16)jr_strlen(pd)));
    if (!m || !m->code) {
        /* GameCanvas default paint: show the off-screen buffer */
        if (cls_is_sub(o->cls, vm->cls_gamecanvas) && o->kind == K_INST && o->len > DS) {
            JImage *bb = img_of(vm, ((s32 *)ODATA(o))[DS]);
            if (bb) { jr_mcpy(vm->screen.pix, bb->pix, (u32)bb->w * bb->h * 2u); { vm->screen_dirty = 1; vm->frame_no++; } }
        }
        return;
    }
    if (!vm->screen_gfx) vm->screen_gfx = gfx_new(vm, 0);
    JGfx *g = gfx_of(vm, vm->screen_gfx);
    if (!g) return;
    jr_mset(g, 0, sizeof(JGfx));
    g->cw = JR_SCREEN_W; g->ch = JR_SCREEN_H; g->alpha = 255u;
    vm_paint(vm, vm->current, vm->screen_gfx);   /* paint_done() marks the frame when it is complete */
}

void jvm_focus(Jvm *vm, int shown)
{
    if (!vm || !vm->running || !vm->current) return;
    if (!shown) {
        if (vm->shown) vm_call(vm, vm->current, "hideNotify", "()V", 0, 0);
        vm->shown = 1;                   /* keep ui_tick from calling showNotify while hidden */
        vm->hidden = 1;
    } else if (vm->hidden) {
        vm->hidden = 0;
        vm->shown = 0;                   /* ui_tick: showNotify + repaint */
    }
}

/* Games built for a smaller phone (e.g. Assassin's Creed 176x208) never ask the canvas size and draw only in the
 * top-left corner. Watch what is drawn: if nothing ever lands outside a standard small size, the host scales that
 * area up to fill the screen. Anything drawn outside it later widens the view again; asking the size, or drawing
 * outside every small size, keeps the native 240x320 for good. */
void jvm_view_update(Jvm *vm)
{
    static const u16 cand[][2] = { { 128, 128 }, { 128, 160 }, { 176, 208 }, { 176, 220 } };
    if (vm->view_lock || scr_is_screen(vm)) return;
    if (vm->asked_size) { vm->view_w = vm->view_h = 0; vm->view_lock = 1; return; }
    const u16 *p = vm->screen.pix;
    u32 mw = vm->seen_w, mh = vm->seen_h;
    for (u32 y = 0; y < JR_SCREEN_H; y++, p += JR_SCREEN_W) {
        u32 x0 = (y < mh) ? mw : 0;                /* only pixels outside the known extent matter */
        for (u32 x = JR_SCREEN_W; x > x0; x--)
            if (p[x - 1]) { if (x > mw) mw = x; if (y + 1 > mh) mh = y + 1; break; }
    }
    vm->seen_w = (u16)mw; vm->seen_h = (u16)mh;
    if (!mw) return;                               /* nothing drawn yet */
    if (vm->view_w) {
        /* decided: sprites running past the right edge are clipped as on the real phone; drawing well below the
         * small screen means a full-screen game after all */
        if (mh > vm->view_h + 16u) {
            if (mh <= 220u && vm->view_h < 220u) { vm->view_w = 176; vm->view_h = 220; }
            else { vm->view_w = vm->view_h = 0; vm->view_lock = 1; }
        }
        if (++vm->view_frames >= 3000) vm->view_lock = 1;
        return;
    }
    if (mh > 220u) { vm->view_lock = 1; return; } /* draws near the bottom: native 240x320 */
    if (++vm->view_frames < 40) return;
    for (u32 i = 0; i < 4; i++)
        if (mw <= cand[i][0] && mh <= cand[i][1]) { vm->view_w = cand[i][0]; vm->view_h = cand[i][1]; return; }
    if (vm->view_frames >= 300) vm->view_lock = 1; /* wide but short content for 15 s: leave it native */
}

void ui_tick(Jvm *vm)
{
    if (vm->current && !vm->shown) {
        vm->shown = 1;
        vm_call(vm, vm->current, "showNotify", "()V", 0, 0);
        vm->repaint_pending = 1;
    }
    while (vm->kq_head != vm->kq_tail && vm->running) {
        u16 e = vm->keyq[vm->kq_head], kc = (u16)(e & 0x7FFF);
        u32 i = 0;
        while (i < JR_KP && vm->kp_key[i] != kc) i++;
        if (!(e & 0x8000)) {
            /* Quick tap: games such as Diamond Rush set a bit in keyPressed, clear it in keyReleased and read it once
             * per game loop (50 ms). Hold the release until the game has drawn a frame since the press (max 200 ms),
             * so every tap is seen by at least one loop. */
            if (i < JR_KP) {
                if (vm->kp_frame[i] == vm->frame_no && (u32)(vm->clock_ms - vm->kp_time[i]) < 200u) break;
                vm->kp_key[i] = 0;
            }
        } else {
            if (i == JR_KP) { i = 0; while (i < JR_KP && vm->kp_key[i]) i++; }
            if (i < JR_KP) { vm->kp_key[i] = kc; vm->kp_frame[i] = vm->frame_no; vm->kp_time[i] = vm->clock_ms; }
        }
        vm->kq_head = (u8)((vm->kq_head + 1) % JR_KEYQ);
        s32 k = (s32)(e & 0x7FFF);
        if (k & 0x4000) k |= (s32)0xFFFF8000; /* sign-extend negative key codes */
        if ((e & 0x8000) && scr_key(vm, k)) { if (i < JR_KP) vm->kp_key[i] = 0; continue; }
        if (vm->current && !scr_is_screen(vm)) vm_call(vm, vm->current, (e & 0x8000) ? "keyPressed" : "keyReleased", "(I)V", &k, 1);
    }
    scr_tick(vm);
    u32 n = vm->evq_n;
    for (u32 i = 0; i < n && i < vm->evq_n; i++) {
        jref r = vm->evq[i];
        if (vm->evq_kind[i] == 0) vm_call(vm, r, "run", "()V", 0, 0);
        else {
            JObject *po = obj_get(vm, r);
            if (po && po->kind == K_PLAYER) {
                JPlayer *p = (JPlayer *)ODATA(po);
                p->state = 300;
                if (p->listener) {
                    s32 args[3];
                    args[0] = r;
                    args[1] = str_from_ascii(vm, "endOfMedia");
                    args[2] = 0;
                    tmp_push(vm, args[1]);
                    vm_call(vm, p->listener, "playerUpdate", "(Ljavax/microedition/media/Player;Ljava/lang/String;Ljava/lang/Object;)V", args, 3);
                    tmp_pop(vm, 1);
                }
            }
        }
    }
    if (vm->evq_n > n) { for (u32 i = n; i < vm->evq_n; i++) { vm->evq[i - n] = vm->evq[i]; vm->evq_kind[i - n] = vm->evq_kind[i]; } vm->evq_n -= n; }
    else vm->evq_n = 0;
    if (vm->repaint_pending && vm->running && !vm->painting) {
        vm->repaint_pending = 0;
        do_paint(vm);
    }
}

/* ---------------- MIDlet / Display ---------------- */
NAT(n_midlet_destroyed) { vm->running = 0; return 0; }
NAT(n_midlet_getprop)
{
    char key[64], val[128];
    str_to_ascii(vm, a[1], key, sizeof(key));
    a[0] = jar_manifest_get(&vm->jar, key, jr_strlen(key), val, sizeof(val)) ? str_from_utf8(vm, (const u8 *)val, jr_strlen(val)) : 0;
    return 1;
}
NAT(n_display_get)
{
    if (!vm->display) vm->display = inst_new(vm, cls_find_z(vm, "javax/microedition/lcdui/Display"));
    a[0] = vm->display;
    return 1;
}
NAT(n_display_setcur)
{
    if (a[1] && a[1] != vm->current) { jref prev = vm->current; vm->current = a[1]; vm->shown = 0; scr_shown(vm, prev); }
    vm->repaint_pending = 1;
    return 0;
}
NAT(n_display_getcur) { a[0] = vm->current; return 1; }
NAT(n_display_vibrate) { JLOG("vibrate %d\n", (int)a[1]); a[0] = 1; return 1; }
NAT(n_display_colors) { a[0] = 65536; return 1; }
NAT(n_display_alpha) { a[0] = 256; return 1; }
NAT(n_display_serially) { evq_push(vm, a[1], 0); return 0; }
NAT(n_disp_width) { vm->asked_size = 1; a[0] = JR_SCREEN_W; return 1; }
NAT(n_disp_height) { vm->asked_size = 1; a[0] = JR_SCREEN_H - scr_softbar(vm, a[0]); return 1; }
NAT(n_disp_isshown) { a[0] = a[0] == vm->current; return 1; }

/* ---------------- Canvas / GameCanvas ---------------- */
NAT(n_canvas_repaint) { vm->repaint_pending = 1; return 0; }
NAT(n_canvas_fullscreen) { vm->fullscreen = (u8)a[1]; vm->repaint_pending = 1; return 0; }
NAT(n_canvas_gameaction) { a[0] = game_action(a[1]); return 1; }
NAT(n_canvas_keycode)
{
    static const s8 codes[13] = { 0, -1, -3, 0, 0, -4, -2, 0, -5, '7', '9', '*', '#' };
    a[0] = (a[1] >= 0 && a[1] < 13) ? codes[a[1]] : 0;
    return 1;
}
NAT(n_canvas_keyname)
{
    char b[8];
    s32 k = a[1];
    if (k >= 32 && k < 127) { b[0] = (char)k; b[1] = 0; } else fmt_int(k, 10, b);
    a[0] = str_from_ascii(vm, b);
    return 1;
}
NAT(n_canvas_service)
{
    /* run paint(g) synchronously on the calling thread */
    if (!vm->repaint_pending) return 0;
    if (vm->painting) { t->yield = 1; return 0; }  /* another paint is running; ui_tick repaints after it */
    vm->repaint_pending = 0;
    JObject *o = obj_get(vm, vm->current);
    if (!o || !o->cls) return 0;
    JMethod *m = cls_method(o->cls, "paint", "(Ljavax/microedition/lcdui/Graphics;)V");
    for (JClass *k = o->cls; !m && k && !(k->flags & CF_LIB); k = k->super) m = cls_method(k, "paint", "(Ljavax/microedition/lcdui/Graphics;)V");
    if (!m || !m->code) { vm->repaint_pending = 1; return 0; }
    if (!vm->screen_gfx) vm->screen_gfx = gfx_new(vm, 0);
    JGfx *g = gfx_of(vm, vm->screen_gfx);
    if (!g) return 0;
    jr_mset(g, 0, sizeof(JGfx));
    g->cw = JR_SCREEN_W; g->ch = JR_SCREEN_H; g->alpha = 255u;
    s32 args[2] = { vm->current, vm->screen_gfx };
    t->frames[t->fp].sp = a;
    if (thr_push(vm, t, m, args, 2)) { t->paint_fp = t->fp; vm->painting = 1; vm->paint_t0 = vm->clock_ms; }
    return 0;
}
NAT(n_gc_init)
{
    JObject *o = obj_get(vm, a[0]);
    jref bb = img_new(vm, JR_SCREEN_W, JR_SCREEN_H, 1, 0);
    if (!bb) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    fill_white(img_of(vm, bb));
    o = obj_get(vm, a[0]);
    if (o && o->kind == K_INST && o->len > DS) ((s32 *)ODATA(o))[DS] = bb;
    return 0;
}
static jref gc_buffer(Jvm *vm, jref canvas)
{
    JObject *o = obj_get(vm, canvas);
    return (o && o->kind == K_INST && o->len > DS) ? ((s32 *)ODATA(o))[DS] : 0;
}
NAT(n_gc_getgraphics)
{
    jref bb = gc_buffer(vm, a[0]);
    a[0] = bb ? gfx_new(vm, bb) : 0;
    return 1;
}
NAT(n_gc_flush)
{
    JImage *bb = img_of(vm, gc_buffer(vm, a[0]));
    if (bb && a[0] == vm->current) {
        jr_mcpy(vm->screen.pix, bb->pix, (u32)bb->w * bb->h * 2u);
        { vm->screen_dirty = 1; vm->frame_no++; }
    }
    t->yield = 1; /* let the host present the frame */
    return 0;
}
NAT(n_gc_flush_r) { return n_gc_flush(vm, t, a); }
NAT(n_gc_keystates)
{
    a[0] = (s32)(vm->key_state | vm->key_latch);
    vm->key_latch = 0;
    return 1;
}
NAT(n_gc_paint)
{
    JImage *bb = img_of(vm, gc_buffer(vm, a[0]));
    JGfx *g = gfx_of(vm, a[1]);
    if (bb && g) { JImage *dst = gfx_target(vm, g); if (dst) gfx_blit(dst, g, bb, 0, 0, bb->w, bb->h, 0, g->tx, g->ty); }
    return 0;
}

/* ---------------- Image ---------------- */
NAT(n_img_create_wh)
{
    if (a[0] <= 0 || a[1] <= 0) return vm_throw(vm, t, "java/lang/IllegalArgumentException", 0);
    jref r = img_new(vm, (u32)a[0], (u32)a[1], 1, 0);
    if (!r) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    fill_white(img_of(vm, r));
    a[0] = r;
    return 1;
}
static jref img_from_png(Jvm *vm, const u8 *d, u32 n)
{
    JImage tmp;
    if (vm->gc_request) gc_run(vm);
    if (!png_decode(d, n, &tmp)) {                   /* corrupt, or out of memory: collect and retry once */
        gc_run(vm);
        if (!png_decode(d, n, &tmp)) return -1;
    }
    heap_note(vm, (u32)tmp.w * tmp.h * (tmp.alpha ? 3u : 2u));
    jref r = obj_new(vm, cls_find_z(vm, "javax/microedition/lcdui/Image"), K_IMG, sizeof(JImage));
    JObject *o = obj_get(vm, r);
    if (!o) { pal_free(tmp.pix); pal_free(tmp.alpha); return 0; }
    *(JImage *)ODATA(o) = tmp;
    return r;
}
NAT(n_img_create_s)
{
    u32 len = 0;
    u8 *buf = res_load(vm, 0, a[0], &len);
    if (!buf) return vm_throw(vm, t, "java/io/IOException", 0);
    jref r = img_from_png(vm, buf, len);
    pal_free(buf);
    if (r < 0) return vm_throw(vm, t, "java/io/IOException", 0);
    if (!r) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    a[0] = r;
    return 1;
}
NAT(n_img_create_bii)
{
    u32 bl; u8 *b = (u8 *)arr_data(vm, a[0], &bl, 0);
    if (!b) return nat_npe(vm, t);
    if (a[1] < 0 || a[2] < 0 || (u32)a[1] + (u32)a[2] > bl) return nat_oob(vm, t);
    jref r = img_from_png(vm, b + a[1], (u32)a[2]);
    if (r < 0) return vm_throw(vm, t, "java/lang/IllegalArgumentException", 0);
    if (!r) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    a[0] = r;
    return 1;
}
/* copy a transformed region including alpha (used by createImage(Image,...)) */
static jref img_region(Jvm *vm, jref srcr, s32 x, s32 y, s32 w, s32 h, s32 tr)
{
    int swap = (tr == 4 || tr == 5 || tr == 6 || tr == 7);
    JImage *s = img_of(vm, srcr);
    if (!s) return 0;
    tmp_push(vm, srcr);
    jref r = img_new(vm, (u32)(swap ? h : w), (u32)(swap ? w : h), 0, s->has_alpha);
    tmp_pop(vm, 1);
    JImage *d = img_of(vm, r);
    s = img_of(vm, srcr);
    if (!d || !s) return 0;
    JGfx g;
    jr_mset(&g, 0, sizeof(g));
    g.cw = d->w; g.ch = d->h;
    JImage opaque = *s;
    opaque.has_alpha = 0; opaque.alpha = 0;
    gfx_blit(d, &g, &opaque, x, y, w, h, tr, 0, 0);
    if (s->has_alpha && d->alpha) {
        /* map alpha with the same transform through a temporary 565 view of the alpha plane */
        for (s32 yy = 0; yy < d->h; yy++) for (s32 xx = 0; xx < d->w; xx++) {
            s32 u = xx, v = yy, sx, sy;
            switch (tr) {
                default: sx = u; sy = v; break;
                case 2: sx = w - 1 - u; sy = v; break;
                case 1: sx = u; sy = h - 1 - v; break;
                case 3: sx = w - 1 - u; sy = h - 1 - v; break;
                case 5: sx = v; sy = h - 1 - u; break;
                case 6: sx = w - 1 - v; sy = u; break;
                case 7: sx = w - 1 - v; sy = h - 1 - u; break;
                case 4: sx = v; sy = u; break;
            }
            d->alpha[(u32)yy * d->w + (u32)xx] = s->alpha[(u32)(y + sy) * s->w + (u32)(x + sx)];
        }
    }
    return r;
}
NAT(n_img_create_img)
{
    JImage *s = img_of(vm, a[0]);
    if (!s) return nat_npe(vm, t);
    if (!s->is_mutable) return 1;
    a[0] = img_region(vm, a[0], 0, 0, s->w, s->h, 0);
    return a[0] ? 1 : vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
}
NAT(n_img_create_region)
{
    JImage *s = img_of(vm, a[0]);
    if (!s) return nat_npe(vm, t);
    if (a[3] <= 0 || a[4] <= 0 || a[1] < 0 || a[2] < 0 || a[1] + a[3] > s->w || a[2] + a[4] > s->h || a[5] < 0 || a[5] > 7)
        return vm_throw(vm, t, "java/lang/IllegalArgumentException", 0);
    a[0] = img_region(vm, a[0], a[1], a[2], a[3], a[4], a[5]);
    return a[0] ? 1 : vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
}
NAT(n_img_create_rgb)
{
    u32 n; u32 *rgb = (u32 *)arr_data(vm, a[0], &n, 0);
    s32 w = a[1], h = a[2];
    if (!rgb) return nat_npe(vm, t);
    if (w <= 0 || h <= 0) return vm_throw(vm, t, "java/lang/IllegalArgumentException", 0);
    if ((u32)w * (u32)h > n) return nat_oob(vm, t);
    jref r = img_new(vm, (u32)w, (u32)h, 0, a[3] != 0);
    JImage *im = img_of(vm, r);
    if (!im) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    rgb = (u32 *)arr_data(vm, a[0], 0, 0);
    u32 cnt = (u32)w * (u32)h, opaque = 1;
    for (u32 i = 0; i < cnt; i++) {
        u32 p = rgb[i];
        im->pix[i] = (u16)(((p >> 8) & 0xF800u) | ((p >> 5) & 0x07E0u) | ((p >> 3) & 0x1Fu));
        if (im->alpha) { im->alpha[i] = (u8)(p >> 24); if ((p >> 24) != 255) opaque = 0; }
    }
    if (im->alpha && opaque) { pal_free(im->alpha); im->alpha = 0; im->has_alpha = 0; }
    a[0] = r;
    return 1;
}
NAT(n_img_getgraphics)
{
    JImage *im = img_of(vm, a[0]);
    if (!im) return nat_npe(vm, t);
    if (!im->is_mutable) return vm_throw(vm, t, "java/lang/IllegalStateException", 0);
    a[0] = gfx_new(vm, a[0]);
    return 1;
}
NAT(n_img_width) { JImage *im = img_of(vm, a[0]); a[0] = im ? im->w : 0; return 1; }
NAT(n_img_height) { JImage *im = img_of(vm, a[0]); a[0] = im ? im->h : 0; return 1; }
NAT(n_img_ismutable) { JImage *im = img_of(vm, a[0]); a[0] = im ? im->is_mutable : 0; return 1; }
NAT(n_img_getrgb)
{
    JImage *im = img_of(vm, a[0]);
    u32 n; u32 *rgb = (u32 *)arr_data(vm, a[1], &n, 0);
    s32 off = a[2], scan = a[3], x = a[4], y = a[5], w = a[6], h = a[7];
    if (!im || !rgb) return nat_npe(vm, t);
    if (x < 0 || y < 0 || x + w > im->w || y + h > im->h || w < 0 || h < 0) return vm_throw(vm, t, "java/lang/IllegalArgumentException", 0);
    for (s32 r = 0; r < h; r++) for (s32 c = 0; c < w; c++) {
        s32 di = off + r * scan + c;
        if (di < 0 || (u32)di >= n) return nat_oob(vm, t);
        u32 si = (u32)(y + r) * im->w + (u32)(x + c);
        u16 p = im->pix[si];
        u32 rr = (p >> 11) & 0x1F, gg = (p >> 5) & 0x3F, bb = p & 0x1F;
        u32 al = im->alpha ? im->alpha[si] : 255u;
        rgb[di] = (al << 24) | (((rr << 3) | (rr >> 2)) << 16) | (((gg << 2) | (gg >> 4)) << 8) | ((bb << 3) | (bb >> 2));
    }
    return 0;
}

/* ---------------- Graphics ---------------- */
#define G() JGfx *g = gfx_of(vm, a[0]); JImage *im = g ? gfx_target(vm, g) : 0; if (!g || !im) return nat_npe(vm, t)

static void set_rgb(JGfx *g, u32 c)
{
    g->rgb = c & 0xFFFFFFu;
    g->c565 = (u16)(((c >> 8) & 0xF800u) | ((c >> 5) & 0x07E0u) | ((c >> 3) & 0x1Fu));
    g->alpha = 255u;
}
static void set_argb(JGfx *g, u32 c)
{
    g->rgb = c & 0xFFFFFFu;
    g->c565 = (u16)(((c >> 8) & 0xF800u) | ((c >> 5) & 0x07E0u) | ((c >> 3) & 0x1Fu));
    g->alpha = (u8)(c >> 24);
}
NAT(n_g_setcolor) { G(); set_rgb(g, (u32)a[1]); return 0; }
NAT(n_g_setcolor3)
{
    G();
    if ((u32)a[1] > 255 || (u32)a[2] > 255 || (u32)a[3] > 255) return vm_throw(vm, t, "java/lang/IllegalArgumentException", 0);
    set_rgb(g, ((u32)a[1] << 16) | ((u32)a[2] << 8) | (u32)a[3]);
    return 0;
}
NAT(n_g_getcolor) { G(); a[0] = (s32)g->rgb; return 1; }
NAT(n_g_red) { G(); a[0] = (s32)((g->rgb >> 16) & 255); return 1; }
NAT(n_g_green) { G(); a[0] = (s32)((g->rgb >> 8) & 255); return 1; }
NAT(n_g_blue) { G(); a[0] = (s32)(g->rgb & 255); return 1; }
NAT(n_g_setgray) { G(); u32 v = (u32)a[1] & 255; set_rgb(g, (v << 16) | (v << 8) | v); return 0; }
NAT(n_g_getgray) { G(); a[0] = (s32)(((g->rgb >> 16 & 255) + (g->rgb >> 8 & 255) + (g->rgb & 255)) / 3); return 1; }
NAT(n_g_dispcolor) { G(); u32 c = (u32)a[1] & 0xF8FCF8u; a[0] = (s32)c; return 1; }
NAT(n_g_fillrect) { G(); gfx_fill_rect(im, g, a[1], a[2], a[3], a[4]); return 0; }
NAT(n_g_drawrect)
{
    G();
    s32 x = a[1], y = a[2], w = a[3], h = a[4];
    if (w < 0 || h < 0) return 0;
    gfx_line(im, g, x, y, x + w, y); gfx_line(im, g, x, y + h, x + w, y + h);
    gfx_line(im, g, x, y, x, y + h); gfx_line(im, g, x + w, y, x + w, y + h);
    return 0;
}
NAT(n_g_drawline) { G(); gfx_line(im, g, a[1], a[2], a[3], a[4]); return 0; }
NAT(n_g_fillround) { G(); gfx_round_rect(im, g, a[1], a[2], a[3], a[4], a[5], a[6], 1); return 0; }
NAT(n_g_drawround) { G(); gfx_round_rect(im, g, a[1], a[2], a[3], a[4], a[5], a[6], 0); return 0; }
NAT(n_g_fillarc) { G(); gfx_arc(im, g, a[1], a[2], a[3], a[4], a[5], a[6], 1); return 0; }
NAT(n_g_drawarc) { G(); gfx_arc(im, g, a[1], a[2], a[3], a[4], a[5], a[6], 0); return 0; }
NAT(n_g_filltri) { G(); gfx_fill_tri(im, g, a[1], a[2], a[3], a[4], a[5], a[6]); return 0; }
NAT(n_g_translate) { G(); g->tx += a[1]; g->ty += a[2]; return 0; }
NAT(n_g_gettx) { G(); a[0] = g->tx; return 1; }
NAT(n_g_getty) { G(); a[0] = g->ty; return 1; }
NAT(n_g_setclip)
{
    G();
    s32 x = a[1] + g->tx, y = a[2] + g->ty, w = a[3], h = a[4];
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    s32 x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > im->w) x1 = im->w;
    if (y1 > im->h) y1 = im->h;
    g->cx = x; g->cy = y; g->cw = x1 > x ? x1 - x : 0; g->ch = y1 > y ? y1 - y : 0;
    return 0;
}
NAT(n_g_cliprect)
{
    G();
    s32 x = a[1] + g->tx, y = a[2] + g->ty, x1 = x + a[3], y1 = y + a[4];
    if (x < g->cx) x = g->cx;
    if (y < g->cy) y = g->cy;
    if (x1 > g->cx + g->cw) x1 = g->cx + g->cw;
    if (y1 > g->cy + g->ch) y1 = g->cy + g->ch;
    g->cx = x; g->cy = y; g->cw = x1 > x ? x1 - x : 0; g->ch = y1 > y ? y1 - y : 0;
    return 0;
}
NAT(n_g_clipx) { G(); a[0] = g->cx - g->tx; return 1; }
NAT(n_g_clipy) { G(); a[0] = g->cy - g->ty; return 1; }
NAT(n_g_clipw) { G(); a[0] = g->cw; return 1; }
NAT(n_g_cliph) { G(); a[0] = g->ch; return 1; }
NAT(n_g_setstroke) { G(); g->stroke = (u8)a[1]; return 0; }
NAT(n_g_getstroke) { G(); a[0] = g->stroke; return 1; }
NAT(n_g_setfont) { G(); g->font = a[1]; return 0; }

static void anchor_xy(s32 anchor, s32 w, s32 h, s32 *x, s32 *y)
{
    if (anchor & 1) *x -= w / 2; else if (anchor & 8) *x -= w;
    if (anchor & 2) *y -= h / 2; else if (anchor & 32) *y -= h;
}
NAT(n_g_drawimage)
{
    G();
    JImage *s = img_of(vm, a[1]);
    if (!s) return nat_npe(vm, t);
    s32 x = a[2], y = a[3];
    anchor_xy(a[4], s->w, s->h, &x, &y);
    gfx_blit(im, g, s, 0, 0, s->w, s->h, 0, x + g->tx, y + g->ty);
    return 0;
}
NAT(n_g_drawregion)
{
    G();
    JImage *s = img_of(vm, a[1]);
    s32 sx = a[2], sy = a[3], w = a[4], h = a[5], tr = a[6], x = a[7], y = a[8];
    if (!s) return nat_npe(vm, t);
    if (tr < 0 || tr > 7 || sx < 0 || sy < 0 || w < 0 || h < 0 || sx + w > s->w || sy + h > s->h)
        return vm_throw(vm, t, "java/lang/IllegalArgumentException", 0);
    int swap = (tr == 4 || tr == 5 || tr == 6 || tr == 7);
    anchor_xy(a[9], swap ? h : w, swap ? w : h, &x, &y);
    gfx_blit(im, g, s, sx, sy, w, h, tr, x + g->tx, y + g->ty);
    return 0;
}
NAT(n_g_drawrgb)
{
    G();
    u32 n; u32 *rgb = (u32 *)arr_data(vm, a[1], &n, 0);
    s32 off = a[2], scan = a[3], w = a[6], h = a[7];
    if (!rgb) return nat_npe(vm, t);
    if (w <= 0 || h <= 0) return 0;
    s64 first = (s64)off, last = (s64)off + (s64)(h - 1) * scan + (w - 1);
    s64 lo = first < last ? first : last, hi = first < last ? last : first;
    if (scan < 0) lo = (s64)off + (s64)(h - 1) * scan;
    if (lo < 0 || hi >= (s64)n) return nat_oob(vm, t);
    gfx_rgb(im, g, rgb, off, scan, a[4], a[5], w, h, a[8] != 0);
    return 0;
}
NAT(n_g_copyarea)
{
    G();
    s32 sx = a[1] + g->tx, sy = a[2] + g->ty, w = a[3], h = a[4], dx = a[5], dy = a[6];
    if (w <= 0 || h <= 0 || sx < 0 || sy < 0 || sx + w > im->w || sy + h > im->h) return 0;
    jref tmp = img_new(vm, (u32)w, (u32)h, 1, 0);
    JImage *ti = img_of(vm, tmp);
    g = gfx_of(vm, a[0]); im = g ? gfx_target(vm, g) : 0;
    if (!ti || !im) return 0;
    for (s32 r = 0; r < h; r++) jr_mcpy(ti->pix + (u32)r * (u32)w, im->pix + (u32)(sy + r) * im->w + (u32)sx, (u32)w * 2u);
    anchor_xy(a[7], w, h, &dx, &dy);
    gfx_blit(im, g, ti, 0, 0, w, h, 0, dx + g->tx, dy + g->ty);
    return 0;
}

static JFont *g_font(Jvm *vm, JGfx *g) { return font_of(vm, g->font); }
static int draw_chars(Jvm *vm, JThread *t, s32 *a, const u16 *c, u32 n, s32 x, s32 y, s32 anchor)
{
    G();
    u16 tmp[128];
    if (n > 128) n = 128;
    jr_mcpy(tmp, c, n * 2u);
    gfx_text(im, g, tmp, n, x, y, anchor, g_font(vm, g));
    return 0;
}
NAT(n_g_drawstring)
{
    u32 l; u16 *c = str_chars(vm, a[1], &l);
    if (!c) return nat_npe(vm, t);
    return draw_chars(vm, t, a, c, l, a[2], a[3], a[4]);
}
NAT(n_g_drawsubstring)
{
    u32 l; u16 *c = str_chars(vm, a[1], &l);
    if (!c) return nat_npe(vm, t);
    if (a[2] < 0 || a[3] < 0 || (u32)a[2] + (u32)a[3] > l) return vm_throw(vm, t, "java/lang/StringIndexOutOfBoundsException", 0);
    return draw_chars(vm, t, a, c + a[2], (u32)a[3], a[4], a[5], a[6]);
}
NAT(n_g_drawchar) { u16 c = (u16)a[1]; return draw_chars(vm, t, a, &c, 1, a[2], a[3], a[4]); }
NAT(n_g_drawchars)
{
    u32 l; u16 *c = (u16 *)arr_data(vm, a[1], &l, 0);
    if (!c) return nat_npe(vm, t);
    if (a[2] < 0 || a[3] < 0 || (u32)a[2] + (u32)a[3] > l) return nat_oob(vm, t);
    return draw_chars(vm, t, a, c + a[2], (u32)a[3], a[4], a[5], a[6]);
}

/* ---------------- Font ---------------- */
static jref font_new(Jvm *vm, s32 face, s32 style, s32 size)
{
    jref r = obj_new(vm, cls_find_z(vm, "javax/microedition/lcdui/Font"), K_FONT, sizeof(JFont));
    JObject *o = obj_get(vm, r);
    if (o) { JFont *f = (JFont *)ODATA(o); f->face = (u8)face; f->style = (u8)style; f->size = (u8)size; }
    return r;
}
NAT(n_font_get) { a[0] = font_new(vm, a[0], a[1], a[2]); return 1; }
NAT(n_font_default) { a[0] = font_new(vm, 0, 0, 0); return 1; }
NAT(n_g_getfont) { G(); a[0] = g->font ? g->font : font_new(vm, 0, 0, 0); return 1; }
NAT(n_font_height) { a[0] = font_height(font_of(vm, a[0])); return 1; }
NAT(n_font_baseline) { a[0] = font_baseline(font_of(vm, a[0])); return 1; }
NAT(n_font_strwidth) { u32 l; u16 *c = str_chars(vm, a[1], &l); if (!c) return nat_npe(vm, t); a[0] = font_width(font_of(vm, a[0]), c, l); return 1; }
NAT(n_font_charwidth) { u16 c = (u16)a[1]; a[0] = font_width(font_of(vm, a[0]), &c, 1); return 1; }
NAT(n_font_substrwidth) { a[0] = font_width(font_of(vm, a[0]), 0, (u32)(a[3] > 0 ? a[3] : 0)); return 1; }
NAT(n_font_charswidth) { a[0] = font_width(font_of(vm, a[0]), 0, (u32)(a[3] > 0 ? a[3] : 0)); return 1; }
NAT(n_font_face) { JFont *f = font_of(vm, a[0]); a[0] = f ? f->face : 0; return 1; }
NAT(n_font_style) { JFont *f = font_of(vm, a[0]); a[0] = f ? f->style : 0; return 1; }
NAT(n_font_size) { JFont *f = font_of(vm, a[0]); a[0] = f ? f->size : 0; return 1; }

/* ---------------- media (silent) ---------------- */
NAT(n_mgr_create)
{
    jref r = obj_new(vm, cls_find_z(vm, "javax/microedition/media/Player"), K_PLAYER, sizeof(JPlayer));
    JObject *o = obj_get(vm, r);
    if (!o) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    ((JPlayer *)ODATA(o))->state = 100;
    ((JPlayer *)ODATA(o))->volume = 100;
    a[0] = r;
    return 1;
}
static JPlayer *pl_of(Jvm *vm, jref r) { JObject *o = obj_get(vm, r); return (o && o->kind == K_PLAYER) ? (JPlayer *)ODATA(o) : 0; }
NAT(n_pl_realize) { JPlayer *p = pl_of(vm, a[0]); if (p && p->state < 200) p->state = 200; return 0; }
NAT(n_pl_prefetch) { JPlayer *p = pl_of(vm, a[0]); if (p && p->state < 300) p->state = 300; return 0; }
NAT(n_pl_start)
{
    JPlayer *p = pl_of(vm, a[0]);
    if (p) { p->state = 400; evq_push(vm, a[0], 1); }
    return 0;
}
NAT(n_pl_stop) { JPlayer *p = pl_of(vm, a[0]); if (p && p->state == 400) p->state = 300; return 0; }
NAT(n_pl_dealloc) { JPlayer *p = pl_of(vm, a[0]); if (p && p->state > 200) p->state = 200; return 0; }
NAT(n_pl_close) { JPlayer *p = pl_of(vm, a[0]); if (p) p->state = 0; return 0; }
NAT(n_pl_state) { JPlayer *p = pl_of(vm, a[0]); a[0] = p ? p->state : 0; return 1; }
NAT(n_pl_listener) { JPlayer *p = pl_of(vm, a[0]); if (p) p->listener = a[1]; return 0; }
NAT(n_pl_loops) { JPlayer *p = pl_of(vm, a[0]); if (p) p->loops = a[1]; return 0; }
NAT(n_pl_getcontrol) { return 1; /* the player doubles as its VolumeControl */ }
NAT(n_vol_set) { JPlayer *p = pl_of(vm, a[0]); s32 v = a[1] < 0 ? 0 : a[1] > 100 ? 100 : a[1]; if (p) p->volume = v; a[0] = v; return 1; }
NAT(n_vol_get) { JPlayer *p = pl_of(vm, a[0]); a[0] = p ? p->volume : 100; return 1; }

/* ---------------- NokiaUI ---------------- */
static s32 nokia_transform(s32 manip)
{
    s32 fh = (manip & 0x2000) ? 1 : 0, fv = (manip & 0x4000) ? 1 : 0, rot = (manip & 0x1FFF) % 360;
    if (fv) { fh ^= 1; rot += 180; }
    s32 cw = (360 - rot % 360) % 360;
    static const s8 plain[4] = { 0, 5, 3, 6 }, mir[4] = { 2, 7, 1, 4 };
    return fh ? mir[cw / 90] : plain[cw / 90];
}
NAT(n_du_getdg) { return 1; }
NAT(n_du_createimg)
{
    if (a[0] <= 0 || a[1] <= 0) return vm_throw(vm, t, "java/lang/IllegalArgumentException", 0);
    u32 c = (u32)a[2];
    u8 al = (u8)(c >> 24);
    jref r = img_new(vm, (u32)a[0], (u32)a[1], 1, al < 255u ? 1 : 0);
    JImage *im = img_of(vm, r);
    if (!im) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    u16 p = (u16)(((c >> 8) & 0xF800u) | ((c >> 5) & 0x07E0u) | ((c >> 3) & 0x1Fu));
    u32 cnt = (u32)a[0] * (u32)a[1];
    for (u32 i = 0; i < cnt; i++) im->pix[i] = p;
    if (im->alpha) jr_mset(im->alpha, al, cnt);
    a[0] = r;
    return 1;
}
NAT(n_dg_drawimage)
{
    G();
    JImage *s = img_of(vm, a[1]);
    if (!s) return nat_npe(vm, t);
    s32 tr = nokia_transform(a[5]), x = a[2], y = a[3];
    int swap = (tr == 4 || tr == 5 || tr == 6 || tr == 7);
    anchor_xy(a[4], swap ? s->h : s->w, swap ? s->w : s->h, &x, &y);
    gfx_blit(im, g, s, 0, 0, s->w, s->h, tr, x + g->tx, y + g->ty);
    return 0;
}
NAT(n_dg_setargb) { G(); set_argb(g, (u32)a[1]); return 0; }
NAT(n_dg_filltri) { G(); u32 sv = g->rgb; u8 sa = g->alpha; set_argb(g, (u32)a[7]); gfx_fill_tri(im, g, a[1], a[2], a[3], a[4], a[5], a[6]); set_rgb(g, sv); g->alpha = sa; return 0; }
NAT(n_dg_drawtri)
{
    G();
    u32 sv = g->rgb; u8 sa = g->alpha;
    set_argb(g, (u32)a[7]);
    gfx_line(im, g, a[1], a[2], a[3], a[4]); gfx_line(im, g, a[3], a[4], a[5], a[6]); gfx_line(im, g, a[5], a[6], a[1], a[2]);
    set_rgb(g, sv); g->alpha = sa;
    return 0;
}
NAT(n_dg_fillpoly)
{
    G();
    u32 nx, ny; s32 *xs = (s32 *)arr_data(vm, a[1], &nx, 0), *ys = (s32 *)arr_data(vm, a[3], &ny, 0);
    s32 xo = a[2], yo = a[4], n = a[5];
    if (!xs || !ys) return nat_npe(vm, t);
    if (n < 3 || xo < 0 || yo < 0 || (u32)(xo + n) > nx || (u32)(yo + n) > ny) return 0;
    u32 sv = g->rgb; u8 sa = g->alpha;
    set_argb(g, (u32)a[6]);
    for (s32 i = 1; i + 1 < n; i++) gfx_fill_tri(im, g, xs[xo], ys[yo], xs[xo + i], ys[yo + i], xs[xo + i + 1], ys[yo + i + 1]);
    set_rgb(g, sv); g->alpha = sa;
    return 0;
}
NAT(n_dg_drawpoly)
{
    G();
    u32 nx, ny; s32 *xs = (s32 *)arr_data(vm, a[1], &nx, 0), *ys = (s32 *)arr_data(vm, a[3], &ny, 0);
    s32 xo = a[2], yo = a[4], n = a[5];
    if (!xs || !ys) return nat_npe(vm, t);
    if (n < 2 || xo < 0 || yo < 0 || (u32)(xo + n) > nx || (u32)(yo + n) > ny) return 0;
    u32 sv = g->rgb; u8 sa = g->alpha;
    set_argb(g, (u32)a[6]);
    for (s32 i = 0; i < n; i++) gfx_line(im, g, xs[xo + i], ys[yo + i], xs[xo + (i + 1) % n], ys[yo + (i + 1) % n]);
    set_rgb(g, sv); g->alpha = sa;
    return 0;
}
NAT(n_dg_alpha) { G(); a[0] = (s32)g->alpha; return 1; }
NAT(n_dg_format) { a[0] = 565; return 1; }
static u32 px_to_argb(u32 v, s32 fmt)
{
    switch (fmt) {
        case 4444: return (((v >> 12) & 15) * 0x11u) << 24 | (((v >> 8) & 15) * 0x11u) << 16 | (((v >> 4) & 15) * 0x11u) << 8 | ((v & 15) * 0x11u);
        case 444: return 0xFF000000u | (((v >> 8) & 15) * 0x11u) << 16 | (((v >> 4) & 15) * 0x11u) << 8 | ((v & 15) * 0x11u);
        case 565: return 0xFF000000u | (((v >> 11) & 31) << 19) | (((v >> 5) & 63) << 10) | ((v & 31) << 3);
        case 888: return 0xFF000000u | v;
        default: return v;
    }
}
static int dg_pixels(Jvm *vm, JThread *t, s32 *a, int is_short)
{
    G();
    u32 n; u8 et; void *d = arr_data(vm, a[1], &n, &et);
    s32 transp = a[2], off = a[3], scan = a[4], x = a[5], y = a[6], w = a[7], h = a[8], manip = a[9], fmt = a[10];
    if (!d) return nat_npe(vm, t);
    if (w <= 0 || h <= 0 || w > 1024 || h > 1024) return 0;
    u32 cnt = (u32)w * (u32)h;
    u16 *tpix = (u16 *)pal_alloc(cnt * 2u);
    u8  *talp = (u8 *)pal_alloc(cnt);
    if (!tpix || !talp) {
        pal_free(tpix); pal_free(talp);
        gc_run(vm);
        tpix = (u16 *)pal_alloc(cnt * 2u);
        talp = (u8 *)pal_alloc(cnt);
        if (!tpix || !talp) { pal_free(tpix); pal_free(talp); return 0; }
        g = gfx_of(vm, a[0]); im = g ? gfx_target(vm, g) : 0;
        d = arr_data(vm, a[1], &n, &et);
        if (!im || !d) { pal_free(tpix); pal_free(talp); return 0; }
    }
    JImage ti;
    ti.w = (u16)w; ti.h = (u16)h; ti.is_mutable = 0; ti.has_alpha = 1;
    ti.pix = tpix; ti.alpha = talp;
    for (s32 r = 0; r < h; r++) for (s32 c = 0; c < w; c++) {
        s32 si = off + r * scan + c;
        u32 v = (si >= 0 && (u32)si < n) ? (is_short ? ((u16 *)d)[si] : ((u32 *)d)[si]) : 0;
        u32 argb = px_to_argb(v, fmt);
        if (!transp) argb |= 0xFF000000u;
        u32 o = (u32)r * (u32)w + (u32)c;
        ti.pix[o] = (u16)(((argb >> 8) & 0xF800u) | ((argb >> 5) & 0x07E0u) | ((argb >> 3) & 0x1Fu));
        ti.alpha[o] = (u8)(argb >> 24);
    }
    s32 tr = nokia_transform(manip);
    gfx_blit(im, g, &ti, 0, 0, w, h, tr, x + g->tx, y + g->ty);
    pal_free(tpix);
    pal_free(talp);
    return 0;
}
NAT(n_dg_pixels_s) { return dg_pixels(vm, t, a, 1); }
NAT(n_dg_pixels_i) { return dg_pixels(vm, t, a, 0); }

/* ==================== MIDP 2.0 Game API: Layer / Sprite / TiledLayer / LayerManager ==================== */
/* Layer hidden slots [0..4]: [0]=x, [1]=y, [2]=w, [3]=h, [4]=visible */
static s32 *inst_f(Jvm *vm, jref r, u32 min_slots)
{
    JObject *o = obj_get(vm, r);
    return (o && o->kind == K_INST && o->len >= min_slots) ? (s32 *)ODATA(o) : 0;
}

NAT(n_lay_getx)   { s32 *f = inst_f(vm, a[0], 5); a[0] = f ? f[0] : 0; return 1; }
NAT(n_lay_gety)   { s32 *f = inst_f(vm, a[0], 5); a[0] = f ? f[1] : 0; return 1; }
NAT(n_lay_getw)   { s32 *f = inst_f(vm, a[0], 5); a[0] = f ? f[2] : 0; return 1; }
NAT(n_lay_geth)   { s32 *f = inst_f(vm, a[0], 5); a[0] = f ? f[3] : 0; return 1; }
NAT(n_lay_isvis)  { s32 *f = inst_f(vm, a[0], 5); a[0] = f ? f[4] : 0; return 1; }
NAT(n_lay_setvis) { s32 *f = inst_f(vm, a[0], 5); if (f) f[4] = a[1] ? 1 : 0; return 0; }
NAT(n_lay_setpos) { s32 *f = inst_f(vm, a[0], 5); if (f) { f[0] = a[1]; f[1] = a[2]; } return 0; }
NAT(n_lay_move)   { s32 *f = inst_f(vm, a[0], 5); if (f) { f[0] += a[1]; f[1] += a[2]; } return 0; }

/* Sprite slots [5..16]: [5]=img, [6]=seq(int[]), [7]=fw, [8]=fh, [9]=frame, [10]=tr,
 *                       [11]=refX, [12]=refY, [13]=cx, [14]=cy, [15]=cw, [16]=ch */
static s32 sp_raw_cnt(Jvm *vm, const s32 *f)
{
    JImage *im = img_of(vm, f[5]);
    if (!im || f[7] <= 0 || f[8] <= 0) return 1;
    s32 n = (s32)(im->w / (u32)f[7]) * (s32)(im->h / (u32)f[8]);
    return n > 0 ? n : 1;
}

static s32 sp_seq_len(Jvm *vm, const s32 *f)
{
    if (f[6]) { u32 n = 0; if (arr_data(vm, f[6], &n, 0) && n) return (s32)n; }
    return sp_raw_cnt(vm, f);
}

static s32 sp_cur_raw(Jvm *vm, const s32 *f)
{
    s32 idx = f[9];
    if (f[6]) {
        u32 n = 0; s32 *sq = (s32 *)arr_data(vm, f[6], &n, 0);
        if (sq && idx >= 0 && (u32)idx < n) return sq[idx];
    }
    return idx;
}

static void sp_set_img(Jvm *vm, s32 *f, jref img_r, s32 fw, s32 fh)
{
    JImage *im = img_of(vm, img_r);
    if (!im) return;
    if (fw <= 0) fw = (s32)im->w;
    if (fh <= 0) fh = (s32)im->h;
    f[5] = img_r; f[6] = 0; f[7] = fw; f[8] = fh; f[9] = 0;
    f[2] = (f[10] >= 4) ? fh : fw;
    f[3] = (f[10] >= 4) ? fw : fh;
    f[13] = 0; f[14] = 0; f[15] = fw; f[16] = fh;
}

NAT(n_sp_init1)
{
    s32 *f = inst_f(vm, a[0], 17);
    if (!f) return 0;
    f[0] = 0; f[1] = 0; f[4] = 1; f[10] = 0; f[11] = 0; f[12] = 0;
    sp_set_img(vm, f, a[1], 0, 0);
    return 0;
}
NAT(n_sp_init3)
{
    s32 *f = inst_f(vm, a[0], 17);
    if (!f) return 0;
    f[0] = 0; f[1] = 0; f[4] = 1; f[10] = 0; f[11] = 0; f[12] = 0;
    sp_set_img(vm, f, a[1], a[2], a[3]);
    return 0;
}
NAT(n_sp_init_cp)
{
    s32 *d = inst_f(vm, a[0], 17), *s = inst_f(vm, a[1], 17);
    if (d && s) jr_mcpy(d, s, 17u * 4u);
    return 0;
}
NAT(n_sp_setimg)   { s32 *f = inst_f(vm, a[0], 17); if (f) sp_set_img(vm, f, a[1], a[2], a[3]); return 0; }
NAT(n_sp_setfrm)   { s32 *f = inst_f(vm, a[0], 17); if (f) { s32 n = sp_seq_len(vm, f); f[9] = (a[1] >= 0 && a[1] < n) ? a[1] : 0; } return 0; }
NAT(n_sp_getfrm)   { s32 *f = inst_f(vm, a[0], 17); a[0] = f ? f[9] : 0; return 1; }
NAT(n_sp_rawcnt)   { s32 *f = inst_f(vm, a[0], 17); a[0] = f ? sp_raw_cnt(vm, f) : 0; return 1; }
NAT(n_sp_seqlen)   { s32 *f = inst_f(vm, a[0], 17); a[0] = f ? sp_seq_len(vm, f) : 0; return 1; }
NAT(n_sp_nextfrm)  { s32 *f = inst_f(vm, a[0], 17); if (f) { s32 n = sp_seq_len(vm, f); f[9] = n ? (f[9] + 1) % n : 0; } return 0; }
NAT(n_sp_prevfrm)  { s32 *f = inst_f(vm, a[0], 17); if (f) { s32 n = sp_seq_len(vm, f); f[9] = n ? (f[9] + n - 1) % n : 0; } return 0; }
NAT(n_sp_setseq)   { s32 *f = inst_f(vm, a[0], 17); if (f) { f[6] = a[1]; f[9] = 0; } return 0; }
NAT(n_sp_defref)   { s32 *f = inst_f(vm, a[0], 17); if (f) { f[11] = a[1]; f[12] = a[2]; } return 0; }
NAT(n_sp_setref)   { s32 *f = inst_f(vm, a[0], 17); if (f) { f[0] = a[1] - f[11]; f[1] = a[2] - f[12]; } return 0; }
NAT(n_sp_getrefx)  { s32 *f = inst_f(vm, a[0], 17); a[0] = f ? (f[0] + f[11]) : 0; return 1; }
NAT(n_sp_getrefy)  { s32 *f = inst_f(vm, a[0], 17); a[0] = f ? (f[1] + f[12]) : 0; return 1; }
NAT(n_sp_settr)
{
    s32 *f = inst_f(vm, a[0], 17);
    if (!f) return 0;
    s32 tr = a[1] & 7;
    f[10] = tr;
    f[2] = (tr >= 4) ? f[8] : f[7];
    f[3] = (tr >= 4) ? f[7] : f[8];
    return 0;
}
NAT(n_sp_defcol)   { s32 *f = inst_f(vm, a[0], 17); if (f) { f[13] = a[1]; f[14] = a[2]; f[15] = a[3]; f[16] = a[4]; } return 0; }
static int rect_hit(s32 x1, s32 y1, s32 w1, s32 h1, s32 x2, s32 y2, s32 w2, s32 h2)
{
    return w1 > 0 && h1 > 0 && w2 > 0 && h2 > 0 && x1 < x2 + w2 && x2 < x1 + w1 && y1 < y2 + h2 && y2 < y1 + h1;
}
NAT(n_sp_col_sp)
{
    s32 *f1 = inst_f(vm, a[0], 17), *f2 = inst_f(vm, a[1], 17);
    if (!f1 || !f2 || !f1[4] || !f2[4]) { a[0] = 0; return 1; }
    a[0] = rect_hit(f1[0] + f1[13], f1[1] + f1[14], f1[15], f1[16],
                    f2[0] + f2[13], f2[1] + f2[14], f2[15], f2[16]);
    return 1;
}
NAT(n_sp_col_img)
{
    s32 *f1 = inst_f(vm, a[0], 17); JImage *im = img_of(vm, a[1]);
    if (!f1 || !im || !f1[4]) { a[0] = 0; return 1; }
    a[0] = rect_hit(f1[0] + f1[13], f1[1] + f1[14], f1[15], f1[16], a[2], a[3], (s32)im->w, (s32)im->h);
    return 1;
}
NAT(n_sp_col_tl)
{
    s32 *f1 = inst_f(vm, a[0], 17), *tl = inst_f(vm, a[1], 13);
    if (!f1 || !tl || !f1[4] || !tl[4] || tl[10] <= 0 || tl[11] <= 0) { a[0] = 0; return 1; }
    s32 rx = f1[0] + f1[13], ry = f1[1] + f1[14], rw = f1[15], rh = f1[16];
    if (!rect_hit(rx, ry, rw, rh, tl[0], tl[1], tl[2], tl[3])) { a[0] = 0; return 1; }
    u32 cn = 0; s32 *cells = (s32 *)arr_data(vm, tl[6], &cn, 0);
    if (!cells) { a[0] = 0; return 1; }
    s32 c0 = (rx - tl[0]) / tl[10], c1 = (rx + rw - 1 - tl[0]) / tl[10];
    s32 r0 = (ry - tl[1]) / tl[11], r1 = (ry + rh - 1 - tl[1]) / tl[11];
    if (c0 < 0) c0 = 0;
    if (r0 < 0) r0 = 0;
    if (c1 >= tl[8]) c1 = tl[8] - 1;
    if (r1 >= tl[9]) r1 = tl[9] - 1;
    for (s32 r = r0; r <= r1; r++) for (s32 c = c0; c <= c1; c++) {
        u32 idx = (u32)(r * tl[8] + c);
        if (idx < cn && cells[idx] != 0) { a[0] = 1; return 1; }
    }
    a[0] = 0; return 1;
}
NAT(n_sp_paint)
{
    s32 *f = inst_f(vm, a[0], 17);
    JGfx *g = gfx_of(vm, a[1]); JImage *dst = g ? gfx_target(vm, g) : 0;
    if (!f || !f[4] || !dst) return 0;
    JImage *src = img_of(vm, f[5]);
    if (!src || f[7] <= 0 || f[8] <= 0) return 0;
    s32 cols = (s32)(src->w / (u32)f[7]);
    if (cols <= 0) return 0;
    s32 raw = sp_cur_raw(vm, f);
    if (raw < 0) raw = 0;
    s32 sx = (raw % cols) * f[7], sy = (raw / cols) * f[8];
    gfx_blit(dst, g, src, sx, sy, f[7], f[8], f[10], f[0] + g->tx, f[1] + g->ty);
    return 0;
}

/* TiledLayer slots [5..12]: [5]=img, [6]=cells(int[]), [7]=anims(int[]), [8]=cols, [9]=rows, [10]=tw, [11]=th, [12]=anim_cnt */
NAT(n_tl_init)
{
    s32 *f = inst_f(vm, a[0], 13);
    s32 cols = a[1], rows = a[2], tw = a[4], th = a[5];
    if (!f || cols <= 0 || rows <= 0 || tw <= 0 || th <= 0) return 0;
    f[0] = 0; f[1] = 0; f[2] = cols * tw; f[3] = rows * th; f[4] = 1;
    f[5] = a[3]; f[8] = cols; f[9] = rows; f[10] = tw; f[11] = th; f[12] = 0;
    tmp_push(vm, a[0]);
    jref cells = arr_new(vm, T_INT, (u32)(cols * rows), 0, 1);
    jref anims = arr_new(vm, T_INT, 32u, 0, 1);
    tmp_pop(vm, 1);
    f = inst_f(vm, a[0], 13);
    if (f) { f[6] = cells; f[7] = anims; }
    return 0;
}
NAT(n_tl_setcell)
{
    s32 *f = inst_f(vm, a[0], 13);
    if (!f || a[1] < 0 || a[1] >= f[8] || a[2] < 0 || a[2] >= f[9]) return 0;
    u32 cn = 0; s32 *cells = (s32 *)arr_data(vm, f[6], &cn, 0);
    u32 idx = (u32)(a[2] * f[8] + a[1]);
    if (cells && idx < cn) cells[idx] = a[3];
    return 0;
}
NAT(n_tl_getcell)
{
    s32 *f = inst_f(vm, a[0], 13);
    a[0] = 0;
    if (!f || a[1] < 0 || a[1] >= f[8] || a[2] < 0 || a[2] >= f[9]) return 1;
    u32 cn = 0; s32 *cells = (s32 *)arr_data(vm, f[6], &cn, 0);
    u32 idx = (u32)(a[2] * f[8] + a[1]);
    if (cells && idx < cn) a[0] = cells[idx];
    return 1;
}
NAT(n_tl_fill)
{
    s32 *f = inst_f(vm, a[0], 13);
    if (!f) return 0;
    u32 cn = 0; s32 *cells = (s32 *)arr_data(vm, f[6], &cn, 0);
    if (!cells) return 0;
    for (s32 r = a[2]; r < a[2] + a[4] && r < f[9]; r++)
        for (s32 c = a[1]; c < a[1] + a[3] && c < f[8]; c++)
            if (r >= 0 && c >= 0) { u32 idx = (u32)(r * f[8] + c); if (idx < cn) cells[idx] = a[5]; }
    return 0;
}
NAT(n_tl_cols) { s32 *f = inst_f(vm, a[0], 13); a[0] = f ? f[8] : 0; return 1; }
NAT(n_tl_rows) { s32 *f = inst_f(vm, a[0], 13); a[0] = f ? f[9] : 0; return 1; }
NAT(n_tl_cw)   { s32 *f = inst_f(vm, a[0], 13); a[0] = f ? f[10] : 0; return 1; }
NAT(n_tl_ch)   { s32 *f = inst_f(vm, a[0], 13); a[0] = f ? f[11] : 0; return 1; }
NAT(n_tl_mk_anim)
{
    s32 *f = inst_f(vm, a[0], 13);
    if (!f || f[12] >= 32) { a[0] = -1; return 1; }
    u32 an = 0; s32 *anims = (s32 *)arr_data(vm, f[7], &an, 0);
    s32 idx = f[12]++;
    if (anims && (u32)idx < an) anims[idx] = a[1];
    a[0] = -(idx + 1);
    return 1;
}
NAT(n_tl_set_anim)
{
    s32 *f = inst_f(vm, a[0], 13);
    if (!f || a[1] >= 0) return 0;
    s32 idx = -a[1] - 1;
    u32 an = 0; s32 *anims = (s32 *)arr_data(vm, f[7], &an, 0);
    if (anims && idx >= 0 && (u32)idx < an) anims[idx] = a[2];
    return 0;
}
NAT(n_tl_get_anim)
{
    s32 *f = inst_f(vm, a[0], 13);
    a[0] = 0;
    if (!f || a[1] >= 0) return 1;
    s32 idx = -a[1] - 1;
    u32 an = 0; s32 *anims = (s32 *)arr_data(vm, f[7], &an, 0);
    if (anims && idx >= 0 && (u32)idx < an) a[0] = anims[idx];
    return 1;
}
NAT(n_tl_setimg)
{
    s32 *f = inst_f(vm, a[0], 13);
    if (!f || a[2] <= 0 || a[3] <= 0) return 0;
    f[5] = a[1]; f[10] = a[2]; f[11] = a[3];
    f[2] = f[8] * f[10]; f[3] = f[9] * f[11];
    return 0;
}
NAT(n_tl_paint)
{
    s32 *f = inst_f(vm, a[0], 13);
    JGfx *g = gfx_of(vm, a[1]); JImage *dst = g ? gfx_target(vm, g) : 0;
    if (!f || !f[4] || !dst) return 0;
    JImage *src = img_of(vm, f[5]);
    if (!src || f[10] <= 0 || f[11] <= 0) return 0;
    u32 cn = 0, an = 0;
    s32 *cells = (s32 *)arr_data(vm, f[6], &cn, 0);
    s32 *anims = (s32 *)arr_data(vm, f[7], &an, 0);
    if (!cells) return 0;
    s32 tcols = (s32)(src->w / (u32)f[10]);
    if (tcols <= 0) return 0;
    for (s32 r = 0; r < f[9]; r++) {
        s32 dy = f[1] + r * f[11] + g->ty;
        if (dy + f[11] <= g->cy || dy >= g->cy + g->ch) continue;
        for (s32 c = 0; c < f[8]; c++) {
            s32 dx = f[0] + c * f[10] + g->tx;
            if (dx + f[10] <= g->cx || dx >= g->cx + g->cw) continue;
            u32 idx = (u32)(r * f[8] + c);
            s32 tile = idx < cn ? cells[idx] : 0;
            if (tile < 0 && anims) {
                s32 ai = -tile - 1;
                tile = (ai >= 0 && (u32)ai < an) ? anims[ai] : 0;
            }
            if (tile <= 0) continue;
            s32 ti = tile - 1;
            gfx_blit(dst, g, src, (ti % tcols) * f[10], (ti / tcols) * f[11], f[10], f[11], 0, dx, dy);
        }
    }
    return 0;
}

/* LayerManager slots [0..4]: [0]=layers(Object[]), [1]=cnt, [2]=vx, [3]=vy, [4]=vw<<16|vh (0=unbounded) */
NAT(n_lm_init)
{
    s32 *f = inst_f(vm, a[0], 5);
    if (!f) return 0;
    tmp_push(vm, a[0]);
    jref arr = arr_new(vm, T_REF, 32u, vm->cls_object, 1);
    tmp_pop(vm, 1);
    f = inst_f(vm, a[0], 5);
    if (f) { f[0] = arr; f[1] = 0; f[2] = 0; f[3] = 0; f[4] = 0; }
    return 0;
}
NAT(n_lm_append)
{
    s32 *f = inst_f(vm, a[0], 5);
    if (!f || !a[1]) return 0;
    u32 n = 0; s32 *ls = (s32 *)arr_data(vm, f[0], &n, 0);
    if (ls && f[1] >= 0 && (u32)f[1] < n) ls[f[1]++] = a[1];
    return 0;
}
NAT(n_lm_insert)
{
    s32 *f = inst_f(vm, a[0], 5);
    if (!f || !a[1]) return 0;
    u32 n = 0; s32 *ls = (s32 *)arr_data(vm, f[0], &n, 0);
    s32 pos = a[2];
    if (!ls || pos < 0 || pos > f[1] || (u32)f[1] >= n) return 0;
    for (s32 i = f[1]; i > pos; i--) ls[i] = ls[i - 1];
    ls[pos] = a[1]; f[1]++;
    return 0;
}
NAT(n_lm_remove)
{
    s32 *f = inst_f(vm, a[0], 5);
    if (!f || !a[1]) return 0;
    u32 n = 0; s32 *ls = (s32 *)arr_data(vm, f[0], &n, 0);
    if (!ls) return 0;
    for (s32 i = 0; i < f[1] && (u32)i < n; i++) {
        if (ls[i] == a[1]) {
            for (s32 j = i; j + 1 < f[1]; j++) ls[j] = ls[j + 1];
            f[1]--; ls[f[1]] = 0; break;
        }
    }
    return 0;
}
NAT(n_lm_get)  { s32 *f = inst_f(vm, a[0], 5); u32 n = 0; s32 *ls = f ? (s32 *)arr_data(vm, f[0], &n, 0) : 0; a[0] = (ls && a[1] >= 0 && a[1] < f[1]) ? ls[a[1]] : 0; return 1; }
NAT(n_lm_size) { s32 *f = inst_f(vm, a[0], 5); a[0] = f ? f[1] : 0; return 1; }
NAT(n_lm_view)
{
    s32 *f = inst_f(vm, a[0], 5);
    if (!f) return 0;
    f[2] = a[1]; f[3] = a[2];
    u32 vw = a[3] > 0 ? (u32)a[3] : 0u, vh = a[4] > 0 ? (u32)a[4] : 0u;
    f[4] = (s32)(((vw & 0xFFFFu) << 16) | (vh & 0xFFFFu));
    return 0;
}
NAT(n_lm_paint)
{
    s32 *f = inst_f(vm, a[0], 5);
    JGfx *g = gfx_of(vm, a[1]);
    if (!f || !g) return 0;
    s32 sx = g->tx, sy = g->ty, ocx = g->cx, ocy = g->cy, ocw = g->cw, och = g->ch;
    s32 vw = (s32)((u32)f[4] >> 16), vh = (s32)((u32)f[4] & 0xFFFFu);
    if (vw > 0 && vh > 0) {
        s32 x1 = a[2] + sx, y1 = a[3] + sy, x2 = x1 + vw, y2 = y1 + vh;
        s32 gx2 = ocx + ocw, gy2 = ocy + och;
        if (x1 < ocx) x1 = ocx;
        if (y1 < ocy) y1 = ocy;
        if (x2 > gx2) x2 = gx2;
        if (y2 > gy2) y2 = gy2;
        g->cx = x1; g->cy = y1; g->cw = x2 > x1 ? x2 - x1 : 0; g->ch = y2 > y1 ? y2 - y1 : 0;
    }
    g->tx = sx + a[2] - f[2];
    g->ty = sy + a[3] - f[3];
    s32 cnt = f[1];
    for (s32 i = cnt - 1; i >= 0; i--) {
        f = inst_f(vm, a[0], 5);
        u32 n = 0; s32 *ls = f ? (s32 *)arr_data(vm, f[0], &n, 0) : 0;
        if (!ls || (u32)i >= n || !ls[i]) continue;
        s32 lref = ls[i];
        JObject *lo = obj_get(vm, lref);
        if (!lo || !lo->cls) continue;
        if (jr_streq(lo->cls->name, "javax/microedition/lcdui/game/Sprite")) {
            s32 pa[2] = { lref, a[1] }; n_sp_paint(vm, t, pa);
        } else if (jr_streq(lo->cls->name, "javax/microedition/lcdui/game/TiledLayer")) {
            s32 pa[2] = { lref, a[1] }; n_tl_paint(vm, t, pa);
        } else {
            s32 pa[1] = { a[1] }; vm_call(vm, lref, "paint", "(Ljavax/microedition/lcdui/Graphics;)V", pa, 1);
        }
    }
    g = gfx_of(vm, a[1]);
    if (g) { g->tx = sx; g->ty = sy; g->cx = ocx; g->cy = ocy; g->cw = ocw; g->ch = och; }
    return 0;
}

/* ==================== Nokia Sound API (com/nokia/mid/sound/Sound) ==================== */
/* slots: [0]=state (0=PLAYING, 1=STOPPED, 3=UNINITIALIZED), [1]=gain (0..255) */
NAT(n_nsnd_init)   { s32 *f = inst_f(vm, a[0], 2); if (f) { f[0] = 1; f[1] = 200; } return 0; }
NAT(n_nsnd_play)   { s32 *f = inst_f(vm, a[0], 2); if (f) f[0] = 1; return 0; }
NAT(n_nsnd_stop)   { s32 *f = inst_f(vm, a[0], 2); if (f) f[0] = 1; return 0; }
NAT(n_nsnd_state)  { s32 *f = inst_f(vm, a[0], 2); a[0] = f ? f[0] : 1; return 1; }
NAT(n_nsnd_setg)   { s32 *f = inst_f(vm, a[0], 2); if (f) f[1] = a[1]; return 0; }
NAT(n_nsnd_getg)   { s32 *f = inst_f(vm, a[0], 2); a[0] = f ? f[1] : 200; return 1; }
NAT(n_nsnd_conc)   { a[0] = 1; return 1; }
NAT(n_nsnd_fmts)   { a[0] = arr_new(vm, T_INT, 2u, 0, 1); u32 n = 0; s32 *d = (s32 *)arr_data(vm, a[0], &n, 0); if (d && n >= 2) { d[0] = 1; d[1] = 5; } return 1; }
