#include "c.h"
#include "ir.h"
#include "obj.h"
#include "u_endian.h"
#include <limits.h>

#define TYF80 (-2)
static int
forcenumtype(enum typetag tt) {
   if (tt == TYLDOUBLE) return targ_ldblbits == 80 ? TYF80 : TYDOUBLE;
   if (tt == TYPTR) return targ_64bit ? TYUVLONG : TYUINT;
   return tt;
}

s64int
intcast(enum typetag to, s64int x) {
   assert(isintt(to));
   if (to == TYBOOL) return !!x;
   int n = 8*targ_primsizes[to];
   if (n == 64) return x;
   x &= BIT(n) - 1;
   if (issignedt(to)) {
      int s = 64 - n;
      return (s64int)((u64int)x << s) >> s;
   }
   return x;
}

static inline float80 *
f80dup(CComp *cm, float80 f) { return anewcopy(&cm->exarena, float80, &f); }

bool
numcast(CComp *cm, Type ty, Expr *dst, const Expr *src) {
   enum typetag td = forcenumtype(scalartypet(ty)),
                ts = forcenumtype(scalartypet(src->ty));
   s64int isrc;
   Expr tmp;
   if (src == dst) tmp = *src, src = &tmp;

   if (td == TYF80 && !cm) return 0;
   assert(src->t == ENUMLIT);
#define TT(d,s) (td == d && ts == s)
   if (!ts || !td) return 0;
   else if (TT(TYFLOAT, TYFLOAT)) dst->fs = src->fs;
   else if (TT(TYFLOAT, TYDOUBLE)) dst->fs = src->fd;
   else if (TT(TYFLOAT, TYF80)) dst->fs = f80tofs(*src->f80);
   else if (TT(TYDOUBLE, TYFLOAT)) dst->fd = src->fs;
   else if (TT(TYDOUBLE, TYDOUBLE)) dst->fd = src->fd;
   else if (TT(TYDOUBLE, TYF80)) dst->fd = f80tofd(*src->f80);
   else if (TT(TYF80, TYFLOAT)) dst->f80 = f80dup(cm, F80(src->fs));
   else if (TT(TYF80, TYDOUBLE)) dst->f80 = f80dup(cm, F80(src->fd));
   else if (TT(TYF80, TYF80)) dst->f80 = src->f80;
   else if (TT(TYFLOAT, TYUVLONG)) dst->fs = src->u;
   else if (TT(TYDOUBLE, TYUVLONG)) dst->fd = src->u;
   else if (TT(TYF80, TYUVLONG)) dst->f80 = f80dup(cm, F80(src->u));
   else if (td == TYFLOAT) dst->fs = src->i;
   else if (td == TYDOUBLE) dst->fd = src->i;
   else if (td == TYF80) dst->f80 = f80dup(cm, F80(src->i));
   else if (TT(TYUVLONG, TYFLOAT)) dst->u = src->fs;
   else if (TT(TYUVLONG, TYDOUBLE)) dst->u = src->fd;
   else if (TT(TYUVLONG, TYF80)) dst->u = f80toul(*src->f80);
   else if (TT(TYBOOL, TYFLOAT)) dst->i = (bool) src->fs;
   else if (TT(TYBOOL, TYDOUBLE)) dst->i = (bool) src->fd;
   else if (TT(TYBOOL, TYF80)) dst->i = !f80equ(*src->f80, F80(0));
   else if (ts == TYFLOAT) { isrc = src->fs; goto Narrow; }
   else if (ts == TYDOUBLE) { isrc = src->fd; goto Narrow; }
   else if (ts == TYF80) { isrc = f80tol(*src->f80); goto Narrow; }
   else {
      isrc = src->i;
   Narrow:
      switch (td) {
      case TYINT128: case TYUINT128: /* NYI */ return 0;
      default:
         assert(isintt(td) && "bad cast?");
         dst->i = intcast(td, isrc);
      }
   }
#undef TT

   dst->t = ENUMLIT;
   dst->ty = ty;
   return 1;
}

static Expr *
lit2ssym(Expr *ex) {
   ex->ssym.sym = xcon2sym(expraddr(NULL, ex).i);
   ex->ssym.local = 1;
   ex->ssym.func = 0;
   ex->ssym.off = 0;
   ex->t = ESSYMREF;
   return ex;
}

static Expr
staticaddrof(CComp *cm, Expr *ex, enum evalmode mode) {
   Expr ret = { .ty = mkptrtype(ex->ty, ex->qual), .span = ex->span };
   if (ex->t == ESYM && ex->ty.t < NTYPETAG) {
      const Decl *decl = &declsbuf.p[ex->decl];
      if (decl->sym && (decl->scls & (SCAUTO|SCREGISTER|SCTHREADLOCAL)) == 0) {
         ret.t = ESSYMREF;
         ret.ssym.sym = decl->sym;
         ret.ssym.off = 0;
         ret.ssym.func = decl->ty.t == TYFUNC;
         ret.ssym.local = (decl->scls & SCSTATIC) || decl->isdef;
      }
   } else if (ex->t == EDEREF && eval(cm, ex->sub, EVSTATICINI)) {
      ret = *ex->sub;
   } else if (ex->t == EGETF && (ret = staticaddrof(cm, ex->sub, mode)).t) {
      if (ret.t == ESSYMREF) {
         ex->t = ESSYMREF;
         s64int off = (s64int) ret.ssym.off + ex->fld.off;
         if ((int) off != off) return ret.t = 0, ret;
         ret.ssym.off = off;
      } else if (ret.t == ENUMLIT) {
         ret.u += ex->fld.off;
      } else assert(0);
   } else if (ex->t == ESTRLIT || (mode == EVSTATICINI && ex->t == EINIT)) {
      ret = *lit2ssym(ex);
   } else if (ex->t == ENUMLIT || ex->t == ESSYMREF) ret = *ex;
   return ret;
}

static bool
isstaticlval(const Expr *ex, enum evalmode mode) {
   return ex->t == ESTRLIT || ex->t == ESSYMREF || (mode == EVSTATICINI && ex->t == EINIT);
}

static bool
truthy(const Expr *ex) {
   switch (ex->t) {
   default: assert(0 && "!scalar?");
   case ENUMLIT:
      if (!isflt(ex->ty)) return ex->u != 0;
      switch (forcenumtype(scalartypet(ex->ty))) { default: assert(!"?truthy type");
      case TYFLOAT: return ex->fs != 0.0f;
      case TYDOUBLE: return ex->fd != 0.0;
      case TYF80: return !f80equ(*ex->f80, F80(0));
      }
   case ESTRLIT: case ESSYMREF:
      return 1;
   }
}

static bool
unop(CComp *cm, Expr *ex, enum evalmode mode) {
   Expr *sub = ex->sub, ex2;

   if (mode >= EVSTATICINI && ex->t == EDEREF) {
      u64int off;
      uchar *p;
      uint len;
      uint csiz;
      /* HACK */
      if (sub->t == ESTRLIT) {
         /*  *"s"  */
         off = 0;
         p = sub->s.p, len = sub->s.n;
         csiz = typesize(typechild(sub->ty));
      StrRead:
         if (off > len) return 0;
         ex->t = ENUMLIT;
         ex->ty = mktype(TYINT);
         if (off == len) ex->u = 0;
         else if (csiz == 1) ex->u = p[off];
         else if (csiz == 2) ex->u = ((short *)p)[off];
         else if (csiz == 4) ex->u = ((int *)p)[off];
         return 1;
      } else if (sub->t == EADD && sub->sub[0].t == ESTRLIT && eval(cm, &sub->sub[1], EVINTCONST)) {
         /*  "s"[0]  */
         assert(sub->sub[1].t == ENUMLIT && isint(sub->sub[1].ty));
         off = sub->sub[1].u;
         p = sub->sub[0].s.p, len = sub->sub[0].s.n;
         csiz = typesize(typechild(sub->sub[0].ty));
         goto StrRead;
      } else if (sub->t == EADD && sub->sub[1].t == ESTRLIT && eval(cm, &sub->sub[0], EVINTCONST)) {
         /*  0["s"]  */
         assert(sub->sub[0].t == ENUMLIT && isint(sub->sub[0].ty));
         off = sub->sub[0].u;
         p = sub->sub[1].s.p, len = sub->sub[1].s.n;
         csiz = typesize(typechild(sub->sub[1].ty));
         goto StrRead;
      } else if (ex->ty.t == TYARRAY && eval(cm, sub, mode)) {
         sub->ty = ex->ty;
         *ex = *sub;
         return 1;
      } else return 0;
   } else if (ex->t == EADDROF) {
      assert(ex->ty.t == TYPTR);
      ex2 = staticaddrof(cm, ex->sub, mode);
      if (!ex2.t) return 0;
      ex2.span = ex->span;
      ex2.ty = ex->ty;
      *ex = ex2;
      return 1;
   } else if (ex->t == EGETF && !ex->fld.bitsiz) {
      /* <lvalue>.memb -> is an address lvalue if 'memb' is of array type */
      if (ex->ty.t == TYARRAY) {
         Expr ex2;
         if ((ex2 = staticaddrof(cm, ex->sub, mode)).t) {
            if (ex2.t == ENUMLIT) {
               ex->t = ENUMLIT;
               ex->u = ex2.u + ex->fld.off;
               return 1;
            } else {
               assert(ex2.t == ESSYMREF);
               ex->t = ESSYMREF;
               s64int off = (s64int) ex2.ssym.off + ex->fld.off;
               if ((int) off != off) return 0;
               ex->ssym = ex2.ssym;
               ex->ssym.off = off;
               return mode >= EVSTATICINI;
            }
         }
      }
      return 0;
   }
   if (!eval(cm, sub, mode)) {
      if (mode == EVINTCONST && isint(ex->ty) && ex->t == ECAST && isflt(sub->ty) && sub->t == ENUMLIT) {
         /* C11 allows 'float constants that are the immediate operands of casts' as
          * integer constant expressions */
      } else {
         return 0;
      }
   }
   switch (ex->t) {
   case ECAST:
      if (ex->ty.t == TYPTR && sub->t == ENUMLIT) {
         ex->t = ENUMLIT;
         ex->u = sub->u;
         return 1;
      } else if (isstaticlval(sub, mode)
       && (ex->ty.t == TYPTR || (isint(ex->ty) && typesize(ex->ty) == targ_primsizes[TYPTR]))) {
         /* ptr -> int */
         if (sub->t == ESTRLIT || sub->t == EINIT)
            lit2ssym(sub);
         sub->span = ex->span, sub->ty = ex->ty;
         *ex = *sub;
         return 1;
      }
      if (ex->ty.t == TYVOID) return eval(cm, ex->sub, mode);
      break;
   case EPLUS:
      break;
   case ENEG:
      if (sub->t != ENUMLIT) return 0;
      if (isint(sub->ty)) sub->u = -sub->u;
      else if (sub->ty.t == TYFLOAT) sub->fs = -sub->fs;
      else if (forcenumtype(sub->ty.t) == TYF80) {
         if (!cm) return 0;
         sub->f80 = f80dup(cm, f80neg(*sub->f80));
      } else assert(isflt(sub->ty)), sub->fd = -sub->fd;
      break;
   case ECOMPL:
      if (sub->t != ENUMLIT) return 0;
      assert(isint(sub->ty));
      sub->u = ~sub->u;
      break;
   case ELOGNOT:
      sub->u = !truthy(sub);
      sub->t = ENUMLIT;
      break;
   default:
      return 0;
   }
   if (sub->t != ENUMLIT || !numcast(cm, ex->ty, ex, sub)) return 0;
   return 1;
}

static bool
binop(CComp *cm, Expr *ex, enum evalmode mode) {
   Expr *a = &ex->sub[0], *b = &ex->sub[1];
   if (!eval(cm, a, mode)) return 0;
   Type opty;
   if (in_range(ex->t, EADD, ESHR))
      opty = ex->ty;
   else /* compare, logical, set (result type != operation type) */
      opty = cvtarith(a->ty, b->ty);
   if (isstaticlval(a, mode)) {
      if ((ex->t == EADD || ex->t == ESUB) && eval(cm, b, mode) && b->t == ENUMLIT) {
         assert(isint(b->ty));
         assert(in_range(a->ty.t, TYPTR, TYARRAY));
         if (a->t == ESTRLIT) {
            lit2ssym(a);
         } else assert(a->t == ESSYMREF);
         s64int addend = b->i * typesize(typechild(a->ty)),
               off = a->ssym.off + (u64int) (ex->t == EADD ? addend : -addend);
         ex->t = ESSYMREF;
         if ((int) off != off) return 0;
         ex->ssym = a->ssym;
         ex->ssym.off = off;
         return 1;
      }
      return 0;
   }

   enum { U = 0, S = 1<<8, FS = 1<<9, FD = 1<<10, FX = 1<<11 };
   enum typetag tt = forcenumtype(opty.t);
   if (tt == TYF80 && !cm) return 0;
   int op = (isintt(tt) && issignedt(tt))<<8 | (tt == TYFLOAT)<<9
          | (tt == TYDOUBLE)<<10 | (tt == TYF80)<<11 | ex->t;
   bool c;
   if (ex->t != ELOGAND && ex->t != ELOGIOR) {
      if (!numcast(cm, opty, a, a)) return 0;
      if (!eval(cm, b, mode) || !numcast(cm, opty, b, b)) return 0;
   }
   switch (op) {
   case EADD|U:
   case EADD|S: a->u += opty.t == TYPTR ? b->u * typesize(typechild(opty)) : b->u; break;
   case EADD|FS: a->fs += b->fs; break;
   case EADD|FD: a->fd += b->fd; break;
   case EADD|FX: a->f80 = f80dup(cm, f80add(*a->f80, *b->f80)); break;

   case ESUB|U:
   case ESUB|S: if (opty.t == TYPTR) {
                   assert(a->t == ENUMLIT && b->t == ENUMLIT);
                   Type base = typechild(ex->ty);
                   assert(!isincomplete(base) || base.t == TYVOID);
                   a->u = (a->u - b->u) / typesize(base);
                } else a->u -= b->u;
                break;
   case ESUB|FS: a->fs -= b->fs; break;
   case ESUB|FD: a->fd -= b->fd; break;
   case ESUB|FX: a->f80 = f80dup(cm, f80sub(*a->f80, *b->f80)); break;

   case EMUL|U:
   case EMUL|S: a->u *= b->u; break;
   case EMUL|FS: a->fs *= b->fs; break;
   case EMUL|FD: a->fd *= b->fd; break;
   case EMUL|FX: a->f80 = f80dup(cm, f80mul(*a->f80, *b->f80)); break;

   case EDIV|U: if (!b->u) return 0;
                a->u /= b->u;
                break;
   case EDIV|S: if (!b->i) return 0;
                if (a->i == LLONG_MIN && b->i == -1) break;
                a->i /= b->i;
                break;
   case EDIV|FS: a->fs /= b->fs; break;
   case EDIV|FD: a->fd /= b->fd; break;
   case EDIV|FX: a->f80 = f80dup(cm, f80div(*a->f80, *b->f80)); break;

   case EREM|U: if (!b->u) return 0;
                a->u %= b->u;
                break;
   case EREM|S: if (!b->i) return 0;
                if (a->i == LLONG_MIN && b->i == -1) a->i = 0;
                a->i %= b->i;
                break;

   case EBAND|U:
   case EBAND|S: a->u &= b->u; break;

   case EBIOR|U:
   case EBIOR|S: a->u |= b->u; break;

   case EXOR|U:
   case EXOR|S: a->u ^= b->u; break;

   case ESHL|S: if (a->i < 0) { /* UB, but it's fine? */ }
   case ESHL|U: if (b->u >= 8*targ_primsizes[opty.t]) return 0;
                a->u <<= b->u;
                break;

   case ESHR|U:  if (b->u >= 8*targ_primsizes[opty.t]) return 0;
                 a->u >>= b->i;
                 break;
   case ESHR|S:  if (b->u >= 8*targ_primsizes[opty.t]) return 0;
                 a->i >>= b->i;
                 break;

   case EEQU|U:
   case EEQU|S: a->u = a->u == b->u; break;
   case EEQU|FS: a->u = a->fs == b->fs; break;
   case EEQU|FD: a->u = a->fd == b->fd; break;
   case EEQU|FX: a->u = f80equ(*a->f80, *b->f80); break;

   case ENEQ|U:
   case ENEQ|S: a->u = a->u != b->u; break;
   case ENEQ|FS: a->u = a->fs != b->fs; break;
   case ENEQ|FD: a->u = a->fd != b->fd; break;
   case ENEQ|FX: a->u = !f80equ(*a->f80, *b->f80); break;

   case ELTH|U: a->u = a->u < b->u; break;
   case ELTH|S: a->u = a->i < b->i; break;
   case ELTH|FS: a->u = a->fs < b->fs; break;
   case ELTH|FD: a->u = a->fd < b->fd; break;
   case ELTH|FX: a->u = f80lth(*a->f80, *b->f80); break;

   case EGTH|U: a->u = a->u > b->u; break;
   case EGTH|S: a->u = a->i > b->i; break;
   case EGTH|FS: a->u = a->fs > b->fs; break;
   case EGTH|FD: a->u = a->fd > b->fd; break;
   case EGTH|FX: a->u = f80gth(*a->f80, *b->f80); break;

   case ELTE|U: a->u = a->u <= b->u; break;
   case ELTE|S: a->u = a->i <= b->i; break;
   case ELTE|FS: a->u = a->fs <= b->fs; break;
   case ELTE|FD: a->u = a->fd <= b->fd; break;
   case ELTE|FX: a->u = f80lte(*a->f80, *b->f80); break;

   case EGTE|U: a->u = a->u >= b->u; break;
   case EGTE|S: a->u = a->i >= b->i; break;
   case EGTE|FS: a->u = a->fs >= b->fs; break;
   case EGTE|FD: a->u = a->fd >= b->fd; break;
   case EGTE|FX: a->u = f80gte(*a->f80, *b->f80); break;

   case ELOGAND|U:
   case ELOGAND|S:
   case ELOGAND|FS:
   case ELOGAND|FD:
   case ELOGAND|FX:
      c = truthy(a);
      if (c) {
         if (!eval(cm, b, mode)) return 0;
         c = truthy(b);
      }
      a->u = c;
      break;

   case ELOGIOR|U:
   case ELOGIOR|S:
   case ELOGIOR|FS:
   case ELOGIOR|FD:
   case ELOGIOR|FX:
      c = truthy(a);
      if (!c) {
         if (!eval(cm, b, mode)) return 0;
         c = truthy(b);
      }
      a->u = c;
      break;
   default: return 0;
   }

   if (!in_range(ex->t, EADD, ESHR)) {
      a->t = ENUMLIT;
      a->ty = mktype(TYINT);
   }
   return numcast(cm, ex->ty, ex, a);
}

static bool
tryreadconst(CComp *cm, Expr *ex) {
   assert(ex->t == ESYM);
   const struct Decl *decl = &declsbuf.p[ex->decl];
   assert(decl->ty.bits == ex->ty.bits && isarith(ex->ty));
   if ((decl->scls & (SCAUTO|SCREGISTER)) || !decl->sym) return 0;
   enum section sec;
   uint off;
   if (!(sec = objhassym(decl->sym, &off)) || (sec != Stext && sec != Srodata))
      return 0;
   const uchar *dat = objsecdata(sec, off);
   int siz = targ_primsizes[scalartypet(decl->ty)];
   ex->t = ENUMLIT;
   enum { F = 1 << 6, S = 1 << 5 };
   switch (isflt(ex->ty)*F | issigned(ex->ty)*S | siz) {
   case S|1: ex->i = *(schar *)dat; break;
   case   1: ex->u = *(uchar *)dat; break;
   case S|2: ex->i = rd16targ(dat); break;
   case   2: ex->u = rd16targ(dat); break;
   case S|4: ex->i = rd32targ(dat); break;
   case   4: ex->u = rd32targ(dat); break;
   case S|8:
   case   8: ex->u = rd64targ(dat); break;
   case F|4: ex->fs = rdf32targ(dat); break;
   case F|8: ex->fd = rdf64targ(dat); break;
   case F|16: assert(type2cls[scalartypet(ex->ty)] == KF80);
              if (!cm) return 0;
              ex->f80 = f80dup(cm, f80dec(dat));
              break;
   default: assert(!"nyi");
   }
   return 1;
}

bool
eval(CComp *cm, Expr *ex, enum evalmode mode) {
   if (iscomplex(ex->ty)) return complexeval(cm, ex, mode);
   switch (ex->t) {
   case EGETF: goto Unop;
   case ESEQ:
      if (!eval(cm, &ex->sub[0], mode)) return 0;
      Span span = ex->span;
      *ex = ex->sub[1];
      ex->span = span;
      return eval(cm, ex, mode);
   case ECOND:
      if (!eval(cm, &ex->sub[0], mode)) return 0;
      span = ex->span;
      *ex = ex->sub[2-truthy(&ex->sub[0])];
      ex->span = span;
      return eval(cm, ex, mode);
   case EELVIS:
      if (!eval(cm, &ex->sub[0], mode)) return 0;
      span = ex->span;
      *ex = ex->sub[!truthy(&ex->sub[0])];
      ex->span = span;
      return eval(cm, ex, mode);
   case EINIT:
      for (InitElem *v = ex->init->vals; v; v = v->next) {
         if (!eval(cm, &v->ex, mode)) return 0;
      }
      return 1;
   case ENUMLIT:
      if (mode <= EVINTCONST) return !isflt(ex->ty);
      return 1;
   case ESYM:
      if (in_range(ex->ty.t, TYARRAY, TYFUNC)
       && mode >= EVSTATICINI) {
         Expr ex2 = staticaddrof(cm, ex, mode);
         if (ex2.t) {
            Type ty = ex->ty;
            *ex = ex2;
            ex->ty = ty;
            return 1;
         }
      } else if (mode == EVFOLD && isarith(ex->ty)) {
         return tryreadconst(cm, ex);
      }
      return 0;
   case ESTRLIT: case ESSYMREF:
      return mode >= EVSTATICINI;
   default:
      if (isunop(ex->t)) Unop: return unop(cm, ex, mode);
      if (isbinop(ex->t)) return binop(cm, ex, mode);
   }
   return 0;
}

/* vim:set ts=3 sw=3 expandtab: */
