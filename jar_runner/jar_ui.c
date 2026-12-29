/* JAR Runner - 240x320 RTL Hebrew launcher + MIDP host window for Mocor RTOS.
 * Scans E:\Games\, E:\ and D:\ for .jar files and runs them in the built-in VM.
 * The VM is driven by a one-shot window timer (5..30 ms) with a bounded amount of work per tick, and its
 * 240x320 RGB565 screen is blitted to the LCD layer (RGB565 or ARGB8888).
 * Zero writable globals; KEY_RED always goes back to the OS. */
#include "jar_runner.h"
#include "jvm_nat.h"
#include "../theme/ui_tone.h"
#include "../theme/ui_shape.h"

#define WN(x) ((u32)(sizeof(x) / sizeof((x)[0])) - 1u)
#define WS(name, text) static const u16 name[] = text

WS(W_TITLE,  u"מריץ JAR");
WS(W_PLAY,   u"הפעל");
WS(W_OPTS,   u"אפשרויות");
WS(W_BACK,   u"חזרה");
WS(W_SELECT, u"בחר");
WS(W_OKAY,     u"אישור");
WS(W_EMPTY,  u"לא נמצאו קבצי JAR");
WS(W_HINT,   u"שים קבצי jar. בתיקייה E:\\Games");
WS(W_RECENT, u"הופעל לאחרונה");
WS(W_MORE,   u"יש עוד אפליקציות שלא מוצגות");
WS(W_LOAD,   u"טוען את האפליקציה");
WS(W_EXITHINT, u"# ארוך: תפריט המריץ");
WS(W_INFO,   u"פרטים");
WS(W_VIEW,   u"תצוגה: ");
WS(W_V0,     u"אוטומטי");
WS(W_V1,     u"מקורי");
WS(W_V2,     u"מסך מלא");
WS(W_DELSAVE, u"מחק שמירות");
WS(W_DELGAME, u"מחק אפליקציה");
WS(W_PAUSED, u"מושהה");
WS(W_RESUME, u"המשך");
WS(W_RESTART, u"התחל מחדש");
WS(W_EXIT,   u"יציאה");
WS(W_ASKSAVE, u"למחוק את השמירות?");
WS(W_ASKGAME, u"למחוק אפליקציה ושמירות?");
WS(W_NOUNDO, u"אי אפשר לבטל את המחיקה");
WS(W_NO,     u"לא");
WS(W_YES,    u"כן, מחק");
WS(W_FAIL,   u"האפליקציה לא הצליחה לפעול");
WS(W_E1,     u"קובץ האפליקציה פגום");
WS(W_E2,     u"אין מספיק זיכרון פנוי");
WS(W_E3,     u"נדרשת תמיכה שאין במריץ");
WS(W_E4,     u"האפליקציה נתקלה בשגיאה ונסגרה");
WS(W_T1,     u"אין שמירות לאפליקציה הזאת");
WS(W_T2,     u"השמירות נמחקו");
WS(W_T3,     u"האפליקציה נמחקה");
WS(W_T4,     u"המחיקה נכשלה");
WS(W_RENAME, u"שינוי שם");
WS(W_PIN,    u"הצמד לראש הרשימה");
WS(W_UNPIN,  u"בטל הצמדה");
WS(W_PINNED, u"מוצמד");
WS(W_SAVE,   u"שמור");
WS(W_EDHELP, u"* מחק    # שפה");
WS(W_EDEMPTY, u"שם ריק מחזיר את השם המקורי");
WS(W_T5,     u"השם שונה");
WS(W_T6,     u"השם המקורי הוחזר");
WS(W_IVENDOR, u"יצרן");
WS(W_IVER,   u"גרסה");
WS(W_ISIZE,  u"גודל");
WS(W_IFILE,  u"קובץ");
WS(W_ISAVES, u"שמירות");
WS(W_NONE,   u"אין");

static int get_fb(JarApp *a)
{
    u32 st = 0, w = 0, h = 0; void *fb = 0;
    if (!FN_GUILCD_GetLayerInfo(LCD_DEV_MAIN, &st, &w, &h, &fb) || !fb || w < LCD_W || h < LCD_H || st < w) return 0;
    u32 fmt = FN_GUILCD_GetPixelFormat(LCD_DEV_MAIN);
    a->fb = fb; a->stride = st; a->lw = w; a->lh = h;
    a->bpp32 = (fmt == 0 || fmt == 9) ? 1 : 0;
    a->light = !UI_DARK(); a->big = UI_BIG();
    return 1;
}

static void fill(JarApp *a, int x, int y, int w, int h, u16 col)
{
    if (!a->fb) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > LCD_W) w = LCD_W - x;
    if (y + h > LCD_H) h = LCD_H - y;
    if (w <= 0 || h <= 0) return;
    if (a->light) col = UI_LIGHT(col);
    if (a->bpp32) {
        u32 r = (col >> 11) & 0x1F, g = (col >> 5) & 0x3F, b = col & 0x1F;
        u32 c32 = 0xFF000000u | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
        for (int yy = y; yy < y + h; yy++) {
            u32 *row = (u32 *)a->fb + (u32)yy * a->stride + (u32)x;
            for (int xx = 0; xx < w; xx++) row[xx] = c32;
        }
    } else {
        for (int yy = y; yy < y + h; yy++) {
            u16 *row = (u16 *)a->fb + (u32)yy * a->stride + (u32)x;
            for (int xx = 0; xx < w; xx++) row[xx] = col;
        }
    }
}

/* Copy the VM's 240x320 RGB565 screen to the whole LCD layer. */
static inline u32 px32(u32 c)
{
    u32 r = (c >> 11) & 0x1F, g = (c >> 5) & 0x3F, b = c & 0x1F;
    return 0xFF000000u | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
}

/* Fixed-size game: show the vw x vh top-left area of the VM screen as dw x dh in the middle of the LCD, black
 * around it. Nearest neighbour. */
static void blit_scaled(JarApp *a, const u16 *src, u32 vw, u32 vh, u32 dw, u32 dh)
{
    u32 ox = (LCD_W - dw) / 2, oy = (LCD_H - dh) / 2;
    u16 xm[LCD_W];
    for (u32 x = 0; x < dw; x++) xm[x] = (u16)(x * vw / dw);
    for (u32 y = 0; y < LCD_H; y++) {
        int in = (y >= oy && y < oy + dh);
        const u16 *s = in ? src + ((y - oy) * vh / dh) * LCD_W : 0;
        if (a->bpp32) {
            u32 *row = (u32 *)a->fb + y * a->stride;
            for (u32 x = 0; x < LCD_W; x++)
                row[x] = (in && x >= ox && x < ox + dw) ? px32(s[xm[x - ox]]) : 0xFF000000u;
        } else {
            u16 *row = (u16 *)a->fb + y * a->stride;
            for (u32 x = 0; x < LCD_W; x++)
                row[x] = (in && x >= ox && x < ox + dw) ? s[xm[x - ox]] : 0;
        }
    }
}

static void blit_screen(JarApp *a, const u16 *src)
{
    if (a->bpp32) {
        for (u32 y = 0; y < LCD_H; y++) {
            u32 *row = (u32 *)a->fb + y * a->stride;
            const u16 *s = src + y * LCD_W;
            for (u32 x = 0; x < LCD_W; x++) {
                u32 c = s[x], r = (c >> 11) & 0x1F, g = (c >> 5) & 0x3F, b = c & 0x1F;
                row[x] = 0xFF000000u | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
            }
        }
    } else {
        for (u32 y = 0; y < LCD_H; y++) jr_mcpy((u16 *)a->fb + y * a->stride, src + y * LCD_W, LCD_W * 2u);
    }
}

static void rawtext(const JarApp *a, int x, int y, int w, int h, const u16 *ws, u32 len, u16 col, u32 font, u32 align)
{
    if (!ws || !len || w <= 0 || h <= 0) return;
    GUI_RECT_T r = { (int16_t)x, (int16_t)y, (int16_t)(x + w - 1), (int16_t)(y + h - 1) };
    MMI_STRING_T ms = { (u16 *)ws, (u16)len, 0 };
    GUISTR_STYLE_T st;
    jr_mset(&st, 0, sizeof(st));
    FN_GUISTR_STYLE_Init(&st, align, font, UI_COLOR(a->light, col));
    FN_GUISTR_DrawTextInRect(LCD_DEV_MAIN, &r, &r, &ms, &st, GUISTR_STATE_STD, -1);
}

/* the runner's own screens follow the "text size in apps" setting; the apps' screens (ui_text) keep the size they were laid out for */
static void wtext_(const JarApp *a, int x, int y, int w, int h, const u16 *ws, u32 len, u16 col, u32 font, u32 align) { rawtext(a, x, y, w, h, ws, len, col, ui_size(a->big, font, (u32)h), align); }
#define wtext(...) wtext_(a, __VA_ARGS__)

static void atext_(const JarApp *a, int x, int y, int w, int h, const char *s, u16 col, u32 font, u32 align)
{
    u16 b[48]; u32 n = 0;
    while (s[n] && n < 48) { b[n] = (u8)s[n]; n++; }
    wtext(x, y, w, h, b, n, col, font, align);
}
#define atext(...) atext_(a, __VA_ARGS__)

static u16 to_lo(u16 c) { return (c >= 'A' && c <= 'Z') ? (u16)(c + 32) : c; }

static u32 path_hash(const u16 *p, u32 n)
{
    u32 h = JR_FNV_INIT;
    for (u32 i = 0; i < n; i++) { u8 b[2] = { (u8)p[i], (u8)(p[i] >> 8) }; h = jr_hash(b, 2, h); }
    return h;
}

static JarFileInfo *add_jar(JarApp *a)
{
    if (a->jar_cnt == MAX_JARS) return 0;
    if (a->jar_cnt == a->jar_cap) {
        u32 nc = a->jar_cap ? a->jar_cap * 2u : 16u;
        JarFileInfo *n = (JarFileInfo *)jr_zalloc(nc * (u32)sizeof(JarFileInfo));
        if (!n) return 0;
        if (a->jars) { jr_mcpy(n, a->jars, a->jar_cnt * (u32)sizeof(JarFileInfo)); pal_free(a->jars); }
        a->jars = n; a->jar_cap = (u16)nc;
    }
    return &a->jars[a->jar_cnt];
}

static void scan_jar_dir(JarApp *a, const u16 *dir, u32 dlen)
{
    u16 pat[32];
    for (u32 i = 0; i < dlen; i++) pat[i] = dir[i];
    pat[dlen] = '*'; pat[dlen + 1] = '.'; pat[dlen + 2] = 'j'; pat[dlen + 3] = 'a'; pat[dlen + 4] = 'r'; pat[dlen + 5] = 0;

    SFS_FIND_DATA_T *fd = (SFS_FIND_DATA_T *)pal_alloc(sizeof(SFS_FIND_DATA_T));
    if (!fd) return;
    jr_mset(fd, 0, sizeof(SFS_FIND_DATA_T));
    SFS_HANDLE h = FN_SFS_FindFirstFile(pat, fd);
    if (h) {
        do {
            if ((fd->attr & SFS_ATTR_DIR) || fd->name[0] == '.') continue;        /* "._game.jar": 4 KB companion a Mac writes for every copied file */
            u32 nl = 0; while (nl < 250 && fd->name[nl]) nl++;
            if (nl < 5 || to_lo(fd->name[nl-3]) != 'j' || to_lo(fd->name[nl-2]) != 'a' || to_lo(fd->name[nl-1]) != 'r') continue;
            JarFileInfo *jf = (dlen + nl < 120) ? add_jar(a) : 0;   /* 120: room for ".<store>.rms" in the VM's 160 */
            u16 *p = jf ? (u16 *)pal_alloc((dlen + nl + 1u) * 2u) : 0;
            if (!p) { a->more = 1; continue; }
            jr_mset(jf, 0, sizeof(*jf));
            jr_mcpy(p, dir, dlen * 2u);
            jr_mcpy(p + dlen, fd->name, nl * 2u);
            p[dlen + nl] = 0;
            jf->path = p; jf->plen = (u16)(dlen + nl);
            u32 fl = nl < 39 ? nl : 39;
            jr_mcpy(jf->fname, fd->name, fl * 2u);
            jf->flen = (u16)fl;
            jf->size_bytes = fd->length;
            jf->hash = path_hash(p, dlen + nl);
            a->jar_cnt++;
        } while (FN_SFS_FindNextFile(h, fd) == 0);
        FN_SFS_FindClose(h);
    }
    pal_free(fd);
}

/* ---------------- play history and per-game settings ---------------- */
#define STATE_MAGIC1 0x3143524Au  /* "JRC1" */
#define STATE_MAGIC  0x3243524Au  /* "JRC2" */
static const u16 k_state_e[] = u"E:\\jrun_state.dat";
static const u16 k_state_d[] = u"D:\\jrun_state.dat";

static StateEnt *st_find(JarApp *a, u32 hash)
{
    for (u32 i = 0; i < a->st.cnt; i++) if (a->st.e[i].hash == hash) return &a->st.e[i];
    return 0;
}

static void state_load(JarApp *a)
{
    JarState *s = &a->st;
    PalFile f = pal_open_read(k_state_e);
    if (!f) f = pal_open_read(k_state_d);
    u32 n = 0;
    if (f) { n = pal_read(f, s, sizeof(*s)); pal_close(f); }
    if (n >= 12 && s->magic == STATE_MAGIC1 && s->cnt <= MAX_STATE) {      /* first version: 12-byte records, no names */
        const u8 *o = (const u8 *)s->e;
        for (u32 i = s->cnt; i-- > 0; ) {
            u32 v[3];
            jr_mcpy(v, o + i * 12u, 12);
            jr_mset(&s->e[i], 0, sizeof(StateEnt));
            s->e[i].hash = v[0]; s->e[i].seq = v[1]; s->e[i].view = (u8)v[2];
        }
        s->magic = STATE_MAGIC;
    } else if (n < 12 || s->magic != STATE_MAGIC || s->cnt > MAX_STATE || n < 12 + s->cnt * (u32)sizeof(StateEnt)) {
        jr_mset(s, 0, sizeof(*s)); s->magic = STATE_MAGIC;
    }
    for (u32 i = 0; i < s->cnt; i++) if (s->e[i].nlen > NAME_MAX_CH) s->e[i].nlen = 0;
    for (u16 k = 0; k < a->jar_cnt; k++) {
        StateEnt *e = st_find(a, a->jars[k].hash);
        if (e) { a->jars[k].seq = e->seq; a->jars[k].view = e->view < V_CNT ? e->view : V_AUTO; }
    }
}

static void state_write(JarApp *a)
{
    PalFile f = pal_open_write(k_state_e);
    if (!f) f = pal_open_write(k_state_d);
    if (f) { pal_write(f, &a->st, sizeof(a->st)); pal_close(f); }
}

/* record of an application, created when missing; never 0 */
static StateEnt *st_get(JarApp *a, const JarFileInfo *jf)
{
    JarState *s = &a->st;
    StateEnt *e = st_find(a, jf->hash);
    if (e) return e;
    if (s->cnt < MAX_STATE) e = &s->e[s->cnt++];
    else {                                                 /* full: drop the oldest, records with a name or pin last */
        e = &s->e[0];
        for (u32 k = 1; k < MAX_STATE; k++) {
            StateEnt *q = &s->e[k];
            int qk = q->nlen || q->pin, ek = e->nlen || e->pin;
            if (qk != ek ? qk < ek : q->seq < e->seq) e = q;
        }
    }
    jr_mset(e, 0, sizeof(*e));
    e->hash = jf->hash;
    return e;
}

static void state_save(JarApp *a, const JarFileInfo *jf)
{
    StateEnt *e = st_get(a, jf);
    e->seq = jf->seq; e->view = jf->view;
    state_write(a);
}

static void state_drop(JarApp *a, u32 hash)
{
    StateEnt *e = st_find(a, hash);
    if (!e) return;
    StateEnt *l = &a->st.e[--a->st.cnt];
    if (e != l) jr_mcpy(e, l, sizeof(*e));
    jr_mset(l, 0, sizeof(*l));
    state_write(a);
}

static int is_pinned(JarApp *a, const JarFileInfo *jf) { StateEnt *e = st_find(a, jf->hash); return e && e->pin; }

/* order[]: pinned applications, the last ones used, then everything as found on the card. Keeps game `keep` selected */
static void sort_jars(JarApp *a, int keep)
{
    u16 n = 0;
    for (u16 i = 0; i < a->jar_cnt; i++) if (is_pinned(a, &a->jars[i])) a->order[n++] = i;
    for (u32 r = 0; r < RECENT_CNT; r++) {
        int best = -1;
        for (u16 i = 0; i < a->jar_cnt; i++) {
            int used = !a->jars[i].seq;
            for (u16 k = 0; k < n; k++) if (a->order[k] == i) used = 1;
            if (!used && (best < 0 || a->jars[i].seq > a->jars[best].seq)) best = i;
        }
        if (best < 0) break;
        a->order[n++] = (u16)best;
    }
    u16 rec = n;
    for (u16 i = 0; i < a->jar_cnt; i++) {
        int used = 0;
        for (u16 k = 0; k < rec; k++) if (a->order[k] == i) used = 1;
        if (!used) a->order[n++] = i;
    }
    if (keep >= 0) for (u16 i = 0; i < n; i++) if (a->order[i] == keep) a->sel = i;
    if (a->sel >= a->jar_cnt) a->sel = a->jar_cnt ? (u16)(a->jar_cnt - 1) : 0;
    if (a->sel < a->top) a->top = a->sel;
    if (a->sel >= a->top + ROWS_VISIBLE) a->top = (u16)(a->sel - ROWS_VISIBLE + 1);
    if (a->top && a->top + ROWS_VISIBLE > a->jar_cnt) a->top = a->jar_cnt > ROWS_VISIBLE ? (u16)(a->jar_cnt - ROWS_VISIBLE) : 0;
}

static JarFileInfo *cur_jar(JarApp *a) { return a->sel < a->jar_cnt ? &a->jars[a->order[a->sel]] : 0; }

/* Save files of a game: "<jar path without .jar>.<store>.rms", store names never contain a dot (jvm_rms.c).
 * del = 0: count them; del = 1: delete them one by one (searching again after each). Returns 0 if a delete failed */
static int saves_walk(const JarFileInfo *jf, int del, u32 *cnt, u32 *bytes)
{
    u32 dlen = jf->plen, blen = jf->plen - 4u, ok = 1;
    while (dlen && jf->path[dlen - 1] != '\\') dlen--;
    *cnt = 0; *bytes = 0;
    u16 *pat = (u16 *)pal_alloc(400u * 2u);
    SFS_FIND_DATA_T *fd = (SFS_FIND_DATA_T *)pal_alloc(sizeof(SFS_FIND_DATA_T));
    for (int again = 1; again && pat && fd; ) {
        again = 0;
        jr_mcpy(pat, jf->path, dlen * 2u);
        static const u16 ext[] = u"*.rms";
        jr_mcpy(pat + dlen, ext, sizeof(ext));
        jr_mset(fd, 0, sizeof(SFS_FIND_DATA_T));
        SFS_HANDLE h = FN_SFS_FindFirstFile(pat, fd);
        if (!h) break;
        do {
            u32 nl = 0, pre = blen - dlen; while (nl < 250 && fd->name[nl]) nl++;
            if ((fd->attr & SFS_ATTR_DIR) || nl < pre + 5u || fd->name[pre] != '.') continue;
            int hit = to_lo(fd->name[nl-4]) == '.' && to_lo(fd->name[nl-3]) == 'r' && to_lo(fd->name[nl-2]) == 'm' && to_lo(fd->name[nl-1]) == 's';
            for (u32 i = 0; i < pre && hit; i++) if (to_lo(fd->name[i]) != to_lo(jf->path[dlen + i])) hit = 0;
            for (u32 i = pre + 1; i < nl - 4 && hit; i++) if (fd->name[i] == '.') hit = 0;
            if (!hit) continue;
            (*cnt)++; *bytes += fd->length;
            if (del) { jr_mcpy(pat + dlen, fd->name, (nl + 1u) * 2u); again = 1; break; }
        } while (FN_SFS_FindNextFile(h, fd) == 0);
        FN_SFS_FindClose(h);
        if (again && !pal_delete(pat)) { ok = 0; break; }
        if (*cnt > 64) break;
    }
    pal_free(pat); pal_free(fd);
    return (int)ok;
}

static u16 blend565(u16 fg, u16 bg, u8 al)
{
    if (al >= 250) return fg;
    if (al <= 5) return bg;
    u32 fr = (fg >> 11) & 31u, fgg = (fg >> 5) & 63u, fb = fg & 31u;
    u32 br = (bg >> 11) & 31u, bgg = (bg >> 5) & 63u, bb = bg & 31u;
    u32 a = al, ia = 255u - a;
    u32 r = (fr * a + br * ia + 127u) / 255u;
    u32 g = (fgg * a + bgg * ia + 127u) / 255u;
    u32 b = (fb * a + bb * ia + 127u) / 255u;
    return (u16)((r << 11) | (g << 5) | b);
}

static void blit_icon(JarApp *a, int bx, int by, int box, const JarFileInfo *jf, u16 bg_col)
{
    if (!a->fb || !jf->icon_pix || !jf->icon_w || !jf->icon_h) return;
    int ox = bx + (box - (int)jf->icon_w) / 2;
    int oy = by + (box - (int)jf->icon_h) / 2;
    for (u32 y = 0; y < jf->icon_h; y++) {
        int dy = oy + (int)y;
        if (dy < STATUS_H || dy >= LCD_H) continue;
        for (u32 x = 0; x < jf->icon_w; x++) {
            int dx = ox + (int)x;
            if (dx < 0 || dx >= LCD_W) continue;
            u32 idx = y * jf->icon_w + x;
            u8 al = jf->icon_alpha ? jf->icon_alpha[idx] : 255u;
            if (al <= 5) continue;
            u16 c = blend565(jf->icon_pix[idx], bg_col, al);
            if (a->bpp32) ((u32 *)a->fb)[(u32)dy * a->stride + (u32)dx] = px32(c);
            else ((u16 *)a->fb)[(u32)dy * a->stride + (u32)dx] = c;
        }
    }
}

static void free_icon(JarFileInfo *jf)
{
    pal_free(jf->icon_pix); pal_free(jf->icon_alpha);
    jf->icon_pix = 0; jf->icon_alpha = 0; jf->icon_w = jf->icon_h = 0; jf->meta_loaded = 0;
}

static void free_jar_icons(JarApp *a, const JarFileInfo *keep)
{
    for (u16 i = 0; i < a->jar_cnt; i++) if (&a->jars[i] != keep) free_icon(&a->jars[i]);
}

/* Manifest text: UTF-8, or Windows-1255 when it is not valid UTF-8 (older Hebrew games) */
static u32 dec_text(const char *src, u16 *out, u32 cap)
{
    const u8 *s = (const u8 *)src;
    u32 n = jr_strlen(src), k = 0;
    int utf = 1;
    for (u32 i = 0; i < n && utf; ) {
        u32 l = s[i] < 0x80 ? 1 : (s[i] & 0xE0) == 0xC0 ? 2 : (s[i] & 0xF0) == 0xE0 ? 3 : (s[i] & 0xF8) == 0xF0 ? 4 : 0;
        if (!l) utf = 0;
        else if (i + l > n) break;                         /* cut in the middle of a character by the buffer size */
        for (u32 q = 1; q < l && utf; q++) if ((s[i + q] & 0xC0) != 0x80) utf = 0;
        i += l;
    }
    for (u32 i = 0; i < n && k < cap; ) {
        u8 c = s[i];
        if (c < 0x80) { out[k++] = c >= 32 ? c : ' '; i++; }
        else if (!utf) { out[k++] = (c >= 0xE0 && c <= 0xFA) ? (u16)(0x5D0 + c - 0xE0) : c; i++; }
        else if ((c & 0xE0) == 0xC0) { if (i + 1 >= n) break; out[k++] = (u16)(((c & 0x1F) << 6) | (s[i + 1] & 0x3F)); i += 2; }
        else if ((c & 0xF0) == 0xE0) {
            if (i + 2 >= n) break;
            u16 v = (u16)(((c & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F));
            i += 3;
            if (v != 0xFEFF) out[k++] = v;
        } else { out[k++] = '?'; i += 4; }
    }
    return k;
}

static void load_jar_meta(JarFileInfo *jf)
{
    jf->meta_loaded = 1;
    JarArchive arc;
    if (!jar_open(jf->path, &arc)) return;
    if (!jf->tlen) jf->tlen = (u16)dec_text(arc.midlet_name, jf->title, 39);
    int idx = -1;
    if (arc.midlet_icon[0]) idx = jar_find(&arc, arc.midlet_icon, jr_strlen(arc.midlet_icon));
    if (idx < 0) {
        static const char *const fb_names[] = { "icon.png", "i.png", "Icon.png", "ICON.PNG", "res/icon.png" };
        for (u32 i = 0; i < 5 && idx < 0; i++) idx = jar_find(&arc, fb_names[i], jr_strlen(fb_names[i]));
    }
    if (idx >= 0 && arc.ent[idx].usize > 0 && arc.ent[idx].usize <= 65536u) {
        u32 plen = 0;
        u8 *png = jar_extract_idx(&arc, idx, &plen);
        if (png) {
            JImage im;
            if (png_decode(png, plen, &im) && im.pix && im.w && im.h) {
                /* Fit icon cleanly into 32x32 keeping aspect ratio */
                u32 dw = 32, dh = 32;
                if (im.w >= im.h) {
                    dw = 32;
                    dh = (im.h * 32u + im.w / 2u) / im.w;
                    if (!dh) dh = 1;
                } else {
                    dh = 32;
                    dw = (im.w * 32u + im.h / 2u) / im.h;
                    if (!dw) dw = 1;
                }
                u16 *dp = (u16 *)pal_alloc(dw * dh * 2u);
                u8  *da = im.alpha ? (u8 *)pal_alloc(dw * dh) : 0;
                if (dp) {
                    for (u32 y = 0; y < dh; y++) {
                        u32 sy = y * im.h / dh;
                        for (u32 x = 0; x < dw; x++) {
                            u32 sx = x * im.w / dw;
                            u32 si = sy * im.w + sx, di = y * dw + x;
                            dp[di] = im.pix[si];
                            if (da) da[di] = im.alpha[si];
                        }
                    }
                    jf->icon_pix = dp;
                    jf->icon_alpha = da;
                    jf->icon_w = (u16)dw;
                    jf->icon_h = (u16)dh;
                } else if (da) {
                    pal_free(da);
                }
            }
            pal_free(im.pix);
            pal_free(im.alpha);
            pal_free(png);
        }
    }
    jar_close(&arc);
}

void JarLabel_Fill(MMI_STRING_T *out)
{
    if (!out) return;
    out->wstr_ptr = (u16 *)W_TITLE;
    out->wstr_len = (u16)WN(W_TITLE);
    out->is_ucs2  = 1;
}

static const u16 *jar_label(JarApp *a, const JarFileInfo *jf, u32 *n)
{
    StateEnt *e = st_find(a, jf->hash);
    if (e && e->nlen) { *n = e->nlen; return e->name; }
    *n = jf->tlen ? jf->tlen : jf->flen;
    return jf->tlen ? jf->title : jf->fname;
}

UI_DEFINE_PILL(JarApp *, fill)

static void bar_top(JarApp *a, const u16 *w, u32 n)
{
    pill(a, UI_HDR_X, UI_HDR_Y, UI_HDR_W, UI_HDR_H, JR_BAR, 0);
    wtext(8, UI_HDR_Y, LCD_W - 16, UI_HDR_H, w, n, JR_INK_HI, 20, ALIGN_CENTER_VMID);
}

static void bar_bottom(JarApp *a, const u16 *l, u32 ln, const u16 *r, u32 rn)
{
    pill(a, UI_HDR_X, UI_SK_Y, UI_HDR_W, UI_SK_H, JR_BAR, 1);
    wtext(4, UI_SK_Y + 2, 110, UI_SK_H - 2, l, ln, JR_INK_HI, 18, ALIGN_LEFT_VMID);
    wtext(126, UI_SK_Y + 2, 110, UI_SK_H - 2, r, rn, JR_INK_HI, 18, ALIGN_RIGHT_VMID);
}

static u32 num16(u16 *d, u32 v)
{
    u16 t[10]; u32 n = 0, k = 0;
    do { t[n++] = (u16)('0' + v % 10u); v /= 10u; } while (v);
    while (n) d[k++] = t[--n];
    return k;
}

static u32 size_text(u16 *d, u32 bytes)
{
    u32 k = num16(d, (bytes + 1023u) / 1024u);
    d[k++] = ' '; d[k++] = 'K'; d[k++] = 'B';
    return k;
}

static void draw_icon(JarApp *a, int x, int y, const JarFileInfo *jf, u16 bg, int hi)
{
    if (jf->icon_pix) { blit_icon(a, x - 1, y - 2, 34, jf, bg); return; }
    fill(a, x, y, 32, 30, hi ? JR_BAR2 : JR_STRIP);
    atext(x, y, 32, 30, "JAR", hi ? JR_INK_HI : JR_SUB, 12, ALIGN_CENTER_VMID);
}

static void render_toast(JarApp *a)
{
    static const struct { const u16 *w; u16 n; u8 bad; } tt[] = {
        { W_T1, WN(W_T1), 0 }, { W_T2, WN(W_T2), 0 }, { W_T3, WN(W_T3), 0 }, { W_T4, WN(W_T4), 1 }, { W_T5, WN(W_T5), 0 }, { W_T6, WN(W_T6), 0 } };
    if (a->toast) {
        u32 i = a->toast - 1u;
        pill(a, 8, 257, LCD_W - 16, 25, tt[i].bad ? JR_ERR : JR_CARD_HI, 2);
        wtext(12, 257, LCD_W - 24, 25, tt[i].w, tt[i].n, JR_INK_HI, 14, ALIGN_CENTER_VMID);
    }
}

static void render_launcher(JarApp *a)
{
    fill(a, 0, STATUS_H, LCD_W, LCD_H - STATUS_H, JR_BG);
    bar_top(a, W_TITLE, WN(W_TITLE));
    if (a->jar_cnt) {                                      /* position counter: 3/12 */
        u16 b[16]; u32 k = num16(b, a->sel + 1u);
        b[k++] = '/'; k += num16(b + k, a->jar_cnt);
        if (a->more) b[k++] = '+';
        wtext(8, UI_HDR_Y, 60, UI_HDR_H, b, k, JR_INK_HI, 14, ALIGN_LEFT_VMID);
    }

    int ly = UI_LIST2_Y, rh = UI_ROW2_H;
    if (!a->jar_cnt) {
        wtext(10, 140, LCD_W - 20, 28, W_EMPTY, WN(W_EMPTY), JR_INK, 18, ALIGN_CENTER_VMID);
        wtext(10, 172, LCD_W - 20, 24, W_HINT, WN(W_HINT), JR_SUB, 13, ALIGN_CENTER_VMID);
    }
    int rx = a->jar_cnt > ROWS_VISIBLE ? 6 : 4;
    for (u16 i = 0; i < a->jar_cnt; i++)                   /* icons far from the view: give the memory back */
        if (i + 6 < a->top || i >= a->top + 12) free_icon(&a->jars[a->order[i]]);
    for (int r = 0; r < ROWS_VISIBLE && a->top + r < a->jar_cnt; r++) {
        u16 idx = (u16)(a->top + r);
        JarFileInfo *jf = &a->jars[a->order[idx]];
        if (!jf->meta_loaded) load_jar_meta(jf);
        int y = ly + r * rh, hi = (idx == a->sel);
        u16 row_bg = hi ? JR_CARD_HI : JR_BG;
        if (hi) pill(a, rx, y, 238 - rx, rh - 1, row_bg, 2);
        draw_icon(a, 200, y + 6, jf, row_bg, hi);
        u32 llen; const u16 *lbl = jar_label(a, jf, &llen);
        wtext(12, y + 1, 182, 24, lbl, llen, JR_INK, 18, ALIGN_RIGHT_VMID);
        u16 kb[16]; u32 k = size_text(kb, jf->size_bytes);
        int pin = is_pinned(a, jf), rec = 0;
        if (jf->seq && !pin) {                             /* one of the last RECENT_CNT used, among the unpinned */
            for (u16 q = 0; q < a->jar_cnt; q++) rec += a->jars[q].seq > jf->seq && !is_pinned(a, &a->jars[q]);
            rec = rec < RECENT_CNT;
        }
        if (pin || rec) {
            wtext(94, y + 24, 100, 17, pin ? W_PINNED : W_RECENT, pin ? WN(W_PINNED) : WN(W_RECENT), JR_ACCENT, 12, ALIGN_RIGHT_VMID);
            wtext(12, y + 24, 70, 17, kb, k, JR_SUB, 12, ALIGN_LEFT_VMID);
        } else wtext(12, y + 24, 182, 17, kb, k, JR_SUB, 12, ALIGN_RIGHT_VMID);
    }
    scrollbar(a, 0, a->top, ROWS_VISIBLE, a->jar_cnt, JR_SCROLL);
    if (a->more && !a->toast && a->sel + 1 == a->jar_cnt) {
        pill(a, 8, 257, LCD_W - 16, 25, JR_CARD_HI, 2);
        wtext(12, 257, LCD_W - 24, 25, W_MORE, WN(W_MORE), JR_INK_HI, 14, ALIGN_CENTER_VMID);
    }
    render_toast(a);
    if (a->jar_cnt) bar_bottom(a, W_OPTS, WN(W_OPTS), W_BACK, WN(W_BACK));
    else bar_bottom(a, 0, 0, W_BACK, WN(W_BACK));
}

static u32 view_text(u16 *b, u8 view)
{
    static const struct { const u16 *w; u32 n; } v[V_CNT] = { { W_V0, WN(W_V0) }, { W_V1, WN(W_V1) }, { W_V2, WN(W_V2) } };
    u32 k = WN(W_VIEW);
    jr_mcpy(b, W_VIEW, k * 2u);
    jr_mcpy(b + k, v[view].w, v[view].n * 2u);
    return k + v[view].n;
}

typedef struct { const u16 *w; u32 n; } WStr;

static void menu_rows_h(JarApp *a, int x, int y, int w, int rh, const WStr *it, int n)
{
    for (int i = 0; i < n; i++) {
        int hi = i == a->msel;
        if (hi) pill(a, x, y + i * rh, w, rh, JR_CARD_HI, 2);
        wtext(x + 8, y + i * rh, w - 11, rh, it[i].w, it[i].n, JR_INK, 19, ALIGN_RIGHT_VMID);
    }
}

static void menu_rows(JarApp *a, int x, int y, int w, const WStr *it, int n) { menu_rows_h(a, x, y, w, 40, it, n); }

static void render_opts(JarApp *a)
{
    JarFileInfo *jf = cur_jar(a);
    if (!jf) return;
    u32 n; const u16 *l = jar_label(a, jf, &n);
    u16 v[32]; u32 vn = view_text(v, jf->view);
    int pin = is_pinned(a, jf);
    const WStr it[O_CNT] = { { W_PLAY, WN(W_PLAY) }, { W_RENAME, WN(W_RENAME) }, { pin ? W_UNPIN : W_PIN, pin ? WN(W_UNPIN) : WN(W_PIN) },
                             { v, vn }, { W_INFO, WN(W_INFO) }, { W_DELSAVE, WN(W_DELSAVE) }, { W_DELGAME, WN(W_DELGAME) } };
    fill(a, 0, STATUS_H, LCD_W, LCD_H - STATUS_H, JR_BG);
    bar_top(a, l, n);
    menu_rows_h(a, 2, UI_LIST_Y, 236, UI_ROW_H, it, O_CNT);
    render_toast(a);
    bar_bottom(a, W_SELECT, WN(W_SELECT), W_BACK, WN(W_BACK));
}

static void render_rename(JarApp *a)
{
    static const char mn[4][4] = { "abc", "ABC", "123", "" };
    static const u16 heb[] = u"אבג";
    u16 b[NAME_MAX_CH + 1];
    JarFileInfo *jf = cur_jar(a);
    if (!jf) return;
    fill(a, 0, STATUS_H, LCD_W, LCD_H - STATUS_H, JR_BG);
    bar_top(a, W_RENAME, WN(W_RENAME));
    draw_icon(a, LCD_W / 2 - 16, 68, jf, JR_BG, 0);
    pill(a, 2, 111, 236, 40, JR_INPUT_B, 2);
    pill(a, 4, 113, 232, 36, JR_INPUT, 2);
    jr_mcpy(b, a->ed, a->ed_n * 2u);
    b[a->ed_n] = '|';
    /* long names: show the end, where the typing is */
    u32 from = a->ed_n > 22 ? a->ed_n - 22u : 0;
    int rtl = 0;
    for (u32 i = 0; i < a->ed_n; i++) if (b[i] >= 0x590 && b[i] < 0x700) rtl = 1;
    if (!a->ed_n) rtl = a->ed_mode == 3;
    wtext(16, 114, LCD_W - 32, 34, b + from, a->ed_n + 1u - from, JR_INK_HI, 17, rtl ? ALIGN_RIGHT_VMID : ALIGN_LEFT_VMID);
    wtext(8, 160, LCD_W - 16, 22, W_EDHELP, WN(W_EDHELP), JR_SUB, 14, ALIGN_CENTER_VMID);
    if (!a->ed_n) wtext(8, 184, LCD_W - 16, 22, W_EDEMPTY, WN(W_EDEMPTY), JR_SUB, 13, ALIGN_CENTER_VMID);
    bar_bottom(a, W_SAVE, WN(W_SAVE), W_BACK, WN(W_BACK));
    if (a->ed_mode == 3) wtext(8, UI_HDR_Y, 44, UI_HDR_H, heb, WN(heb), JR_INK_HI, 15, ALIGN_CENTER_VMID);
    else atext(8, UI_HDR_Y, 44, UI_HDR_H, mn[a->ed_mode], JR_INK_HI, 15, ALIGN_CENTER_VMID);
}

static void info_row(const JarApp *a, int y, const u16 *l, u32 ln, const u16 *v, u32 vn)
{
    if (!vn) { v = W_NONE; vn = WN(W_NONE); }
    wtext(150, y, 82, 24, l, ln, JR_SUB, 14, ALIGN_RIGHT_VMID);
    wtext(8, y, 150, 24, v, vn, JR_INK, 15, ALIGN_LEFT_VMID);
}

static void render_info(JarApp *a)
{
    JarFileInfo *jf = cur_jar(a);
    if (!jf) return;
    u32 n; const u16 *l = jar_label(a, jf, &n);
    u16 b[40]; u32 k;
    fill(a, 0, STATUS_H, LCD_W, LCD_H - STATUS_H, JR_BG);
    bar_top(a, W_INFO, WN(W_INFO));
    draw_icon(a, LCD_W / 2 - 16, 66, jf, JR_BG, 0);
    wtext(8, 98, LCD_W - 16, 26, l, n, JR_INK_HI, 17, ALIGN_CENTER_VMID);
    int y = 132;
    info_row(a, y, W_IVENDOR, WN(W_IVENDOR), a->info.vendor, a->info.vlen);
    info_row(a, y + 28, W_IVER, WN(W_IVER), a->info.version, a->info.rlen);
    k = size_text(b, jf->size_bytes); info_row(a, y + 56, W_ISIZE, WN(W_ISIZE), b, k);
    info_row(a, y + 84, W_IFILE, WN(W_IFILE), jf->fname, jf->flen);
    k = a->info.saves ? size_text(b, a->info.save_bytes) : 0; info_row(a, y + 112, W_ISAVES, WN(W_ISAVES), b, k);
    bar_bottom(a, 0, 0, W_BACK, WN(W_BACK));
}

static void render_confirm(JarApp *a)
{
    JarFileInfo *jf = cur_jar(a);
    if (!jf) return;
    u32 n; const u16 *l = jar_label(a, jf, &n);
    const WStr it[2] = { { W_NO, WN(W_NO) }, { W_YES, WN(W_YES) } };
    fill(a, 0, STATUS_H, LCD_W, LCD_H - STATUS_H, JR_BG);
    bar_top(a, l, n);
    if (a->confirm == CF_GAME) wtext(6, 80, LCD_W - 12, 28, W_ASKGAME, WN(W_ASKGAME), JR_INK_HI, 16, ALIGN_CENTER_VMID);
    else wtext(6, 80, LCD_W - 12, 28, W_ASKSAVE, WN(W_ASKSAVE), JR_INK_HI, 16, ALIGN_CENTER_VMID);
    wtext(6, 110, LCD_W - 12, 24, W_NOUNDO, WN(W_NOUNDO), JR_SUB, 14, ALIGN_CENTER_VMID);
    menu_rows(a, 2, 160, 236, it, 2);
    bar_bottom(a, W_SELECT, WN(W_SELECT), W_BACK, WN(W_BACK));
}

static void render_error(JarApp *a)
{
    static const WStr why[4] = { { W_E1, WN(W_E1) }, { W_E2, WN(W_E2) }, { W_E3, WN(W_E3) }, { W_E4, WN(W_E4) } };
    JarFileInfo *jf = cur_jar(a);
    u32 n = 0, i = (a->err.code >= JE_CORRUPT && a->err.code <= JE_CRASH) ? a->err.code - 1u : 3u;
    const u16 *l = jf ? jar_label(a, jf, &n) : 0;
    fill(a, 0, STATUS_H, LCD_W, LCD_H - STATUS_H, JR_BG);
    bar_top(a, l, n);
    pill(a, 2, 90, 236, 34, JR_ERR, 2);
    wtext(6, 90, LCD_W - 12, 34, W_FAIL, WN(W_FAIL), JR_INK_HI, 16, ALIGN_CENTER_VMID);
    wtext(6, 140, LCD_W - 12, 28, why[i].w, why[i].n, JR_INK, 16, ALIGN_CENTER_VMID);
    const char *w = a->err.what;                           /* missing API: only the end of the name is telling */
    u32 len = jr_strlen(w);
    if (len > 30) {
        w += len - 30;
        while (*w && *w != '/') w++;                       /* start at a whole package name */
        if (*w) w++; else w = a->err.what + len - 30;
    }
    if (len) atext(6, 172, LCD_W - 12, 22, w, JR_SUB, 13, ALIGN_CENTER_VMID);
    bar_bottom(a, W_OKAY, WN(W_OKAY), W_BACK, WN(W_BACK));
}

static void render_loading(JarApp *a)
{
    JarFileInfo *jf = cur_jar(a);
    if (!jf) return;
    u32 n; const u16 *l = jar_label(a, jf, &n);
    fill(a, 0, 0, LCD_W, LCD_H, JR_BG);
    fill(a, LCD_W / 2 - 26, 92, 52, 50, JR_CARD);
    draw_icon(a, LCD_W / 2 - 16, 102, jf, JR_CARD, 0);
    wtext(8, 152, LCD_W - 16, 28, l, n, JR_INK_HI, 18, ALIGN_CENTER_VMID);
    wtext(8, 182, LCD_W - 16, 24, W_LOAD, WN(W_LOAD), JR_SUB, 14, ALIGN_CENTER_VMID);
    fill(a, 60, 216, 120, 4, JR_STRIP);                    /* moving bar: the game is alive */
    fill(a, 60 + (int)((a->ticks / 4u * 10u) % 90u), 216, 30, 4, JR_ACCENT);
    wtext(8, 290, LCD_W - 16, 22, W_EXITHINT, WN(W_EXITHINT), JR_SUB, 12, ALIGN_CENTER_VMID);
}

static void render_game(JarApp *a)
{
    Jvm *vm = a->vm;
    if (scr_is_screen(vm)) { scr_render(vm); return; }
    u32 vw = vm->view_w, vh = vm->view_h;
    JarFileInfo *jf = cur_jar(a);
    u8 view = jf ? jf->view : V_AUTO;
    if (!vw) blit_screen(a, vm->screen.pix);
    else if (view == V_ORIG) blit_scaled(a, vm->screen.pix, vw, vh, vw, vh);
    else if (view == V_FULL) blit_scaled(a, vm->screen.pix, vw, vh, LCD_W, LCD_H);
    else {
        u32 dw = LCD_W, dh = vh * LCD_W / vw;
        if (dh > LCD_H) { dh = LCD_H; dw = vw * LCD_H / vh; }
        blit_scaled(a, vm->screen.pix, vw, vh, dw, dh);
    }
    if (scr_visible(vm)) scr_render(vm);                   /* softkey labels / command menu over the canvas */
}

static void render_pause(JarApp *a)
{
    JarFileInfo *jf = cur_jar(a);
    u16 v[32]; u32 vn = view_text(v, jf ? jf->view : V_AUTO);
    const WStr it[4] = { { W_RESUME, WN(W_RESUME) }, { v, vn }, { W_RESTART, WN(W_RESTART) }, { W_EXIT, WN(W_EXIT) } };
    if (a->frames) render_game(a); else render_loading(a);
    pill(a, 16, 66, 208, 204, JR_POP, 2);
    wtext(24, 70, 192, 32, W_PAUSED, WN(W_PAUSED), JR_INK_HI, 17, ALIGN_CENTER_VMID);
    menu_rows(a, 20, 104, 200, it, 4);
}

static void render(JarApp *a)
{
    if (!a->win || !FN_MMK_IsFocusWin(a->win) || !get_fb(a)) return;
    GUI_RECT_T inv = { 0, STATUS_H, LCD_W - 1, LCD_H - 1 };
    int full = a->mode == M_RUN || a->mode == M_LOAD || a->mode == M_PAUSE;
    if (a->was_full && !full) { fill(a, 0, 0, LCD_W, STATUS_H, 0); inv.top = 0; }   /* wipe the game from under the status bar */
    a->was_full = (u8)full;
    if (a->mode == M_LIST) render_launcher(a);
    else if (a->mode == M_OPTS) render_opts(a);
    else if (a->mode == M_INFO) render_info(a);
    else if (a->mode == M_RENAME) render_rename(a);
    else if (a->mode == M_CONFIRM) render_confirm(a);
    else if (a->mode == M_ERROR) render_error(a);
    else {
        inv.top = 0;
        if (a->mode == M_PAUSE) render_pause(a);
        else if (a->mode == M_LOAD || !a->frames) render_loading(a);
        else render_game(a);
    }
    FN_GUILCD_InvalidateRect(LCD_DEV_MAIN, inv);
}

/* ---- drawing calls of the VM's high-level UI (jvm_screen.c) ---- */
void ui_fill(void *ctx, s32 x, s32 y, s32 w, s32 h, u16 col) { fill((JarApp *)ctx, x, y, w, h, col); }
void ui_text(void *ctx, s32 x, s32 y, s32 w, s32 h, const u16 *s, u32 n, u16 col, u32 font, u32 align)
{
    rawtext((const JarApp *)ctx, x, y, w, h, s, n, col, font, align);
}
void ui_image(void *ctx, s32 x, s32 y, s32 maxw, s32 maxh, const void *jimage)
{
    JarApp *a = (JarApp *)ctx;
    const JImage *im = (const JImage *)jimage;
    s32 w = im->w, h = im->h;
    if (!a->fb || !im->pix || w <= 0 || h <= 0) return;
    if (w > maxw) { h = h * maxw / w; w = maxw; }          /* shrink to fit */
    if (h > maxh) { w = w * maxh / h; h = maxh; }
    for (s32 dy = 0; dy < h; dy++) {
        s32 yy = y + dy;
        if (yy < 0 || yy >= LCD_H) continue;
        u32 row = (u32)(dy * im->h / h) * im->w;
        for (s32 dx = 0; dx < w; dx++) {
            s32 xx = x + dx;
            if (xx < 0 || xx >= LCD_W) continue;
            u32 i = row + (u32)(dx * im->w / w), at = (u32)yy * a->stride + (u32)xx;
            u8 al = im->alpha ? im->alpha[i] : 255u;
            if (al <= 5) continue;
            if (a->bpp32) {
                u32 *p = (u32 *)a->fb + at, o = *p;
                *p = px32(blend565(im->pix[i], (u16)(((o >> 8) & 0xF800u) | ((o >> 5) & 0x07E0u) | ((o >> 3) & 0x1Fu)), al));
            } else { u16 *p = (u16 *)a->fb + at; *p = blend565(im->pix[i], *p, al); }
        }
    }
}

/* One-shot timer re-armed after every tick: no timer messages pile up in front of key messages, and a
 * sleeping game thread is woken close to its own wake time (Diamond Rush: sleep(50 - frame time)). */
static void arm_timer(JarApp *a, u32 ms)
{
    if (ms < JR_TICK_MIN_MS) ms = JR_TICK_MIN_MS;
    if (ms > JR_TICK_MS) ms = JR_TICK_MS;
    a->timer_id = FN_MMK_CreateWinTimer(a->win, ms, 0, 0, 0);
}

static void repaint(JarApp *a) { FN_MMK_PostMsg(a->win, MSG_FULL_PAINT, 0, 0); }

static void stop_game(JarApp *a)
{
    if (a->timer_id) { FN_MMK_StopTimer(a->timer_id); a->timer_id = 0; }
    if (a->vm) { jvm_destroy(a->vm); a->vm = 0; }
    if (a->mode == M_RUN || a->mode == M_PAUSE || a->mode == M_LOAD) FN_MMIDEFAULT_AllowTurnOffBackLight(1);
    a->mode = M_LIST;
}

static void to_list(JarApp *a)
{
    int keep = a->sel < a->jar_cnt ? a->order[a->sel] : -1;
    stop_game(a);
    sort_jars(a, keep);
    repaint(a);
}

/* Show the loading screen first; the timer then creates the VM (create_game), which may block for a while */
static void start_game(JarApp *a)
{
    JarFileInfo *jf = cur_jar(a);
    if (!jf) return;
    a->toast = TOAST_NONE;
    a->ticks = 0; a->frames = 0;
    jr_mset(a->hk, 0, sizeof(a->hk));
    jr_mset(&a->err, 0, sizeof(a->err));
    free_jar_icons(a, jf);                                 /* the game needs the memory */
    if (!jf->meta_loaded) load_jar_meta(jf);
    jf->seq = ++a->st.seq;
    state_save(a, jf);
    a->mode = M_LOAD;
    FN_MMIDEFAULT_AllowTurnOffBackLight(0);
    render(a);
    arm_timer(a, JR_TICK_MS);
}

static void fail_game(JarApp *a)
{
    to_list(a);
    a->mode = M_ERROR;
}

static void create_game(JarApp *a)
{
    a->vm = jvm_create(cur_jar(a)->path, a, &a->err);
    if (!a->vm) { fail_game(a); return; }
    a->mode = M_RUN;
    a->last_ms = FN_SCI_GetTickCount();
    if (FN_MMK_IsFocusWin(a->win)) arm_timer(a, JR_TICK_MIN_MS);
    else jvm_focus(a->vm, 0);                              /* covered meanwhile: GET_FOCUS resumes */
}

static s32 java_key(u32 k)
{
    switch (k) {
        case KEY_UP: return -1;
        case KEY_DOWN: return -2;
        case KEY_LEFT: return -3;
        case KEY_RIGHT: return -4;
        case KEY_WEB: return -5;               /* Center square key (0x1B) -> FIRE */
        case KEY_OK: case KEY_LSK: return -6;  /* Left softkey (0x16) / Green (0x05) -> LSK */
        case KEY_RSK: return -7;               /* Right softkey (0x17) -> RSK */
        case KEY_STAR: return '*';
        case KEY_HASH: return '#';
        default: break;
    }
    if (k >= KEY_0 && k <= KEY_9) return (s32)('0' + (k - KEY_0));
    return 0;
}

static void release_keys(JarApp *a)
{
    for (u32 i = 0; i < 8; i++)
        if (a->hk[i]) { s32 jk = java_key(a->hk[i]); if (jk && a->vm) jvm_key(a->vm, jk, 0); a->hk[i] = 0; }
}

static void suspend_game(JarApp *a)
{
    release_keys(a);
    if (a->timer_id) { FN_MMK_StopTimer(a->timer_id); a->timer_id = 0; }
    jvm_tick(a->vm, 0, 20000u);                            /* deliver the releases */
    jvm_focus(a->vm, 0);
}

static void resume_game(JarApp *a)
{
    a->mode = M_RUN;
    jvm_focus(a->vm, 1);
    a->last_ms = FN_SCI_GetTickCount();
    if (!a->timer_id) arm_timer(a, JR_TICK_MIN_MS);
}

static void open_pause(JarApp *a)
{
    suspend_game(a);
    a->mode = M_PAUSE; a->msel = 0;
    FN_MMIDEFAULT_AllowTurnOffBackLight(1);
    repaint(a);
}

static void open_info(JarApp *a)
{
    JarFileInfo *jf = cur_jar(a);
    JarArchive *arc = (JarArchive *)pal_alloc(sizeof(JarArchive));
    jr_mset(&a->info, 0, sizeof(a->info));
    if (arc && jar_open(jf->path, arc)) {
        a->info.vlen = (u16)dec_text(arc->midlet_vendor, a->info.vendor, 40);
        a->info.rlen = (u16)dec_text(arc->midlet_version, a->info.version, 16);
        jar_close(arc);
    }
    pal_free(arc);
    saves_walk(jf, 0, &a->info.saves, &a->info.save_bytes);
    a->mode = M_INFO;
}

static void cycle_view(JarApp *a)
{
    JarFileInfo *jf = cur_jar(a);
    jf->view = (u8)((jf->view + 1) % V_CNT);
    state_save(a, jf);
}

static void do_delete(JarApp *a)
{
    JarFileInfo *jf = cur_jar(a);
    u32 n, b;
    int ok = saves_walk(jf, 1, &n, &b);
    a->mode = M_OPTS;
    if (a->confirm == CF_SAVES) { a->toast = ok ? TOAST_SAVEDEL : TOAST_DELFAIL; a->msel = O_DELSAVE; return; }
    if (!pal_delete(jf->path)) { a->toast = TOAST_DELFAIL; a->msel = O_DELAPP; return; }
    u16 at = a->order[a->sel];
    state_drop(a, jf->hash);                               /* name, pin and history go with it */
    free_icon(jf); pal_free(jf->path);
    for (u16 i = at; i + 1 < a->jar_cnt; i++) jr_mcpy(&a->jars[i], &a->jars[i + 1], sizeof(JarFileInfo));
    a->jar_cnt--;
    a->mode = M_LIST; a->toast = TOAST_GAMEDEL;
    sort_jars(a, -1);
}

static void open_rename(JarApp *a)
{
    u32 n; const u16 *l = jar_label(a, cur_jar(a), &n);
    if (n > NAME_MAX_CH) n = NAME_MAX_CH;
    jr_mcpy(a->ed, l, n * 2u);
    a->ed_n = (u8)n; a->ed_mode = 3; a->ed_key = 0;
    a->mode = M_RENAME;
}

static void save_name(JarApp *a)
{
    JarFileInfo *jf = cur_jar(a);
    u32 n = a->ed_n, i = 0;
    while (n && a->ed[n - 1] == ' ') n--;
    while (i < n && a->ed[i] == ' ') i++;
    StateEnt *e = st_get(a, jf);
    e->seq = jf->seq; e->view = jf->view;
    e->nlen = (u8)(n - i);
    jr_mcpy(e->name, a->ed + i, (n - i) * 2u);
    state_write(a);
    a->mode = M_OPTS; a->msel = O_RENAME;
    a->toast = e->nlen ? TOAST_RENAMED : TOAST_NAMEBACK;
}

/* rename editor: digits = multi-tap letters, * = delete (held: keeps deleting), # = next alphabet */
static void rename_key(JarApp *a, u32 k, int repeat)
{
    if (k == KEY_STAR) { if (a->ed_n) a->ed_n--; a->ed_key = 0; }
    else if (repeat) return;
    else if (k == KEY_HASH) { a->ed_mode = (u8)((a->ed_mode + 1) & 3); a->ed_key = 0; }
    else if (k == KEY_RSK) { a->mode = M_OPTS; a->msel = O_RENAME; }
    else if (k == KEY_OK || k == KEY_WEB || k == KEY_LSK) save_name(a);
    else {
        s32 d = java_key(k) - '0';
        u32 now = FN_SCI_GetTickCount(), cnt;
        if (d < 0 || d > 9) return;
        if (a->ed_key == k && a->ed_mode != 2 && a->ed_n && now - a->ed_time < 900u) { a->ed_n--; a->ed_idx++; }
        else a->ed_idx = 0;
        if (a->ed_n < NAME_MAX_CH) { a->ed[a->ed_n++] = scr_key_char((u32)d, a->ed_mode, a->ed_idx, &cnt); a->ed_key = (u8)k; }
        a->ed_time = now;
    }
    repaint(a);
}

/* keys of every screen except the running game; ok = select, back = right softkey */
static void menu_key(JarApp *a, u32 k, int repeat)
{
    if (a->mode == M_RENAME) { a->toast = TOAST_NONE; rename_key(a, k, repeat); return; }
    int ok = !repeat && (k == KEY_OK || k == KEY_WEB || k == KEY_LSK), back = !repeat && k == KEY_RSK;
    int dir = k == KEY_UP ? -1 : k == KEY_DOWN ? 1 : 0, cnt = 0;
    if (!ok && !back && !dir) return;
    if (a->mode != M_PAUSE) a->toast = TOAST_NONE;
    switch (a->mode) {
        case M_LIST:
            if (dir && a->jar_cnt) {
                a->sel = (u16)((a->sel + dir + a->jar_cnt) % a->jar_cnt);
                if (a->sel < a->top) a->top = a->sel;
                if (a->sel >= a->top + ROWS_VISIBLE) a->top = (u16)(a->sel - ROWS_VISIBLE + 1);
            } else if (ok && a->jar_cnt) {
                if (k == KEY_OK) { a->mode = M_OPTS; a->msel = 0; }
                else { start_game(a); return; }
            } else if (back) { FN_MMK_CloseWin(a->win); return; }
            break;
        case M_OPTS:
            cnt = O_CNT;
            if (back) a->mode = M_LIST;
            else if (ok) switch (a->msel) {
                case O_PLAY: start_game(a); return;
                case O_RENAME: open_rename(a); break;
                case O_PIN: {
                    StateEnt *e = st_get(a, cur_jar(a));
                    e->pin = !e->pin; e->seq = cur_jar(a)->seq; e->view = cur_jar(a)->view;
                    state_write(a);
                    sort_jars(a, a->order[a->sel]);
                    break;
                }
                case O_VIEW: cycle_view(a); break;
                case O_INFO: open_info(a); break;
                case O_DELSAVE: {
                    u32 n, b;
                    saves_walk(cur_jar(a), 0, &n, &b);
                    if (!n) a->toast = TOAST_NOSAVE;
                    else { a->confirm = CF_SAVES; a->mode = M_CONFIRM; a->msel = 0; }
                    break;
                }
                default: a->confirm = CF_GAME; a->mode = M_CONFIRM; a->msel = 0; break;
            }
            break;
        case M_CONFIRM:
            cnt = 2;
            if (ok && a->msel == 1) do_delete(a);
            else if (ok || back) { a->mode = M_OPTS; a->msel = a->confirm == CF_GAME ? O_DELAPP : O_DELSAVE; }
            break;
        case M_INFO:
            if (ok || back) { a->mode = M_OPTS; a->msel = O_INFO; }
            break;
        case M_ERROR:
            if (ok || back) a->mode = M_LIST;
            break;
        case M_PAUSE:
            cnt = 4;
            if (back || (ok && a->msel == 0)) { FN_MMIDEFAULT_AllowTurnOffBackLight(0); resume_game(a); }
            else if (ok && a->msel == 1) cycle_view(a);
            else if (ok && a->msel == 2) { stop_game(a); start_game(a); return; }
            else if (ok) { to_list(a); return; }
            break;
        default: break;
    }
    if (dir && cnt) a->msel = (u8)((a->msel + dir + cnt) % cnt);
    repaint(a);
}

static uint32_t jar_proc(uint32_t win, uint32_t msg, uint32_t param)
{
    (void)param;
    JarApp *a = (JarApp *)FN_MMK_GetWinAddData(win);
    if (!a || a->magic != JAR_MAGIC) return 0;

    if (msg == MSG_OPEN_WINDOW) {
        a->win = win;
        FN_GUIWIN_SetStbState(win);
        FN_GUIWIN_SetSoftkeyDisplay(win, 2, 1);
        FN_GUIWIN_SetTitleDisplay(win, 1);
        return 1;
    }
    if (msg == MSG_TIMER) {
        a->timer_id = 0;                                     /* one-shot: already freed by the OS */
        if (a->mode == M_LOAD) { create_game(a); return 1; }
        if (a->mode == M_RUN && a->vm) {
            a->ticks++;
            u32 now = FN_SCI_GetTickCount(), dt = now - a->last_ms;
            a->last_ms = now;
            if (dt > 1000u) dt = JR_TICK_MS;               /* clock oddity / back from a pause */
            else if (dt > 100u) dt = 100u;                  /* very slow tick: slow down instead of jumping */
            for (u32 i = 0; i < 8; i++)                     /* lost release: free the key after 3 s of silence */
                if (a->hk[i] && now - a->ht[i] > 3000u) {
                    s32 jk = java_key(a->hk[i]);
                    if (jk) jvm_key(a->vm, jk, 0);
                    a->hk[i] = 0;
                }
            jvm_tick(a->vm, dt, JR_TICK_STEPS);
            if (!a->vm->running || a->vm->fatal) {
                if (a->vm->fatal) { jvm_error(a->vm, &a->err); fail_game(a); }
                else to_list(a);
            } else if (a->vm->screen_dirty) {
                a->vm->screen_dirty = 0;
                a->frames++;
                jvm_view_update(a->vm);
                render(a);
            } else if (!a->frames && (a->ticks & 7u) == 1u) {
                render(a);                       /* keep the loading bar moving */
            }
            if (a->mode == M_RUN && a->vm) {
                u32 w = jvm_next_wake(a->vm);
                u32 el = FN_SCI_GetTickCount() - now;    /* time this tick took */
                arm_timer(a, w > el ? w - el : 0);
            }
        }
        return 1;
    }
    if (msg == MSG_FULL_PAINT) { render(a); return 1; }
    if (msg == MSG_GET_FOCUS) {
        if (a->mode == M_RUN && a->vm) resume_game(a);     /* showNotify + repaint, restart the clock */
        repaint(a);
        return 1;
    }
    if (msg == MSG_LOSE_FOCUS) {                           /* call, alarm, popup: pause the game */
        if (a->mode == M_RUN && a->vm) suspend_game(a);
        return 1;
    }
    if (msg == MSG_CLOSE_WINDOW) {
        stop_game(a);
        free_jar_icons(a, 0);
        for (u16 i = 0; i < a->jar_cnt; i++) pal_free(a->jars[i].path);
        pal_free(a->jars);
        a->magic = 0;
        pal_free(a);
        return 1;
    }
    /* Mocor RTOS key messages:
     *   0xFA00 = MSG_KEYDOWN (pressed)
     *   0xFB00 = MSG_KEYLONG (long press)
     *   0xFC00 = MSG_KEYUP (released)
     *   0xFD00 = MSG_KEYPRESSUP (released after long press)
     *   0xFE00 = MSG_KEYREPEAT (key still held) */
    u32 kind = msg & 0xFF00u;
    if (kind >= 0xFA00u && kind <= 0xFE00u && a->mode == M_RUN && a->vm) {
        u32 k = msg & 0xFFu;
        if (k == KEY_RED) return 0; /* always hand KEY_RED to the OS */
        if (k == KEY_HASH && kind == 0xFB00u) { open_pause(a); return 1; }   /* long #: game menu, works even if the game hangs */
        s32 jk = java_key(k);
        if (!jk) return 1;
        u32 now = FN_SCI_GetTickCount(), i, f = 8;
        for (i = 0; i < 8 && a->hk[i] != k; i++) if (!a->hk[i] && f == 8) f = i;
        int down = (kind == 0xFA00u || kind == 0xFB00u || kind == 0xFE00u);
        if (down) {
            if (i == 8) {                                   /* not held yet: deliver the press */
                if (f == 8) return 1;
                a->hk[f] = (u8)k; a->ht[f] = now;
                jvm_key(a->vm, jk, 1);
            } else {
                a->ht[i] = now;                             /* still held: keep it alive */
                if (kind == 0xFE00u && (jk == -1 || jk == -2) && (scr_is_screen(a->vm) || a->vm->cmd_menu))
                    jvm_key(a->vm, jk, 1);                  /* lists, forms and menus scroll while held */
            }
        } else if (i < 8) {
            a->hk[i] = 0;
            jvm_key(a->vm, jk, 0);
        }
        return 1;
    }
    if (kind >= 0xFA00u && kind <= 0xFE00u) {
        u32 k = msg & 0xFFu;
        if (k == KEY_RED) return 0; /* always hand KEY_RED to the OS */
        if (kind == 0xFA00u) menu_key(a, k, 0);
        else if (kind == 0xFE00u) menu_key(a, k, 1);       /* held: only moves the selection */
        return 1;
    }
    return 0;
}

void JarRunner_Open(void)
{
    static const MMI_WIN_TAB_ITEM_T tab[3] = {
#ifdef JR_SIM
        { 0xF001u, 0 },
#else
        { 0xF001u, (uint32_t)jar_proc },
#endif
        { 0xF002u, WIN_ID_JAR },
        { 0xF030u, 0 }
    };
    static const u16 d_games[] = { 'E',':','\\','G','a','m','e','s','\\', 0 };
    static const u16 d_root[]  = { 'E',':','\\', 0 };
    static const u16 d_d[]     = { 'D',':','\\', 0 };

    JarApp *a = (JarApp *)jr_zalloc(sizeof(JarApp));
    if (!a) return;
    a->magic = JAR_MAGIC;
    scan_jar_dir(a, d_games, 9);
    scan_jar_dir(a, d_root, 3);
    scan_jar_dir(a, d_d, 3);
    state_load(a);
    sort_jars(a, -1);
    if (!FN_MMK_CreateWin(tab, a)) {
        for (u16 i = 0; i < a->jar_cnt; i++) pal_free(a->jars[i].path);
        pal_free(a->jars);
        a->magic = 0;
        pal_free(a);
    }
}
