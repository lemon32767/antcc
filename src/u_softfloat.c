#include "u_float.h"
#include "u_bits.h"
#include "u_endian.h"
#include <limits.h>

#if !NATIVE_F80_LDBL

/** this implementation is based on Berkeley SoftFloat (BSD-3 License) **/

#define BIT(x) (1ull<<(x))

float80
f80neg(float80 x) { return x.s^=1, x; }

float80
utof80(uint x) {
   int e = 0;
   if (x) {
      int sh = bclz(32, x);
      e = 0x401E - sh, x <<= sh;
   }
   return (float80){.e=e, .m = (u64int)x << 32};
}
float80
itof80(int x) { return x >= 0 ? utof80(x) : f80neg(utof80(-(uint)x)); }

float80
ultof80(u64int x) {
   int e = 0;
   if (x) {
      int sh = bclz(64, x);
      e = 0x403E - sh, x <<= sh;
   }
   return (float80){.e=e, .m=x};
}
float80
ltof80(s64int x) { return x >= 0 ? ultof80(x) : f80neg(ultof80(-(u64int)x)); }

float80
fstof80(float x) { 
   uint u = (union{float f; uint u;}){x}.u;
   uint s = u>>31, e = u>>23 & 0xFF, m = u & (BIT(23)-1);
   float80 r = {.s=s};
   if (e == 0xFF) { /* inf/nan */
      if (m) return F80NAN;
      return r.e = 0x7FFF, r.m = BIT(63), r;
   } else if (!e) { /* subnorm/zero */
      if (!m) return r;
      int sh = bclz(32,m) - 8;
      e = 1 - sh, m = m << sh;
   }
   r.e = e+0x3F80, r.m = (u64int)(m | 0x800000) << 40;
   return r;
}

float80
fdtof80(double x) {
   u64int u = (union{double f; u64int u;}){x}.u, m;
   uint s = u>>63, e = u>>52 & 0x7FF; m = u & (BIT(52)-1);
   float80 r = {.s=s};
   if (e == 0x7FF) { /* inf/nan */
      if (m) return F80NAN;
      return r.e = 0x7FFF, r.m = BIT(63), r;
   } else if (!e) { /* subnorm/zero */
      if (!m) return r;
      int sh = bclz(64,m) - 11;
      e = 1 - sh, m = m << sh;
   }
   r.e = e+0x3C00, r.m = (u64int)(m | 0x10000000000000ull) << 11;
   return r;
}

static u64int
shreven(u64int x, unsigned s) {
   if (s == 0) return x;
   if (s > 64) return 0;
   if (s == 64) return x > BIT(63);
   u64int y = x >> s,
          h = 1ull << (s-1),
          rem = x & ((1ull << s) - 1);
   return y + (rem > (h - (y&1)));
}

static u64int
shrjamx(u64int x, u64int *ex, unsigned s) {
   u64int z;
   if (!s) return x;
   else if (s < 64) z = x<<(-s&63), x>>=s;
   else z = (s == 64 ? x : x!=0), x = 0;
   return *ex = z | !!*ex, x;
}

double
f80tofd(float80 f) {
   uint s = f.s, e = 0;
   u64int m = 0;
   if (!(f.e|f.m)) goto Bits; /* zero */ 
   if (f.e == 0x7FFF) { /* inf/nan */
      e = 0x7FF, m = (f.m & (BIT(63)-1)) ? BIT(51) : 0;
   } else {
      assert(!(f.e && !f.m) && "unnormal");
      int ue = (f.e?f.e:1)-16383;
      int ldz = bclz(64, f.m);
      m = f.m << ldz, ue -= ldz;
      //while (!(m & BIT(63))) m <<= 1, --ue;
      if (ue >= -1022) {
         m = shreven(m, 11);
         if (m == BIT(53)) m >>= 1, ++ue;
         if (ue > 1023) /* too big, inf */
            e = 0x7FF, m = 0;
         else /* normal */
            e = ue+1023, m &= BIT(52)-1;
      } else { /* subnormal/underflow */
         m = shreven(m, -ue-1011);
         if (m >= BIT(52)) /* round up to min normal */
            e = 1, m = 0;
      }
   }
Bits:
   return (union {u64int u; double f;}){(u64int)s<<63 | (u64int)e<<52 | m}.f;
}

float
f80tofs(float80 f) {
   uint s = f.s, e = 0;
   u64int m = 0;
   if (!(f.e|f.m)) goto Bits; /* zero */ 
   if (f.e == 0x7FFF) { /* inf/nan */
      e = 0xFF, m = (f.m & (BIT(63)-1)) ? BIT(22) : 0;
   } else {
      assert(!(f.e && !f.m) && "unnormal");
      int ue = (f.e?f.e:1)-16383;
      int ldz = bclz(64, f.m);
      m = f.m << ldz, ue -= ldz;
      //while (!(m & BIT(63))) m <<= 1, --ue;
      if (ue >= -126) {
         m = shreven(m, 40);
         if (m == BIT(24)) m >>= 1, ++ue;
         if (ue > 127) /* too big, inf */
            e = 0xFF, m = 0;
         else /* normal */
            e = ue+127, m &= BIT(23)-1;
      } else { /* subnormal/underflow */
         m = shreven(m, -ue-86);
         if (m >= BIT(23)) /* round up to min normal */
            e = 1, m = 0;
      }
   }
Bits:
   return (union {uint u; float f;}){s<<31 | e<<23 | m}.f;
}

int
f80toi(float80 f) {
   int sh = 0x403E - f.e;
   if (sh >= 64) return 0;
   if (sh < 33) return INT_MIN;
   int abs = f.m >> sh;
   return (abs^-f.s) + f.s;
}

s64int
f80tol(float80 f) {
   int sh = 0x403E - f.e;
   if (sh >= 64) return 0;
   if (sh <= 0) return LLONG_MIN;
   s64int abs = f.m >> sh;
   return (abs^-(s64int)f.s) + f.s;
}

bool
f80isnan(float80 x) { return x.e == 0x7FFF && x.m & (BIT(63)-1); }

/* unsigned conversions match ir_builder lowerings */
uint
f80tou(float80 f) { return (uint)f80tol(f); }
u64int
f80toul(float80 f) {
   if (f80isnan(f)) return 1ull<<63;
   /* if (x < 2p63) (s64int)(x) else ((s64int)(x - 2p63) ^ (1<<63)) */
   float80 k2p63 = F80(1ull<<63);
   if (f80lth(f, k2p63)) return f80tol(f);
   return f80tol(f80sub(f, k2p63)) ^ BIT(63);
}

bool
f80isinf(float80 x) { return x.e == 0x7FFF && !(x.m<<1); }

#define NORMALIZE(m,e) do {        \
   int ldz = bclz(64, (m));        \
   (m) <<= ldz, (e) += !(e) - ldz; \
} while (0)

/* s_normRoundPackToExtF80 */
static float80
normroundpack(bool s, int e, u64int m, u64int rbits) {
   if (!m) {
      if (!rbits) return (float80){s};
      e -= 64, m = rbits, rbits = 0;
   }
   int sh = bclz(64, m);
   e -= sh;
   if (sh) m = m<<sh | rbits>>(-sh&63), rbits <<= sh;
   bool inc = rbits >> 63;
   if (e <= 0) { /* subnormal */
      m = shrjamx(m, &rbits, 1-e);
      if (rbits >> 63)
         m = (m+1) &~+(u64int)!(rbits & (BIT(63)-1));
      e = (m&BIT(63)) != 0;
   } else if (e > 0x7FFE || (e == 0x7FFE && m == ~0ull && inc)) {
      return (float80){.s=s, .e=0x7FFF, .m=BIT(63)};
   } else if (inc) {
      if (!++m) ++e, m = BIT(63);
      else m &= ~+(u64int)!(rbits & (BIT(63)-1));
   }
   return (float80){.s=s, .e=e, .m=m};
}

static float80
addabs(bool s, u64int xm, int xe, u64int ym, int ye) {
   if (ye == 0x7FFF || xe == 0x7FFF)
      return (float80){.s=s, .e=0x7FFF, .m=BIT(63)};
   if (!xm) return (float80){.s=s, .e=ye, .m=ym};
   if (!ym) return (float80){.s=s, .e=xe, .m=xm};

   NORMALIZE(xm,xe); NORMALIZE(ym,ye);
   if (ye > xe) { /* swap if |y| > |x| */
      int te = xe; xe = ye, ye = te;
      u64int m = xm; xm = ym, ym = m;
   }
   /* |x| > |y|; adjust y to have x's exponent */
   int diff = xe - ye;
   u64int rbits = 0;
   ye -= diff, ym = shrjamx(ym, &rbits, diff);
   u64int m = xm + ym;
   if (m < xm) /* carry */
      ++xe, m = BIT(63)|shrjamx(m, &rbits, 1);
   return normroundpack(s, xe, m, rbits);
}

struct u128 { u64int l,h; };
static struct u128
u128add(u64int xhi, u64int xlo, u64int yhi, u64int ylo) {
   u64int l = xlo+ylo;
   return (struct u128){l, xhi+yhi+(l<xlo)};
}
static struct u128
u128sub(u64int xhi, u64int xlo, u64int yhi, u64int ylo) {
   return (struct u128){xlo-ylo, xhi-yhi-(xlo<ylo)};
}
static bool
u128lte(struct u128 x, struct u128 y) {
   return x.h == y.h ? x.l <= y.l : x.h < y.h;
}
static struct u128
u128shrjam(u64int hi, u64int lo, int s) {
   if (!s) return (struct u128){lo, hi};
   if (s < 64) return (struct u128){hi<<(-s&63) | lo>>s | !!(lo<<(-s&63)),
                                    hi>>s};
   return (struct u128){s < 127 ? hi>>(s&63) | !!((hi & (BIT(s&63) - 1)) | lo)
                                : !!(hi|lo)};
}
static struct u128
u128shl(u64int hi, u64int lo, int s) {
   return (struct u128){lo<<s, hi<<s | lo>>(-s&63)};
}
static struct u128
mul64to128(u64int x, u64int y) {
   struct u128 r;
   uint xh = x>>32, xl = x, yh = y>>32, yl = y;
   r.l = (u64int) xl * yl;
   u64int mid1 = (u64int) xh * yl,
          mid  = mid1 + (u64int) xl * yh;
   r.h = ((u64int) xh * yh) + ((u64int)(mid<mid1)<<32 | mid>>32);
   mid <<= 32;
   r.l += mid, r.h += (r.l < mid);
   return r;
}
static struct u128
mul64sh32to128(u64int x, uint y) {
   u64int mid = (u64int)(uint)x * y;
   return (struct u128){mid<<32, (x>>32)*y + (mid>>32)};
}

static float80
subabs(bool s, u64int xm, int xe, u64int ym, int ye) {
   if (xe == 0x7FFF) /* inf - y|inf */
      return ye == 0x7FFF ? F80NAN : (float80){.s=s, .e=0x7FFF, .m=BIT(63)}; 
   else if (ye == 0x7FFF) /* x - inf */
      return (float80){.s=s^1, .e=0x7FFF, .m=BIT(63)};
   if (!ym) return !xm ? (float80){0} : (float80){.s=s, .e=xe, .m=xm};
   if (!xm) return (float80){.s=s^1, .e=ye, .m=ym};
   /* normalize */
   NORMALIZE(xm,xe); NORMALIZE(ym,ye);
   if (ye > xe || (ye == xe && ym > xm)) { /* swap if |y| > |x| */
      int te = xe; xe = ye, ye = te;
      u64int m = xm; xm = ym, ym = m;
      s^=1;
   }
   /* |x| > |y|; adjust y to have x's exponent */
   int diff = xe - ye;
   ye -= diff;
   struct u128 m128 = u128shrjam(ym, 0, diff);
   m128 = u128sub(xm, 0, m128.h, m128.l);
   u64int m = m128.h, rbits = m128.l;
   if (!(m|rbits)) return (float80){0};
   return normroundpack(s, xe, m, rbits);
}

float80
f80add(float80 x, float80 y) {
   if (f80isnan(x)) return x;
   if (f80isnan(y)) return y;
   if (x.s != y.s) return x.s ? f80sub(y,f80neg(x)) : f80sub(x,f80neg(y));
   return addabs(x.s|y.s, x.m, x.e, y.m, y.e);
}

float80
f80sub(float80 x, float80 y) {
   if (f80isnan(x)) return x;
   if (f80isnan(y)) return y;
   if (x.s != y.s) return addabs(x.s, x.m, x.e, y.m, y.e);
   return subabs(x.s, x.m, x.e, y.m, y.e);
}

float80
f80mul(float80 x, float80 y) {
   if (f80isnan(x)) return x;
   if (f80isnan(y)) return y;
   int s = x.s ^ y.s;
   if (x.e == 0x7FFF) return !y.m ? F80NAN : (float80){s,0x7FFF,.m=BIT(63)};
   if (y.e == 0x7FFF) return !x.m ? F80NAN : (float80){s,0x7FFF,.m=BIT(63)};
   if (!x.m || !y.m) return (float80){.s=s};
   int xe = x.e, ye = y.e;
   NORMALIZE(x.m, xe); NORMALIZE(y.m, ye);
   int e = xe + ye - 0x3FFE;
   struct u128 p = mul64to128(x.m, y.m);
   if (p.h < BIT(63))
      --e, p = u128shl(p.h, p.l, 1);
   return normroundpack(s, e, p.h, p.l);
}

float80
f80div(float80 x, float80 y) {
   if (f80isnan(x)) return x;
   if (f80isnan(y)) return y;
   int s = x.s ^ y.s;
   float80 inf = (float80){s,0x7FFF,.m=BIT(63)};
   if (x.e == 0x7FFF) return y.e == 0x7FFF ? F80NAN : inf;
   if (y.e == 0x7FFF) return x.e == 0x7FFF ? F80NAN : (float80){s};
   if (!x.m) return y.m ? (float80){s} : F80NAN;
   if (!y.m) return inf;
   int xe = x.e, ye = y.e;
   NORMALIZE(x.m, xe); NORMALIZE(y.m, ye);
   int e = xe - ye + 0x3FFF;
   struct u128 rem, term;
   if (x.m < y.m) --e, rem = u128shl(0, x.m, 32);
   else rem = u128shl(0, x.m, 31);
   uint inv; {
      uint a = y.m >> 32;
      /* softfloat_approxRecip32_1 */
      static const ushort r1k0s[16] = {
          0xFFC4, 0xF0BE, 0xE363, 0xD76F, 0xCCAD, 0xC2F0, 0xBA16, 0xB201,
          0xAA97, 0xA3C6, 0x9D7A, 0x97A6, 0x923C, 0x8D32, 0x887E, 0x8417
      }, r1k1s[16] = {
          0xF0F1, 0xD62C, 0xBFA1, 0xAC77, 0x9C0A, 0x8DDB, 0x8185, 0x76BA,
          0x6D3B, 0x64D4, 0x5D5C, 0x56B1, 0x50B6, 0x4B55, 0x4679, 0x4211
      };
      int i = a>>27 & 0xF;
      ushort eps = a>>11,
             r0 = r1k0s[i] - ((r1k1s[i] * (uint)eps)>>20);
      uint sigma0 = ~((r0 * (u64int)a)>>7);
      inv = ((uint)r0<<16) + ((r0 * (u64int)sigma0)>>24);
      uint sqrSigma0 = ((u64int)sigma0 * sigma0)>>32;
      inv += (inv * (u64int)sqrSigma0)>>48;
   }
   u64int m = 0;
   uint q;
   for (int ix = 2;;) {
      u64int q64 = (u64int)(rem.h>>2)*inv;
      q = (q64+0x80000000)>>32;
      if (--ix < 0) break;
      rem = u128shl(rem.h,rem.l, 29);
      term = mul64sh32to128(y.m, q);
      rem = u128sub(rem.h,rem.l, term.h, term.l);
      if (rem.h & BIT(63))
         --q, rem = u128add(rem.h,rem.l, y.m>>32, y.m<<32);
      m = (m<<29)+q;
   }
   if (((q+1) & 0x3FFFFF) < 2) {
      rem = u128shl(rem.h,rem.l, 29);
      term = mul64sh32to128(y.m, q);
      rem = u128sub(rem.h,rem.l, term.h,term.l);
      term = u128shl(0, y.m, 32);
      if (rem.h & BIT(63))
         --q, rem = u128add(rem.h,rem.l, term.h,term.l);
      else if (u128lte(term, rem))
         ++q, rem = u128sub(rem.h,rem.l, term.h, term.l);
      if (rem.h | rem.l) q |= 1;
   }
   m = (m<<6) + (q>>23);
   u64int rbits = (u64int)q<<41;
   return normroundpack(s, e, m, rbits);
}

enum { REQU=1, RLTH=2, RGTH=4, RUNO=8 };
static int
f80cmp(float80 x, float80 y) {
   if (f80isnan(x) || f80isnan(y)) return RUNO;
   if (x.s != y.s) return !(x.m|x.e|y.e|y.m) ? REQU : (x.s ? RLTH : RGTH);
   if (!x.m) return y.m ? RLTH<<x.s : REQU;
   if (!y.m) return RGTH>>x.s;
   int xe = x.e, ye = y.e;
   NORMALIZE(x.m, xe); NORMALIZE(y.m, ye);
   if (xe != ye) return x.s^(xe<ye) ? RLTH : RGTH;
   return x.m == y.m ? REQU : x.s^(x.m<y.m) ? RLTH : RGTH;
}

bool f80equ(float80 x, float80 y) { return f80cmp(x,y) == REQU; }
bool f80lth(float80 x, float80 y) { return f80cmp(x,y) == RLTH; }
bool f80gth(float80 x, float80 y) { return f80cmp(x,y) == RGTH; }
bool f80lte(float80 x, float80 y) { return f80cmp(x,y) & (REQU|RLTH); }
bool f80gte(float80 x, float80 y) { return f80cmp(x,y) & (REQU|RGTH); }

char *
f80enc(void *buf, size_t sz, float80 f) {
   assert(sz >= 10);
   wr64le(buf, f.m), wr16le((uchar *)buf + 8, f.e|(f.s<<15));
   return memset((char *)buf + 10, 0, sz-10);
}

float80
f80dec(const void *buf) {
   int exp = rd16targ((uchar *)buf + 8);
   int e = exp&0x7FFF;
   u64int m = rd64targ(buf);
   if (e == 0x7FFF) m |= BIT(63); /* fix pseudo-inf/pseudo-nan */
   else if (!m) e = 0; /* canon zero */
   return (float80){exp>>15, e, m};
}

#include <stdio.h>
#include <math.h>
#include <stdlib.h>

int
f80fmt(char *buf, size_t n, const char *fmt, float80 x) {
   if (f80isnan(x)) return snprintf(buf, n, "%s", &"-nan"[1^x.s]);
   if (f80isinf(x)) return snprintf(buf, n, "%s", &"-inf"[1^x.s]);
   /* this function is only for debug printing so precision is not too important..
    * print as a double unless the conversion overflows/underflows (fallback to
    * the trivial hex formatting) */
   double d = f80tofd(x);
   if (isinf(d) || (d == 0.0 && x.m) || *fmt == 'x') {
      int e = x.e;
      NORMALIZE(x.m, e);
      char frac[20];
      snprintf(frac, sizeof frac, "%016llx", x.m<<1);
      for (char *p = frac+15; *p == '0' && p != frac; --p) *p = 0;
      return snprintf(buf, n, "%s0x1.%sp%d", &"-"[1^x.s], frac, e - 16383);
   }
   return snprintf(buf, n, *fmt == 'g' ? "%g" : "%f", d);
}

/** adapted from musl <src/internal/floatscan.c> (MIT license) **/

static int
scget(const char **sp) {
   int c = (uchar)**sp;
   if (c) ++*sp;
   return c;
}

static void
scunget(const char **sp, int c) {
   if (c) --*sp;
}

static s64int
scanexp(const char **sp) {
   const char *p = *sp;
   bool neg = 0;
   if (*p=='+' || *p=='-')
      neg = (*p=='-'), ++p;
   uint d = (uchar)*p - '0';
   if (d >= 10U)
      return LLONG_MIN;
   s64int y = 0;
   for (; (d = (uchar)*p - '0') < 10U; ++p) {
      if (y <= (LLONG_MAX - (int)d)/10)
         y = 10*y + d;
   }
   *sp = p;
   return neg ? -y : y;
}

static float80
withsign(bool s, float80 x) { return x.s = s, x; }

static float80
decfloat(const char **ps, bool sign) {
   enum { KMAX = 2048, MASK = KMAX-1 };
   static const uint th[] = {18, 446744073, 709551616};
   static const int p10s[] = {
      10, 100, 1000, 10000, 100000, 1000000, 10000000, 100000000
   };
   const char *p = *ps, *start = p;
   uint x[KMAX];
   s64int lrp = 0, dc = 0, e10;
   bool gotdig = 0, gotrad = 0, sticky = 0;

   int j = 0, k = 0, c;
   x[0] = 0;
   /* Don't let leading zeros consume buffer space */
   while ((c = scget(&p)) == '0') gotdig = 1;
   if (c == '.') {
      gotrad = 1;
      for (c = scget(&p); c == '0'; c = scget(&p))
         gotdig = 1, lrp--;
   }
   for (; c-'0' < 10U || c == '.'; c = scget(&p)) {
      if (c == '.') {
         if (gotrad) break;
         gotrad = 1;
         lrp = dc;
      } else if (k < KMAX-3) {
         dc++;
         if (j) x[k] = x[k]*10 + c-'0';
         else x[k] = c-'0';
         if (++j == 9) {
            k++;
            j = 0;
         }
         gotdig = 1;
      } else {
         dc++;
         if (c != '0') sticky = 1;
      }
   }
   if (!gotrad) lrp = dc;

   if (gotdig && (c|32) == 'e') {
      e10 = scanexp(&p);
      if (e10 == LLONG_MIN)
         scunget(&p, c), e10 = 0;
      if (e10 > 100000) e10 = 100000;
      if (e10 < -100000) e10 = -100000;
      lrp += e10;
   } else {
      scunget(&p, c);
   }
   *ps = p;
   if (!gotdig) {
      *ps = start;
      return (float80){0};
   }
   if (!x[0] || lrp < -6000) return (float80){.s=sign};
   if (lrp > 6000) return withsign(sign, F80INF);

   /* Align incomplete final B1B digit */
   if (j) {
      for (; j<9; j++) x[k] *= 10;
      k++;
   }

   int a = 0, z = k, e2 = 0, rp = (int)lrp;

   /* Align radix point to B1B digit boundary */
   if (rp % 9) {
      int rpm9 = rp >= 0 ? rp%9 : rp%9+9;
      int p10 = p10s[8-rpm9];
      uint carry = 0;
      for (k=a; k!=z; k++) {
         uint tmp = x[k] % p10;
         x[k] = x[k]/p10 + carry;
         carry = 1000000000/p10 * tmp;
         if (k==a && !x[k]) {
            a = (a+1) & MASK;
            rp -= 9;
         }
      }
      if (carry) x[z++] = carry;
      rp += 9-rpm9;
   }

   /* Upscale until desired number of bits are left of radix point */
   while (rp < 9*3 || (rp == 9*3 && x[a] < th[0])) {
      uint carry = 0;
      e2 -= 29;
      for (k = (z-1) & MASK;; k = (k-1) & MASK) {
         u64int tmp = ((u64int)x[k] << 29) + carry;
         if (tmp >= 1000000000) {
            carry = tmp / 1000000000;
            x[k] = tmp % 1000000000;
         } else {
            carry = 0;
            x[k] = tmp;
         }
         if (k == ((z-1) & MASK) && k!=a && !x[k]) z = k;
         if (k==a) break;
      }
      if (carry) {
         rp += 9;
         a = (a-1) & MASK;
         if (a == z) {
            z = (z-1) & MASK;
            x[(z-1) & MASK] |= x[z];
         }
         x[a] = carry;
      }
   }

   /* Downscale until exactly the desired number of bits are left */
   for (;;) {
      uint carry = 0;
      int sh = 1, i;
      for (i=0; i<3; i++) {
         k = (a+i) & MASK;
         if (k == z || x[k] < th[i]) {
            i = 3;
            break;
         }
         if (x[(a+i) & MASK] > th[i]) break;
      }
      if (i==3 && rp==9*3) break;
      if (rp > 9+9*3) sh = 9;
      e2 += sh;
      for (k=a; k!=z; k=(k+1) & MASK) {
         uint tmp = x[k] & ((1<<sh)-1);
         x[k] = (x[k]>>sh) + carry;
         carry = (1000000000>>sh) * tmp;
         if (k==a && !x[k]) {
            a = (a+1) & MASK;
            rp -= 9;
         }
      }
      if (carry) {
         if (((z+1) & MASK) != a) {
            x[z] = carry;
            z = (z+1) & MASK;
         } else x[(z-1) & MASK] |= 1;
      }
   }

   /* Assemble desired 64 bits into integer */
   u64int y = 0;
   int ov = 0;
   for (int i=0; i<3; i++) {
      uint d;
      if (((a+i) & MASK) == z) {
         x[z] = 0;
         z = (z+1) & MASK;
      }
      d = x[(a+i) & MASK];
      u64int prod = y * 1000000000ull, sum = prod + d;
      if (sum < prod) ov = 1;
      y = sum;
   }

   int tail = (z - ((a+3) & MASK)) & MASK,
       tail_nonzero = sticky,
       tail_gt_half = 0, tail_eq_half = 0;
   if (tail > 0) {
      uint t = x[(a+3) & MASK];
      int more = sticky;
      for (int n=1; n<tail && !more; n++)
         if (x[(a+3+n) & MASK]) more = 1;
      if (t || more) tail_nonzero = 1;
      if (t > 500000000 || (t == 500000000 && more))
         tail_gt_half = 1;
      else if (t == 500000000)
         tail_eq_half = 1;
   }

   u64int rbits = 0;
   if (ov) {
      y = BIT(63);
      ++e2;
      if (tail_nonzero) rbits = 1;
   } else if (tail_gt_half) {
      rbits = BIT(63) | 1;
   } else if (tail_eq_half) {
      rbits = BIT(63);
   } else if (tail_nonzero) {
      rbits = 1;
   }
   return normroundpack(sign, e2 + 0x403E, y, rbits);
}

static float80
hexfloat(const char **ps, bool sign) {
   const char *p = *ps, *start = p;
   int c, d;
   bool gotdig = 0, seen_dot = 0, started = 0, sticky = 0;
   int frac_digs = 0, sig_digs = 0, acc_digs = 0;
   s64int e2 = 0;
   struct u128 n = {00};

   for (;;) {
      if ((c = scget(&p)) == '.') {
         if (seen_dot) break;
         seen_dot = 1;
         continue;
      }
      if (c-'0' < 10U) d = c-'0';
      else if ((c|32)-'a' < 6U) d = (c|32)+10-'a';
      else break;
      gotdig = 1;
      if (seen_dot) frac_digs++;
      if (started || d) {
         started = 1;
         sig_digs++;
         if (acc_digs < 32) {
            n = u128shl(n.h, n.l, 4);
            n.l |= d;
            acc_digs++;
         } else if (d) sticky = 1;
      }
   }
   if ((c|32) == 'p') {
      s64int pe = scanexp(&p);
      if (pe == LLONG_MIN)
         scunget(&p, c), pe = 0;
      e2 = pe;
   } else {
      scunget(&p, c);
   }
   if (!gotdig) {
      *ps = start;
      return (float80){0};
   }
   *ps = p;
   if (!started) return (float80){.s=sign};
   if (e2 > 100000) e2 = 100000;
   if (e2 < -100000) e2 = -100000;
   n.l |= sticky;
   s64int exp2 = e2 - 4LL*frac_digs + 4LL*(sig_digs - acc_digs);
   int e = exp2 + 16510;
   return normroundpack(sign, e, n.h, n.l);
}

float80
strtof80(const char *s, char **eptr) {
   const char *p = s;
   const char *start;
   int c, i;
   while (aisspace(c = (uchar)*p)) ++p;
   bool sign = 0;
   if (c=='+' || c=='-')
      sign = (c=='-'), c = *++p;

   start = p;
   for (i=0; i<8 && (c|32)=="infinity"[i]; i++)
      if (i<7) c = *++p;
   if (i >= 3) {
      p = start + (i==8 ? 8 : 3);
      if (eptr) *eptr = (char *)p;
      return (float80){.s=sign, .e=0x7FFF, .m=BIT(63)};
   }
   if (i) p = start, c = (uchar)*p;

   start = p;
   for (i=0; i<3 && (c|32)=="nan"[i]; i++)
      if (i<2) c = *++p;
   if (i==3) {
      p = start + 3;
      if (*p == '(') {
         const char *q = p+1;
         while (aisdigit(*q) || aisalpha(*q) || *q == '_') ++q;
         if (*q == ')') p = q+1;
      }
      if (eptr) *eptr = (char *)p;
      return withsign(sign, F80NAN);
   }
   if (i) p = start, c = (uchar)*p;
   float80 x;
   bool ok;
   const char *q = p+2;
   if (*p == '0' && (p[1]|32) == 'x' && (aisxdigit(*q == '.' ? q[1] : *q))) {
      x = hexfloat(&q, sign);
      if ((ok = q != p+2)) p = q;
   } else {
      q = p, x = decfloat(&q, sign);
      if ((ok = q != p)) p = q;
   }
   if (eptr) *eptr = ok ? (char *)p : (char *)s;
   return x;
}

#endif
