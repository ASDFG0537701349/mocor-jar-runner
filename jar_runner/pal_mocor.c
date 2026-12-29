/* PAL on Mocor RTOS: SCI heap + SFS files. No writable globals: an open file is a small heap
 * record {handle, size}; the size comes from SFS_FindFirstFile (length @+0x18, verified). */
#include "mocor_api.h"

const GUI_LCD_DEV_INFO k_lcd_dev_main = {0u, 0u};

typedef struct { SFS_HANDLE h; u32 size; } MFile;

void *pal_alloc(u32 size) { return FN_SCI_ALLOCA(size ? size : 1u, "jrun", 1); }
void  pal_free(void *p)   { if (p) FN_SCI_FREE(p, "jrun", 1); }
void  pal_log(const char *s) { (void)s; }
u32   pal_ticks(void)     { return FN_SCI_GetTickCount(); }
s64   pal_epoch_ms(void)
{
    union { u32 w[4]; u8 b[16]; u16 h[8]; } d, t;
    for (u32 i = 0; i < 4; i++) d.w[i] = t.w[i] = 0;
    FN_TM_GetSysDate(&d); FN_TM_GetSysTime(&t);
    if (d.h[1] < 1980 || d.h[1] > 2100 || !d.b[1] || d.b[1] > 12 || !d.b[0]) return 0;
    return (s64)jr_days(d.h[1], d.b[1] - 1, d.b[0]) * 86400000LL + (s64)(t.b[2] * 3600 + t.b[1] * 60 + t.b[0]) * 1000LL;
}

static u32 file_len(const u16 *wpath)
{
    SFS_FIND_DATA_T *fd = (SFS_FIND_DATA_T *)pal_alloc(sizeof(SFS_FIND_DATA_T));
    u32 n = 0;
    if (!fd) return 0;
    jr_mset(fd, 0, sizeof(SFS_FIND_DATA_T));
    SFS_HANDLE fh = FN_SFS_FindFirstFile(wpath, fd);
    if (fh) { n = fd->length; FN_SFS_FindClose(fh); }
    pal_free(fd);
    return n;
}

static PalFile wrap(SFS_HANDLE h, u32 size)
{
    if (!h) return 0;
    MFile *f = (MFile *)pal_alloc(sizeof(MFile));
    if (!f) { FN_SFS_CloseFile(h); return 0; }
    f->h = h; f->size = size;
    return (PalFile)(uintptr_t)f;
}

PalFile pal_open_read(const u16 *wpath)
{
    SFS_HANDLE h = FN_SFS_CreateFile(wpath, SFS_MODE_READ_EXIST, 0, 0);
    return h ? wrap(h, file_len(wpath)) : 0;
}

PalFile pal_open_write(const u16 *wpath)
{
    return wrap(FN_SFS_CreateFile(wpath, SFS_MODE_WRITE_CREATE, 0, 0), 0);
}

u32 pal_read(PalFile pf, void *buf, u32 n)
{
    MFile *f = (MFile *)(uintptr_t)pf;
    u32 rd = 0;
    if (!f || !n) return 0;
    if (FN_SFS_ReadFile(f->h, buf, n, &rd, 0) != 0 && !rd) return 0;
    return rd;
}

u32 pal_write(PalFile pf, const void *buf, u32 n)
{
    MFile *f = (MFile *)(uintptr_t)pf;
    u32 wr = 0;
    if (!f || !n) return 0;
    if (FN_SFS_WriteFile(f->h, buf, n, &wr, 0) != 0 && !wr) return 0;
    f->size += wr;
    return wr;
}

int pal_seek(PalFile pf, u32 off)
{
    MFile *f = (MFile *)(uintptr_t)pf;
    return f && FN_SFS_SetFilePointer(f->h, (int64_t)off, SFS_SEEK_BEGIN) == 0;
}

u32 pal_size(PalFile pf)
{
    MFile *f = (MFile *)(uintptr_t)pf;
    return f ? f->size : 0;
}

void pal_close(PalFile pf)
{
    MFile *f = (MFile *)(uintptr_t)pf;
    if (!f) return;
    FN_SFS_CloseFile(f->h);
    pal_free(f);
}

int pal_delete(const u16 *wpath) { return FN_SFS_DeleteFile(wpath, 0) == 0; }
