#include "c.h"
#include "ir.h"

static const Type ANYTYPE = { .bits = -1u };

static bool
callcheck(const Span *span, int nparam, const Type *param, int narg, Expr *args) {
   bool ok = 1;
   for (int i = 0, n = narg < nparam ? narg : nparam; i < n; ++i) {
      if (param[i].bits != ANYTYPE.bits
       && (!assigncheck(typedecay(param[i]), &args[i]) || (iscomplex(args[i].ty) && !iscomplex(param[i]))))
      {
         ok = 0;
         error(&args[i].span, "arg #%d of type '%ty' is incompatible with '%ty'",
               i, args[i].ty, param[i]);
      }
   }

   if (narg > nparam) {
      error(&args[nparam].span, "too many args to builtin function taking %d params", nparam);
      ok = 0;
   } else if (narg < nparam) {
      error(span, "not enough args to builtin function taking %d param%s", nparam,
            nparam != 1 ? "s" : "");
      ok = 0;
   }
   return ok;
}

#define DEF_FNLIKE_SEMA(name, retty, ...)                                      \
   static bool                                                                 \
   name##_sema(CComp *cm, Expr *ex) {                                          \
      Type par[] = { {{0}}, __VA_ARGS__ };                                     \
      ex->ty = retty;                                                          \
      return callcheck(&ex->span, countof(par)-1, par+1, ex->narg, ex->sub+1); \
   }

/* __builtin_va_start */
static bool
va_start_sema(CComp *cm, Expr *ex) {
   ex->ty = mktype(TYVOID);
   int narg = ex->narg;
   if (narg == 2) narg = 1; /* ignore arg #2 */
   return callcheck(&ex->span, 1, &cvalistty, narg, ex->sub+1);
}
static Ref
va_start_comp(Function *fn, Expr *ex, bool discard) {
   assert(ex->t == ECALL && ex->narg <= 2);
   assert(typedecay(ex->sub[1].ty).bits == typedecay(cvalistty).bits);
   if (!typedata[fn->fnty.dat].variadic)
      error(&ex->span, "va_start used in non-variadic function");
   if (ex->narg == 1) /* compile but discard arg #2 */
      expreffects(fn, &ex->sub[2]);
   addinstr(fn, mkinstr1(Ovastart, 0, exprvalue(fn, &ex->sub[1])));
   return NOREF;
}

/* __builtin_va_end */
static bool
va_end_sema(CComp *cm, Expr *ex) {
   ex->ty = mktype(TYVOID);
   return callcheck(&ex->span, 1, &cvalistty, ex->narg, ex->sub+1);
}

static Ref
va_end_comp(Function *fn, Expr *ex, bool discard) {
   return NOREF;
}

/* __builtin_va_copy */
DEF_FNLIKE_SEMA(va_copy, mktype(TYVOID), cvalistty, cvalistty)
static Ref
va_copy_comp(Function *fn, Expr *ex, bool discard) {
   IRType typ = mkirtype(cvalistty.t == TYARRAY ? typechild(cvalistty) : cvalistty);
   for (int i = 1; i <= 2; ++i)
      assert(typedecay(ex->sub[i].ty).bits == typedecay(cvalistty).bits);
   Ref dst = exprvalue(fn, &ex->sub[1]), src = exprvalue(fn, &ex->sub[2]);
   addinstr(fn, mkarginstr(typ, dst));
   addinstr(fn, mkarginstr(typ, src));
   addinstr(fn, mkintrin(INstructcopy, 0, 2));
   return NOREF;
}

/* __builtin_trap */
DEF_FNLIKE_SEMA(trap, mktype(TYVOID), )
static Ref
trap_comp(Function *fn, Expr *ex, bool discard) {
   puttrap(fn);
   useblk(fn, newblk(fn)); /* unreachable block, but simplifies expr codegen */
   return NOREF;
}

/* __builtin_unreachable */
DEF_FNLIKE_SEMA(unreachable, mktype(TYVOID), )
static Ref
unreachable_comp(Function *fn, Expr *ex, bool discard) {
   /* just compile to a trap, don't have poison values/control flow */
   return trap_comp(fn, ex, discard);
}

/* __builtin_bswap16 */
DEF_FNLIKE_SEMA(bswap16, mktype(TYUSHORT), mktype(TYUSHORT))
static Ref
bswap16_comp(Function *fn, Expr *ex, bool discard) {
   assert(isint(ex->ty));
   Ref x = compileexpr(fn, &ex->sub[1], discard);
   if (discard) return NOREF;
   return irunop(fn, Obswap16, KI32, scalarcvt(fn, ex->ty, ex->sub[1].ty, x));
}
/* __builtin_bswap32 */
DEF_FNLIKE_SEMA(bswap32, mktype(TYUINT), mktype(TYUINT))
static Ref
bswap32_comp(Function *fn, Expr *ex, bool discard) {
   assert(isint(ex->ty));
   Ref x = compileexpr(fn, &ex->sub[1], discard);
   if (discard) return NOREF;
   return irunop(fn, Obswap32, KI32, scalarcvt(fn, ex->ty, ex->sub[1].ty, x));
}
/* __builtin_bswap64 */
DEF_FNLIKE_SEMA(bswap64, mktype(TYUVLONG), mktype(TYUVLONG))
static Ref
bswap64_comp(Function *fn, Expr *ex, bool discard) {
   assert(isint(ex->ty));
   Ref x = compileexpr(fn, &ex->sub[1], discard);
   if (discard) return NOREF;
   return irunop(fn, Obswap64, KI64, scalarcvt(fn, ex->ty, ex->sub[1].ty, x));
}

/* __builtin_constant_p */
DEF_FNLIKE_SEMA(constant_p, mktype(TYINT), ANYTYPE)
static Ref
constant_p_comp(Function *fn, Expr *ex, bool discard) {
   if (discard) return NOREF;
   ex = &ex->sub[1];
   if (eval(ex, EVFOLD) && isarith(ex->ty)) return mkref(RICON, 1);
   /* XXX: this only performs peephole optimizations, not backend level,
    *      misses things that might be actually constant after -O2. */
   Block *next = newblk(fn);
   putbranch(fn, next);
   useblk(fn, newblk(fn));
   Ref r = exprvalue(fn, ex);
   puttrap(fn);
   useblk(fn, next);
   return mkref(RICON, isnumcon(r));
}

/* __builtin_expect (stub) */
DEF_FNLIKE_SEMA(expect, mktype(TYLONG), mktype(TYLONG), mktype(TYLONG))
static Ref
expect_comp(Function *fn, Expr *ex, bool discard) {
   return compileexpr(fn, &ex->sub[1], discard);
}

/* __builtin_alloca */
DEF_FNLIKE_SEMA(alloca, mkptrtype(mktype(TYVOID), /*qual*/0), mktype(TYLONG))
static Ref
alloca_comp(Function *fn, Expr *ex, bool discard) {
   Ref r = compileexpr(fn, &ex->sub[1], discard);
   if (discard) return NOREF;
   Ref siz = scalarcvt(fn, mktype(targ_sizetype), ex->sub[1].ty, r);
   Instr alloc = isintcon(siz) ? mkalloca(intconval(siz), 16)
                               : mkinstr1(Oallocav, KPTR, siz);
   return addinstr(fn, alloc);
}

/* __builtin_choose_expr */
static bool
choose_expr_sema(CComp *cm, Expr *ex) {
   if (!callcheck(&ex->span, 3, (const Type []){{.t=TYINT}, ANYTYPE, ANYTYPE}, ex->narg, ex->sub+1))
      return *ex = mkexpr(ENUMLIT, ex->span, mktype(TYINT),), 0;
   bool t = 0, ok;
   if ((ok = eval2xintcon(&ex->sub[1]))) {
      assert(ex->sub[1].t == ENUMLIT);
      t = ex->sub[1].u;
   } else {
      error(&ex->sub[1].span, "condition is not a constant expression");
   }
   *ex = ex->sub[3-t];
   return ok;
}
static Ref choose_expr_comp(Function *fn, Expr *ex, bool c) { assert(0); }

static void
libcfallback(CComp *cm, Expr *ex, const char *name, Type ret, const Type *par, int npar) {
   Type fnty = mkfntype(ret, npar, par, 0, 0);
   ex->sub[0] = mkexpr(ESYM, ex->span, fnty, .decl = putexterndecl(cm, &ex->span, intern(name), fnty));
}
#define DEF_MATH_CONST(name, type,a,F, val, hasfallback)                          \
   static bool                                                                    \
   name##_sema(CComp *cm, Expr *ex) {                                             \
      Type par[] = { {{0}}, a };                                                  \
      bool ok = callcheck(&ex->span, countof(par)-1, par+1, ex->narg, ex->sub+1); \
      ex->ty = mktype(type);                                                      \
      if (!(hasfallback) || eval(&ex->sub[1], EVFOLD))                            \
         *ex = mkexpr(ENUMLIT, ex->span, ex->ty, .f##F = (val));                  \
      else                                                                        \
         libcfallback(cm, ex, #name, ex->ty, &ccharptrt, 1);                      \
      return ok;                                                                  \
   }                                                                              \
   static Ref                                                                     \
   name##_comp(Function *fn, Expr *ex, bool discard) {                            \
      if (discard) return NOREF;                                                  \
      return mkflt##F##con((val));                                                \
   }
#define bits2d(b) ((union{u64int i; double f;}){(b)}).f
#define bits2f(b) ((union{uint   i; float  f;}){(b)}).f
static const Type ccharptrt = {.t=TYPTR, .flag=TFCHLDPRIM|QCONST, .child=TYCHAR};
DEF_MATH_CONST(huge_val,  TYDOUBLE,,d,bits2d(0x7ff0000000000000ll), NULL)
DEF_MATH_CONST(huge_valf, TYFLOAT,,s,bits2f(0x7f800000), NULL)
DEF_MATH_CONST(inf,  TYDOUBLE,,d,bits2d(0x7ff0000000000000ll), NULL)
DEF_MATH_CONST(inff, TYFLOAT,,s,bits2f(0x7f800000), NULL)
DEF_MATH_CONST(nan,  TYDOUBLE,ccharptrt,d,bits2d(0x7ff8000000000000), 1)
DEF_MATH_CONST(nanf, TYFLOAT,ccharptrt,s,bits2f(0x7fc00000), 1)
DEF_MATH_CONST(nans, TYDOUBLE,ccharptrt,d,bits2d(0x7ff0000000000001), NULL)
DEF_MATH_CONST(nansf, TYFLOAT,ccharptrt,s,bits2f(0x7f800001), NULL)
/* long double stubs to double */
DEF_MATH_CONST(huge_vall, TYDOUBLE,,d,bits2d(0x7ff0000000000000ll), NULL)
DEF_MATH_CONST(infl, TYDOUBLE,,d,bits2d(0x7ff0000000000000ll), NULL)
DEF_MATH_CONST(nanl, TYDOUBLE,ccharptrt,d,bits2d(0x7ff8000000000000), NULL)
DEF_MATH_CONST(nansl, TYDOUBLE,ccharptrt,d,bits2d(0x7ff0000000000001), NULL)

DEF_FNLIKE_SEMA(isnan, mktype(TYINT), mktype(TYDOUBLE))
static Ref
isnan_comp(Function *fn, Expr *ex, bool discard) {
   Ref x = compileexpr(fn, &ex->sub[1], discard);
   if (discard) return NOREF;
   if (!isflt(ex->sub[1].ty)) return ZEROREF;
   return irbinop(fn, Oneq, type2cls[ex->sub[1].ty.t], x, x);
}
DEF_FNLIKE_SEMA(isinf, mktype(TYINT), mktype(TYDOUBLE))
static Ref
isinf_comp(Function *fn, Expr *ex, bool discard) {
   Ref x = compileexpr(fn, &ex->sub[1], discard);
   if (discard) return NOREF;
   if (!isflt(ex->sub[1].ty)) return ZEROREF;
   enum irclass fty = type2cls[ex->sub[1].ty.t],
               intty = fty == KF32 ? KI32 : KI64;
   u64int mask = fty == KF32 ? 0xFF000000 : 0xFFE0ull<<48;
   x = irunop(fn, Ocopy, intty, x);
   Ref t1 = irbinop(fn, Oshl, intty, x, mkref(RICON, 1));
   return irbinop(fn, Oequ, intty, t1, mkintcon(intty, mask));
}

#define DEF_BITOPt(cname, tt, x, ...)                              \
   DEF_FNLIKE_SEMA(cname, mktype(TYINT), mktype(tt))               \
   static Ref cname##_comp(Function *fn, Expr *ex, bool discard) { \
      enum irclass k = type2cls[tt];                               \
      Ref x = compileexpr(fn, &ex->sub[1], discard);               \
      if (discard) return NOREF;                                   \
      x = scalarcvt(fn, mktype(tt), ex->sub[1].ty, x);             \
      __VA_ARGS__                                                  \
   }
#define DEF_BITOP(f, x, ...)                \
   DEF_BITOPt(f, TYINT, x, __VA_ARGS__)     \
   DEF_BITOPt(f##l, TYLONG, x, __VA_ARGS__) \
   DEF_BITOPt(f##ll, TYVLONG, x, __VA_ARGS__)
DEF_BITOP(ctz, x, return irunop(fn, Ocopy, KI32, irunop(fn, Octz, k, x));)
DEF_BITOP(clz, x, return irunop(fn, Ocopy, KI32, irunop(fn, Oclz, k, x));)
DEF_BITOP(popcount, x, return irunop(fn, Ocopy, KI32, irunop(fn, Opopcnt, k, x));)
DEF_BITOP(clrsb, x, return irunop(fn, Ocopy, KI32, irunop(fn, Oclrsb, k, x));)
DEF_BITOP(ffs, x,
   /* TODO cmov */
   Block *t = newblk(fn), *f = newblk(fn), *e = newblk(fn);
   putcondbranch(fn, irbinop(fn, Oneq, k, x, ZEROREF), t, f);
   useblk(fn, t);
   Ref r[2] = {irunop(fn, Ocopy, KI32, irunop(fn, Octz, k, x)), mkintcon(KI32, -1)};
   putbranch(fn, e);
   useblk(fn, f), putbranch(fn, e);
   useblk(fn, e);
   return irbinop(fn, Oadd, KI32, addphi(fn, KI32, r), mkref(RICON, 1));
)
DEF_BITOP(parity, x,
   Ref popcnt = irunop(fn, Ocopy, KI32, irunop(fn, Opopcnt, k, x));
   return irbinop(fn, Oand, KI32, popcnt, mkref(RICON, 1));)

#define LIST_BUILTINS(_) \
   _(va_start) _(va_copy) _(va_end) \
   _(trap) _(bswap16) _(bswap32) _(bswap64) \
   _(unreachable) _(constant_p) _(expect) _(alloca) \
   _(choose_expr) \
   _(huge_val) _(huge_valf) _(huge_vall) \
   _(inf) _(inff) _(infl) \
   _(nan) _(nanf) _(nanl) _(nans) _(nansf) _(nansl) \
   _(isnan) _(isinf) \
   _(ctz) _(ctzl) _(ctzll) _(clz) _(clzl) _(clzll) \
   _(popcount) _(popcountl) _(popcountll) _(clrsb) _(clrsbl) _(clrsbll) \
   _(ffs) _(ffsl) _(ffsll) _(parity) _(parityl) _(parityll)

static const struct {
   const char *name;
   Builtin b;
} tab[] = {
#define FNS(x) { "__builtin_" #x, { x##_sema, x##_comp } },
   LIST_BUILTINS(FNS)
#undef FNS
};

void
putbuiltins(Env *env, const Span *span) {
   for (int i = 0; i < countof(tab); ++i) {
      envadddecl(env, &(Decl) {
         .span = *span,
         .name = intern(tab[i].name),
         .isbuiltin = 1,
         .builtin = &tab[i].b,
      });
   }
}

/* this is separate because it's a keyword */
Ref
builtin_va_arg_comp(Function *fn, const Expr *ex, bool discard) {
   assert(ex->t == EVAARG && ex->ty.t);
   enum irclass k = (isagg(ex->ty) || iscomplex(ex->ty)) ? KPTR : type2cls[scalartypet(ex->ty)];
   return addinstr(fn, mkinstr2(Ovaarg, k, exprvalue(fn, ex->sub), mktyperef(mkirtype(ex->ty))));
}

bool
hasbuiltin(const char *name, uint len) {
   for (int i = 0; i < countof(tab); ++i)
      if (!strncmp(name, tab[i].name, len) && !tab[i].name[len])
         return 1;
   if (!strcmp(name, "__builtin_offsetof")) return 1;
   if (!strcmp(name, "__builtin_va_arg")) return 1;
   if (!strcmp(name, "__builtin_types_compatible_p")) return 1;
   return 0;
}

/* vim:set ts=3 sw=3 expandtab: */
