#ifndef JAR_ZIP_H
#define JAR_ZIP_H

#include "jr_pal.h"

#define JR_FNV_INIT 2166136261u

typedef struct {
    u32 hash;
    u32 local_off;
    u32 csize, usize;
    u32 name_off;
    u16 method, nlen;
} ZipEntry;

typedef struct {
    PalFile f;
    u32 fsize;
    ZipEntry *ent;
    u32 cnt;
    char *names;
    u8 *manifest;
    u32 manifest_len;
    u8  nomem;             /* open failed for lack of memory, not because of a bad file */
    char midlet_name[96];
    char midlet_vendor[64];
    char midlet_version[16];
    char midlet_class[96];
    char midlet_icon[64];
} JarArchive;

typedef u32 (*JrRefill)(void *ctx, u8 *buf, u32 cap);

u32  jr_hash(const u8 *s, u32 n, u32 h);
int  jr_inflate(JrRefill refill, void *ctx, u8 *out, u32 out_cap, u32 *out_len);

int  jar_open(const u16 *path, JarArchive *out);
void jar_close(JarArchive *jar);
int  jar_find(const JarArchive *jar, const char *name, u32 nlen);
u8  *jar_extract_idx(const JarArchive *jar, int idx, u32 *out_len);
u8  *jar_extract(const JarArchive *jar, const char *name, u32 *out_len);
int  jar_manifest_get(const JarArchive *jar, const char *key, u32 klen, char *out, u32 cap);

#endif
