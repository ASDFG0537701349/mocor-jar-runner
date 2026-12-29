/* Platform abstraction layer: the VM core only talks to the outside world through these calls.
 * Implemented by pal_mocor.c (device) and host/pal_host.c (macOS test harness). */
#ifndef JR_PAL_H
#define JR_PAL_H

#include <stdint.h>
#include <stddef.h>

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int8_t   s8;
typedef int16_t  s16;
typedef int32_t  s32;
typedef int64_t  s64;
typedef uint64_t u64;

typedef u32 PalFile; /* 0 = invalid */

void   *pal_alloc(u32 size);          /* uninitialised; NULL on failure */
void    pal_free(void *p);

PalFile pal_open_read(const u16 *wpath);
PalFile pal_open_write(const u16 *wpath); /* create or truncate */
u32     pal_read(PalFile f, void *buf, u32 n);
u32     pal_write(PalFile f, const void *buf, u32 n);
int     pal_seek(PalFile f, u32 off);
u32     pal_size(PalFile f);
void    pal_close(PalFile f);
int     pal_delete(const u16 *wpath);

void    pal_log(const char *s);       /* debug log; no-op on device */
u32     pal_ticks(void);              /* monotonic ms clock (SCI_GetTickCount on device) */
s64     pal_epoch_ms(void);           /* local wall clock of the phone in ms since 1970, 0 = not set */
s64     jr_now_utc(void);             /* the same as real UTC (jvm_date.c) */
s32     jr_days(s32 y, s32 m, s32 d); /* days since 1970-01-01, m = 0..11 (jvm_date.c) */

/* Drawing with the platform's own font, for the high-level UI. ctx = Jvm.host. Coordinates are LCD pixels. */
void    ui_fill(void *ctx, s32 x, s32 y, s32 w, s32 h, u16 col);
void    ui_text(void *ctx, s32 x, s32 y, s32 w, s32 h, const u16 *s, u32 n, u16 col, u32 font, u32 align);
void    ui_image(void *ctx, s32 x, s32 y, s32 maxw, s32 maxh, const void *jimage);

/* Small freestanding helpers (jar_zip.c) */
void jr_mset(void *d, u8 v, u32 n);
void jr_mcpy(void *d, const void *s, u32 n);
int  jr_mcmp(const void *a, const void *b, u32 n);
u32  jr_strlen(const char *s);
int  jr_streq(const char *a, const char *b);
int  jr_streq_n(const u8 *a, u32 al, const char *b);
void *jr_zalloc(u32 n);

#endif
