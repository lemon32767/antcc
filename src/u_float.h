#pragma once

#include "antcc.h"
#include <float.h>

#if LDBL_MANT_DIG == 64
#define NATIVE_F80_LDBL 1
#else
#define NATIVE_F80_LDBL 0 
#endif

typedef struct float80 {
#if NATIVE_F80_LDBL
   union {
      long double ld;
      struct {u64int m; ushort e;};
   };
#else
   bool s;
   ushort e;
   u64int m;
#endif
} float80;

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

#endif

#define F80INF  ((float80){.e=0x7FFF,.m=0x8000000000000000ull})
#define F80NAN  ((float80){.e=0x7FFF,.m=0xC000000000000000ull})
#define F80NANS ((float80){.e=0x7FFF,.m=0xA000000000000000ull})
