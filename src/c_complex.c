#include "c.h"
#include "ir.h"
#include "u_chkarith.h"

typedef struct Ref2 { Ref a,b; } Ref2;
#define UNDREF2 (Ref2){UNDREF, UNDREF}

Ref
complex2scalar(Function *fn, Type to, const Expr *ex) {
   Ref2 c = compcomplexex(fn, ex, 0);
   if (!fn->curblk) return UNDREF;
   Type base = typechild(ex->ty);
   to.t = scalartypet(to);
   if (to.t == TYBOOL) { /* implicit != 0.0 */
      /* meh */
      Ref r = scalarcvt(fn, mktype(TYBOOL), base, c.a),
          i = scalarcvt(fn, mktype(TYBOOL), base, c.b);
      return irbinop(fn, Oior, KI32, r, i);
   } else {
      return scalarcvt(fn, to, base, c.a);
   }
}

Ref2
cvt2complex(Function *fn, Type base, const Expr *ex) {
   assert(isscalar(base) && isflt(base));
   if (iscomplex(ex->ty)) {
      Ref2 c = compcomplexex(fn, ex, 0);
      if (!fn->curblk) return UNDREF2;
      Type base2 = typechild(ex->ty);
      if (base2.bits != base.bits) {
         c.a = scalarcvt(fn, base, base2, c.a);
         c.b = scalarcvt(fn, base, base2, c.b);
      }
      return c;
   }
   return (Ref2){scalarcvt(fn, base, ex->ty, exprvalue(fn, ex)), mkfltcon_np(type2cls[base.t], 0)};
}

Ref2
complexload(Function *fn, Type base, Ref adr, bool volatyl) {
   if (!fn->curblk) return UNDREF2;
   assert(isscalar(base) && isflt(base));
   return (Ref2){
      genload(fn, base, adr, volatyl),
      genload(fn, base, genptroffk(fn, adr, targ_primsizes[base.t]), volatyl)
   };
}

void
complexstore(Function *fn, Type base, Ref adr, Ref2 c, bool volatyl) {
   if (!fn->curblk) return;
   assert(isscalar(base) && isflt(base));
   genstore(fn, base, adr, c.a, volatyl);
   genstore(fn, base, genptroffk(fn, adr, targ_primsizes[base.t]), c.b, volatyl);
}

Ref
complex2addr_cvt(Function *fn, Type to, const Expr *ex) {
   assert(iscomplex(to));
   if (ex->ty.bits == to.bits && islvalue(ex))
      return expraddr(fn, ex);
   Type base = typechild(to);
   Ref2 uv = cvt2complex(fn, base, ex);
   if (!fn->curblk) return UNDREF;
   Ref r = addinstr(fn, mkalloca(targ_primsizes[base.t]*2, targ_primalign[base.t]));
   complexstore(fn, base, r, uv, 0);
   return r;
}

Ref2
compcomplexex(Function *fn, const Expr *ex, bool discard) {
   if (!fn->curblk) return UNDREF2;
   static const Ref2 NIL = { 0 };
   assert(iscomplex(ex->ty));
   Type sty = typechild(ex->ty);
   assert(isflt(sty));
   enum irclass cls = type2cls[sty.t];
   const Expr *sub = ex->sub;
   Ref adr, r;
   Ref2 q, w, z;
   Type ty;
   enum op op;
   Block *tr, *fl, *end;
   switch (ex->t) {
   case ENUMLIT: /* imaginary literal e.g. 1.0iF */
      if (discard) return NIL;
      return (Ref2){mkfltcon_np(cls,0),
                    (cls == KF32 ? mkfltscon(ex->fs)
                   : cls == KF64 ? mkfltdcon(ex->fd)
                   : cls == KF80 ? mkflt80con(*ex->f80)
                   : (assert(0),UNDREF))};
   case ECMPLXLIT:
      if (discard) return NIL;
      switch (cls) { default: assert(0);
      case KF32: return (Ref2){mkfltscon(ex->cfs[0]), mkfltscon(ex->cfs[1])};
      case KF64: return (Ref2){mkfltdcon(ex->cfd[0]), mkfltdcon(ex->cfd[1])};
      case KF80: return (Ref2){mkflt80con(ex->f80[0]), mkflt80con(ex->f80[1])};
      }
   case ESYM:
      if (discard && !(ex->qual & QVOLATILE)) return NIL;
      adr = expraddr(fn, ex);
   Load:
      return complexload(fn, sty, adr, ex->qual & QVOLATILE);
   case EVAARG:
      adr = builtin_va_arg_comp(fn, ex, discard);
      if (discard) return NIL;
      goto Load;
   case EGETF:
      if (discard && !(ex->qual & QVOLATILE)) return NIL;
      adr = expraddr(fn, ex);
      goto Load;
   case ECAST:
      /* fallthru */
   case EPLUS:
      if (discard) {
         expreffects(fn, sub);
         return NIL;
      }
      return cvt2complex(fn, sty, sub);
   case ENEG:
      q = compcomplexex(fn, sub, discard);
      if (discard) return q;
      assert(sub->ty.bits == ex->ty.bits);
      if (!fn->curblk) return UNDREF2;
      return (Ref2){irunop(fn, Oneg, cls, q.a), irunop(fn, Oneg, cls, q.b)};
   case EDEREF:
      discard &= (ex->qual & QVOLATILE) == 0;
      adr = compileexpr(fn, sub, discard);
      if (discard) return NIL;
      goto Load;
   case ESUB:
      op = Osub;
      goto Additive;
   case EADD:
      op = Oadd;
   Additive:
      if (discard) {
         expreffects(fn, &sub[0]), expreffects(fn, &sub[1]);
         return NIL;
      }
      q = cvt2complex(fn, sty, &sub[0]);
      w = cvt2complex(fn, sty, &sub[1]);
      if (!fn->curblk) return UNDREF2;
      /* per ISO C, must avoid unnecessarily addition of constant 0.0, not a NO-OP in IEE754 */
      if (iscomplex(sub[0].ty) && iscomplex(sub[1].ty)) { /* complex +/- complex */
         return (Ref2){
            irbinop(fn, op, cls, q.a, w.a),
            irbinop(fn, op, cls, q.b, w.b),
         };
      } else if (iscomplex(sub[0].ty)) { /* complex +/- real */
         return (Ref2){ irbinop(fn, op, cls, q.a, w.a), q.b };
      } else { /* real +/- complex */
         return (Ref2){
            irbinop(fn, op, cls, q.a, w.a),
            op == Oadd ? w.b : irunop(fn, Oneg, cls, w.b),
         };
      }
   case EMUL:
      if (discard) {
         expreffects(fn, &sub[0]), expreffects(fn, &sub[1]);
         return NIL;
      }
      int swp = 0;
      if (iscomplex(sub[0].ty) && !iscomplex(sub[1].ty)) { /* complex * real */
      Scale:
         q = cvt2complex(fn, sty, &sub[swp]);
         r = scalarcvt(fn, sty, sub[swp^1].ty, exprvalue(fn, &sub[swp^1]));
         if (!fn->curblk) return UNDREF2;
         return (Ref2){
            irbinop(fn, Omul, cls, q.a, r),
            irbinop(fn, Omul, cls, q.b, r),
         };
      } else if (!iscomplex(sub[0].ty) && iscomplex(sub[1].ty)) { /* real * complex */
         swp = 1;
         goto Scale;
      } else RuntimeCall: { /* complex * complex */
         /* call runtime function */
         static const char *rtfn[][3] = {
            {"__mulsc3", "__muldc3", "__mulxc3"},
            {"__divsc3", "__divdc3", "__divxc3"},
         };
         Instr ins = {Ocall, KPTR};
         IRType typ = mkirtype(ex->ty);
         q.a = complex2addr_cvt(fn, ex->ty, &sub[0]);
         q.b = complex2addr_cvt(fn, ex->ty, &sub[1]);
         if (!fn->curblk) return UNDREF2;
         addinstr(fn, mkarginstr(typ, q.a));
         addinstr(fn, mkarginstr(typ, q.b));
         ins.l = mksymref(intern(rtfn[ex->t == EDIV][type2cls[sty.t] - KF32]), SFUNC);
         ins.r = mkcallarg(mkirtype(ex->ty), 2, -1);
         adr = addinstr(fn, ins);
         goto Load;
      }
   case EDIV:
      if (discard) {
         expreffects(fn, &sub[0]), expreffects(fn, &sub[1]);
         return NIL;
      }
      if (iscomplex(sub[0].ty) && !iscomplex(sub[1].ty)) { /* complex / real */
         q = cvt2complex(fn, sty, &sub[0]);
         r = scalarcvt(fn, sty, sub[1].ty, exprvalue(fn, &sub[1]));
         if (!fn->curblk) return UNDREF2;
         return (Ref2){
            irbinop(fn, Odiv, cls, q.a, r),
            irbinop(fn, Odiv, cls, q.b, r),
         };
      } else { /* any / complex */
         goto RuntimeCall;
      }
   case ESET:
      assert(sub[0].ty.bits == ex->ty.bits);
      q = cvt2complex(fn, sty, &sub[1]);
      adr = expraddr(fn, &sub[0]);
      if (!fn->curblk) return UNDREF2;
      complexstore(fn, sty, adr, q, sub[0].qual & QVOLATILE);
      return q;
   case EPREINC:
   case EPOSTINC:
   case EPREDEC:
   case EPOSTDEC:
      assert(ex->ty.bits == sub->ty.bits);
      adr = expraddr(fn, sub);
      if (!fn->curblk) return UNDREF2;
      q = complexload(fn, sty, adr, sub->qual & QVOLATILE);
      w.a = irbinop(fn, ex->t < EPREDEC ? Oadd : Osub, cls, q.a, mkfltcon_np(cls, 1.0));
      w.b = q.b;
      complexstore(fn, sty, adr, w, sub->qual & QVOLATILE);
      return (ex->t == EPREINC || ex->t == EPREDEC) ? w : q;
   case ESETMUL:
   case ESETDIV:
   case ESETSUB:
   case ESETADD:
      ty = cvtarith(sub[0].ty, sub[1].ty);
      adr = expraddr(fn, &sub[0]);
      w = cvt2complex(fn, sty, &sub[1]);
      if (!fn->curblk) return UNDREF2;
      q = compcomplexex(fn,
            &mkexpr(ex->t - ESETADD + EADD, ex->span, ty, .sub = (Expr *)sub), 0);
      if (sub[0].ty.bits == sub[1].ty.bits) {
         complexstore(fn, sty, adr, q, sub[0].qual & QVOLATILE);
      } else {
         Type to = typechild(sub[0].ty), from = typechild(ty);
         w.a = scalarcvt(fn, to, from, q.a);
         w.b = scalarcvt(fn, to, from, q.b);
         complexstore(fn, sty, adr, w, sub[0].qual & QVOLATILE);
      }
      return q;
   case ECALL:
      adr = compilecall(fn, ex);
      if (discard) return NIL;
      goto Load;
   case ECOND:
      for (bool c; knowntruthy(&c, &ex->sub[0]);) {
         if (discard) {
            expreffects(fn, &ex->sub[2-c]);
            return NIL;
         }
         return cvt2complex(fn, sty, &ex->sub[2-c]);
      }
      Ref2 phiarg[2] = {0};
      int nphiarg = 0;
      condjump(fn, &sub[0], tr = newblk(fn), fl = newblk(fn));
      useblk(fn, tr);
      q = cvt2complex(fn, sty, &sub[1]);
      end = newblk(fn);
      if (fn->curblk) {
         putbranch(fn, end);
         phiarg[nphiarg++] = q;
      }
      useblk(fn, fl);
      w = cvt2complex(fn, sty, &sub[2]);
      if (fn->curblk) {
         putbranch(fn, end);
         phiarg[nphiarg++] = w;
      }
      useblk(fn, end);
      if (discard) return NIL;
      z.a = addphi(fn, cls, (Ref[2]){phiarg[0].a, phiarg[1].a});
      z.b = addphi(fn, cls, (Ref[2]){phiarg[0].b, phiarg[1].b});
      return z;
   case EELVIS:
      for (bool c; knowntruthy(&c, &ex->sub[0]);) {
         if (discard) {
            if (!c) expreffects(fn, &ex->sub[1]);
            return NIL;
         }
         return cvt2complex(fn, sty, &ex->sub[c^1]);
      }
      if (discard) {
         condjump(fn, &sub[0], end = newblk(fn), fl = newblk(fn));
         useblk(fn, fl);
         expreffects(fn, &sub[1]);
         if (fn->curblk)
            putbranch(fn, end);
         useblk(fn, end);
         return NIL;
      } else {
         Ref2 lhs;
         Ref cnd = UNDREF;
         nphiarg = 0;
         if (iscomplex(sub[0].ty)) {
            Type lbase = typechild(sub[0].ty);
            lhs = compcomplexex(fn, &sub[0], 0);
            Ref lr = scalarcvt(fn, mktype(TYBOOL), lbase, lhs.a),
                li = scalarcvt(fn, mktype(TYBOOL), lbase, lhs.b);
            if (fn->curblk) {
               cnd = irbinop(fn, Oior, KI32, lr, li);
               if (lbase.bits != sty.bits) {
                  lhs.a = scalarcvt(fn, sty, lbase, lhs.a);
                  lhs.b = scalarcvt(fn, sty, lbase, lhs.b);
               }
               phiarg[nphiarg++] = lhs;
            }
         } else {
            Ref lv = exprvalue(fn, &sub[0]);
            cnd = lv;
            lhs.a = scalarcvt(fn, sty, sub[0].ty, lv);
            lhs.b = mkfltcon_np(cls, 0.0);
            if (fn->curblk)
               phiarg[nphiarg++] = lhs;
         }
         if (!fn->curblk) return UNDREF2;
         putcondbranch(fn, cnd, end = newblk(fn), fl = newblk(fn));
         useblk(fn, fl);
         w = cvt2complex(fn, sty, &sub[1]);
         if (fn->curblk) {
            phiarg[nphiarg++] = w;
            putbranch(fn, end);
         }
         useblk(fn, end);
         z.a = addphi(fn, cls, (Ref[2]){phiarg[0].a, phiarg[1].a});
         z.b = addphi(fn, cls, (Ref[2]){phiarg[0].b, phiarg[1].b});
         return z;
      }
   case ESEQ:
      expreffects(fn, &sub[0]);
      return compcomplexex(fn, &sub[1], discard);
   case EIRVALUE:
      if (fn->curblk && ex->irref.blk) {
         putbranch(fn, (*ex->irref.blk)[0]);
         useblk(fn, (*ex->irref.blk)[1]);
      }
      if (discard) return NIL;
      return complexload(fn, sty, (Ref){.bits = ex->irref.bits}, 0);
   default: assert(!"nyi cmplx expr");
   }
}

/** compile time complex evaluation avoids using host's _Complex (not universally
 *  supported by every compiler) */

enum { TYF80 = -2 };
static int
hwtype(Type ty) {
   if (scalartypet(ty) == TYLDOUBLE) return targ_ldblbits == 80 ? TYF80 : TYDOUBLE;
   return assert(isflt(ty)), ty.t;
}
#define TGDO(base,c32,c64,c80) do switch (hwtype(base)) {                 \
   case TYFLOAT:c32;break; case TYDOUBLE:c64;break; case TYF80:c80;break; \
} while(0)
#define Fi2 for (int i=0;i<2;++i)

union Cmplx { float s[2]; double d[2]; float80 x[2]; };

static bool
cmplxpart(CComp *cm, union Cmplx *z, Type base, const Expr *src, int im) {
   assert(src->t == ENUMLIT);
   Expr tmp;
   if (!numcast(cm, base, &tmp, src)) return 0;
   TGDO(base, z->s[im] = tmp.fs,
              z->d[im] = tmp.fd,
              z->x[im] = *tmp.f80);
   return 1;
}

static bool
cmplxparts(CComp *cm, union Cmplx *z, const Expr *ex, Type tobase) {
   assert(iscomplex(ex->ty) && !iscomplex(tobase));
   Type sty = typechild(ex->ty);
   float80 zero = F80(0);
   Expr re = mkexpr(ENUMLIT, ex->span, sty, ), im = re;
   if (ex->t == ENUMLIT) TGDO(sty,
      (re.fs = 0.0f, im.fs = ex->fs),
      (re.fd = 0.0, im.fd = ex->fd),
      (re.f80 = &zero, im.f80 = ex->f80));
   else if (ex->t == ECMPLXLIT) TGDO(sty,
      (re.fs = ex->cfs[0], im.fs = ex->cfs[1]),
      (re.fd = ex->cfd[0], im.fd = ex->cfd[1]),
      (re.f80 = &ex->f80[0], im.f80 = &ex->f80[1]));
   else return 0;
   return cmplxpart(cm, z, tobase, &re, 0) && cmplxpart(cm, z, tobase, &im, 1);
}

static bool
cmplxoperand(CComp *cm, union Cmplx *z, Expr *ex, Type base, enum evalmode mode) {
   if (!eval(cm, ex, mode)) return 0;
   if (iscomplex(ex->ty)) return cmplxparts(cm, z, ex, base);
   assert(ex->t == ENUMLIT);
   if (!cmplxpart(cm, z, base, ex, 0)) return 0;
   TGDO(base, z->s[1] = 0.0f,
              z->d[1] = 0.0,
              z->x[1] = F80(0));
   return 1;
}

static bool
binop(CComp *cm, union Cmplx *z, Expr *a, Expr *b, Type base, enum evalmode mode, enum exprkind op) {
   union Cmplx az, bz;
   bool ca = iscomplex(a->ty), cb = iscomplex(b->ty);
   if (op != EADD && op != ESUB) /* TODO multiplicative. could use libantrt1 routines */
      return 0;
   if (!cmplxoperand(cm, &az, a, base, mode) || !cmplxoperand(cm, &bz, b, base, mode))
      return 0;
   if (!ca && cb) { /* real +/- complex */
      *z = bz;
      TGDO(base, (z->s[0] = op == EADD ? az.s[0] + bz.s[0] : az.s[0] - bz.s[0],
                  z->s[1] = op == EADD ? bz.s[1] : -bz.s[1]),
                 (z->d[0] = op == EADD ? az.d[0] + bz.d[0] : az.d[0] - bz.d[0],
                  z->d[1] = op == EADD ? bz.d[1] : -bz.d[1]),
                 (z->x[0] = op == EADD ? f80add(az.x[0], bz.x[0]) : f80sub(az.x[0], bz.x[0]),
                  z->x[1] = op == EADD ? bz.x[1] : f80neg(bz.x[1])));
   } else if (ca && !cb) { /* complex +/- real */
      *z = az;
      TGDO(base, z->s[0] = op == EADD ? az.s[0] + bz.s[0] : az.s[0] - bz.s[0],
                 z->d[0] = op == EADD ? az.d[0] + bz.d[0] : az.d[0] - bz.d[0],
                 z->x[0] = op == EADD ? f80add(az.x[0], bz.x[0]) : f80sub(az.x[0], bz.x[0]));
   } else { /* complex +/- complex */
      TGDO(base, Fi2(z->s[i] = op == EADD ? az.s[i] + bz.s[i] : az.s[i] - bz.s[i]),
                 Fi2(z->d[i] = op == EADD ? az.d[i] + bz.d[i] : az.d[i] - bz.d[i]),
                 Fi2(z->x[i] = op == EADD ? f80add(az.x[i], bz.x[i]) : f80sub(az.x[i], bz.x[i])));
   }
   return 1;
}

static void
mkcmplxexpr(CComp *cm, Expr *ex, union Cmplx z) {
   Type base = typechild(ex->ty), ty = ex->ty;
   *ex = mkexpr(ECMPLXLIT, ex->span, ty, );
   TGDO(base, memcpy(ex->cfs, z.s, 2*4),
              memcpy(ex->cfd, z.d, 2*8),
              ex->f80 = anewcopyn(&cm->exarena, float80, z.x, 2));
}

bool
complexeval(CComp *cm, Expr *ex, enum evalmode mode) {
   union Cmplx w;
   Type base = typechild(ex->ty);
   if (mode <= EVINTCONST) return 0;
   switch (ex->t) {
   case ENUMLIT: case ECMPLXLIT:
      return 1;
   case ECAST: /* real/complex -> complex, rounding to the target base */
      if (!cmplxoperand(cm, &w, ex->sub, base, mode)) return 0;
      return mkcmplxexpr(cm, ex, w), 1;
   case ENEG:
      if (!cmplxoperand(cm, &w, ex->sub, base, mode)) return 0;
      TGDO(base, Fi2 w.s[i] = -w.s[i],
                 Fi2 w.d[i] = -w.d[i],
                 Fi2 w.x[i] = f80neg(w.x[i]));
      return mkcmplxexpr(cm, ex, w), 1;
   default:
      if (!isbinop(ex->t) || !binop(cm, &w, &ex->sub[0], &ex->sub[1], base, mode, ex->t))
         return 0;
      return mkcmplxexpr(cm, ex, w), 1;
   }
}
