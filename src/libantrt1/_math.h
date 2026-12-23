typedef unsigned long long u64int;
typedef unsigned u32int;
#define complex _Complex
#define INFINITY __builtin_inff()
#define isnan(x) __builtin_isnan(x)
#define isinf(x) __builtin_isinf(x)

/** double **/
static inline double
__rt_fabsd(double x) {
   union { double f; u64int u; } v = {x};
   v.u &= ~(1ull<<63);
   return v.f;
}

static inline int
__rt_isfinited(double x) {
   union { double f; u64int u; } v = {x};
   return ((v.u >> 52) & 0x7ff) != 0x7ff;
}

static inline double
__rt_copysignd(double x, double y) {
   union { double f; u64int u; } v = {x}, s = {y};
   v.u = (v.u & ~(1ull<<63)) | (s.u & (1ull<<63));
   return v.f;
}

static inline double
__rt_fmaxd(double x, double y) {
   if (isnan(x)) return y;
   if (isnan(y)) return x;
   if (x == 0.0 && y == 0.0) return 0.0;
   return x > y ? x : y;
}

static inline double
__rt_logbd(double x) {
   union { double f; u64int u; } v = {x};
   u64int e = (v.u >> 52) & 0x7ff, m = v.u & ((1ull<<52) - 1);
   if (e == 0x7ff) return m ? x : INFINITY;
   if (e) return (double)((int)e - 1023);
   if (!m) return -INFINITY;
   return (double)((63 - __builtin_clzll(m)) - 1074);
}

static inline double
__rt_scalbnd(double x, int n) {
   while (n > 1023) x *= 0x1.0p1023, n -= 1023;
   while (n < -1022) x *= 0x1.0p-1022, n += 1022;
   union { u64int u; double f; } p = {.u = (u64int)(n + 1023) << 52};
   return x * p.f;
}

static inline double
__rt_creald(double complex z) {
   return ((double *)&z)[0];
}

static inline double
__rt_cimagd(double complex z) {
   return ((double *)&z)[1];
}

/** float **/
static inline float
__rt_fabsf(float x) {
   union { float f; u32int u; } v = {x};
   v.u &= ~(1U << 31);
   return v.f;
}

static inline int
__rt_isfinitef(float x) {
   union { float f; u32int u; } v = {x};
   return ((v.u >> 23) & 0xff) != 0xff;
}

static inline float
__rt_copysignf(float x, float y) {
   union { float f; u32int u; } v = {x}, s = {y};
   v.u = (v.u & ~(1U << 31)) | (s.u & (1U << 31));
   return v.f;
}

static inline float
__rt_fmaxf(float x, float y) {
   if (isnan(x)) return y;
   if (isnan(y)) return x;
   if (x == 0.0f && y == 0.0f) return 0.0f;
   return x > y ? x : y;
}

static inline float
__rt_logbf(float x) {
   union { float f; u32int u; } v = {x};
   u32int e = (v.u >> 23) & 0xff, m = v.u & ((1U << 23) - 1);
   if (e == 0xff) return m ? x : INFINITY;
   if (e) return (float)((int)e - 127);
   if (!m) return -INFINITY;
   return (float)((31 - __builtin_clz(m)) - 149);
}

static inline float
__rt_scalbnf(float x, int n) {
   while (n > 127) x *= 0x1.0p127f, n -= 127;
   while (n < -126) x *= 0x1.0p-126f, n += 126;
   union { u32int u; float f; } p = {.u = (u32int)(n + 127) << 23};
   return x * p.f;
}

static inline float
__rt_crealf(float complex z) {
   return ((float *)&z)[0];
}

static inline float
__rt_cimagf(float complex z) {
   return ((float *)&z)[1];
}

/** long double **/
#if __LDBL_MANT_DIG__ == 64
/* x86 extended float */
#define __mant(x) (*(u64int *)&(x))
#define __exps(x) (*(4+(short *)&(x)))
static inline long double
__rt_fabsl(long double x) { return (__exps(x)&=0x7FFF), x; }

static inline int
__rt_isfinitel(long double x) { return (__exps(x)&0x7FFF) != 0x7FFF; }

static inline long double
__rt_copysignl(long double x, long double y) {
   __exps(x) = (__exps(x)&0x7FFF)|(__exps(y)&0x8000);
   return x;
}

static inline long double
__rt_fmaxl(long double x, long double y) {
   if (isnan(x)) return y;
   if (isnan(y)) return x;
   if (x == 0.0f && y == 0.0f) return __exps(x)&=__exps(y), x;
   return x > y ? x : y;
}

static inline long double
__rt_logbl(long double x) {
   int e = __exps(x)&0x7FFF;
   u64int m = __mant(x);
   if (e == 0x7FFF) return m ? x : INFINITY;
   if (e) return e - 16383;
   if (!m) return -INFINITY;
   return (63 - __builtin_clzll(m)) - 16445;
}

static inline long double
__rt_scalbnl(long double x, int n) {
   while (n > 16383) x *= 0x1.0p16383L, n -= 16383;
   while (n < -16382) x *= 0x1.0p-16382L, n += 16382;
   long double p = 1.0l; __exps(p) = n + 16383;
   return x * p;
}

static inline long double
__rt_creall(long double complex z) { return ((long double *)&z)[0]; }

static inline long double
__rt_cimagl(long double complex z) { return ((long double *)&z)[1]; }
#else
#define __rt_fabsl(x) __rt_fabsd(x)
#define __rt_isfinitel(x) __rt_isfinitef(x)
#define __rt_copysignl(x,y) __rt_copysignd(x,y)
#define __rt_fmaxl(x,y) __rt_fmaxd(x,y)
#define __rt_logbl(x) __rt_logbd(x)
#define __rt_scalbnl(x,n) __rt_scalbnd(x,n)
#define __rt_creall(x) __rt_creald(x)
#define __rt_cimagl(x) __rt_cimagd(x)
#endif

/** generic **/
#define __tg(e,nam,c) _Generic(e, c double: __rt_##nam##d, c float: __rt_##nam##f, c long double: __rt_##nam##l)
#define fabs(x) __tg(x,fabs,)(x)
#define isfinite(x) __tg(x,isfinite,)(x)
#define copysign(x,y) __tg((x)+(y),copysign,)(x,y)
#define fmax(x,y) __tg(x,fmax,)(x,y)
#define logb(x) __tg(x,logb,)(x)
#define scalbn(x,n) __tg(x,scalbn,)(x,n)
#define creal(x) __tg(x,creal,complex)(x)
#define cimag(x) __tg(x,cimag,complex)(x)

#define __complex(t,x,y) ((union{t s[2]; complex t z;}){x,y}).z
#define __builtin_complex(x,y) _Generic((x)+(y), \
   float:__complex(float,x,y), double:__complex(double,x,y), long double:__complex(long double,x,y))
