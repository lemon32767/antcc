#include "ir.h"
#include "u_endian.h"
#include "u_bits.h"
#include <limits.h>

#ifdef __clang__
__attribute__((no_sanitize("float-cast-overflow"))) /* silence UBsan for float->int overflow */
#endif
static Ref
foldint(enum op op, enum irclass k, Ref lr, Ref rr) {
   s64int x;
   union {
      s64int s;
      u64int u;
   } l = {.s = intconval(lr)}, r = {.s = intconval(rr)};
   bool w = cls2siz[k] == 8;
   if (in_range(op, Odiv, Ourem)) assert(r.u != 0);
   typedef float fs;
   typedef double fd;
   float80 f80;
   switch (op) {
   case Ocopy: x = l.s; break;
   case Oneg:  x = -l.s; break;
   case Onot:  x = ~l.s; break;
#define CVTF2I(TF, TI) do { \
   TF f = contab.p[lr.i].TF; \
   if (f != f) x = 0;       \
   else x = (TI)f;          \
} while (0)
   case Ocvtf32s: if (w) CVTF2I(fs, s64int); else CVTF2I(fs, int);  break;
   case Ocvtf32u: if (w) CVTF2I(fs, u64int); else CVTF2I(fs, uint); break;
   case Ocvtf64s: if (w) CVTF2I(fd, s64int); else CVTF2I(fd, int);  break;
   case Ocvtf64u: if (w) CVTF2I(fd, u64int); else CVTF2I(fd, uint); break;
   case Ocvtf80s: f80 = flt80convalr(lr), x = w ? f80tol(f80)  : f80toi(f80); break;
   case Ocvtf80u: f80 = flt80convalr(lr), x = w ? f80toul(f80) : f80tou(f80); break;
#undef CVTF2I
   case Oexts8:  x = (schar)l.s; break;
   case Oextu8:  x = (uchar)l.s; break;
   case Oexts16: x = (short)l.s; break;
   case Oextu16: x = (ushort)l.s; break;
   case Oexts32: x = (int)l.s; break;
   case Oextu32: x = (uint)l.s; break;
   case Obswap16: x = bswap16(l.u); break;
   case Obswap32: x = bswap32(l.u); break;
   case Obswap64: x = bswap64(l.u); break;
   case Octz:    x = l.u ? ctz_nonzero(l.u) : 32<<w; break;
   case Oclz:    x = bclz(32<<w, l.u); break;
   case Oclrsb:  x = bclrsb(32<<w, l.s); break;
   case Opopcnt: x = popcnt(w ? l.u : (uint)l.u); break;
   case Oadd:  x = l.u + r.u; break;
   case Osub:  x = l.u - r.u; break;
   case Omul:  x = l.u * r.u; break;
   case Odiv:  if (r.s == -1 && (w ? l.s == LLONG_MIN : (int)l.s == INT_MIN)) x = l.s;
               else x = w ? l.s / r.s : (int)l.s / (int)r.s;
               break;
   case Oudiv: x = w ? l.u / r.u : (uint)l.u / (uint)r.u; break;
   case Orem:  if (r.s == -1 && (w ? l.s == LLONG_MIN : (int)l.s == INT_MIN)) x = 0;
               else x = w ? l.s % r.s : (int)l.s % (int)r.s;
               break;
   case Ourem: x = w ? l.u % r.u : (uint)l.u % (uint)r.u; break;
   case Oand:  x = l.u & r.u; break;
   case Oior:  x = l.u | r.u; break;
   case Oxor:  x = l.u ^ r.u; break;
   case Oshl:  x = l.u << (r.u & (w ? 63 : 31)); break;
   case Oslr:  x = w ? l.u >> (r.u&63) : (uint)l.u >> (r.u&31); break;
   case Osar:  x = w ? l.s >> (r.u&63) :  (int)l.s >> (r.u&31); break;
   case Oequ:  x = l.s == r.s; break;
   case Oneq:  x = l.s != r.s; break;
   case Olth:  x = l.s < r.s; break;
   case Ogth:  x = l.s > r.s; break;
   case Olte:  x = l.s <= r.s; break;
   case Ogte:  x = l.s >= r.s; break;
   case Oulth: x = l.u < r.u; break;
   case Ougth: x = l.u > r.u; break;
   case Oulte: x = l.u <= r.u; break;
   case Ougte: x = l.u >= r.u; break;
   default: assert(!"op?");
   }
   if (!w) x = (int)x;
   return mkintcon(k, x);
}

#define DEF_FOLDFLT(t,type,k)                                 \
static Ref                                                    \
foldflt##t(enum op op, Ref lr, Ref rr) {                      \
   int xi;                                                    \
   type x, l, r;                                              \
   switch (op) {                                              \
   case Ocopy: return lr;                                     \
   case Ocvts32f: x = (int)intconval(lr); goto Done;          \
   case Ocvtu32f: x = (uint)intconval(lr); goto Done;         \
   case Ocvts64f: x = (s64int)intconval(lr); goto Done;       \
   case Ocvtu64f: x = (u64int)intconval(lr); goto Done;       \
   case Ocvtf80f: x = f80tof##t(flt80convalr(lr)); goto Done; \
   default: break;                                            \
   }                                                          \
   l = fltconval_np(lr), r = fltconval_np(rr);                \
   switch (op) {                                              \
   case Oneg:  x = -l; break;                                 \
   case Ocvtf32f: x = (float)l; break;                        \
   case Ocvtf64f: x = (float)l; break;                        \
   case Oadd: x = l + r; break;                               \
   case Osub: x = l - r; break;                               \
   case Omul: x = l * r; break;                               \
   case Odiv: x = l / r; break;                               \
   case Oequ: xi = l == r; goto Cmp;                          \
   case Oneq: xi = l != r; goto Cmp;                          \
   case Olth: xi = l < r; goto Cmp;                           \
   case Ogth: xi = l > r; goto Cmp;                           \
   case Olte: xi = l <= r; goto Cmp;                          \
   case Ogte: xi = l >= r; Cmp: return mkref(RICON, xi);      \
   default: assert(!"op?");                                   \
   }                                                          \
Done: return mkfltcon_np(k, x);                               \
}
DEF_FOLDFLT(s,float,KF32) DEF_FOLDFLT(d,double,KF64)
static Ref
foldflt80(enum op op, Ref lr, Ref rr) {
   int xi;

   float80 x, l, r;
   switch (op) { default: break;
   case Ocopy: return lr;
   case Ocvtf32f:
   case Ocvtf64f: return mkflt80con(F80(fltconval_np(lr)));
   case Ocvts32f: x = F80((int)intconval(lr)); goto Done;
   case Ocvtu32f: x = F80((uint)intconval(lr)); goto Done;
   case Ocvts64f: x = F80((s64int)intconval(lr)); goto Done;
   case Ocvtu64f: x = F80((u64int)intconval(lr)); goto Done;
   }
   l = flt80convalr(lr), r = flt80convalr(rr);
   switch (op) { default: assert(!"op?");
   case Oneg: x = f80neg(l); break;
   case Oadd: x = f80add(l, r); break;
   case Osub: x = f80sub(l, r); break;
   case Omul: x = f80mul(l, r); break;
   case Odiv: x = f80div(l, r); break;
   case Oequ: xi = f80equ(l, r); goto Cmp;
   case Oneq: xi = !f80equ(l, r); goto Cmp;
   case Olth: xi = f80lth(l, r); goto Cmp;
   case Ogth: xi = f80gth(l, r); goto Cmp;
   case Olte: xi = f80lte(l, r); goto Cmp;
   case Ogte: xi = f80gte(l, r); Cmp: return mkref(RICON, xi);
   }
Done:
   return mkflt80con(x);
}

static Ref
foldflt(enum op op, enum irclass k, Ref l, Ref r) {
   assert(kisflt(k));
   static Ref(*const ftab[])(enum op, Ref, Ref) = {foldflts, foldfltd, foldflt80};
   return ftab[k-KF32](op,l,r);
}

bool
foldbinop(Ref *to, enum op op, enum irclass k, Ref l, Ref r) {
   if (!oisarith(op))
      return 0;
   if (!isnumcon(l) || !isnumcon(r)) return 0;
   if (in_range(op, Odiv, Ourem) && kisint(k) && intconval(r) == 0)
      return 0;
   if (kisint(k))
      *to = foldint(op, k, l, r);
   else
      *to = foldflt(op, k, l, r);
   return 1;
}

bool
foldunop(Ref *to, enum op op, enum irclass k, Ref a) {
   if (!isnumcon(a)) return 0;
   if (op != Ocopy && !oisarith(op))
      return 0;
   if (kisint(k))
      *to = foldint(op, k, a, ZEROREF);
   else
      *to = foldflt(op, k, a, ZEROREF);
   return 1;
}

/* vim:set ts=3 sw=3 expandtab: */
