#pragma once

#include "antcc.h"
#include <float.h>

#undef NATIVE_F80_LDBL
#if LDBL_MANT_DIG == 64
#define NATIVE_F80_LDBL 1
#endif

typedef struct float80 {
#if NATIVE_F80_LDBL
   union {
      long double ld;
      struct {u64int m; ushort e;};
   };
#else
   char s;
   ushort e;
   u64int m;
#endif
} float80;

#define F80INF  ((float80){.e=0x7FFF,.m=0x8000000000000000ull})
#define F80NAN  ((float80){.e=0x7FFF,.m=0xC000000000000000ull})
#define F80NANS ((float80){.e=0x7FFF,.m=0xA000000000000000ull})

#if NATIVE_F80_LDBL

#define F80(x) ((float80){.ld=(x)})
#define f80tofd(x) ((double)(x).ld)
#define f80tofs(x) ((float)(x).ld)
#define f80toi(x)  ((int)((x).ld))
#define f80tou(x)  ((uint)((x).ld))
#define f80tol(x)  ((s64int)((x).ld))
#define f80toul(x) ((u64int)((x).ld))
#define f80add(a,b) F80((a).ld + (b).ld)
#define f80sub(a,b) F80((a).ld - (b).ld)
#define f80mul(a,b) F80((a).ld * (b).ld)
#define f80div(a,b) F80((a).ld / (b).ld)
#define f80neg(a) F80(-(a).ld)
#define f80equ(a,b) ((a).ld == (b).ld)
#define f80lth(a,b) ((a).ld <  (b).ld)
#define f80gth(a,b) ((a).ld >  (b).ld)
#define f80lte(a,b) ((a).ld <= (b).ld)
#define f80gte(a,b) ((a).ld >= (b).ld)
long double strtold(const char *restrict, char **restrict);
#define strtof80(...) F80(strtold(__VA_ARGS__))
#define f80enc(buf,sz,x) memset((char *)memcpy((buf), &F80((x).ld).ld, 10) + 10, 0, (sz)-10)
#define f80dec(buf) (*(const float80 *)memcpy(&(float80){0}, (buf), 12))
#define f80fmt(buf,sz,f,x) snprintf((buf),(sz),"%L"f,(x).ld)

#else

float80 itof80(int), utof80(uint), fstof80(float), fdtof80(double), ultof80(u64int), ltof80(s64int);
#define F80(x) _Generic(+(x), int: itof80,  \
                             uint: utof80,  \
                            float: fstof80, \
                           double: fdtof80, \
                           u64int: ultof80, \
                           s64int: ltof80)(x)
double f80tofd(float80); float  f80tofs(float80);
int    f80toi(float80);  uint   f80tou(float80);
s64int f80tol(float80);  u64int f80toul(float80);
float80 f80add(float80,float80), f80sub(float80,float80), f80mul(float80,float80), f80div(float80,float80);
float80 f80neg(float80);
bool f80equ(float80,float80), f80lth(float80,float80), f80gth(float80,float80),
     f80lte(float80,float80), f80gte(float80,float80);
float80 strtof80(const char *, char **);
char *f80enc(void *, size_t, float80);
float80 f80dec(const void *);
int f80fmt(char *, size_t, const char *, float80);

#endif
