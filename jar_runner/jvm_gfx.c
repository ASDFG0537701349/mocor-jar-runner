/* Software rasteriser for MIDP Graphics on RGB565 surfaces (+ optional 8-bit alpha in sources):
 * clipped rect/line/triangle/arc/round-rect fills, image blits with all 8 drawRegion transforms,
 * per-pixel alpha blending, drawRGB and a built-in 5x7 bitmap font. */
#include "jvm_nat.h"

static inline u16 blend565(u16 d, u16 s, u32 a)
{
    a = (a + 4u) >> 3;
    u32 dd = ((u32)d | ((u32)d << 16)) & 0x07E0F81Fu;
    u32 ss = ((u32)s | ((u32)s << 16)) & 0x07E0F81Fu;
    u32 r = (dd + (((ss - dd) * a) >> 5)) & 0x07E0F81Fu;
    return (u16)(r | (r >> 16));
}

static inline u16 rgb_to_565(u32 c)
{
    return (u16)(((c >> 8) & 0xF800u) | ((c >> 5) & 0x07E0u) | ((c >> 3) & 0x001Fu));
}

/* clip box intersected with surface bounds */
typedef struct { s32 x0, y0, x1, y1; } Box;

static int clip_box(const JImage *im, const JGfx *g, Box *b)
{
    b->x0 = g->cx; b->y0 = g->cy; b->x1 = g->cx + g->cw; b->y1 = g->cy + g->ch;
    if (b->x0 < 0) b->x0 = 0;
    if (b->y0 < 0) b->y0 = 0;
    if (b->x1 > im->w) b->x1 = im->w;
    if (b->y1 > im->h) b->y1 = im->h;
    return b->x0 < b->x1 && b->y0 < b->y1;
}

static void hspan(JImage *im, const Box *b, s32 y, s32 x0, s32 x1, u16 c, u8 alpha)
{
    if (!alpha || y < b->y0 || y >= b->y1) return;
    if (x0 < b->x0) x0 = b->x0;
    if (x1 > b->x1) x1 = b->x1;
    u16 *p = im->pix + (u32)y * im->w;
    if (alpha >= 255) {
        for (s32 x = x0; x < x1; x++) p[x] = c;
    } else {
        for (s32 x = x0; x < x1; x++) p[x] = blend565(p[x], c, alpha);
    }
}

static inline void plot(JImage *im, const Box *b, s32 x, s32 y, u16 c, u8 alpha)
{
    if (!alpha || x < b->x0 || x >= b->x1 || y < b->y0 || y >= b->y1) return;
    u32 idx = (u32)y * im->w + (u32)x;
    im->pix[idx] = (alpha >= 255) ? c : blend565(im->pix[idx], c, alpha);
}

void gfx_fill_rect(JImage *im, const JGfx *g, s32 x, s32 y, s32 w, s32 h)
{
    Box b;
    if (w <= 0 || h <= 0 || !g->alpha || !clip_box(im, g, &b)) return;
    x += g->tx; y += g->ty;
    s32 x1 = x + w, y1 = y + h;
    if (y < b.y0) y = b.y0;
    if (y1 > b.y1) y1 = b.y1;
    for (s32 yy = y; yy < y1; yy++) hspan(im, &b, yy, x, x1, g->c565, g->alpha);
}

void gfx_line(JImage *im, const JGfx *g, s32 x0, s32 y0, s32 x1, s32 y1)
{
    Box b;
    if (!g->alpha || !clip_box(im, g, &b)) return;
    x0 += g->tx; y0 += g->ty; x1 += g->tx; y1 += g->ty;
    if (y0 == y1) { if (x0 > x1) { s32 t = x0; x0 = x1; x1 = t; } hspan(im, &b, y0, x0, x1 + 1, g->c565, g->alpha); return; }
    s32 dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    s32 dy = -(y1 > y0 ? y1 - y0 : y0 - y1), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (u32 guard = 0; guard < 8192; guard++) {
        if (!g->stroke || ((guard >> 2) & 1) == 0) plot(im, &b, x0, y0, g->c565, g->alpha);
        if (x0 == x1 && y0 == y1) break;
        s32 e2 = err * 2;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void gfx_fill_tri(JImage *im, const JGfx *g, s32 x1, s32 y1, s32 x2, s32 y2, s32 x3, s32 y3)
{
    Box b;
    if (!g->alpha || !clip_box(im, g, &b)) return;
    x1 += g->tx; x2 += g->tx; x3 += g->tx; y1 += g->ty; y2 += g->ty; y3 += g->ty;
    s32 t;
    if (y1 > y2) { t = y1; y1 = y2; y2 = t; t = x1; x1 = x2; x2 = t; }
    if (y1 > y3) { t = y1; y1 = y3; y3 = t; t = x1; x1 = x3; x3 = t; }
    if (y2 > y3) { t = y2; y2 = y3; y3 = t; t = x2; x2 = x3; x3 = t; }
    if (y3 == y1) {
        s32 lo = x1 < x2 ? x1 : x2, hi = x1 > x2 ? x1 : x2;
        if (x3 < lo) lo = x3;
        if (x3 > hi) hi = x3;
        hspan(im, &b, y1, lo, hi + 1, g->c565, g->alpha);
        return;
    }
    for (s32 y = y1 < b.y0 ? b.y0 : y1; y <= y3 && y < b.y1; y++) {
        s32 xa = x1 + (s32)((s64)(x3 - x1) * (y - y1) / (y3 - y1)), xb;
        if (y < y2) xb = x1 + (s32)((s64)(x2 - x1) * (y - y1) / (y2 - y1));
        else if (y3 != y2) xb = x2 + (s32)((s64)(x3 - x2) * (y - y2) / (y3 - y2));
        else xb = x2;
        if (xa > xb) { t = xa; xa = xb; xb = t; }
        hspan(im, &b, y, xa, xb + 1, g->c565, g->alpha);
    }
}

/* sin(0..90 deg) in Q14 */
static const u16 sin_tab[91] = {
    0,286,572,857,1143,1428,1713,1997,2280,2563,2845,3126,3406,3686,3964,4240,4516,4790,5063,5334,
    5604,5872,6138,6402,6664,6924,7182,7438,7692,7943,8192,8438,8682,8923,9162,9397,9630,9860,10087,10311,
    10531,10749,10963,11174,11381,11585,11786,11982,12176,12365,12551,12733,12911,13085,13255,13421,13583,13741,13894,14044,
    14189,14330,14466,14598,14726,14849,14968,15082,15191,15296,15396,15491,15582,15668,15749,15826,15897,15964,16026,16083,
    16135,16182,16225,16262,16294,16322,16344,16362,16374,16382,16384 };

static s32 isin(s32 deg)
{
    deg %= 360;
    if (deg < 0) deg += 360;
    if (deg <= 90) return sin_tab[deg];
    if (deg <= 180) return sin_tab[180 - deg];
    if (deg <= 270) return -(s32)sin_tab[deg - 180];
    return -(s32)sin_tab[360 - deg];
}
static s32 icos(s32 deg) { return isin(deg + 90); }

/* integer atan2 in degrees 0..359 (y up) */
static s32 iatan2(s32 y, s32 x)
{
    s32 ax = x < 0 ? -x : x, ay = y < 0 ? -y : y, a;
    if (!ax && !ay) return 0;
    if (ay <= ax) {
        s32 r = (s32)(((s64)ay << 14) / ax); /* tan in Q14 */
        a = 0;
        while (a < 45 && (s32)(((s64)isin(a + 1) << 14) / icos(a + 1)) <= r) a++;
    } else {
        s32 r = (s32)(((s64)ax << 14) / ay);
        a = 0;
        while (a < 45 && (s32)(((s64)isin(a + 1) << 14) / icos(a + 1)) <= r) a++;
        a = 90 - a;
    }
    if (x < 0) a = 180 - a;
    if (y < 0) a = 360 - a;
    return a % 360;
}

static int angle_in(s32 a, s32 sa, s32 aa)
{
    if (aa >= 360 || aa <= -360) return 1;
    if (aa < 0) { sa += aa; aa = -aa; }
    sa %= 360;
    if (sa < 0) sa += 360;
    s32 d = a - sa;
    if (d < 0) d += 360;
    return d <= aa;
}

void gfx_arc(JImage *im, const JGfx *g, s32 x, s32 y, s32 w, s32 h, s32 sa, s32 aa, int fill)
{
    Box b;
    if (w < 0 || h < 0 || !clip_box(im, g, &b)) return;
    x += g->tx; y += g->ty;
    /* centre and radii in half-pixel units */
    s32 cx2 = 2 * x + w, cy2 = 2 * y + h, rx = w, ry = h;
    if (!rx || !ry) { JGfx g2 = *g; g2.tx = g2.ty = 0; gfx_line(im, &g2, x, y, x + w, y + h); return; }
    if (fill) {
        for (s32 py = y; py <= y + h; py++) {
            if (py < b.y0 || py >= b.y1) continue;
            s32 dy = 2 * py + 1 - cy2;
            for (s32 px = x; px <= x + w; px++) {
                s32 dx = 2 * px + 1 - cx2;
                s64 v = (s64)dx * dx * ry * ry + (s64)dy * dy * rx * rx;
                if (v > (s64)rx * rx * ry * ry) continue;
                if (aa < 360 && aa > -360 && !angle_in(iatan2(-dy * rx, dx * ry), sa, aa)) continue;
                plot(im, &b, px, py, g->c565, g->alpha);
            }
        }
        return;
    }
    s32 steps = (w + h) * 2 + 8, a0 = aa < 0 ? sa + aa : sa, span = aa < 0 ? -aa : aa;
    if (span > 360) span = 360;
    for (s32 i = 0; i <= steps; i++) {
        s32 deg = a0 + span * i / steps;
        s32 px = (cx2 + (s32)(((s64)rx * icos(deg)) >> 14)) / 2;
        s32 py = (cy2 - (s32)(((s64)ry * isin(deg)) >> 14)) / 2;
        plot(im, &b, px, py, g->c565, g->alpha);
    }
}

void gfx_round_rect(JImage *im, const JGfx *g, s32 x, s32 y, s32 w, s32 h, s32 aw, s32 ah, int fill)
{
    if (aw > w) aw = w;
    if (ah > h) ah = h;
    if (aw <= 0 || ah <= 0) {
        if (fill) gfx_fill_rect(im, g, x, y, w, h);
        else { gfx_line(im, g, x, y, x + w, y); gfx_line(im, g, x, y + h, x + w, y + h); gfx_line(im, g, x, y, x, y + h); gfx_line(im, g, x + w, y, x + w, y + h); }
        return;
    }
    if (fill) {
        gfx_fill_rect(im, g, x, y + ah / 2, w, h - ah + (ah & 1) + 1);
        gfx_fill_rect(im, g, x + aw / 2, y, w - aw + 1, h);
        gfx_arc(im, g, x, y, aw, ah, 90, 90, 1);
        gfx_arc(im, g, x + w - aw, y, aw, ah, 0, 90, 1);
        gfx_arc(im, g, x, y + h - ah, aw, ah, 180, 90, 1);
        gfx_arc(im, g, x + w - aw, y + h - ah, aw, ah, 270, 90, 1);
    } else {
        gfx_line(im, g, x + aw / 2, y, x + w - aw / 2, y);
        gfx_line(im, g, x + aw / 2, y + h, x + w - aw / 2, y + h);
        gfx_line(im, g, x, y + ah / 2, x, y + h - ah / 2);
        gfx_line(im, g, x + w, y + ah / 2, x + w, y + h - ah / 2);
        gfx_arc(im, g, x, y, aw, ah, 90, 90, 0);
        gfx_arc(im, g, x + w - aw, y, aw, ah, 0, 90, 0);
        gfx_arc(im, g, x, y + h - ah, aw, ah, 180, 90, 0);
        gfx_arc(im, g, x + w - aw, y + h - ah, aw, ah, 270, 90, 0);
    }
}

/* Blit src region (sx,sy,w,h) with MIDP transform `tr` so that its transformed top-left lands at
 * absolute surface position (dx,dy). Translation must already be applied by the caller. */
void gfx_blit(JImage *dst, const JGfx *g, const JImage *src, s32 sx, s32 sy, s32 w, s32 h, s32 tr, s32 dx, s32 dy)
{
    Box b;
    if (w <= 0 || h <= 0 || !clip_box(dst, g, &b)) return;
    int swap = (tr == 4 || tr == 5 || tr == 6 || tr == 7);
    s32 dw = swap ? h : w, dh = swap ? w : h;
    /* src = base + u*du + v*dv  (u along dst x, v along dst y) */
    s32 bx, by, dux, duy, dvx, dvy;
    switch (tr) {
        default:
        case 0: bx = 0;     by = 0;     dux = 1;  duy = 0;  dvx = 0;  dvy = 1;  break;
        case 2: bx = w - 1; by = 0;     dux = -1; duy = 0;  dvx = 0;  dvy = 1;  break;
        case 1: bx = 0;     by = h - 1; dux = 1;  duy = 0;  dvx = 0;  dvy = -1; break;
        case 3: bx = w - 1; by = h - 1; dux = -1; duy = 0;  dvx = 0;  dvy = -1; break;
        case 5: bx = 0;     by = h - 1; dux = 0;  duy = -1; dvx = 1;  dvy = 0;  break;
        case 6: bx = w - 1; by = 0;     dux = 0;  duy = 1;  dvx = -1; dvy = 0;  break;
        case 7: bx = w - 1; by = h - 1; dux = 0;  duy = -1; dvx = -1; dvy = 0;  break;
        case 4: bx = 0;     by = 0;     dux = 0;  duy = 1;  dvx = 1;  dvy = 0;  break;
    }
    s32 x0 = dx, y0 = dy, x1 = dx + dw, y1 = dy + dh;
    if (x0 < b.x0) x0 = b.x0;
    if (y0 < b.y0) y0 = b.y0;
    if (x1 > b.x1) x1 = b.x1;
    if (y1 > b.y1) y1 = b.y1;
    if (x0 >= x1 || y0 >= y1) return;
    const u16 *sp = src->pix;
    const u8 *sa = src->has_alpha ? src->alpha : 0;
    u32 sw = src->w;
    for (s32 y = y0; y < y1; y++) {
        s32 v = y - dy, u = x0 - dx;
        s32 px = sx + bx + u * dux + v * dvx, py = sy + by + u * duy + v * dvy;
        u16 *dp = dst->pix + (u32)y * dst->w;
        if (dux == 1 && duy == 0 && !sa) {
            jr_mcpy(dp + x0, sp + (u32)py * sw + (u32)px, (u32)(x1 - x0) * 2u);
            continue;
        }
        s32 step = dux + duy * (s32)sw;
        s32 si = py * (s32)sw + px;
        for (s32 x = x0; x < x1; x++, si += step) {
            if (sa) {
                u32 al = sa[si];
                if (!al) continue;
                dp[x] = (al >= 255) ? sp[si] : blend565(dp[x], sp[si], al);
            } else {
                dp[x] = sp[si];
            }
        }
    }
}

void gfx_rgb(JImage *dst, const JGfx *g, const u32 *rgb, s32 off, s32 scan, s32 x, s32 y, s32 w, s32 h, int alpha)
{
    Box b;
    if (w <= 0 || h <= 0 || !clip_box(dst, g, &b)) return;
    x += g->tx; y += g->ty;
    for (s32 r = 0; r < h; r++) {
        s32 py = y + r;
        if (py < b.y0 || py >= b.y1) continue;
        const u32 *row = rgb + off + r * scan;
        u16 *dp = dst->pix + (u32)py * dst->w;
        for (s32 c = 0; c < w; c++) {
            s32 px = x + c;
            if (px < b.x0 || px >= b.x1) continue;
            u32 p = row[c], al = alpha ? (p >> 24) : 255u;
            if (!al) continue;
            dp[px] = (al == 255) ? rgb_to_565(p) : blend565(dp[px], rgb_to_565(p), al);
        }
    }
}

/* ---------------- built-in font: 5x7 glyphs for ASCII 32..126, column bytes ---------------- */
static const u8 font5x7[95][5] = {
    {0,0,0,0,0},{0,0,0x5F,0,0},{0,7,0,7,0},{0x14,0x7F,0x14,0x7F,0x14},{0x24,0x2A,0x7F,0x2A,0x12},
    {0x23,0x13,8,0x64,0x62},{0x36,0x49,0x55,0x22,0x50},{0,5,3,0,0},{0,0x1C,0x22,0x41,0},{0,0x41,0x22,0x1C,0},
    {0x14,8,0x3E,8,0x14},{8,8,0x3E,8,8},{0,0x50,0x30,0,0},{8,8,8,8,8},{0,0x60,0x60,0,0},
    {0x20,0x10,8,4,2},{0x3E,0x51,0x49,0x45,0x3E},{0,0x42,0x7F,0x40,0},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{1,0x71,9,5,3},{0x36,0x49,0x49,0x49,0x36},
    {6,0x49,0x49,0x29,0x1E},{0,0x36,0x36,0,0},{0,0x56,0x36,0,0},{8,0x14,0x22,0x41,0},{0x14,0x14,0x14,0x14,0x14},
    {0,0x41,0x22,0x14,8},{2,1,0x51,9,6},{0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},
    {0x3E,0x41,0x41,0x41,0x22},{0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,9,9,9,1},{0x3E,0x41,0x49,0x49,0x7A},
    {0x7F,8,8,8,0x7F},{0,0x41,0x7F,0x41,0},{0x20,0x40,0x41,0x3F,1},{0x7F,8,0x14,0x22,0x41},{0x7F,0x40,0x40,0x40,0x40},
    {0x7F,2,0x0C,2,0x7F},{0x7F,4,8,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},{0x7F,9,9,9,6},{0x3E,0x41,0x51,0x21,0x5E},
    {0x7F,9,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},{1,1,0x7F,1,1},{0x3F,0x40,0x40,0x40,0x3F},{0x1F,0x20,0x40,0x20,0x1F},
    {0x3F,0x40,0x38,0x40,0x3F},{0x63,0x14,8,0x14,0x63},{7,8,0x70,8,7},{0x61,0x51,0x49,0x45,0x43},{0,0x7F,0x41,0x41,0},
    {2,4,8,0x10,0x20},{0,0x41,0x41,0x7F,0},{4,2,1,2,4},{0x40,0x40,0x40,0x40,0x40},{0,1,2,4,0},
    {0x20,0x54,0x54,0x54,0x78},{0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},{0x38,0x44,0x44,0x48,0x7F},{0x38,0x54,0x54,0x54,0x18},
    {8,0x7E,9,1,2},{0x0C,0x52,0x52,0x52,0x3E},{0x7F,8,4,4,0x78},{0,0x44,0x7D,0x40,0},{0x20,0x40,0x44,0x3D,0},
    {0x7F,0x10,0x28,0x44,0},{0,0x41,0x7F,0x40,0},{0x7C,4,0x18,4,0x78},{0x7C,8,4,4,0x78},{0x38,0x44,0x44,0x44,0x38},
    {0x7C,0x14,0x14,0x14,8},{8,0x14,0x14,0x18,0x7C},{0x7C,8,4,4,8},{0x48,0x54,0x54,0x54,0x20},{4,0x3F,0x44,0x40,0x20},
    {0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},{0x3C,0x40,0x30,0x40,0x3C},{0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},
    {0x44,0x64,0x54,0x4C,0x44},{0,8,0x36,0x41,0},{0,0,0x7F,0,0},{0,0x41,0x36,8,0},{0x10,8,8,0x10,8},
};

static s32 font_scale(const JFont *f) { return (f && f->size == 16) ? 2 : 1; }
s32 font_height(const JFont *f) { return font_scale(f) == 2 ? 18 : (f && f->size == 8) ? 10 : 12; }
s32 font_baseline(const JFont *f) { return font_scale(f) == 2 ? 15 : (f && f->size == 8) ? 8 : 9; }
s32 font_width(const JFont *f, const u16 *s, u32 n) { (void)s; return (s32)n * 6 * font_scale(f); }

void gfx_text(JImage *im, const JGfx *g, const u16 *s, u32 n, s32 x, s32 y, s32 anchor, const JFont *f)
{
    Box b;
    if (!clip_box(im, g, &b)) return;
    s32 sc = font_scale(f), w = font_width(f, s, n), h = font_height(f);
    x += g->tx; y += g->ty;
    if (anchor & 1) x -= w / 2; else if (anchor & 8) x -= w;
    if (anchor & 32) y -= h; else if (anchor & 64) y -= font_baseline(f); else if (anchor & 2) y -= h / 2;
    y += (h - 7 * sc) / 2;
    int bold = f && (f->style & 1);
    for (u32 i = 0; i < n; i++) {
        u16 ch = s[i];
        if (ch < 32 || ch > 126) ch = '?';
        const u8 *gl = font5x7[ch - 32];
        for (s32 cx = 0; cx < 5; cx++) {
            u8 col = gl[cx];
            for (s32 cy = 0; cy < 7; cy++) {
                if (!(col & (1u << cy))) continue;
                for (s32 yy = 0; yy < sc; yy++)
                    for (s32 xx = 0; xx < sc + bold; xx++)
                        plot(im, &b, x + cx * sc + xx, y + cy * sc + yy, g->c565, g->alpha);
            }
        }
        if (f && (f->style & 4)) for (s32 k = 0; k < 6 * sc; k++) plot(im, &b, x + k, y + 8 * sc, g->c565, g->alpha);
        x += 6 * sc;
    }
}
