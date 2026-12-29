/* Streaming ZIP reader + RFC 1951 inflate + MANIFEST.MF parser.
 * Only the central directory lives in RAM; entries are read from the file on demand
 * (seek + chunked read), so the JAR size is not limited by the heap. Zero globals. */
#include "jar_zip.h"

void jr_mset(void *d, u8 v, u32 n)
{
    volatile u8 *p = (volatile u8 *)d;
    while (n--) *p++ = v;
}

void jr_mcpy(void *d, const void *s, u32 n)
{
    u8 *a = (u8 *)d;
    const u8 *b = (const u8 *)s;
    if (!(((uintptr_t)a | (uintptr_t)b) & 3u)) {
        while (n >= 4) { *(u32 *)(void *)a = *(const u32 *)(const void *)b; a += 4; b += 4; n -= 4; }
    }
    while (n--) *a++ = *b++;
}

int jr_mcmp(const void *a, const void *b, u32 n)
{
    const u8 *x = (const u8 *)a, *y = (const u8 *)b;
    for (u32 i = 0; i < n; i++) if (x[i] != y[i]) return (int)x[i] - (int)y[i];
    return 0;
}

u32 jr_strlen(const char *s)
{
    u32 n = 0;
    while (s[n]) n++;
    return n;
}

int jr_streq(const char *a, const char *b)
{
    while (*a && *b) { if (*a++ != *b++) return 0; }
    return *a == *b;
}

int jr_streq_n(const u8 *a, u32 al, const char *b)
{
    for (u32 i = 0; i < al; i++) if (!b[i] || (char)a[i] != b[i]) return 0;
    return b[al] == 0;
}

void *jr_zalloc(u32 n)
{
    void *p = pal_alloc(n ? n : 1);
    if (p) jr_mset(p, 0, n);
    return p;
}

u32 jr_hash(const u8 *s, u32 n, u32 h)
{
    for (u32 i = 0; i < n; i++) { h ^= s[i]; h *= 16777619u; }
    return h;
}

static u16 rd16(const u8 *p) { return (u16)((u16)p[0] | ((u16)p[1] << 8)); }
static u32 rd32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }

/* ---------------- RFC 1951 inflate with pull-style input ---------------- */
typedef struct {
    u16 count[16];
    u16 symbol[288];
} Huff;

typedef struct {
    JrRefill refill;
    void *ctx;
    u8  ibuf[512];
    u32 ipos, ilen;
    int eof;
    u32 bit_buf;
    int bit_cnt;
    u8 *out;
    u32 out_cap, out_pos;
    Huff lh, dh, ch;
    u8 lens[320];
} Inf;

static int inf_byte(Inf *f)
{
    if (f->ipos >= f->ilen) {
        if (f->eof) return -1;
        f->ilen = f->refill(f->ctx, f->ibuf, sizeof(f->ibuf));
        f->ipos = 0;
        if (!f->ilen) { f->eof = 1; return -1; }
    }
    return f->ibuf[f->ipos++];
}

static u32 inf_bits(Inf *f, int n)
{
    while (f->bit_cnt < n) {
        int b = inf_byte(f);
        if (b < 0) b = 0;
        f->bit_buf |= (u32)b << f->bit_cnt;
        f->bit_cnt += 8;
    }
    u32 v = f->bit_buf & ((1u << n) - 1u);
    f->bit_buf >>= n;
    f->bit_cnt -= n;
    return v;
}

static void huff_build(Huff *h, const u8 *lens, int nsym)
{
    u16 offs[16];
    for (int i = 0; i < 16; i++) h->count[i] = 0;
    for (int i = 0; i < nsym; i++) h->count[lens[i] & 15]++;
    h->count[0] = 0;
    u16 sum = 0;
    for (int i = 1; i < 16; i++) { offs[i] = sum; sum = (u16)(sum + h->count[i]); }
    for (int i = 0; i < nsym; i++) if (lens[i]) h->symbol[offs[lens[i] & 15]++] = (u16)i;
}

static int huff_dec(Inf *f, const Huff *h)
{
    int code = 0, first = 0, idx = 0;
    for (int len = 1; len < 16; len++) {
        if (!f->bit_cnt) {
            int b = inf_byte(f);
            if (b < 0) b = 0;
            f->bit_buf = (u32)b; f->bit_cnt = 8;
        }
        code |= (int)(f->bit_buf & 1u);
        f->bit_buf >>= 1; f->bit_cnt--;
        int cnt = h->count[len];
        if (code - cnt < first) return h->symbol[idx + (code - first)];
        idx += cnt;
        first = (first + cnt) << 1;
        code <<= 1;
    }
    return -1;
}

static int inf_codes(Inf *f)
{
    static const u16 lbase[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const u8  lext[29]  = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const u16 dbase[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    static const u8  dext[30]  = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
    for (;;) {
        int sym = huff_dec(f, &f->lh);
        if (sym < 0) return 0;
        if (sym < 256) {
            if (f->out_pos < f->out_cap) f->out[f->out_pos++] = (u8)sym;
            else return 0;
        } else if (sym == 256) {
            return 1;
        } else {
            int li = sym - 257;
            if (li >= 29) return 0;
            u32 len = lbase[li] + inf_bits(f, lext[li]);
            int di = huff_dec(f, &f->dh);
            if (di < 0 || di >= 30) return 0;
            u32 dist = dbase[di] + inf_bits(f, dext[di]);
            if (!dist || dist > f->out_pos || f->out_pos + len > f->out_cap) return 0;
            u8 *o = f->out + f->out_pos;
            const u8 *s = o - dist;
            for (u32 k = 0; k < len; k++) o[k] = s[k];
            f->out_pos += len;
        }
    }
}

int jr_inflate(JrRefill refill, void *ctx, u8 *out, u32 out_cap, u32 *out_len)
{
    static const u8 cl_ord[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
    Inf *f = (Inf *)jr_zalloc(sizeof(Inf));
    if (!f) return 0;
    f->refill = refill; f->ctx = ctx; f->out = out; f->out_cap = out_cap;
    int ok = 1, bfinal = 0;
    while (ok && !bfinal) {
        bfinal = (int)inf_bits(f, 1);
        int btype = (int)inf_bits(f, 2);
        if (btype == 0) {
            f->bit_buf = 0; f->bit_cnt = 0;
            int b0 = inf_byte(f), b1 = inf_byte(f), b2 = inf_byte(f), b3 = inf_byte(f);
            if (b3 < 0) { ok = 0; break; }
            u32 len = (u32)b0 | ((u32)b1 << 8);
            (void)b2;
            if (f->out_pos + len > f->out_cap) { ok = 0; break; }
            while (len--) {
                int b = inf_byte(f);
                if (b < 0) { ok = 0; break; }
                f->out[f->out_pos++] = (u8)b;
            }
        } else if (btype == 1) {
            u8 *ll = f->lens;
            for (int i = 0; i < 288; i++) ll[i] = (u8)(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
            huff_build(&f->lh, ll, 288);
            for (int i = 0; i < 30; i++) ll[i] = 5;
            huff_build(&f->dh, ll, 30);
            ok = inf_codes(f);
        } else if (btype == 2) {
            int hlit  = (int)inf_bits(f, 5) + 257;
            int hdist = (int)inf_bits(f, 5) + 1;
            int hclen = (int)inf_bits(f, 4) + 4;
            u8 cl[19];
            jr_mset(cl, 0, sizeof(cl));
            for (int i = 0; i < hclen; i++) cl[cl_ord[i]] = (u8)inf_bits(f, 3);
            huff_build(&f->ch, cl, 19);
            int idx = 0, tot = hlit + hdist;
            if (tot > 320) { ok = 0; break; }
            while (idx < tot) {
                int s = huff_dec(f, &f->ch);
                if (s < 0) { ok = 0; break; }
                if (s < 16) { f->lens[idx++] = (u8)s; continue; }
                u8 val = 0; int rep;
                if (s == 16) { if (!idx) { ok = 0; break; } val = f->lens[idx - 1]; rep = (int)inf_bits(f, 2) + 3; }
                else if (s == 17) rep = (int)inf_bits(f, 3) + 3;
                else rep = (int)inf_bits(f, 7) + 11;
                while (rep-- > 0 && idx < tot) f->lens[idx++] = val;
            }
            if (!ok) break;
            huff_build(&f->lh, f->lens, hlit);
            huff_build(&f->dh, f->lens + hlit, hdist);
            ok = inf_codes(f);
        } else {
            ok = 0;
        }
    }
    if (out_len) *out_len = f->out_pos;
    pal_free(f);
    return ok;
}

/* ---------------- JAR / ZIP archive ---------------- */
typedef struct { PalFile f; u32 left; } FileSrc;

static u32 file_refill(void *ctx, u8 *buf, u32 cap)
{
    FileSrc *s = (FileSrc *)ctx;
    u32 n = s->left < cap ? s->left : cap;
    if (!n) return 0;
    n = pal_read(s->f, buf, n);
    s->left -= n;
    return n;
}

int jar_find(const JarArchive *jar, const char *name, u32 nlen)
{
    if (nlen && name[0] == '/') { name++; nlen--; }
    u32 h = jr_hash((const u8 *)name, nlen, JR_FNV_INIT);
    for (u32 i = 0; i < jar->cnt; i++) {
        const ZipEntry *e = &jar->ent[i];
        if (e->hash == h && e->nlen == nlen && !jr_mcmp(jar->names + e->name_off, name, nlen)) return (int)i;
    }
    return -1;
}

u8 *jar_extract_idx(const JarArchive *jar, int idx, u32 *out_len)
{
    if (idx < 0 || (u32)idx >= jar->cnt) return 0;
    const ZipEntry *ze = &jar->ent[idx];
    u8 lh[30];
    if (!pal_seek(jar->f, ze->local_off) || pal_read(jar->f, lh, 30) != 30 || rd32(lh) != 0x04034b50u) return 0;
    u32 doff = ze->local_off + 30u + rd16(lh + 26) + rd16(lh + 28);
    if (!pal_seek(jar->f, doff)) return 0;
    u8 *dst = (u8 *)pal_alloc(ze->usize + 1);
    if (!dst) return 0;
    u32 got = 0;
    if (ze->method == 0) {
        got = pal_read(jar->f, dst, ze->usize);
    } else if (ze->method == 8) {
        FileSrc src = { jar->f, ze->csize };
        if (!jr_inflate(file_refill, &src, dst, ze->usize, &got)) got = 0;
    }
    if (got != ze->usize) { pal_free(dst); return 0; }
    dst[got] = 0;
    if (out_len) *out_len = got;
    return dst;
}

u8 *jar_extract(const JarArchive *jar, const char *name, u32 *out_len)
{
    return jar_extract_idx(jar, jar_find(jar, name, jr_strlen(name)), out_len);
}

/* Returns value of a manifest attribute (trimmed) into out; 0 if absent. */
int jar_manifest_get(const JarArchive *jar, const char *key, u32 klen, char *out, u32 cap)
{
    const u8 *mf = jar->manifest;
    u32 n = jar->manifest_len, i = 0;
    if (!mf || !cap) return 0;
    while (i < n) {
        u32 ls = i;
        while (i < n && mf[i] != '\n' && mf[i] != '\r') i++;
        u32 le = i;
        while (i < n && (mf[i] == '\n' || mf[i] == '\r')) i++;
        if (le - ls > klen && mf[ls + klen] == ':' && !jr_mcmp(mf + ls, key, klen)) {
            u32 p = ls + klen + 1, k = 0;
            while (p < le && mf[p] == ' ') p++;
            while (le > p && mf[le - 1] == ' ') le--;
            for (;;) {
                while (p < le && k + 1 < cap) out[k++] = (char)mf[p++];
                if (i >= n || mf[i] != ' ') break;             /* a leading space continues the previous line */
                p = i + 1;
                while (i < n && mf[i] != '\n' && mf[i] != '\r') i++;
                le = i;
                while (i < n && (mf[i] == '\n' || mf[i] == '\r')) i++;
            }
            out[k] = 0;
            return 1;
        }
    }
    return 0;
}

static void copy_icon_path(char *dst, u32 cap, const char *src, u32 len)
{
    u32 i = 0, k = 0;
    while (i < len && (src[i] == ' ' || src[i] == '\t' || src[i] == '/')) i++;
    while (len > i && (src[len - 1] == ' ' || src[len - 1] == '\t')) len--;
    while (i < len && k + 1 < cap) dst[k++] = src[i++];
    dst[k] = 0;
}

static void parse_manifest(JarArchive *jar)
{
    jar->manifest = jar_extract(jar, "META-INF/MANIFEST.MF", &jar->manifest_len);
    if (!jar->manifest) return;
    char tmp[128];
    jar_manifest_get(jar, "MIDlet-Name", 11, jar->midlet_name, sizeof(jar->midlet_name));
    jar_manifest_get(jar, "MIDlet-Vendor", 13, jar->midlet_vendor, sizeof(jar->midlet_vendor));
    jar_manifest_get(jar, "MIDlet-Version", 14, jar->midlet_version, sizeof(jar->midlet_version));
    if (jar_manifest_get(jar, "MIDlet-Icon", 11, tmp, sizeof(tmp)))
        copy_icon_path(jar->midlet_icon, sizeof(jar->midlet_icon), tmp, jr_strlen(tmp));
    if (jar_manifest_get(jar, "MIDlet-1", 8, tmp, sizeof(tmp))) {
        u32 tl = jr_strlen(tmp), c1 = tl, c2 = tl;
        for (u32 i = 0; i < tl; i++) {
            if (tmp[i] == ',') {
                if (c1 == tl) c1 = i;
                c2 = i;
            }
        }
        if (!jar->midlet_icon[0] && c1 < c2)
            copy_icon_path(jar->midlet_icon, sizeof(jar->midlet_icon), tmp + c1 + 1, c2 - c1 - 1);
        u32 p = (c2 < tl) ? c2 + 1 : 0, k = 0;
        while (tmp[p] == ' ') p++;
        while (tmp[p] && k + 1 < sizeof(jar->midlet_class)) {
            char c = tmp[p++];
            if (c == '.') c = '/';
            if (c != ' ') jar->midlet_class[k++] = c;
        }
        jar->midlet_class[k] = 0;
    }
}

int jar_open(const u16 *path, JarArchive *out)
{
    jr_mset(out, 0, sizeof(JarArchive));
    out->f = pal_open_read(path);
    if (!out->f) return 0;
    out->fsize = pal_size(out->f);
    if (out->fsize < 22) { jar_close(out); return 0; }

    /* End of central directory: scan the last <=1 KB (comment is normally empty). */
    u32 tail = out->fsize < 1024u ? out->fsize : 1024u;
    u8 *tb = (u8 *)pal_alloc(tail);
    if (!tb) { out->nomem = 1; jar_close(out); return 0; }
    s32 eocd = -1;
    if (pal_seek(out->f, out->fsize - tail) && pal_read(out->f, tb, tail) == tail) {
        for (s32 p = (s32)tail - 22; p >= 0; p--) if (rd32(tb + p) == 0x06054b50u) { eocd = p; break; }
    }
    u32 nent = 0, cdsize = 0, cdoff = 0;
    if (eocd >= 0) { nent = rd16(tb + eocd + 10); cdsize = rd32(tb + eocd + 12); cdoff = rd32(tb + eocd + 16); }
    pal_free(tb);
    if (eocd < 0 || !nent || cdoff + cdsize > out->fsize) { jar_close(out); return 0; }

    u8 *cd = (u8 *)pal_alloc(cdsize);
    out->ent = (ZipEntry *)jr_zalloc(nent * (u32)sizeof(ZipEntry));
    out->names = (char *)pal_alloc(cdsize);
    if (!cd || !out->ent || !out->names || !pal_seek(out->f, cdoff) || pal_read(out->f, cd, cdsize) != cdsize) {
        out->nomem = !cd || !out->ent || !out->names;
        pal_free(cd); jar_close(out); return 0;
    }
    u32 pos = 0, npos = 0;
    for (u32 i = 0; i < nent && pos + 46 <= cdsize; i++) {
        if (rd32(cd + pos) != 0x02014b50u) break;
        u16 nlen = rd16(cd + pos + 28), xlen = rd16(cd + pos + 30), clen = rd16(cd + pos + 32);
        if (pos + 46u + nlen > cdsize) break;
        if (nlen && cd[pos + 46 + nlen - 1] != '/') { /* skip directories */
            ZipEntry *ze = &out->ent[out->cnt++];
            ze->method = rd16(cd + pos + 10);
            ze->csize = rd32(cd + pos + 20);
            ze->usize = rd32(cd + pos + 24);
            ze->local_off = rd32(cd + pos + 42);
            ze->nlen = nlen;
            ze->name_off = npos;
            jr_mcpy(out->names + npos, cd + pos + 46, nlen);
            ze->hash = jr_hash(cd + pos + 46, nlen, JR_FNV_INIT);
            npos += nlen;
        }
        pos += 46u + nlen + xlen + clen;
    }
    pal_free(cd);
    parse_manifest(out);
    return out->cnt != 0;
}

void jar_close(JarArchive *jar)
{
    if (!jar) return;
    if (jar->f) pal_close(jar->f);
    pal_free(jar->ent);
    pal_free(jar->names);
    pal_free(jar->manifest);
    jar->f = 0; jar->ent = 0; jar->names = 0; jar->manifest = 0; jar->cnt = 0;
}
