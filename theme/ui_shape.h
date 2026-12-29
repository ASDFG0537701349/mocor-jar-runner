/* Shapes and positions of the UNIWA S40 screens, measured on native 240x320 screenshots
 * (uniwa-s40-classic-ui: references/native-screens.json). Boxes are x, y, w, h. */
#ifndef UI_SHAPE_H
#define UI_SHAPE_H
#define UI_HDR_X   2
#define UI_HDR_Y   20
#define UI_HDR_W   236
#define UI_HDR_H   41
#define UI_SK_Y    284
#define UI_SK_H    36
#define UI_LIST_Y  63            /* compact rows: first top, pitch, how many */
#define UI_ROW_H   31
#define UI_ROWS    7
#define UI_LIST2_Y 64            /* roomy rows */
#define UI_ROW2_H  43
#define UI_ROWS2   5
#define UI_LIST_END 283
/* Pills: kind 0 = bar, all corners; 1 = bar with a flat bottom edge; 2 = selected row. FILL(ctx, x, y, w, h, colour) */
#define UI_DEFINE_PILL(CTX, FILL)                                                             \
static __attribute__((unused, noinline)) void pill(CTX a, int x, int y, int w, int h, unsigned short c, int kind)  \
{                                                                                             \
    static const unsigned char in[2][7] = { { 5, 3, 2, 1, 1, 0, 0 }, { 6, 4, 3, 2, 1, 1, 0 } }; \
    const unsigned char *p = in[kind == 2];                                                   \
    int i = 0;                                                                                \
    for (; p[i]; i++) {                                                                       \
        FILL(a, x + p[i], y + i, w - 2 * p[i], 1, c);                                         \
        if (kind != 1) FILL(a, x + p[i], y + h - 1 - i, w - 2 * p[i], 1, c);                  \
    }                                                                                         \
    FILL(a, x, y + i, w, h - (kind == 1 ? i : 2 * i), c);                                     \
}                                                                                             \
static __attribute__((unused, noinline)) void scrollbar(CTX a, int x, int first, int rows, int total, unsigned short c)  \
{                                                                                             \
    int hh = UI_LIST_END - UI_LIST2_Y, bh;                                                    \
    if (total <= rows) return;                                                                \
    bh = hh * rows / total;                                                                   \
    if (bh < 14) bh = 14;                                                                     \
    FILL(a, x, UI_LIST2_Y + (hh - bh) * first / (total - rows), 4, bh, c);                    \
}
#endif
