#include "ir.h"

/* binary arithmetic builder with peephole optimizations */
Ref
irbinopf(Function *fn, enum op op, enum irclass k, Ref l, Ref r, enum insflags fl) {
   static const Ref ONE = {.t=RICON, .i=1};
   s64int iv;
   Ref c;

   if (foldbinop(&c, op, k, l, r))
      return c;

   if (opcommut[op] && isnumcon(l)) rswap(l, r);

   switch (op) {
   case Oadd:
      if (l.bits == ZEROREF.bits) return r; /* 0 + x ==> x */
      if (r.bits == ZEROREF.bits) return l; /* x + 0 ==> x */
      break;
   case Osub:
      if (r.bits == ZEROREF.bits) return l; /* x - 0 ==> x */
      if (kisint(k) && l.bits == r.bits) return ZEROREF; /* x - x ==> 0 */
      break;
   case Omul:
      if (isnumcon(l)) rswap(l, r); /* put const in rhs */
      if (kisflt(k)) break;
      if (r.bits == ZEROREF.bits) /* x * 0 ==> 0 */
         return ZEROREF;
      if (r.bits == ONE.bits) /* x * 1 ==> x */
         return l;
      if (isintcon(r) && ispo2(iv = intconval(r))) {
         /* x * 2^y ==> x << y */
         op = Oshl;
         r = mkref(RICON, ilog2(iv));
      } else if (isintcon(r) && intconval(r) == -1) {
         /* x * -1 ==> -x */
         op = Oneg;
         r.bits = 0;
      }
      break;
   case Odiv:
      if (kisflt(k)) break;
      if (r.bits == ONE.bits) /* x/1 ==> x */
         return l;
      if (isintcon(r) && intconval(r) == -1) {
         /* x / -1 ==> -x */
         op = Oneg;
         r.bits = 0;
      }
      break;
   case Oudiv:
      if (r.bits == ONE.bits) /* x/1 ==> x */
         return l;
      if (isintcon(r) && ispo2(iv = intconval(r))) {
         /* x / 2^y ==> x >> y */
         op = Oslr;
         r = mkref(RICON, ilog2(iv));
      }
      break;
   case Orem:
      if (r.bits == ONE.bits || (isintcon(r) && intconval(r) == -1)) {
         /* x % ±1 ==> 0 */
         return ZEROREF;
      }
      break;
   case Ourem:
      if (r.bits == ONE.bits) /* x % 1 ==> 0 */
         return ZEROREF;
      if (isintcon(r) && ispo2(iv = intconval(r))) {
         /* x % 2^y ==> x & 2^y-1 */
         op = Oand;
         r = mkintcon(k, iv - 1);
      }
      break;
   case Oand:
      if (isnumcon(l)) rswap(l, r); /* put const in rhs */
      if (r.bits == ZEROREF.bits) /* x & 0 ==> 0 */
         return ZEROREF;
      break;
   case Oior:
      if (isnumcon(l)) rswap(l, r); /* put const in rhs */
      if (r.bits == ZEROREF.bits) /* x | 0 ==> x */
         return l;
   case Oxor:
      if (isnumcon(l)) rswap(l, r); /* put const in rhs */
      if (r.bits == ZEROREF.bits) /* x ^ 0 ==> x */
         return l;
   case Oshl: case Osar: case Oslr:
      if (r.bits == ZEROREF.bits) /* x shift 0 ==> x */
         return l;
      break;
   case Oequ:
      if (r.bits == l.bits && kisint(k))
         return ONE;
      break;
   case Oneq:
      if (r.bits == l.bits && kisint(k))
         return ZEROREF;
      break;
   case Olth: case Ogth:
   case Olte: case Ogte:
      break;
   case Oulth:
      if (r.bits == ZEROREF.bits) /* x u< 0 ==> f */
         return ZEROREF;
      break;
   case Ougth:
      if (l.bits == ZEROREF.bits) /* 0 u> x ==> f */
         return ZEROREF;
      break;
   case Oulte:
      if (l.bits == ZEROREF.bits) /* 0 u<= x ==> t */
         return ONE;
      break;
   case Ougte:
      if (r.bits == ZEROREF.bits) /* x u>= 0 ==> t */
         return ONE;
      break;
   default:
      assert(!"binop?");
   }
   return fn ? addinstr(fn, mkinstr2(op, k, l, r, .f = fl)) : NOREF;
}

Ref
irbinop(Function *fn, enum op op, enum irclass k, Ref l, Ref r) {
   return irbinopf(fn, op, k, l, r, 0);
}

/* implements f32/f64 -> u64 conversion */
static Ref
cvtfu64(Function *fn, enum irclass from, Ref x) {
   Block *t, *f, *merge;
   Ref tmp, phiarg[2];
   /* if (x >= 2p63) cvtfXs(x - 2p63) ^ (1<<63) else cvtfXs(x) */
   Ref max = mkfltcon_np(from, 0x1.0p63);
   enum op cvt = from == KF32 ? Ocvtf32s : from == KF64 ? Ocvtf64s : Ocvtf80s;
   putcondbranch(fn, irbinop(fn, Ogte, from, x, max), t = newblk(fn), f = newblk(fn));

   useblk(fn, t);
   tmp = irbinop(fn, Osub, from, x, max);
   tmp = irunop(fn, cvt, KI64, tmp);
   phiarg[0] = irbinop(fn, Oxor, KI64, tmp, mkintcon(KI64, 1ull<<63));
   putbranch(fn, merge = newblk(fn));

   useblk(fn, f);
   phiarg[1] = irunop(fn, cvt, KI64, x);
   putbranch(fn, merge);

   useblk(fn, merge);
   return addphi(fn, KI64, phiarg);
}

/* implements u64 -> f32/f64 conversion */
static Ref
cvtu64f(Function *fn, enum irclass to, Ref x) {
   Block *t, *f, *merge;
   Ref t1, t2, phiarg[2];

   /* if ((s64)x >= 0) ... */
   putcondbranch(fn, irbinop(fn, Ogte, KI64, x, ZEROREF), t = newblk(fn), f = newblk(fn));

   useblk(fn, t);
   /*  -> cvts64f(x) */
   phiarg[0] = irunop(fn, Ocvts64f, to, x);
   putbranch(fn, merge = newblk(fn));

   useblk(fn, f);
   if (to < KF80) {
      /* else -> cvts64f((x>>1)|(x&1))*2 */
      t1 = irbinop(fn, Oslr, KI64, x, mkref(RICON, 1));
      t2 = irbinop(fn, Oand, KI64, x, mkref(RICON, 1));
      t1 = irbinop(fn, Oior, KI64, t1, t2);
      t1 = irunop(fn, Ocvts64f, to, t1);
      t1 = irbinop(fn, Oadd, to, t1, t1);
   } else {
      /* else -> cvts64f(x &~ BIT(63)) + 2.0^63 */
      t1 = irbinop(fn, Oand, KI64, x, mkintcon(KI64, ~BIT(63)));
      t1 = irunop(fn, Ocvts64f, to, t1);
      t1 = irbinop(fn, Oadd, to, t1, mkfltcon_np(KF80, 0x1.0p63));
   }
   phiarg[1] = t1;
   putbranch(fn, merge);

   useblk(fn, merge);
   return addphi(fn, to, phiarg);
}

Ref
irunopf(Function *fn, enum op op, enum irclass k, Ref a, enum insflags fl) {
   Ref c;
   Instr *ins = NULL;
   if (foldunop(&c, op, k, a))
      return c;
   if (a.t == RTMP) ins = &instrtab[a.i];
   switch (op) {
   case Oneg:
      if (ins && ins->op == Oneg) /* -(-x) ==> x */
         return ins->l;
      break;
   case Onot:
      if (ins && ins->op == Onot) /* ~(~x) ==> x */
         return ins->l;
      break;
   case Ocvtf32s: case Ocvtf32f: case Ocvtf64s:
   case Ocvtf64f: case Ocvts32f: case Ocvtu32f:
   case Ocvts64f: case Ocvtf80s: case Ocvtf80f:
      break;
   case Ocvtf32u: case Ocvtf64u: case Ocvtf80u:
      if (target.arch == ISx86_64 && k == KI64 && fn) {
         /* this should probably be handled in a separate "arithmetic-lowering" pass, earlier than isel
          */
         return cvtfu64(fn, op == Ocvtf32u ? KF32 : op == Ocvtf64u ? KF64 : KF80, a);
      }
      break;
   case Ocvtu64f:
      /* XXX see above */
      if (target.arch == ISx86_64 && fn)
         return cvtu64f(fn, k, a);
   case Oexts8: case Oextu8: case Oexts16: case Oextu16:
   case Oexts32: case Oextu32:
   case Ocopy:
      break;
   case Obswap16: case Obswap32: case Obswap64:
      break;
   case Octz: case Oclz: case Opopcnt: case Oclrsb:
      break;
   default: assert(!"unop?");
   }
   return fn ? addinstr(fn, mkinstr1(op, k, a, .f = fl)) : NOREF;
}

Ref
irunop(Function *fn, enum op op, enum irclass k, Ref a) {
   return irunopf(fn, op, k, a, 0);
}

int allocinstr(void);

Ref
addinstr(Function *fn, Instr ins) {
   int new = allocinstr();
   assert(fn->curblk != NULL);
   instrtab[new] = ins;
   adduse(fn->curblk, new, ins.l);
   adduse(fn->curblk, new, ins.r);
   vpush(&fn->curblk->ins, new);
   return mkref(RTMP, new);
}

Ref
foldaddinstr(Function *fn, Instr ins) {
   if (oisarith(ins.op)) {
      return ins.op < Oadd ? irunopf(fn, ins.op, ins.cls, ins.l, ins.f)
                           : irbinopf(fn, ins.op, ins.cls, ins.l, ins.r, ins.f);
   }
   return addinstr(fn, ins);
}

void
useblk(Function *fn, Block *blk) {
   extern int nerror;
   if (fn->curblk && nerror == 0) assert(fn->curblk->jmp.t && "never finished block");
   if (blk) assert(!blk->jmp.t && "reusing built block");
   if (blk && !blk->lprev) { /* initialize */
      blk->lnext = fn->entry;
      blk->lprev = fn->entry->lprev;
      blk->lprev->lnext = blk;
      blk->id = fn->nblk++;
      fn->entry->lprev = blk;
   }
   fn->curblk = blk;
}

Ref
addphi(Function *fn, enum irclass cls, Ref *r) {
   assert(fn->curblk);
   if (fn->curblk->npred == 0) return UNDREF;
   if (fn->curblk->npred == 1) /* 1-argument phi is identity */
      return *r;

   Ref *refs = NULL;
   xbgrow(&refs, fn->curblk->npred);
   memcpy(refs, r, fn->curblk->npred * sizeof *r);
   vpush(&phitab, refs);
   /*assert(fn->curblk->ins.n == 0);*/
   int new = allocinstr();
   instrtab[new] = mkinstr1(Ophi, cls, {.i=phitab.n-1});
   for (int i = 0; i < fn->curblk->npred; ++i) {
      adduse(fn->curblk, new, r[i]);
   }
   vpush(&fn->curblk->phi, new);
   return mkref(RTMP, new);
}

#define putjump(fn, j, _narg, arg0, arg1, T, F) \
   fn->curblk->jmp.t = j;                       \
   fn->curblk->jmp.narg = (_narg);              \
   fn->curblk->jmp.arg[0] = arg0;               \
   fn->curblk->jmp.arg[1] = arg1;               \
   fn->curblk->s1 = T;                          \
   fn->curblk->s2 = F;                          \
   fn->curblk = NULL;

void
putbranch(Function *fn, Block *blk) {
   assert(fn->curblk && blk);
   addpred(blk, fn->curblk);
   putjump(fn, Jb, 0, NOREF, NOREF, blk, NULL);
}

void
putcondbranch(Function *fn, Ref arg, Block *t, Block *f) {
   assert(fn->curblk && t && f);
   if (iscon(arg)) {
      bool truthy;
      if (isintcon(arg)) truthy = intconval(arg) != 0;
      else if (isfltcon(arg)) truthy = fltconval_np(arg) != 0.0;
      else if (isaddrcon(arg,0)) truthy = 1; /* XXX ok to assume symbols have non null addresses? */
      else goto Cond;
      putbranch(fn, truthy ? t : f);
   } else {
   Cond:
      adduse(fn->curblk, USERJUMP, arg);
      addpred(t, fn->curblk);
      addpred(f, fn->curblk);
      putjump(fn, Jb, 1, arg, NOREF, t, f);
   }
}

void
putreturn(Function *fn, Ref r0, Ref r1) {
   assert(fn->curblk);
   adduse(fn->curblk, USERJUMP, r0);
   adduse(fn->curblk, USERJUMP, r1);
   putjump(fn, Jret, !!r0.bits + !!r1.bits, r0, r1, NULL, NULL);
}

void
puttrap(Function *fn) {
   assert(fn->curblk);
   putjump(fn, Jtrap, 0, NOREF, NOREF, NULL, NULL);
}

static void
putswitchlinear(Function *fn, Ref sel, enum irclass k, IRSwitchCase *cs, uint n, Block *def) {
   for (uint i = 0; i < n; ++i) {
      IRSwitchCase *c = &cs[i];
      Block *next = i < n - 1 ? newblk(fn) : def;
      putcondbranch(fn, irbinop(fn, Oequ, k, sel, mkintcon(k, c->v)), c->b, next);
      if (next != def) useblk(fn, next);
   }
}

enum { LINEARSWITCHTHRESH = 5 };

static void
putswitchbtree(Function *fn, Ref sel, enum irclass k, IRSwitchCase *cs, uint n, Block *def) {
   while (n > LINEARSWITCHTHRESH) {
      uint m = n / 2;
      IRSwitchCase *c = &cs[m];
      Block *lt = newblk(fn), *ge = newblk(fn);

      /* if (sel < m) switch{c_lo..m-1} */
      putcondbranch(fn, irbinop(fn, Olth, k, sel, mkintcon(k, c->v)), lt, ge);
      useblk(fn, lt);
      putswitchbtree(fn, sel, k, cs, m, def);

      /* else if (sel == m) ->b */
      useblk(fn, ge);
      Block *right = newblk(fn);
      putcondbranch(fn, irbinop(fn, Oequ, k, sel, mkintcon(k, c->v)), c->b, right);

      /* else switch{m+1..c_hi} */
      useblk(fn, right);
      cs += m + 1, n -= m + 1; /* tail recurse */
   }
   putswitchlinear(fn, sel, k, cs, n, def);
}

void
putswitch(Function *fn, Ref sel, IRSwitchCase *cs, uint n, Block *bdefault, bool sorted) {
   enum irclass k = KI32;
   if (sel.t == RTMP) k = insrescls(instrtab[sel.i]);
   else if (iscon(sel)) k = concls(sel);
   assert(kisint(k));
   if (sorted && n > LINEARSWITCHTHRESH)
      putswitchbtree(fn, sel, k, cs, n, bdefault);
   else
      putswitchlinear(fn, sel, k, cs, n, bdefault);
}

#undef putjump

/* vim:set ts=3 sw=3 expandtab: */
