#include "ir.h"
#include <stdlib.h>
#include <stdarg.h>

static struct {
   int nfail;
   const Instr *ins;
} checkstate;

static void
checkfail(const char *fmt, ...) {
   va_list ap;
   va_start(ap, fmt);
   efmt("CHECK FAIL: ");
   if (checkstate.ins && checkstate.ins->op)
      efmt("'%s' ", opnames[checkstate.ins->op]);
   vbfmt(&bstderr, fmt, ap);
   va_end(ap);
   ++checkstate.nfail;
}

#define CHECK(x, ...) do if (!(x)) { \
   checkfail(__VA_ARGS__);           \
   ioputc(&bstderr, '\n');           \
} while (0)

static void
priclsfail(enum irclass k, const Ref *r, int n) {
   checkfail("type error: had <%s; args: ", k ? clsname[k] : "void");
   assert(n > 0);
   while (n --> 0)
      efmt("%k%s", irrefcls(*r++), n ? ", " : ">\n");
}

/* homogenous */
static void
checkhomo(enum irclass k, const Ref *r, int n) {
   bool ok = 1;
   assert(n > 0);
   for (int i = 0; i < n; ++i) {
      ok = ok && clseqlrefcls(k, r[i]);
   }
   if (!ok) priclsfail(k, r, n);
}

/* Oext* */
static void
checkintext(enum irclass k, Ref r) {
   enum irclass refk = irrefcls(r);
   if (r.bits != UNDREF.bits)
   if (!kisint(k) || !kisint(refk) || refk > k)
      priclsfail(k, &r, 1);
}

/* int only */
static void
checkint(enum irclass k, const Ref *r, int n) {
   if (kisint(k))
      checkhomo(k, r, n);
   else
      priclsfail(k, r, n);
}

/* Ocvtf*u/s* */
static void
checkf2icvt(enum irclass from, enum irclass k, Ref r) {
   if (!kisint(k) || !clseqlrefcls(from, r))
      priclsfail(k, &r, 1);
}

/* Ocvtu/s*f* */
static void
checki2fcvt(enum irclass from, enum irclass k, Ref r) {
   if (!kisflt(k) || !clseqlrefcls(from, r))
      priclsfail(k, &r, 1);
}

/* Ocvtf*f */
static void
checkf2fcvt(enum irclass from, enum irclass k, Ref r) {
   if (!kisflt(k) || k == from || !clseqlrefcls(from, r))
      priclsfail(k, &r, 1);
}

static void
checkreg(Ref r) {
   CHECK(r.t == RREG, "expected register (got %r)", r);
}

static bool
isx87operand(Ref r) {
   if (r.t == RREG) {
      if (mctarg->nrf < 3) return 0;
      const MCRegFile *rf = &mctarg->rf[2]; /* FP0..FP7 */
      return (uint)(r.i - rf->r0) < 8;
   }
   return r.t == RSTACK || r.t == RADDR || isaddrcon(r, 0);
}

/* Oload* */
static void
checkload(enum op op, enum irclass retk, Ref oper) {
   bool ok;
   switch (op) { default: assert(0);
   case Oloads8: case Oloadu8: case Oloads16: case Oloadu16:
      ok = kisint(retk);
      break;
   case Oloads32: case Oloadu32:
      ok = kisint(retk) || retk == KF80;
      break;
   case Oloadi64: ok = irclseql0(retk, KI64) || retk == KF80; break;
   case Oloadf32: ok = retk == KF32 || retk == KF80; break;
   case Oloadf64: ok = retk == KF64 || retk == KF80; break;
   case Oloadf80: ok = retk == KF80; break;
   }
   if (!ok || !clseqlrefcls(KPTR, oper))
      priclsfail(retk, &oper, 1);
}

/* Ostore* */
static bool
storeclseql(enum op op, Ref r) {
   enum irclass k;
   switch (op) { default: assert(0);
   case Ostorei8: case Ostorei16: return clseqlrefcls(KI32, r);
   case Ostorei32: k = KI32; break;
   case Ostorei64: k = KI64; break;
   case Ostoref32: k = KF32; break;
   case Ostoref64: k = KF64; break;
   case Ostoref80: k = KF80; break;
   }
   return clseqlrefcls(k, r) || clseqlrefcls(KF80, r);
}
static void
checkstore(enum irclass retk, enum op op, const Ref *oper) {
   if (retk || !clseqlrefcls(KPTR, oper[0]) || !storeclseql(op, oper[1]))
      priclsfail(retk, oper, 2);
}

static void
checkcall(enum irclass k, const IRCall *call) {
   if (!call->abiarg && call->ret.bits)  {
      enum irclass retk = call->ret.isagg ? KPTR : call->ret.cls;
      CHECK(irclseql0(retk, k),
            "returns %r, instr had %k", mktyperef(call->ret), k);
   }
   /* TODO check actual args */
   CHECK(call->vararg == -1 || (uint)call->vararg <= call->narg,
         "vararg index %d", call->vararg);
}

static void
checkins(Function *fn, const Instr *ins) {
   enum irclass k = ins->cls;
   switch ((enum op)ins->op) {
   case Oxxx: case NOPER: assert(!"unreachable");
   case Onop: break;
   case Ocopy: break;
   case Oswap:
      checkreg(ins->r);
   case Omove:
      checkreg(ins->l);
      break;

   case Ocvtf32s: case Ocvtf32u: checkf2icvt(KF32, k, ins->l); break;
   case Ocvtf64s: case Ocvtf64u: checkf2icvt(KF64, k, ins->l); break;
   case Ocvtf80s: case Ocvtf80u: checkf2icvt(KF80, k, ins->l); break;
   case Ocvts32f: case Ocvtu32f: checki2fcvt(KI32, k, ins->l); break;
   case Ocvts64f: case Ocvtu64f: checki2fcvt(KI64, k, ins->l); break;
   case Ocvtf32f: checkf2fcvt(KF32, k, ins->l); break;
   case Ocvtf64f: checkf2fcvt(KF64, k, ins->l); break;
   case Ocvtf80f: checkf2fcvt(KF80, k, ins->l); break;

   case Oneg: case Oadd: case Osub: case Omul: case Odiv:
   case Olth: case Ogth: case Olte: case Ogte: case Oequ: case Oneq:
   case Omsub:
      /* a, a -> a */
      checkhomo(k, ins->oper, opnoper[ins->op]);
      break;

   case Oexts8: case Oextu8: case Oexts16: case Oextu16: case Oexts32: case Oextu32:
      /* Int a -> Int b; rank b > rank a */
      checkintext(k, ins->l);
      break;

   case Onot: case Obswap16: case Obswap32: case Obswap64:
   case Octz: case Oclz: case Opopcnt: case Oclrsb:
      /* Int a -> a */
   case Oudiv: case Orem: case Ourem: case Oand: case Oior: case Oxor:
   case Oulth: case Ougth: case Oulte: case Ougte:
      /* Int a, a -> a */
      checkint(k, ins->oper, opnoper[ins->op]);
      break;

   case Oshl: case Osar: case Oslr:
      /* Int a, Int b -> a */
      if (!kisint(k) || !clseqlrefcls(k, ins->l) || !kisint(irrefcls(ins->r)))
         priclsfail(k, ins->oper, 2);
      break;

   case Oalloca1: case Oalloca2: case Oalloca4: case Oalloca8: case Oalloca16:
      if (k != KPTR || !kisint(irrefcls(ins->l)))
         priclsfail(k, ins->oper, 1);
      else if (!isintcon(ins->l))
         checkfail("expected int constant (%r)\n", ins->l);
      break;

   case Oallocav:
      checkint(k, &ins->l, 1);
      break;

   case Oloads8: case Oloadu8:
   case Oloads16: case Oloadu16:
   case Oloads32: case Oloadu32:
   case Oloadi64: case Oloadf32: case Oloadf64: case Oloadf80:
      checkload(ins->op, k, ins->l);
      break;

   case Ostorei8: case Ostorei16: case Ostorei32: case Ostorei64:
   case Ostoref32: case Ostoref64: case Ostoref80:
      checkstore(k, ins->op, ins->oper);
      break;

   case O_fld:
      if (!kisint(k) && !kisflt(k)) priclsfail(k, &ins->l, 1);
      CHECK(isx87operand(ins->l) || ins->l.bits == ZEROREF.bits, "expected x87 operand (%r)", ins->l);
      break;
   case O_fst: case O_fstp:
      if (!kisint(k) && !kisflt(k)) priclsfail(k, &ins->l, 1);
      CHECK(isx87operand(ins->l), "expected x87 operand (%r)", ins->l);
      break;
   case O_fnstcw: case O_fldcw:
      CHECK(ins->l.t == RSTACK, "expected stack ref (%r)", ins->l);
      break;

   case Oparam:
      if (fn->abiarg) {
         CHECK(ins->l.t == RICON && ins->l.i < fn->nabiarg,
               "no. %r", ins->l);
         ABIArg abi = fn->abiarg[ins->l.i];
         if (abi.isstk) {
            IRType rt = ref2type(ins->r);
            CHECK(ins->r.t == RTYPE && !rt.isagg && rt.cls == KPTR,
                  "type %r, expect ptr (to %r)", ins->r, mktyperef(abi.ty));
         } else {
            CHECK(ins->r.t == RTYPE && ins->r.i == abi.ty.bits,
                  "type %r (expect %r)", ins->r, mktyperef(abi.ty));
         }
      }
      break;

   case Ocall:
      if (!clseqlrefcls(KPTR, ins->l))
         priclsfail(k, ins->oper, 1);
      assert(!ins->r.t);
      checkcall(k, &calltab.p[ins->r.i]);
      break;

   case Ointrin:
      if (ins->l.t != RICON)
         checkfail("intrin? %r\n", ins->l);
      assert(!ins->r.t);
      checkcall(k, &calltab.p[ins->r.i]);
      break;

   case Ocall2r:
      if (ins->l.t != RTMP || instrtab[ins->l.i].op != Ocall) {
         checkfail("expected to point to call op; got %r", ins->l);
         if (ins->l.t == RTMP)
            efmt(" (%s)", opnames[instrtab[ins->l.i].op]);
         efmt("\n");
      }
      break;

   case Oarg:
      if (ins->l.t != RTYPE) {
         checkfail("type? got %r\n", ins->l);
      } else {
         IRType irtyp = ref2type(ins->l);
         if (!clseqlrefcls(irtyp.isagg ? KPTR : irtyp.cls, ins->r))
            checkfail("expected compatible with %r, got %k\n", ins->l, irrefcls(ins->r));
      }
      break;

   case Oxvaprologue:
      if (k || !clseqlrefcls(KPTR, ins->l))
         priclsfail(k, ins->oper, 1);
      break;
   case Ovastart:
      if (k || !clseqlrefcls(KPTR, ins->l))
         priclsfail(k, ins->oper, 1);
      break;
   case Ovaarg:
      if (!k || !clseqlrefcls(KPTR, ins->l))
         priclsfail(k, ins->oper, 1);
      if (ins->r.t == RTYPE) {
         IRType irtyp = ref2type(ins->r);
         if (!irclseql0(irtyp.isagg ? KPTR : irtyp.cls, k))
            checkfail("arg type %k != %r\n", k, ins->r);
      } else {
         checkfail("type? got %r\n", ins->l);
      }
      break;
   case Ophi: checkfail("unexpected phi instruction\n");
   }
}

#define WRAP_INSCHECK(_ins, ...) do { \
      int last = checkstate.nfail;    \
      checkstate.ins = _ins;          \
      __VA_ARGS__;                    \
      checkstate.ins = NULL;          \
      if (checkstate.nfail != last) { \
         efmt("  ... in: '");         \
         dumpinstr(&bstderr, ins);    \
         efmt("'\n");                 \
      }                               \
} while (0)


static void
checkblk(Function *fn, Block *b) {
   CHECK(b != fn->entry || b->npred == 0,
          "entry block @%d has %d predecessors", b->id, b->npred);
   CHECK(b->lnext->lprev == b && b->lprev->lnext == b,
          "block @%d has broken link list", b->id);
   CHECK(b->npred > 0 || b->phi.n == 0,
          "block @%d has phis but no predecessors", b->id);
   for (int i = 0; i < b->phi.n; ++i) {
      Instr *ins = &instrtab[b->phi.p[i]];
      WRAP_INSCHECK(ins,
         CHECK(ins->op == Ophi, "expected phi");
         checkhomo(ins->cls, phitab.p[ins->l.i], b->npred);
      );
   }
   for (int i = 0; i < b->ins.n; ++i) {
      Instr *ins = &instrtab[b->ins.p[i]];
      WRAP_INSCHECK(ins,
         checkins(fn, ins);
      );
   }

   /* for each suc of b check b in suc.preds */
   for (int i = 0; i < 2; ++i) {
      Block *s = (&b->s1)[i];
      if (!s) continue;
      int found = 0;
      for (int j = 0; j < s->npred; ++j)
         if (blkpred(s, j) == b) ++found;
      CHECK(found, "block @%d -> @%d but @%d has no matching pred", b->id, s->id, s->id);
   }
   /* for each pred of b check b in pred.suc */
   for (int j = 0; j < b->npred; ++j) {
      Block *p = blkpred(b, j);
      if (!p) continue;
      CHECK(p->s1 == b || p->s2 == b,
         "block @%d's pred @%d does not have @%d as a suc", b->id, p->id, b->id);
   }
   checkstate.ins = NULL;
}

void
ircheck(Function *fn) {
   memset(&checkstate, 0, sizeof checkstate);
   int nblk = 0;
   Block *b = fn->entry;
   CHECK(b != NULL, "function %s has NULL entry", fn->name);
   do {
      checkblk(fn, b);
      ++nblk;
   } while ((b = b->lnext) != fn->entry);

   CHECK(fn->nblk == nblk,
          "function %s: expected %d blocks, counted %d", fn->name, fn->nblk, nblk);
   if (checkstate.nfail) {
      efmt(" ... %d fails while checking %'s\n", checkstate.nfail, fn->name);
      WriteBuf *dbgout = ccopt.dbg.out;
      ccopt.dbg.out = &bstderr;
      irdump(fn);
      ccopt.dbg.out = dbgout;
      abort();
   }
}

/* vim:set ts=3 sw=3 expandtab: */
