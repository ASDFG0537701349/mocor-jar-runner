/* jrhost - headless macOS harness for the Mocor JAR runner VM.
 * Runs a real .jar with a virtual clock, injects scripted key presses and dumps the 240x320
 * screen to PNG files so rendering can be verified before flashing a .pac.
 *
 *   jrhost game.jar [-t total_ms] [-o outdir] [-s shot_every_ms] [-k "ms:KEY[:hold],..."] [-m heap_kb] [-q]
 *   KEY = UP DOWN LEFT RIGHT FIRE LSK RSK STAR POUND 0..9 or a raw integer key code. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../jvm.h"
#include "host.h"

static uint32_t crc_tab[256];
static void crc_init(void)
{
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_tab[n] = c;
    }
}
static uint32_t crc(uint32_t c, const uint8_t *b, size_t n) { c ^= 0xFFFFFFFFu; while (n--) c = crc_tab[(c ^ *b++) & 0xFF] ^ (c >> 8); return c ^ 0xFFFFFFFFu; }
static void be32w(FILE *f, uint32_t v) { uint8_t b[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v }; fwrite(b, 1, 4, f); }
static void chunk(FILE *f, const char *ty, const uint8_t *d, uint32_t n)
{
    be32w(f, n);
    uint8_t *tmp = malloc(n + 4);
    memcpy(tmp, ty, 4); if (n) memcpy(tmp + 4, d, n);
    fwrite(tmp, 1, n + 4, f);
    be32w(f, crc(0, tmp, n + 4));
    free(tmp);
}

static int write_png(const char *path, const uint16_t *pix, int w, int h)
{
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    fwrite(sig, 1, 8, f);
    uint8_t ihdr[13] = { 0,0,0,0, 0,0,0,0, 8, 2, 0, 0, 0 };
    ihdr[2] = (uint8_t)(w >> 8); ihdr[3] = (uint8_t)w; ihdr[6] = (uint8_t)(h >> 8); ihdr[7] = (uint8_t)h;
    chunk(f, "IHDR", ihdr, 13);
    size_t rawn = (size_t)h * (1 + w * 3);
    uint8_t *raw = malloc(rawn), *p = raw;
    for (int y = 0; y < h; y++) {
        *p++ = 0;
        for (int x = 0; x < w; x++) {
            uint16_t c = pix[y * w + x];
            uint32_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
            *p++ = (uint8_t)((r << 3) | (r >> 2)); *p++ = (uint8_t)((g << 2) | (g >> 4)); *p++ = (uint8_t)((b << 3) | (b >> 2));
        }
    }
    /* zlib stream with stored blocks */
    size_t nblk = (rawn + 65534) / 65535, zn = 2 + rawn + nblk * 5 + 4;
    uint8_t *z = malloc(zn), *q = z;
    *q++ = 0x78; *q++ = 0x01;
    uint32_t s1 = 1, s2 = 0;
    for (size_t i = 0; i < rawn; i++) { s1 = (s1 + raw[i]) % 65521; s2 = (s2 + s1) % 65521; }
    for (size_t off = 0; off < rawn; off += 65535) {
        size_t n = rawn - off > 65535 ? 65535 : rawn - off;
        *q++ = (off + n >= rawn) ? 1 : 0;
        *q++ = (uint8_t)n; *q++ = (uint8_t)(n >> 8); *q++ = (uint8_t)~n; *q++ = (uint8_t)(~n >> 8);
        memcpy(q, raw + off, n); q += n;
    }
    uint32_t ad = (s2 << 16) | s1;
    *q++ = (uint8_t)(ad >> 24); *q++ = (uint8_t)(ad >> 16); *q++ = (uint8_t)(ad >> 8); *q++ = (uint8_t)ad;
    chunk(f, "IDAT", z, (uint32_t)(q - z));
    chunk(f, "IEND", 0, 0);
    fclose(f);
    free(raw); free(z);
    return 1;
}

typedef struct { uint32_t at; int32_t key; int down; } KeyEv;

static int32_t key_code(const char *s)
{
    static const struct { const char *n; int32_t k; } tab[] = {
        { "UP", -1 }, { "DOWN", -2 }, { "LEFT", -3 }, { "RIGHT", -4 }, { "FIRE", -5 }, { "OK", -5 },
        { "LSK", -6 }, { "RSK", -7 }, { "STAR", '*' }, { "POUND", '#' }, { "HASH", '#' } };
    for (size_t i = 0; i < sizeof tab / sizeof tab[0]; i++) if (!strcmp(s, tab[i].n)) return tab[i].k;
    if (s[0] >= '0' && s[0] <= '9' && !s[1]) return s[0];
    return (int32_t)strtol(s, 0, 0);
}

static int parse_keys(const char *spec, KeyEv *ev, int max)
{
    int n = 0;
    char *dup = strdup(spec), *save = 0;
    for (char *tok = strtok_r(dup, ",", &save); tok && n + 2 <= max; tok = strtok_r(0, ",", &save)) {
        char *p1 = strchr(tok, ':');
        if (!p1) continue;
        *p1++ = 0;
        char *p2 = strchr(p1, ':');
        uint32_t hold = 120;
        if (p2) { *p2++ = 0; hold = (uint32_t)atoi(p2); }
        uint32_t at = (uint32_t)atoi(tok);
        int32_t k = key_code(p1);
        ev[n++] = (KeyEv){ at, k, 1 };
        ev[n++] = (KeyEv){ at + hold, k, 0 };
    }
    free(dup);
    return n;
}

/* same scaling as the device blit (jar_ui.c): fit view_w x view_h into 240x320 keeping the aspect ratio */
static const uint16_t *host_view(Jvm *vm)
{
    static uint16_t out[JR_SCREEN_W * JR_SCREEN_H];
    uint32_t vw = vm->view_w, vh = vm->view_h;
    if (!vw) return vm->screen.pix;
    uint32_t dw = JR_SCREEN_W, dh = vh * JR_SCREEN_W / vw;
    if (dh > JR_SCREEN_H) { dh = JR_SCREEN_H; dw = vw * JR_SCREEN_H / vh; }
    uint32_t ox = (JR_SCREEN_W - dw) / 2, oy = (JR_SCREEN_H - dh) / 2;
    memset(out, 0, sizeof out);
    for (uint32_t y = 0; y < dh; y++)
        for (uint32_t x = 0; x < dw; x++)
            out[(oy + y) * JR_SCREEN_W + ox + x] = vm->screen.pix[(y * vh / dh) * JR_SCREEN_W + x * vw / dw];
    return out;
}

void ui_fill(void *c, s32 x, s32 y, s32 w, s32 h, u16 col) { (void)c; (void)x; (void)y; (void)w; (void)h; (void)col; }
void ui_text(void *c, s32 x, s32 y, s32 w, s32 h, const u16 *s, u32 n, u16 col, u32 font, u32 al) { (void)c; (void)x; (void)y; (void)w; (void)h; (void)s; (void)n; (void)col; (void)font; (void)al; }
void ui_image(void *c, s32 x, s32 y, s32 mw, s32 mh, const void *im) { (void)c; (void)x; (void)y; (void)mw; (void)mh; (void)im; }

int main(int argc, char **argv)
{
    const char *jar = 0, *out = "frames", *keys = "";
    uint32_t total = 10000, shot = 500, step = 30, ticks = 0;
    int dev = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-t") && i + 1 < argc) total = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) shot = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "-k") && i + 1 < argc) keys = argv[++i];
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) g_host.heap_limit = (size_t)atoi(argv[++i]) * 1024u;
        else if (!strcmp(argv[i], "-q")) g_host.quiet = 1;
        else if (!strcmp(argv[i], "-d")) dev = 1;
        else jar = argv[i];
    }
    if (!jar) { fprintf(stderr, "usage: jrhost game.jar [-t ms] [-o dir] [-s shot_ms] [-k keys] [-m heap_kb] [-q]\n"); return 2; }
    crc_init();
    mkdir(out, 0755);
    static KeyEv ev[512];
    int nev = parse_keys(keys, ev, 512);

    g_host.virtual_time = 1;
    host_set_clock(0);
    uint16_t wpath[1024];
    size_t n = 0;
    for (; jar[n] && n < 1023; n++) wpath[n] = (uint8_t)jar[n];
    wpath[n] = 0;
    JErr jerr;
    Jvm *vm = jvm_create(wpath, 0, &jerr);
    if (!vm) { fprintf(stderr, "jvm_create failed: code %d %s\n", jerr.code, jerr.what); return 1; }
    fprintf(stderr, "MIDlet '%s' by '%s' main=%s classes=%u\n", vm->jar.midlet_name, vm->jar.midlet_vendor, vm->jar.midlet_class, vm->cls_cnt);

    uint32_t next_shot = 0, frames = 0, shots = 0;
    char path[512];
    /* -d: device-like scheduling (one-shot timer re-armed at the VM's next wake time, 5..30 ms, 400k steps) */
    uint32_t last = 0;
    for (uint32_t now = 0; now <= total && vm->running && !vm->fatal; ) {
        host_set_clock(now);
        for (int i = 0; i < nev; i++) if (ev[i].at >= last && ev[i].at < now + (dev ? 0 : step) + (now == last)) jvm_key(vm, ev[i].key, ev[i].down);
        jvm_tick(vm, dev ? now - last : step, dev ? 400000 : 2000000);
        last = now;
        if (dev) { uint32_t w = jvm_next_wake(vm); if (w < 5) w = 5; if (w > 30) w = 30; now += w; ticks++; }
        else now += step;
        if (vm->screen_dirty) {
            vm->screen_dirty = 0;
            jvm_view_update(vm);
            frames++;
            if (now >= next_shot) {
                snprintf(path, sizeof path, "%s/f%06u.png", out, now);
                write_png(path, host_view(vm), JR_SCREEN_W, JR_SCREEN_H);
                shots++;
                next_shot = now + shot;
            }
        }
    }
    snprintf(path, sizeof path, "%s/last.png", out);
    write_png(path, host_view(vm), JR_SCREEN_W, JR_SCREEN_H);
    fprintf(stderr, "view=%ux%u lock=%u asked=%u seen=%ux%u\n", vm->view_w, vm->view_h, vm->view_lock, vm->asked_size, vm->seen_w, vm->seen_h);
    if (getenv("JR_MEMSTAT")) {                       /* live object breakdown */
        gc_run(vm);
        uint64_t by[32] = {0}, cnt[32] = {0}, imgpix = 0, imga = 0, arrb[16] = {0};
        for (uint32_t i = 0; i < vm->obj_cap; i++) {
            JObject *o = vm->objs[i];
            if (!o) continue;
            uint64_t sz = sizeof(JObject) + (uint64_t)o->len * (o->kind == K_ARR ? arr_esize(o->etype) : 4);
            by[o->kind & 31] += sz; cnt[o->kind & 31]++;
            if (o->kind == K_ARR) arrb[o->etype & 15] += sz;
            if (o->kind == K_IMG) { JImage *im = (JImage *)ODATA(o); imgpix += (uint64_t)im->w * im->h * 2; if (im->alpha) imga += (uint64_t)im->w * im->h; }
        }
        for (int k = 0; k < 32; k++) if (cnt[k]) fprintf(stderr, "kind %2d: %6llu objs %8llu B\n", k, (unsigned long long)cnt[k], (unsigned long long)by[k]);
        for (int k = 0; k < 16; k++) if (arrb[k]) fprintf(stderr, "  arr etype %2d: %8llu B\n", k, (unsigned long long)arrb[k]);
        fprintf(stderr, "images: pix %llu B alpha %llu B\n", (unsigned long long)imgpix, (unsigned long long)imga);
    }
    uint32_t nthr = 0;
    for (JThread *t = vm->threads; t; t = t->next) nthr++;
    fprintf(stderr, "ticks=%u fps=%.1f ", ticks, total ? frames * 1000.0 / total : 0.0);
    fprintf(stderr, "steps=%u done: running=%d fatal=%d frames=%u shots=%u classes=%u objs=%u threads=%u heap_peak=%zuKB heap_now=%zuKB max_block=%zuKB big_blocks=%zu allocs=%llu reads=%llu fails=%llu\n",
            vm->steps_total, vm->running, vm->fatal, frames, shots, vm->cls_cnt, vm->obj_live, nthr, g_host.heap_peak / 1024, g_host.heap_cur / 1024, g_host.max_alloc / 1024, g_host.big_allocs,
            (unsigned long long)g_host.allocs, (unsigned long long)g_host.file_reads, (unsigned long long)g_host.alloc_fail);
    jvm_destroy(vm);
    fprintf(stderr, "after destroy: heap=%zu bytes, allocs-frees=%lld\n", g_host.heap_cur, (long long)(g_host.allocs - g_host.frees));
    return 0;
}
