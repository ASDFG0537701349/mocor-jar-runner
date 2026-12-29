/* PNG decoder -> RGB565 + optional 8-bit alpha plane.
 * Colour types 0/2/3/4/6, bit depths 1..16, tRNS, Adam7 interlacing. IDAT chunks are fed to
 * the shared inflater straight from the PNG buffer (no concatenation copy). */
#include "jvm_nat.h"

static u32 rd32be(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }

typedef struct {
    const u8 *d;
    u32 len;
    u32 pos;        /* position of current chunk data */
    u32 left;       /* bytes left in current IDAT */
    u32 skip;       /* zlib header bytes to drop */
} IdatSrc;

static u32 idat_refill(void *ctx, u8 *buf, u32 cap)
{
    IdatSrc *s = (IdatSrc *)ctx;
    u32 n = 0;
    while (n < cap) {
        if (!s->left) {
            /* advance to next IDAT chunk */
            u32 p = s->pos;
            for (;;) {
                if (p + 8 > s->len) return n;
                u32 cl = rd32be(s->d + p);
                const u8 *ty = s->d + p + 4;
                if (ty[0] == 'I' && ty[1] == 'D' && ty[2] == 'A' && ty[3] == 'T') {
                    if (p + 8 + cl > s->len) return n;
                    s->pos = p + 8 + cl + 4;
                    s->left = cl;
                    p += 8;
                    break;
                }
                if (ty[0] == 'I' && ty[1] == 'E' && ty[2] == 'N' && ty[3] == 'D') return n;
                p += 12 + cl;
            }
            s->d += 0;
            /* data starts at s->pos - 4 - left */
        }
        const u8 *src = s->d + (s->pos - 4 - s->left);
        while (s->left && n < cap) {
            if (s->skip) { s->skip--; src++; s->left--; continue; }
            buf[n++] = *src++;
            s->left--;
        }
    }
    return n;
}

static u8 paeth(u8 a, u8 b, u8 c)
{
    s32 p = (s32)a + b - c, pa = p - a, pb = p - b, pc = p - c;
    if (pa < 0) pa = -pa;
    if (pb < 0) pb = -pb;
    if (pc < 0) pc = -pc;
    return (pa <= pb && pa <= pc) ? a : (pb <= pc) ? b : c;
}

static int unfilter(u8 *raw, u32 rows, u32 rb, u32 bpp)
{
    u8 *prev = 0;
    for (u32 y = 0; y < rows; y++) {
        u8 *row = raw + y * (rb + 1);
        u8 ft = row[0];
        u8 *p = row + 1;
        for (u32 i = 0; i < rb; i++) {
            u8 a = i >= bpp ? p[i - bpp] : 0, b = prev ? prev[i] : 0, c = (prev && i >= bpp) ? prev[i - bpp] : 0;
            switch (ft) {
                case 0: break;
                case 1: p[i] = (u8)(p[i] + a); break;
                case 2: p[i] = (u8)(p[i] + b); break;
                case 3: p[i] = (u8)(p[i] + ((a + b) >> 1)); break;
                case 4: p[i] = (u8)(p[i] + paeth(a, b, c)); break;
                default: return 0;
            }
        }
        prev = p;
    }
    return 1;
}

typedef struct {
    u32 w, h;
    u8 depth, ctype;
    u8 pal[256 * 3];
    u8 palA[256];
    u32 npal;
    s32 trns_g, trns_r, trns_gg, trns_b; /* -1 = none */
} PngInfo;

static u32 sample(const u8 *row, u32 idx, u8 depth)
{
    if (depth == 8) return row[idx];
    if (depth == 16) return row[idx * 2];
    u32 per = 8u / depth, byte = row[idx / per], shift = 8u - depth * (idx % per + 1u);
    return (byte >> shift) & ((1u << depth) - 1u);
}

static void put_px(const PngInfo *pi, JImage *im, const u8 *row, u32 i, u32 x, u32 y)
{
    u32 r, g, b, a = 255, ch;
    u8 d = pi->depth;
    u32 s16 = (d == 16);
    switch (pi->ctype) {
        case 0: {
            u32 v = sample(row, i, d), raw = v;
            if (d == 16) raw = ((u32)row[i * 2] << 8) | row[i * 2 + 1];
            if (d < 8) v = v * 255u / ((1u << d) - 1u);
            r = g = b = v;
            if (pi->trns_g >= 0 && raw == (u32)pi->trns_g) a = 0;
            break;
        }
        case 2:
            ch = s16 ? 6 : 3;
            r = row[i * ch]; g = row[i * ch + (s16 ? 2 : 1)]; b = row[i * ch + (s16 ? 4 : 2)];
            if (pi->trns_r >= 0 && !s16 && r == (u32)pi->trns_r && g == (u32)pi->trns_gg && b == (u32)pi->trns_b) a = 0;
            break;
        case 3: {
            u32 v = sample(row, i, d);
            if (v < pi->npal) { r = pi->pal[v * 3]; g = pi->pal[v * 3 + 1]; b = pi->pal[v * 3 + 2]; a = pi->palA[v]; }
            else { r = g = b = 0; }
            break;
        }
        case 4:
            ch = s16 ? 4 : 2;
            r = g = b = row[i * ch]; a = row[i * ch + (s16 ? 2 : 1)];
            break;
        default:
            ch = s16 ? 8 : 4;
            r = row[i * ch]; g = row[i * ch + (s16 ? 2 : 1)]; b = row[i * ch + (s16 ? 4 : 2)]; a = row[i * ch + (s16 ? 6 : 3)];
            break;
    }
    u32 o = y * im->w + x;
    im->pix[o] = (u16)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    if (im->alpha) im->alpha[o] = (u8)a;
}

int png_decode(const u8 *d, u32 len, JImage *out)
{
    static const u8 sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    jr_mset(out, 0, sizeof(JImage));
    if (len < 33 || jr_mcmp(d, sig, 8)) return 0;
    PngInfo *pi = (PngInfo *)jr_zalloc(sizeof(PngInfo));
    if (!pi) return 0;
    pi->trns_g = pi->trns_r = -1;
    u8 interlace = 0;
    int has_trns = 0;
    u32 p = 8;
    while (p + 8 <= len) {
        u32 cl = rd32be(d + p);
        const u8 *ty = d + p + 4, *cd = d + p + 8;
        if (p + 12 + cl > len) break;
        if (!jr_mcmp(ty, "IHDR", 4) && cl >= 13) {
            pi->w = rd32be(cd); pi->h = rd32be(cd + 4); pi->depth = cd[8]; pi->ctype = cd[9]; interlace = cd[12];
        } else if (!jr_mcmp(ty, "PLTE", 4)) {
            pi->npal = cl / 3 > 256 ? 256 : cl / 3;
            jr_mcpy(pi->pal, cd, pi->npal * 3);
            for (u32 i = 0; i < 256; i++) pi->palA[i] = 255;
        } else if (!jr_mcmp(ty, "tRNS", 4)) {
            has_trns = 1;
            if (pi->ctype == 3) { for (u32 i = 0; i < cl && i < 256; i++) pi->palA[i] = cd[i]; }
            else if (pi->ctype == 0 && cl >= 2) pi->trns_g = (s32)(((u32)cd[0] << 8) | cd[1]);
            else if (pi->ctype == 2 && cl >= 6) { pi->trns_r = cd[1]; pi->trns_gg = cd[3]; pi->trns_b = cd[5]; }
        } else if (!jr_mcmp(ty, "IEND", 4)) break;
        p += 12 + cl;
    }
    if (pi->ctype != 3) for (u32 i = 0; i < 256; i++) pi->palA[i] = 255;
    u32 chans = pi->ctype == 2 ? 3 : pi->ctype == 4 ? 2 : pi->ctype == 6 ? 4 : 1;
    if (!pi->w || !pi->h || pi->w > 2048 || pi->h > 2048 || !pi->depth || pi->depth > 16) { pal_free(pi); return 0; }
    u32 bits = chans * pi->depth, bpp = (bits + 7) / 8;
    int alpha = (pi->ctype == 4 || pi->ctype == 6 || has_trns);

    static const u8 ax0[7] = { 0, 4, 0, 2, 0, 1, 0 }, ay0[7] = { 0, 0, 4, 0, 2, 0, 1 };
    static const u8 adx[7] = { 8, 8, 4, 4, 2, 2, 1 }, ady[7] = { 8, 8, 8, 4, 4, 2, 2 };
    u32 npass = interlace ? 7 : 1, total = 0;
    for (u32 ps = 0; ps < npass; ps++) {
        u32 pw = interlace ? (pi->w + adx[ps] - 1 - ax0[ps]) / adx[ps] : pi->w;
        u32 ph = interlace ? (pi->h + ady[ps] - 1 - ay0[ps]) / ady[ps] : pi->h;
        if (pi->w <= ax0[ps]) pw = 0;
        if (pi->h <= ay0[ps]) ph = 0;
        if (pw && ph) total += ph * ((pw * bits + 7) / 8 + 1);
    }
    u8 *raw = (u8 *)pal_alloc(total + 1);
    out->w = (u16)pi->w; out->h = (u16)pi->h;
    out->pix = (u16 *)pal_alloc(pi->w * pi->h * 2u);
    out->alpha = alpha ? (u8 *)pal_alloc(pi->w * pi->h) : 0;
    int ok = raw && out->pix && (!alpha || out->alpha);
    if (ok) {
        IdatSrc src = { d, len, 8, 0, 2 };
        u32 got = 0;
        ok = jr_inflate(idat_refill, &src, raw, total, &got) || got == total;
        if (got != total) ok = 0;
    }
    if (ok) {
        if (out->alpha) jr_mset(out->alpha, 0, pi->w * pi->h);
        u8 *rp = raw;
        for (u32 ps = 0; ps < npass && ok; ps++) {
            u32 x0 = interlace ? ax0[ps] : 0, y0 = interlace ? ay0[ps] : 0;
            u32 dx = interlace ? adx[ps] : 1, dy = interlace ? ady[ps] : 1;
            u32 pw = pi->w > x0 ? (pi->w - x0 + dx - 1) / dx : 0, ph = pi->h > y0 ? (pi->h - y0 + dy - 1) / dy : 0;
            if (!pw || !ph) continue;
            u32 rb = (pw * bits + 7) / 8;
            if (!unfilter(rp, ph, rb, bpp)) { ok = 0; break; }
            for (u32 yy = 0; yy < ph; yy++) {
                const u8 *row = rp + yy * (rb + 1) + 1;
                for (u32 xx = 0; xx < pw; xx++) put_px(pi, out, row, xx, x0 + xx * dx, y0 + yy * dy);
            }
            rp += ph * (rb + 1);
        }
    }
    pal_free(raw);
    pal_free(pi);
    if (!ok) { pal_free(out->pix); pal_free(out->alpha); jr_mset(out, 0, sizeof(JImage)); return 0; }
    if (out->alpha) {
        u32 n = (u32)out->w * out->h, i;
        for (i = 0; i < n && out->alpha[i] == 255; i++) {}
        if (i == n) { pal_free(out->alpha); out->alpha = 0; }
    }
    out->has_alpha = out->alpha ? 1 : 0;
    return 1;
}
