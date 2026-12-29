/* java.lang.Math for double (CLDC 1.1): sqrt, sin, cos, tan, ceil, floor, toRadians, toDegrees, min, max, abs.
 * No libm on the phone. sin/cos use the usual minimax kernels on [-pi/4, pi/4] with a three-part pi/2 reduction,
 * good to about 1 ulp for |x| < 1e5 (far more than calendars and games need). */
#include "jvm.h"

#define NAT(n) u32 n(Jvm *vm, JThread *t, s32 *a)
#pragma GCC diagnostic ignored "-Wunused-parameter"

typedef union { double d; u64 u; s64 s; } Dbl;

static double dget(const s32 *a) { Dbl v; v.s = jl_get(a); return v.d; }
static u32 dret(s32 *a, double d) { Dbl v; v.d = d; jl_set(a, v.s); return 2; }
static int is_special(double x) { Dbl v; v.d = x; return (v.u >> 52 & 0x7FF) == 0x7FF; }   /* NaN, infinity */
static double d_nan(void) { Dbl v; v.u = 0x7FF8000000000000ULL; return v.d; }
static double dabs(double x) { Dbl v; v.d = x; v.u &= ~(1ULL << 63); return v.d; }

static double d_floor(double x)
{
    if (is_special(x) || dabs(x) >= 4503599627370496.0) return x;
    double r = (double)(s64)x;
    if (r > x) r -= 1.0;
    if (r == 0.0) { Dbl v, q; v.d = x; q.d = 0.0; q.u |= v.u & (1ULL << 63); return x < 0 ? r : q.d; }
    return r;
}

static double d_sqrt(double x)                             /* exact: bit by bit on the 53-bit mantissa */
{
    Dbl v; v.d = x;
    if (x == 0.0 || (v.u >> 52) == 0x7FF) return x;
    if (v.u >> 63 || is_special(x)) return d_nan();
    s32 e = (s32)(v.u >> 52);
    u64 m = v.u & 0xFFFFFFFFFFFFFULL;
    if (e) m |= 1ULL << 52;
    else { e = 1; while (!(m >> 52)) { m <<= 1; e--; } }
    e -= 1023;
    if (e & 1) { m <<= 1; e--; }
    u64 q = 0, s = 0, r = 1ULL << 53;                      /* q: 54 bits of the root, the last one for rounding */
    m <<= 1;
    while (r) {
        u64 k = s + r;
        if (k <= m) { s = k + r; m -= k; q += r; }
        m <<= 1; r >>= 1;
    }
    if (m) q += q & 1;                                     /* round to nearest (never a tie) */
    v.u = (q >> 1) + ((u64)(e / 2 + 1022) << 52);
    return v.d;
}

static double k_sin(double x, double y)
{
    double z = x * x, v = z * x;
    double r = 8.33333333332248946124e-03 + z * (-1.98412698298579493134e-04 + z * (2.75573137070700676789e-06
             + z * (-2.50507602534068634195e-08 + z * 1.58969099521155010221e-10)));
    return x - ((z * (0.5 * y - v * r) - y) - v * -1.66666666666666324348e-01);
}

static double k_cos(double x, double y)
{
    double z = x * x;
    double r = z * (4.16666666666666019037e-02 + z * (-1.38888888888741095749e-03 + z * (2.48015872894767294178e-05
             + z * (-2.75573143513906633035e-07 + z * (2.08757232129817482790e-09 + z * -1.13596475577881948265e-11)))));
    double hz = 0.5 * z, w = 1.0 - hz;
    return w + (((1.0 - w) - hz) + (z * r - x * y));
}

/* x = n * pi/2 + y[0] + y[1]; returns n mod 4 */
static u32 rem_pio2(double x, double *y)
{
    if (dabs(x) <= 7.85398163397448278999e-01) { y[0] = x; y[1] = 0; return 0; }
    double fn = d_floor(x * 6.36619772367581382433e-01 + 0.5);
    double r = x - fn * 1.57079632673412561417e+00, w0 = fn * 6.07710050630396597660e-11, tt = r;
    r = tt - w0;
    double w = fn * 2.02226624879595063154e-21 - ((tt - r) - w0);
    y[0] = r - w;
    y[1] = (r - y[0]) - w;
    return (u32)(s32)(fn - 4.0 * d_floor(fn * 0.25));
}

static double d_sin(double x, u32 add)                     /* add = 1: cos */
{
    double y[2];
    if (is_special(x)) return d_nan();
    u32 n = rem_pio2(x, y) + add;
    double r = (n & 1) ? k_cos(y[0], y[1]) : k_sin(y[0], y[1]);
    return (n & 2) ? -r : r;
}

NAT(n_math_sqrt)  { return dret(a, d_sqrt(dget(a))); }
NAT(n_math_sin)   { return dret(a, d_sin(dget(a), 0)); }
NAT(n_math_cos)   { return dret(a, d_sin(dget(a), 1)); }
NAT(n_math_tan)   { double x = dget(a); return dret(a, d_sin(x, 0) / d_sin(x, 1)); }
NAT(n_math_floor) { return dret(a, d_floor(dget(a))); }
NAT(n_math_ceil)  { return dret(a, -d_floor(-dget(a))); }
NAT(n_math_torad) { return dret(a, dget(a) * 1.74532925199432957692e-02); }
NAT(n_math_todeg) { return dret(a, dget(a) * 5.72957795130823208768e+01); }
NAT(n_math_abs_d) { return dret(a, dabs(dget(a))); }
NAT(n_math_min_d) { double x = dget(a), y = dget(a + 2); return dret(a, x != x ? x : y != y ? y : x < y ? x : y); }
NAT(n_math_max_d) { double x = dget(a), y = dget(a + 2); return dret(a, x != x ? x : y != y ? y : x > y ? x : y); }
NAT(n_math_abs_f) { a[0] &= 0x7FFFFFFF; return 1; }
NAT(n_bits_same)  { return 1; }                            /* float <-> int bits: same slot */
NAT(n_bits_same2) { return 2; }
NAT(n_dbl_isnan)  { double x = dget(a); a[0] = x != x; return 1; }
NAT(n_flt_isnan)  { a[0] = (a[0] & 0x7FFFFFFF) > 0x7F800000; return 1; }
