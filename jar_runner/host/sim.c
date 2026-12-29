/* jrsim - runs the real device UI (jar_ui.c) on macOS: fake windows, timers, key messages, files under ./E: and ./D:,
 * and a simulated CPU speed. Text uses a Mac font through CoreText, so glyph shapes differ from the phone.
 *   jrsim [-c steps_per_ms] [-m heap_kb] [-16] script      script lines: "<ms> KEY [hold_ms]" | "<ms> SHOT name"
 *                                                          | "<ms> BLUR" | "<ms> FOCUS" | "<ms> END" */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <CoreText/CoreText.h>
#include "../jvm.h"
extern Jvm *g_cpu_vm;
static void sim_destroy(Jvm *vm) { g_cpu_vm = 0; jvm_destroy(vm); }   /* the clock must not read a freed VM */
#define jvm_destroy sim_destroy
#include "../jar_ui.c"
#include "host.h"

int sim_bpp32 = 1, sim_light = 1;
extern s64 g_epoch;
extern uint32_t g_cpu;                 /* bytecodes per ms, 0 = infinitely fast */
extern uint32_t g_steps0;
extern Jvm *g_cpu_vm;
static uint32_t fb32[320 * 256];
static JarApp *app;
static uint32_t focus = 1, t_at, closed;
static uint8_t t_id, t_on;
static uint32_t q[256], qn;
static uint32_t stat_ticks, stat_maxtick;

MMI_WIN_ID_T sim_CreateWin(const void *tab, void *add) { (void)tab; app = add; return 7; }
uint32_t sim_PostMsg(MMI_WIN_ID_T w, uint32_t m, void *p, uint32_t n) { (void)w; (void)p; (void)n; if (qn < 256) q[qn++] = m; return 1; }
uint32_t sim_CloseWin(MMI_WIN_ID_T w) { return sim_PostMsg(w, MSG_CLOSE_WINDOW, 0, 0); }
void *sim_AddData(MMI_WIN_ID_T w) { (void)w; return app; }
uint32_t sim_IsFocus(MMI_WIN_ID_T w) { (void)w; return focus; }
uint8_t sim_Timer(MMI_WIN_ID_T w, uint32_t ms, uint32_t per, uint32_t a, uint32_t b)
{
    (void)w; (void)a; (void)b;
    if (per) { fprintf(stderr, "SIM: periodic timer\n"); exit(3); }
    if (t_on) { fprintf(stderr, "SIM: second timer while one is pending\n"); exit(3); }
    t_on = 1; t_at = pal_ticks() + ms; if (!++t_id) t_id = 1;
    return t_id;
}
uint32_t sim_StopTimer(uint8_t id) { if (id == t_id) t_on = 0; return 0; }
uint32_t sim_LayerInfo(const GUI_LCD_DEV_INFO *d, uint32_t *st, uint32_t *w, uint32_t *h, void **fb) { (void)d; *st = 256; *w = 240; *h = 320; *fb = fb32; return 1; }

void sim_Text(const GUI_RECT_T *r, const MMI_STRING_T *s, const GUISTR_STYLE_T *st)
{
    int w = r->right - r->left + 1, h = r->bottom - r->top + 1;
    if (w <= 0 || h <= 0) return;
    if (r->left < 0 || r->top < 0 || r->right >= 240 || r->bottom >= 320) { fprintf(stderr, "SIM: text rect outside the LCD %d,%d %d,%d\n", r->left, r->top, r->right, r->bottom); return; }
    uint8_t *g = calloc((size_t)w, (size_t)h);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceGray();
    CGContextRef c = CGBitmapContextCreate(g, (size_t)w, (size_t)h, 8, (size_t)w, cs, kCGImageAlphaNone);
    CFStringRef str = CFStringCreateWithCharacters(0, s->wstr_ptr, s->wstr_len);
    CTFontRef f = CTFontCreateWithName(CFSTR("Arial"), st->font * 0.92, 0);
    CGFloat one[2] = { 1, 1 }; CGColorRef col = CGColorCreate(cs, one);
    const void *k[2] = { kCTFontAttributeName, kCTForegroundColorAttributeName }, *v[2] = { f, col };
    CFDictionaryRef d = CFDictionaryCreate(0, k, v, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFAttributedStringRef as = CFAttributedStringCreate(0, str, d);
    CTLineRef ln = CTLineCreateWithAttributedString(as);
    CGFloat asc, desc, lead; double tw = CTLineGetTypographicBounds(ln, &asc, &desc, &lead);
    double x = st->align == ALIGN_LEFT_VMID ? 0 : st->align == ALIGN_RIGHT_VMID ? w - tw : (w - tw) / 2;
    if (x < 0) x = 0;
    CGContextSetTextPosition(c, x, (h - asc - desc) / 2 + desc);
    CTLineDraw(ln, c);
    for (int y = 0; y < h; y++) for (int xx = 0; xx < w; xx++) {
        uint8_t al = g[y * w + xx];
        uint32_t at = (uint32_t)(r->top + y) * 256u + (uint32_t)(r->left + xx);
        if (al > 5) {
            if (sim_bpp32) { uint32_t o = fb32[at]; fb32[at] = px32(blend565(st->font_color, (u16)(((o >> 8) & 0xF800) | ((o >> 5) & 0x7E0) | ((o >> 3) & 0x1F)), al)); }
            else { u16 *p = (u16 *)fb32 + at; *p = blend565(st->font_color, *p, al); }
        }
    }
    CFRelease(ln); CFRelease(as); CFRelease(d); CGColorRelease(col); CFRelease(f); CFRelease(str); CGContextRelease(c); CGColorSpaceRelease(cs);
    free(g);
}

/* ---- directory search ---- */
typedef struct { DIR *d; char dir[256], ext[16]; char exact[256]; } Fnd;
static Fnd *finds[16];
static int fill_fd(Fnd *f, SFS_FIND_DATA_T *fd)
{
    struct dirent *e;
    while ((e = readdir(f->d))) {
        size_t n = strlen(e->d_name), x = strlen(f->ext);
        if (f->exact[0] ? strcmp(e->d_name, f->exact) != 0 : (n < x || strcasecmp(e->d_name + n - x, f->ext) != 0)) continue;
        char p[600]; struct stat sb; snprintf(p, sizeof p, "%s/%s", f->dir, e->d_name);
        if (stat(p, &sb)) continue;
        CFStringRef s = CFStringCreateWithCString(0, e->d_name, kCFStringEncodingUTF8);
        CFMutableStringRef m = CFStringCreateMutableCopy(0, 0, s); CFStringNormalize(m, kCFStringNormalizationFormC);
        CFIndex l = CFStringGetLength(m); CFStringGetCharacters(m, CFRangeMake(0, l), fd->name); fd->name[l] = 0;
        CFRelease(s); CFRelease(m);
        fd->attr = S_ISDIR(sb.st_mode) ? SFS_ATTR_DIR : 0; fd->length = (uint32_t)sb.st_size;
        return 1;
    }
    return 0;
}
SFS_HANDLE sim_FindFirst(const uint16_t *pat, SFS_FIND_DATA_T *fd)
{
    CFIndex n = 0; while (pat[n]) n++;
    char p[600]; CFStringRef s = CFStringCreateWithCharacters(0, pat, n); CFStringGetCString(s, p, sizeof p, kCFStringEncodingUTF8); CFRelease(s);
    for (char *c = p; *c; c++) if (*c == '\\') *c = '/';
    char *sl = strrchr(p, '/'); if (!sl) return 0;
    *sl = 0;
    Fnd *f = calloc(1, sizeof *f);
    snprintf(f->dir, sizeof f->dir, "%s", p);
    if (sl[1] == '*') snprintf(f->ext, sizeof f->ext, "%s", sl + 2); else snprintf(f->exact, sizeof f->exact, "%s", sl + 1);
    f->d = opendir(p);
    if (!f->d || !fill_fd(f, fd)) { if (f->d) closedir(f->d); free(f); return 0; }
    for (int i = 1; i < 16; i++) if (!finds[i]) { finds[i] = f; return (SFS_HANDLE)i; }
    fprintf(stderr, "SIM: search handles leaked\n"); exit(3);
}
uint32_t sim_FindNext(SFS_HANDLE h, SFS_FIND_DATA_T *fd) { return fill_fd(finds[h], fd) ? 0 : 1; }
uint32_t sim_FindClose(SFS_HANDLE h) { closedir(finds[h]->d); free(finds[h]); finds[h] = 0; return 0; }

static void shot(const char *name)
{
    char p[300]; snprintf(p, sizeof p, "%s.ppm", name);
    FILE *f = fopen(p, "wb"); fprintf(f, "P6\n240 320\n255\n");
    for (int y = 0; y < 320; y++) for (int x = 0; x < 240; x++) {
        uint32_t c = sim_bpp32 ? fb32[y * 256 + x] : px32(((u16 *)fb32)[y * 256 + x]);
        uint8_t b[3] = { (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c }; fwrite(b, 1, 3, f);
    }
    fclose(f);
}

static void send(uint32_t m)
{
    g_cpu_vm = app->vm; g_steps0 = app->vm ? app->vm->steps_total : 0;
    uint32_t t0 = pal_ticks();
    jar_proc(7, m, 0);
    g_cpu_vm = app ? app->vm : 0;
    if (closed) return;
    uint32_t el = pal_ticks() - t0;
    g_cpu_vm = 0;
    g_host.vclock = t0 + el;
    if (m == MSG_TIMER) { stat_ticks++; if (el > stat_maxtick) stat_maxtick = el; }
}
static void pump(void)
{
    while (qn && !closed) { uint32_t m = q[0]; memmove(q, q + 1, --qn * 4); if (m == MSG_CLOSE_WINDOW) { closed = 1; jar_proc(7, m, 0); } else send(m); }
}

static uint32_t keyval(const char *s)
{
    static const struct { const char *n; uint32_t k; } t[] = { { "UP", 1 }, { "DOWN", 2 }, { "LEFT", 3 }, { "RIGHT", 4 }, { "GREEN", 5 }, { "OK", 0x16 }, { "LSK", 0x16 },
        { "RSK", 0x17 }, { "RED", 0x18 }, { "WEB", 0x1B }, { "FIRE", 0x1B }, { "STAR", 0x11 }, { "HASH", 0x12 } };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) if (!strcmp(s, t[i].n)) return t[i].k;
    if (s[0] >= '0' && s[0] <= '9' && !s[1]) return 7u + (uint32_t)(s[0] - '0');
    fprintf(stderr, "bad key %s\n", s); exit(2);
}

typedef struct { uint32_t at, msg; char name[64]; } Ev;
static Ev ev[20000]; static int nev;
static void add(uint32_t at, uint32_t msg, const char *n) { ev[nev].at = at; ev[nev].msg = msg; snprintf(ev[nev].name, 64, "%s", n ? n : ""); nev++; }
static int cmpev(const void *a, const void *b) { const Ev *x = a, *y = b; return x->at < y->at ? -1 : x->at > y->at ? 1 : x < y ? -1 : 1; }

int main(int argc, char **argv)
{
    const char *sc = 0;
    g_host.quiet = 1;
    g_epoch = 1798379109000LL;             /* 2026-12-27 13:45:09 */
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-c")) g_cpu = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "-m")) g_host.heap_limit = (size_t)atoi(argv[++i]) * 1024u;
        else if (!strcmp(argv[i], "-16")) sim_bpp32 = 0;
        else if (!strcmp(argv[i], "-v")) g_host.quiet = 0;
        else if (!strcmp(argv[i], "-e")) g_epoch = atoll(argv[++i]);
        else sc = argv[i];
    }
    FILE *f = sc ? fopen(sc, "r") : stdin;
    char ln[200];
    while (fgets(ln, sizeof ln, f)) {
        uint32_t at, hold = 100; char k[32], n[64] = "";
        int c = sscanf(ln, "%u %31s %63s", &at, k, n);
        if (c < 2) continue;
        if (!strcmp(k, "SHOT")) add(at, 1, n);
        else if (!strcmp(k, "BLUR")) add(at, MSG_LOSE_FOCUS, 0);
        else if (!strcmp(k, "FOCUS")) add(at, MSG_GET_FOCUS, 0);
        else if (!strcmp(k, "END")) add(at, 2, 0);
        else {
            uint32_t v = keyval(k); if (c > 2) hold = (uint32_t)atoi(n);
            add(at, 0xFA00 | v, 0);
            if (hold >= 700) { add(at + 700, 0xFB00 | v, 0); for (uint32_t r = 900; r < hold; r += 200) add(at + r, 0xFE00 | v, 0); add(at + hold, 0xFD00 | v, 0); }
            else add(at + hold, 0xFC00 | v, 0);
        }
    }
    mergesort(ev, (size_t)nev, sizeof ev[0], cmpev);
    JarRunner_Open();
    if (!app) { fprintf(stderr, "no window\n"); return 1; }
    send(MSG_OPEN_WINDOW); sim_PostMsg(7, MSG_FULL_PAINT, 0, 0); pump();
    int i = 0, end = 0;
    uint32_t maxlag = 0;
    while (!end && !closed) {
        uint32_t now = g_host.vclock;
        if (i < nev && ev[i].at <= now) {
            Ev *e = &ev[i++];
            if (now - e->at > maxlag) maxlag = now - e->at;
            if (e->msg == 1) { shot(e->name); fprintf(stderr, "[%u] %s mode=%d frames=%u heap=%zuKB peak=%zuKB\n", now, e->name, app->mode, app->frames, g_host.heap_cur / 1024, g_host.heap_peak / 1024); }
            else if (e->msg == 2) end = 1;
            else { if (e->msg == MSG_LOSE_FOCUS) focus = 0; if (e->msg == MSG_GET_FOCUS) focus = 1; send(e->msg); }
            pump();
            continue;
        }
        if (t_on && t_at <= now) { t_on = 0; send(MSG_TIMER); pump(); continue; }
        uint32_t nx = i < nev ? ev[i].at : now + 1000;
        if (t_on && t_at < nx) nx = t_at;
        if (i >= nev && !t_on) break;
        g_host.vclock = nx > now ? nx : now + 1;
    }
    fprintf(stderr, "end t=%u mode=%d closed=%u frames=%u ticks=%u maxtick=%ums maxkeylag=%ums light=%d peak=%zuKB\n", g_host.vclock, closed ? -1 : app->mode, closed, closed ? 0 : app->frames, stat_ticks, stat_maxtick, maxlag, sim_light, g_host.heap_peak / 1024);
    if (!closed) { closed = 1; jar_proc(7, MSG_CLOSE_WINDOW, 0); }
    int open = 0; for (int k = 0; k < 16; k++) open += finds[k] != 0;
    fprintf(stderr, "leaks: heap=%zu blocks=%lld searches=%d\n", g_host.heap_cur, (long long)(g_host.allocs - g_host.frees), open);
    return 0;
}
