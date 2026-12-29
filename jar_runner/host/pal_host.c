/* macOS host implementation of the PAL (malloc, stdio, virtual clock). */
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include "../jvm.h"
#include "host.h"

HostStats g_host;

typedef struct { size_t sz; size_t pad; } Hdr;

void *pal_alloc(u32 size)
{
    if (g_host.heap_limit && g_host.heap_cur + size > g_host.heap_limit) { g_host.alloc_fail++; return 0; }
    Hdr *h = (Hdr *)malloc(sizeof(Hdr) + size);
    if (!h) return 0;
    h->sz = size;
    g_host.heap_cur += size;
    if (g_host.heap_cur > g_host.heap_peak) g_host.heap_peak = g_host.heap_cur;
    g_host.allocs++;
    if (size > g_host.max_alloc) g_host.max_alloc = size;
    if (size >= 65536u) g_host.big_allocs++;
    return h + 1;
}

void pal_free(void *p)
{
    if (!p) return;
    Hdr *h = (Hdr *)p - 1;
    g_host.heap_cur -= h->sz;
    g_host.frees++;
    free(h);
}

void host_set_clock(u32 vms) { g_host.vclock = vms; }

static void wpath_to_utf8(const u16 *w, char *out, size_t cap)
{
    size_t k = 0;
    for (size_t i = 0; w[i] && k + 4 < cap; i++) {
        u16 c = w[i];
        if (c == '\\') c = '/';
        if (c < 0x80) out[k++] = (char)c;
        else if (c < 0x800) { out[k++] = (char)(0xC0 | (c >> 6)); out[k++] = (char)(0x80 | (c & 0x3F)); }
        else { out[k++] = (char)(0xE0 | (c >> 12)); out[k++] = (char)(0x80 | ((c >> 6) & 0x3F)); out[k++] = (char)(0x80 | (c & 0x3F)); }
    }
    out[k] = 0;
}

#define MAXF 32
static FILE *files[MAXF];

static PalFile reg(FILE *f)
{
    if (!f) return 0;
    for (int i = 1; i < MAXF; i++) if (!files[i]) { files[i] = f; return (PalFile)i; }
    fclose(f);
    return 0;
}

PalFile pal_open_read(const u16 *wp) { char p[1024]; wpath_to_utf8(wp, p, sizeof p); return reg(fopen(p, "rb")); }
PalFile pal_open_write(const u16 *wp) { char p[1024]; wpath_to_utf8(wp, p, sizeof p); return reg(fopen(p, "wb")); }
u32 pal_read(PalFile f, void *b, u32 n) { g_host.file_reads++; return (f < MAXF && files[f]) ? (u32)fread(b, 1, n, files[f]) : 0; }
u32 pal_write(PalFile f, const void *b, u32 n) { return (f < MAXF && files[f]) ? (u32)fwrite(b, 1, n, files[f]) : 0; }
int pal_seek(PalFile f, u32 off) { return (f < MAXF && files[f]) ? fseek(files[f], (long)off, SEEK_SET) == 0 : 0; }
u32 pal_size(PalFile f)
{
    if (f >= MAXF || !files[f]) return 0;
    long cur = ftell(files[f]);
    fseek(files[f], 0, SEEK_END);
    long n = ftell(files[f]);
    fseek(files[f], cur, SEEK_SET);
    return (u32)n;
}
void pal_close(PalFile f) { if (f < MAXF && files[f]) { fclose(files[f]); files[f] = 0; } }
int pal_delete(const u16 *wp) { char p[1024]; wpath_to_utf8(wp, p, sizeof p); return remove(p) == 0; }
void pal_log(const char *s) { fputs(s, stderr); }
uint32_t g_cpu, g_steps0;      /* simulated CPU speed: bytecodes per ms (0 = no time passes inside a tick) */
Jvm *g_cpu_vm;
u32  pal_ticks(void) { return g_host.vclock + (g_cpu && g_cpu_vm ? (g_cpu_vm->steps_total - g_steps0) / g_cpu : 0u); }

void jr_logf(const char *fmt, ...)
{
    if (g_host.quiet) return;
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "[%7u] ", g_host.vclock);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}
s64 g_epoch;                   /* 0 = clock not set (deterministic runs of jrhost); the simulator sets it */
s64 pal_epoch_ms(void) { return g_epoch ? g_epoch + g_host.vclock : 0; }
