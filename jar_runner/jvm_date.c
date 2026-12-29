/* java.util.Calendar / Date / TimeZone. The default zone is Israel (GMT+2, summer time from the Friday before the last
 * Sunday of March 02:00 to the last Sunday of October 02:00); the phone's clock is taken as local time there.
 * Other zones: "GMT", "GMT+h[:mm]"; unknown names give GMT, as in Java. */
#include "jvm.h"

#define NAT(n) u32 n(Jvm *vm, JThread *t, s32 *a)
#pragma GCC diagnostic ignored "-Wunused-parameter"

enum { F_Y, F_MO, F_D, F_H, F_MI, F_S, F_MS, F_TZ, F_CNT };      /* hidden slots of a Calendar: raw (lenient) field values + zone */
#define TZ_ISRAEL 0x7FFFFFFF                               /* zone: this, or a fixed offset in ms */
#define DAY_MS 86400000LL

static s32 *cal(Jvm *vm, jref r)
{
    JObject *o = obj_get(vm, r);
    return (o && o->kind == K_INST && o->len >= F_CNT) ? (s32 *)ODATA(o) : 0;
}

static s64 *date(Jvm *vm, jref r)
{
    JObject *o = obj_get(vm, r);
    return (o && o->kind == K_RAND) ? (s64 *)ODATA(o) : 0;
}

static s32 fdiv(s32 x, s32 d) { s32 q = x / d; return (x % d < 0) ? q - 1 : q; }

/* days since 1970-01-01 of a proleptic Gregorian date; m = 0..11 */
s32 jr_days(s32 y, s32 m, s32 d)
{
    y += fdiv(m, 12); m -= fdiv(m, 12) * 12;
    s32 mm = m + 1;
    if (mm <= 2) y--;
    s32 era = fdiv(y, 400), yoe = y - era * 400;
    s32 doy = (153 * (mm + (mm > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static s64 wall_ms(const s32 *f)                          /* fields as if they were GMT */
{
    return (s64)jr_days(f[F_Y], f[F_MO], f[F_D]) * DAY_MS + (s64)f[F_H] * 3600000LL + (s64)f[F_MI] * 60000LL
         + (s64)f[F_S] * 1000LL + f[F_MS];
}

static void wall_split(s64 ms, s32 *f)
{
    s64 dd = ms / DAY_MS;
    s32 rest = (s32)(ms - dd * DAY_MS);
    if (rest < 0) { rest += (s32)DAY_MS; dd--; }
    s32 z = (s32)dd + 719468, era = fdiv(z, 146097), doe = z - era * 146097;
    s32 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    s32 doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    f[F_D] = doy - (153 * mp + 2) / 5 + 1;
    f[F_MO] = mp < 10 ? mp + 2 : mp - 10;
    f[F_Y] = yoe + era * 400 + (f[F_MO] <= 1);
    f[F_H] = rest / 3600000; f[F_MI] = rest / 60000 % 60; f[F_S] = rest / 1000 % 60; f[F_MS] = rest % 1000;
}

/* summer time in Israel at a wall-clock moment given in standard time (GMT+2) */
static int il_summer(s64 std)
{
    s32 f[F_CNT];
    wall_split(std, f);
    if (f[F_MO] < 2 || f[F_MO] > 9) return 0;
    s32 m31 = jr_days(f[F_Y], 2, 31), o31 = jr_days(f[F_Y], 9, 31);
    m31 -= (m31 + 4) % 7 + 2;                              /* last Sunday of March, minus two days: Friday */
    o31 -= (o31 + 4) % 7;
    return std >= m31 * DAY_MS + 7200000 && std < o31 * DAY_MS + 3600000;     /* ends 02:00 summer = 01:00 standard */
}
static s32 tz_off(s32 tz, s64 utc)
{
    if (tz != TZ_ISRAEL) return tz;
    return il_summer(utc + 7200000) ? 10800000 : 7200000;
}
static s64 wall_to_utc(s32 tz, s64 w)
{
    if (tz != TZ_ISRAEL) return w - tz;
    return w - (il_summer(w - 3600000) ? 10800000 : 7200000);
}
static s64 cal_ms(const s32 *f) { return wall_to_utc(f[F_TZ], wall_ms(f)); }
static void cal_split(s64 utc, s32 *f) { wall_split(utc + tz_off(f[F_TZ], utc), f); }

static s32 cal_get(const s32 *raw, s32 field)
{
    s32 f[F_CNT];
    s64 ms = cal_ms(raw);
    f[F_TZ] = raw[F_TZ];
    cal_split(ms, f);
    s32 days = jr_days(f[F_Y], f[F_MO], f[F_D]), yday = days - jr_days(f[F_Y], 0, 1), wd = days + 4;   /* 1970-01-01: Thursday */
    wd -= fdiv(wd, 7) * 7;
    switch (field) {
        case 0: return 1;                                  /* ERA: AD */
        case 1: return f[F_Y];
        case 2: return f[F_MO];
        case 3: return (yday + 7 - wd + 6) / 7 + 0;        /* WEEK_OF_YEAR (weeks start on Sunday) */
        case 4: return (f[F_D] + 6 - wd + 6) / 7;          /* WEEK_OF_MONTH */
        case 5: return f[F_D];
        case 6: return yday + 1;
        case 7: return wd + 1;                             /* SUNDAY = 1 */
        case 8: return (f[F_D] - 1) / 7 + 1;
        case 9: return f[F_H] >= 12;
        case 10: return f[F_H] % 12;
        case 11: return f[F_H];
        case 12: return f[F_MI];
        case 13: return f[F_S];
        case 14: return f[F_MS];
        case 15: return raw[F_TZ] == TZ_ISRAEL ? 7200000 : raw[F_TZ];                              /* ZONE_OFFSET */
        case 16: return raw[F_TZ] == TZ_ISRAEL ? tz_off(TZ_ISRAEL, ms) - 7200000 : 0;              /* DST_OFFSET */
        default: return 0;
    }
}

s64 jr_now_utc(void)                                       /* 0 = the phone's clock is not set */
{
    s64 n = pal_epoch_ms();
    return n ? wall_to_utc(TZ_ISRAEL, n) : 0;
}

static s64 now_ms(Jvm *vm)
{
    s64 n = jr_now_utc();
    return n ? n : vm->epoch_ms + (s64)vm->clock_ms;
}

static s32 *zone(Jvm *vm, jref r)
{
    JObject *o = obj_get(vm, r);
    return (o && o->kind == K_INST && o->len >= 1) ? (s32 *)ODATA(o) : 0;
}

/* ---- Calendar ---- */
static u32 cal_new(Jvm *vm, JThread *t, s32 *a, s32 tz)
{
    jref r = inst_new(vm, cls_find_z(vm, "java/util/Calendar"));
    s32 *f = cal(vm, r);
    if (!f) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    f[F_TZ] = tz;
    cal_split(now_ms(vm), f);
    a[0] = r;
    return 1;
}
NAT(n_cal_getinst) { return cal_new(vm, t, a, TZ_ISRAEL); }
NAT(n_cal_getinst_z) { s32 *z = zone(vm, a[0]); return z ? cal_new(vm, t, a, *z) : (u32)vm_throw(vm, t, "java/lang/NullPointerException", 0); }
NAT(n_cal_init) { s32 *f = cal(vm, a[0]); if (f) { f[F_TZ] = TZ_ISRAEL; cal_split(now_ms(vm), f); } return 0; }
NAT(n_cal_get) { s32 *f = cal(vm, a[0]); a[0] = f ? cal_get(f, a[1]) : 0; return 1; }
NAT(n_cal_set)
{
    s32 *f = cal(vm, a[0]), v = a[2];
    if (!f) return 0;
    switch (a[1]) {
        case 1: f[F_Y] = v; break;
        case 2: f[F_MO] = v; break;
        case 5: f[F_D] = v; break;
        case 6: f[F_MO] = 0; f[F_D] = v; break;
        case 7: f[F_D] += v - cal_get(f, 7); break;        /* same week */
        case 9: f[F_H] = f[F_H] % 12 + (v ? 12 : 0); break;
        case 10: f[F_H] = (f[F_H] >= 12 ? 12 : 0) + v; break;
        case 11: f[F_H] = v; break;
        case 12: f[F_MI] = v; break;
        case 13: f[F_S] = v; break;
        case 14: f[F_MS] = v; break;
        default: break;
    }
    return 0;
}
NAT(n_cal_getms) { s32 *f = cal(vm, a[0]); jl_set(a, f ? cal_ms(f) : 0); return 2; }
NAT(n_cal_setms) { s32 *f = cal(vm, a[0]); if (f) cal_split(jl_get(a + 1), f); return 0; }
NAT(n_cal_gettime)
{
    s32 *f = cal(vm, a[0]);
    s64 ms = f ? cal_ms(f) : 0;
    jref r = obj_new(vm, cls_find_z(vm, "java/util/Date"), K_RAND, 8);
    s64 *d = date(vm, r);
    if (!d) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    *d = ms; a[0] = r;
    return 1;
}
NAT(n_cal_settime)
{
    s32 *f = cal(vm, a[0]); s64 *d = date(vm, a[1]);
    if (!d) return vm_throw(vm, t, "java/lang/NullPointerException", 0);
    if (f) cal_split(*d, f);
    return 0;
}
static s32 cal_cmp(Jvm *vm, const s32 *a)                  /* 2 = not comparable */
{
    s32 *x = cal(vm, a[0]), *y = cal(vm, a[1]);
    if (!x || !y) return 2;
    s64 p = cal_ms(x), q = cal_ms(y);
    return p < q ? -1 : p > q;
}
NAT(n_cal_before) { a[0] = cal_cmp(vm, a) == -1; return 1; }
NAT(n_cal_after)  { a[0] = cal_cmp(vm, a) == 1; return 1; }
NAT(n_cal_equals) { a[0] = cal_cmp(vm, a) == 0; return 1; }

/* ---- Date ---- */
NAT(n_date_init)   { s64 *d = date(vm, a[0]); if (d) *d = now_ms(vm); return 0; }
NAT(n_date_init_j) { s64 *d = date(vm, a[0]); if (d) *d = jl_get(a + 1); return 0; }
NAT(n_date_get)    { s64 *d = date(vm, a[0]); jl_set(a, d ? *d : 0); return 2; }
NAT(n_date_equals) { s64 *x = date(vm, a[0]), *y = date(vm, a[1]); a[0] = x && y && *x == *y; return 1; }
NAT(n_date_hash)   { s64 *d = date(vm, a[0]); a[0] = d ? (s32)*d ^ (s32)(*d >> 32) : 0; return 1; }
NAT(n_date_str)                                            /* "Sun Dec 27 14:05:09 GMT 2026" */
{
    static const char wn[] = "SunMonTueWedThuFriSat", mn[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    s64 *d = date(vm, a[0]);
    s32 f[F_CNT], i, y;
    char b[32];
    f[F_TZ] = 0;                                           /* printed in GMT */
    cal_split(d ? *d : 0, f);
    s32 wd = cal_get(f, 7) - 1;
    for (i = 0; i < 3; i++) { b[i] = wn[wd * 3 + i]; b[4 + i] = mn[f[F_MO] * 3 + i]; }
    b[3] = b[7] = b[10] = b[19] = b[23] = ' '; b[13] = b[16] = ':';
    b[8] = (char)('0' + f[F_D] / 10); b[9] = (char)('0' + f[F_D] % 10);
    b[11] = (char)('0' + f[F_H] / 10); b[12] = (char)('0' + f[F_H] % 10);
    b[14] = (char)('0' + f[F_MI] / 10); b[15] = (char)('0' + f[F_MI] % 10);
    b[17] = (char)('0' + f[F_S] / 10); b[18] = (char)('0' + f[F_S] % 10);
    b[20] = 'G'; b[21] = 'M'; b[22] = 'T';
    for (i = 27, y = f[F_Y]; i > 23; i--, y /= 10) b[i] = (char)('0' + (y < 0 ? 0 : y) % 10);
    b[28] = 0;
    a[0] = str_from_ascii(vm, b);
    return 1;
}

/* ---- TimeZone ---- */
static u32 tz_new(Jvm *vm, JThread *t, s32 *a, s32 tz)
{
    a[0] = inst_new(vm, cls_find_z(vm, "java/util/TimeZone"));
    s32 *z = zone(vm, a[0]);
    if (!z) return vm_throw(vm, t, "java/lang/OutOfMemoryError", 0);
    *z = tz;
    return 1;
}
NAT(n_tz_default) { return tz_new(vm, t, a, TZ_ISRAEL); }
NAT(n_tz_get)
{
    char b[24];
    u32 n = (u32)str_to_ascii(vm, a[0], b, sizeof(b));
    s32 tz = 0;
    if ((n == 14 && !jr_mcmp(b, "Asia/Jerusalem", 14)) || (n == 13 && !jr_mcmp(b, "Asia/Tel_Aviv", 13)) || (n == 6 && !jr_mcmp(b, "Israel", 6))) tz = TZ_ISRAEL;
    else if (n > 4 && !jr_mcmp(b, "GMT", 3) && (b[3] == '+' || b[3] == '-')) {
        s32 h = 0, m = 0; u32 i = 4;
        while (i < n && b[i] >= '0' && b[i] <= '9') h = h * 10 + (b[i++] - '0');
        if (i < n && b[i] == ':') { i++; while (i < n && b[i] >= '0' && b[i] <= '9') m = m * 10 + (b[i++] - '0'); }
        else if (h > 23) { m = h % 100; h /= 100; }        /* GMT+hhmm */
        if (i == n && h < 24 && m < 60) tz = (b[3] == '-' ? -1 : 1) * (h * 60 + m) * 60000;
    }
    return tz_new(vm, t, a, tz);
}
NAT(n_cal_gettz) { s32 *f = cal(vm, a[0]); return tz_new(vm, t, a, f ? f[F_TZ] : 0); }
NAT(n_cal_settz)
{
    s32 *f = cal(vm, a[0]), *z = zone(vm, a[1]);
    if (!z) return vm_throw(vm, t, "java/lang/NullPointerException", 0);
    if (f) { s64 ms = cal_ms(f); f[F_TZ] = *z; cal_split(ms, f); }
    return 0;
}
NAT(n_tz_id)
{
    s32 *z = zone(vm, a[0]), v = z ? *z : 0;
    char b[12] = "GMT";
    if (v == TZ_ISRAEL) { a[0] = str_from_ascii(vm, "Asia/Jerusalem"); return 1; }
    if (v) {
        s32 m = (v < 0 ? -v : v) / 60000;
        b[3] = v < 0 ? '-' : '+'; b[4] = (char)('0' + m / 600); b[5] = (char)('0' + m / 60 % 10); b[6] = ':';
        b[7] = (char)('0' + m % 60 / 10); b[8] = (char)('0' + m % 10); b[9] = 0;
    }
    a[0] = str_from_ascii(vm, b);
    return 1;
}
NAT(n_tz_raw) { s32 *z = zone(vm, a[0]), v = z ? *z : 0; a[0] = v == TZ_ISRAEL ? 7200000 : v; return 1; }
NAT(n_tz_usedst) { s32 *z = zone(vm, a[0]); a[0] = z && *z == TZ_ISRAEL; return 1; }
NAT(n_tz_offset)                                           /* era, year, month, day, weekday, ms of the day in standard time */
{
    s32 *z = zone(vm, a[0]), v = z ? *z : 0;
    if (v == TZ_ISRAEL) v = il_summer(jr_days(a[2], a[3], a[4]) * DAY_MS + a[6]) ? 10800000 : 7200000;
    a[0] = v;
    return 1;
}
