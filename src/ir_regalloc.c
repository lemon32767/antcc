#include "ir.h"
#include "u_bits.h"
#include "u_chkarith.h"

/** Implements linear scan register allocation **/
/* Some references:
 * Linear Scan Register Allocation on SSA Form (Wimmer 2010)
     - https://c9x.me/compile/bib/Wimmer10a.pdf
 * Linear Scan Register Allocation in the Context of SSA Form
   and Register Constraints (Mössenböck 2002)
     - https://bernsteinbear.com/assets/img/linear-scan-ra-context-ssa.pdf
 */

#define DBG(...) if (ra->debug && dumpfilt(&ra->fn->name->c)) bfmt(ccopt.dbg.out, __VA_ARGS__)

/* an allocated physical register or stack slot */
enum { ADEAD, AREG, ASTACK };
enum { ALLOCSLOTBITS = 14 };
typedef union { struct { ushort t : 2, a : ALLOCSLOTBITS; }; ushort bits; } Alloc;
#define afree() ((Alloc) { .t=ADEAD })
#define areg(r) ((Alloc) { .t=AREG, .a=(r) })
#define astack(s) ((Alloc) { .t=ASTACK, .a=(s) })

enum { MAXSPILL = 1024 };

/* half-closed instr range [from, to) */
typedef struct { ushort from, to; } Range;

/* a temporary's lifetime interval */
typedef struct Interval Interval;
struct Interval {
   Interval *next; /* for linked list of unhandled, active & inactive sets in linear scan */
   Alloc alloc;
   schar rhint; /* register hint */
   uchar rf; /* reg file */
   ushort _len;
   uint cost; /* spilling cost estimate */

   /* sorted ranges array */
   ushort nrange;
   union {
      Range _rinl[2];
      Range *_rdyn;
   };
};

/* fixed intervals represent register constraints */
typedef struct FixInterval {
   struct FixInterval *next;
   regset rs;
   Range range;
   /* unlike Interval, there is only one range because it's unnecessary to take
    * gaps into account, since they are already "allocated"; the same
    * register(s) can appear in different disjoint FixIntervals */
} FixInterval;

static regset allregset, regsets[MAXMCREGFILES], allscratchregs;
typedef struct RegAlloc {
   Function *fn;
   Arena **arena;

   BitSet *livephis; /* phis that have non-phi uses */

   int intercount; /* number of actual intervals */
   int ninter; /* size of inter */
   Interval *intertab; /* map of tmp -> interval */
   Interval *inters; /* unhandled intervals linked list */
   FixInterval *fixed; /* linked list of fixed intervals, always sorted */

   int stktop4, /* next free 4-byte spill slot */
       stktop8; /* ditto for 8-byte slot, in 4-byte units */
   bool debug;
   regset physregusage;
} RegAlloc;

static const int _cls2regfilei[] = {
   [KI32]=1, [KI64]=1, [KPTR]=1,
   [KF32]=2, [KF64]=2,
   [KF80]=3,
};
static const int regfile2cls[] = {KPTR, KF64, KF80};
#define cls2regfilei(x) (_cls2regfilei[x]-1)
static inline const MCRegFile *
cls2regfile(enum irclass k) {
   int i = _cls2regfilei[k];
   assert(i);
   return &mctarg->rf[i-1];
}
static int reg2regfile(int reg) {
   for (int i = 0; i < mctarg->nrf; ++i)
      if ((uint)(reg - mctarg->rf[i].r0) < mctarg->rf[i].n)
         return i;
   assert(0);
}

#define stkslotref(fn, off) mkref(RSTACK, (fn)->stksiz + (off))

/* Parallel moves algorithm from QBE
 * <https://c9x.me/git/qbe.git/tree/rega.c?id=e493a7f23352f51acc0a1e12284ab19d7894488a#n201>
 * itself from "Tilting at Windmills with Coq" https://xavierleroy.org/publi/parallel-move.pdf */

enum pmstat { PMTOMOVE, PMMOVING, PMDONE };
typedef struct {
   Function *fn;
   int npmove;
   struct PMove {
      uchar k; /* enum irclass */
      uchar stat; /* enum pmstat */
      Alloc dst, src;
   } *pmove;
} PMState;

static void
pmadd(PMState *pms, enum irclass k, Alloc dst, Alloc src) {
   if (dst.bits == src.bits) return;
   pms->pmove[pms->npmove++] = (struct PMove) { k, PMTOMOVE, dst, src };
}

#define mkmove(k, rd, rs) mkinstr2(Omove, k, mkref(RREG, rd), mkref(RREG, rs))
static void
emitmove(Function *fn, enum irclass k, Alloc dst, Alloc src, Block *blk, int curi) {
   Instr mv = {.f = INSKEEP};
   int reg;
   if (dst.t == AREG && src.t == AREG) {
      insertinstr(blk, curi, mkmove(k, dst.a, src.a));
      return;
   }
   if (src.t == ASTACK) {
      switch (mv.cls = k) {
      default: assert(0);
      case KI32: mv.op = Oloads32; break;
      case KI64: mv.op = Oloadi64; break;
      case KPTR: mv.op = targ_64bit ? Oloadi64 : Oloads32; break;
      case KF32: mv.op = Oloadf32; break;
      case KF64: mv.op = Oloadf64; break;
      }
      if (dst.t == AREG)
         reg = dst.a;
      else
         reg = cls2regfile(k)->scratch;
      mv.reg = reg+1;
      mv.l = stkslotref(fn, src.a*4);
      insertinstr(blk, curi++, mv);
   } else reg = src.a;
   if (dst.t == ASTACK) {
      mv = mkinstr2(cls2store[k], 0, stkslotref(fn, dst.a*4), mkref(RREG, reg));
      insertinstr(blk, curi, mv);
   }
}

static int
pmrec(PMState *pms, int i, Block *blk, int curi, enum irclass *kwide) {
   struct PMove *pm = &pms->pmove[i];
   if (pm->dst.bits == pm->src.bits) {
      pm->stat = PMDONE;
      return -1;
   }

   assert(kisint(pm->k) == kisint(*kwide));
   /* keep track of the widest class in this cycle, needed for reg-reg swaps that
    * have to preserve the full register */
   if (cls2siz[pm->k] > cls2siz[*kwide])
      *kwide = pm->k;

   enum irclass k = pm->k;

   int j, c;
   for (j = 0; j < pms->npmove; ++j) {
      if (pms->pmove[j].dst.bits == pm->src.bits)
         break;
   }
   if (j == pms->npmove) goto Done;
   switch (pms->pmove[j].stat) {
   default: assert(0);
   case PMMOVING:
      c = j;
   Swap:
      if (pm->src.t == AREG && pm->dst.t == AREG) {
         /* cycle could involve mixed width i32/i64 values, even if this specific
          * move is i32 must swap the whole 64-bit reg to avoid clobbering */
         k = *kwide;
         insertinstr(blk, curi,
               (Instr){Oswap, k, .f=INSKEEP,
                        .l = mkref(RREG, pm->dst.a), .r = mkref(RREG, pm->src.a)});
      } else if (pm->src.t != pm->dst.t) { /* stack/reg */
         Alloc reg, stk, regtmp;
         if (pm->src.t == AREG)
            reg = pm->src, stk = pm->dst;
         else
            stk = pm->src, reg = pm->dst;
         assert(reg.t == AREG && stk.t == ASTACK);
         regtmp = areg(cls2regfile(k)->scratch);
         emitmove(pms->fn, k, regtmp, stk, blk, curi++);
         insertinstr(blk, curi++,
               (Instr){Oswap, k, .f=INSKEEP,
                        .l = mkref(RREG, reg.a), .r = mkref(RREG, regtmp.a)});
         emitmove(pms->fn, k, stk, regtmp, blk, curi++);
      } else { /* stack-stack.. */
         /* FIXME using scratch gpr and fpr for this is hackish */
         assert(pm->src.t == ASTACK && pm->dst.t == ASTACK);
         assert(mctarg->nrf >= 2);
         int r1 = mctarg->rf[0].scratch, r2 = mctarg->rf[1].scratch;
         enum irclass k1 = siz2intcls[cls2siz[k]], k2 = KF32 + (cls2siz[k] == 8);
         emitmove(pms->fn, k1, areg(r1), pm->src, blk, curi++);
         emitmove(pms->fn, k2, areg(r2), pm->dst, blk, curi++);
         emitmove(pms->fn, k1, pm->dst, areg(r1), blk, curi++);
         emitmove(pms->fn, k2, pm->src, areg(r2), blk, curi++);
      }
      break;
   case PMTOMOVE:
      pm->stat = PMMOVING;
      c = pmrec(pms, j, blk, curi, kwide);
      if (c == i) {
         c = -1;
         break;
      } else if (c != -1) {
         goto Swap;
      }
      /* fallthru */
   case PMDONE:
   Done:
      c = -1;
      emitmove(pms->fn, k, pm->dst, pm->src, blk, curi);
      break;
   }

   pm->stat = PMDONE;
   return c;
}

static void
emitpm(PMState *pms, Block *blk) {
   int curi = blk->ins.n;
   for (int i = 0; i < pms->npmove; ++i) {
      if (pms->pmove[i].stat == PMTOMOVE) {
         pmrec(pms, i, blk, curi, &(enum irclass) { pms->pmove[i].k });
      }
   }
}

/* remove phis by inserting parallel moves */
static void
lowerphis(RegAlloc *ra, Block *blk, Block *suc) {
   int predno;
   Block *n = NULL;

   if (!blk->npred && blk != ra->fn->entry) {
      assert(!blk->phi.n);
      blk->ins.n = 0;
      return;
   }
   if (!blk->s2) n = blk;

   for (predno = 0; predno < suc->npred; ++predno)
      if (blkpred(suc, predno) == blk)
         break;
   assert(predno < suc->npred);

   DEF_SVEC(struct PMove, 64, pmovebuf);
   PMState pms;
   pms.fn = ra->fn;
   pms.npmove = 0;
   if (suc->phi.n > pmovebuf._vb.cap)
      vresize(&pmovebuf, suc->phi.n);
   pms.pmove = pmovebuf.p;
   /* ensure phi args go to the same slot as phi with parallel copies */
   for (int i = 0; i < suc->phi.n; ++i) {
      Instr *phi = &instrtab[suc->phi.p[i]];
      if (phi->op == Onop) continue;
      Ref *arg = &phitab.p[phi->l.i][predno];
      Alloc from, to;

      if (arg->t == RREG) continue;
      assert(arg->t == RTMP);
      DBG("resolve phi @%d, @%d, %%%d <- %%%d\n", blk->id, suc->id, phi - instrtab, arg->i);
      if (instrtab[arg->i].reg) {
         from = areg(instrtab[arg->i].reg - 1);
         DBG("  it had R%d\n", from.a);
      } else {
         from = ra->intertab[arg->i].alloc;
         assert(from.t != ADEAD);
         DBG("  found %c%d\n", " RS"[from.t], from.a);
         if (from.t == AREG)
            instrtab[arg->i].reg = from.a+1;
      }
      if (phi->reg) {
         to = areg(phi->reg - 1);
         DBG("  phi had R%d\n", to.a);
      } else {
         to = ra->intertab[phi - instrtab].alloc;
         if (to.t == ADEAD) {
            DBG("  skip dead phi\n");
            continue;
         }
         DBG("  found phi %c%d\n", " RS"[to.t], to.a);
         if (to.t == AREG)
            phi->reg = to.a+1;
      }
      DBG(" > phi move %c%d -> %c%d\n", " RS"[from.t], from.a, " RS"[to.t], to.a);
      if (!n) n = insertblk(ra->fn, blk, suc);
      pmadd(&pms, phi->cls, to, from);
   }
   if (n) emitpm(&pms, n);
   vfree(&pmovebuf);
}

/* generate copies for phi operands to transform into conventional-SSA
 * tombstone dead phis */
static void
fixcssa(RegAlloc *ra) {
   Function *fn = ra->fn;
   Block *blk = fn->entry;
   do {
      if (!blk->phi.n) continue;
      for (int p = 0; p < blk->npred; ++p) {
         Block *n, *pred = blkpred(blk, p);
         if (!pred->s2) {
            /* pred only has 1 successor (blk), so insert move directly in it */
            n = pred;
         } else {
            n = insertblk(fn, pred, blk);
            assert(n->jmp.t == Jb && n->s1 == blk);
         }
         for (int i = 0; i < blk->phi.n; ++i) {
            int phi = blk->phi.p[i];
            if (ra->livephis && !bstest(ra->livephis, phi)) {
               instrtab[phi].op = Onop;
               continue;
            }
            Ref *args = phiargs(phi);
            if (args[p].t == RTMP && instrtab[args[p].i].op != Ophi)
               continue;
            args[p] = insertinstr(n, n->ins.n, mkinstr1(Ocopy, instrtab[phi].cls, args[p]));
         }
      }
   } while ((blk = blk->lnext) != fn->entry);

   fn->prop &= ~FNBLKID;
}

static inline bool
rangeoverlap(Range a, Range b) {
   return a.from < b.to && b.from < a.to;
}

static void
pushrange(Interval *it, Range r) {
   if (it->nrange < 2) it->_rinl[it->nrange++] = r;
   else if (it->nrange > 2) xbpush(&it->_rdyn, &it->nrange, r);
   else {
      Range *d = NULL;
      xbgrow(&d, 4);
      memcpy(d, it->_rinl, 2*sizeof *d);
      d[it->nrange++] = r;
      it->_rdyn = d;
   }
}
#define itrange(it, i) ((it)->nrange <= 2 ? (it)->_rinl : (it)->_rdyn)[i]

static inline int
intervalbeg(Interval *it) {
   assert(it->nrange);
   return itrange(it, 0).from;
}

static inline int
intervalend(Interval *it) {
   assert(it->nrange);
   return itrange(it, it->nrange-1).to;
}

static bool
itcontainspos(Interval *it, int pos) {
   if (it->nrange == 1)
      return it->_rinl->from <= pos && pos < it->_rinl->to;
   for (int i = 0; i < it->nrange; ++i) {
      Range r = itrange(it, i);
      if (r.from > pos) return 0;
      if (pos < r.to) return 1;
   }
   return 0;
}

static bool
intersoverlap(Interval *a, Interval *b) {
   for (int i = 0, j = 0; i < a->nrange && j < b->nrange; ) {
      Range r1 = itrange(a, i), r2 = itrange(b, j);
      if (rangeoverlap(r1, r2)) return 1;
      if (r1.to <= r2.from) ++i;
      else ++j;
   }
   return 0;
}

static inline void
incrcost(Interval *it, Block *blk) {
   /* treat each loop as executing instr 8 times */
   it->cost += 1 << (blk->loopdepth * 3);
}

static bool
intervaldef(RegAlloc *ra, int t, Block *blk, int pos, int reghint) {
   Interval *it = &ra->intertab[t];
   if (it->nrange) {
      ushort *beg = &itrange(it, 0).from;
      assert(*beg <= pos);
      incrcost(it, blk);
      *beg = pos;
      return 1;
   }
   return 0;
}

static void
addrange(RegAlloc *ra, int t, Range new, int reghint) {
   Interval *it = &ra->intertab[t];
   Range *fst;
   int n;

   if (!it->nrange) {
      it->next = ra->inters;
      ra->inters = it;
      ++ra->intercount;
      it->rhint = reghint;
      it->rf = cls2regfilei(insrescls(instrtab[t]));
      pushrange(it, new);
      return;
   }

   fst = &itrange(it, 0);
   /* fully covered by first range? */
   if (fst->from <= new.from && fst->to >= new.to) return;
   /* overlaps with first range ? */
   if (fst->from <= new.to && new.to < fst->to) {
      fst->from = new.from;
   } else {
      /* put new range at the start */
      pushrange(it, new);
      memmove(&itrange(it, 1), &itrange(it, 0), sizeof(Range) * (it->nrange - 1));
      itrange(it, 0) = new;
   }

   /* new range might cover existing ranges (loop header lives),
    * check and succesively merge */
   fst = &itrange(it, 0);
   n = 0;
   for (int i = 1; i < it->nrange; ++i) {
      Range other = itrange(it, i);
      if (fst->to >= other.from) {
         fst->to = fst->to > other.to ? fst->to : other.to;
         ++n;
      } else break;
   }

   if (n > 0) {
      for (int i = 1; i + n < it->nrange; ++i)
         itrange(it, i) = itrange(it, i+n);
      if (it->nrange > 2 && it->nrange - n <= 2) {
         Range *dyn = it->_rdyn;
         memcpy(it->_rinl, dyn, (it->nrange - n) * sizeof *dyn);
         xbfree(dyn);
      }
      it->nrange -= n;
   }
}

static void
usereg(RegAlloc *ra, int reg, Block *blk, int pos) {
   FixInterval *fxit;
   if (rstest(mctarg->rglob, reg)) return; /* regalloc never allocates globally live regs, so don't need intervals for those */
   for (FixInterval *prev = NULL, *fxit = ra->fixed; fxit; prev = fxit, fxit = fxit->next) {
      if (fxit->range.from > pos) break;
      if (fxit->rs == BIT(reg) && fxit->range.from <= pos && pos < fxit->range.to) {
         /* contained by existing interval */
         fxit->range.from = blk->inumstart;
         /* insert at head */
         //DBG(">>>extend REG %s range %d-%d\n", mctarg->rnames[reg], fxit->range.from, fxit->range.to);
         if (prev) {
            prev->next = fxit->next;
            fxit->next = ra->fixed;
            ra->fixed = fxit;
         }
         return;
      }
   }
   fxit = anew(ra->arena, FixInterval);
   fxit->next = ra->fixed;
   fxit->range = (Range) {blk->inumstart, pos};
   fxit->rs = BIT(reg);
   ra->fixed = fxit;
}

static bool
defreg(RegAlloc *ra, int reg, int pos) {
   if (rstest(mctarg->rglob, reg)) return 1;
   for (FixInterval *prev = NULL, *fxit = ra->fixed; fxit; prev = fxit, fxit = fxit->next) {
      if (fxit->rs == BIT(reg)) {
         if (fxit->range.from <= pos) {
            FixInterval **at;
            fxit->range.from = pos;
            /* keep sorted */
            //DBG("moved %s\n", mctarg->rnames[reg]);
            if (prev) prev->next = fxit->next;
            else ra->fixed = fxit->next;
            at = &ra->fixed;
            while (*at && (*at)->range.from <= pos)
               at = &(*at)->next;
            fxit->next = *at;
            *at = fxit;
            //DBG(">>>def REG %s range %d-%d\n", mctarg->rnames[reg], fxit->range.from, fxit->range.to);
            return 1;
         }
         break;
      }
   }
   return 0;
}

static void
clobregs(RegAlloc *ra, regset rs, int pos) {
   FixInterval *fxit = anew(ra->arena, FixInterval);
   FixInterval **at = &ra->fixed;
   fxit->range = (Range){pos, pos};
   fxit->rs = rs;
   while (*at && (*at)->range.from <= pos)
      at = &(*at)->next;
   fxit->next = *at;
   *at = fxit;
}

/* lifetime interval construction */
static void
buildintervals(RegAlloc *ra) {
   extern int ninstrtab;
   Block *blk, *last;
   BitSet **livein = anewn(ra->arena, BitSet *, ra->fn->nblk);
   struct Loop {
      struct Loop *next;
      Block *hdr, *end;
      /* list of loops */
   } *loops = NULL;
   for (int i = 0; i < ra->fn->nblk; ++i)
      livein[i] = anewbitset(ra->arena, ninstrtab);
   size_t livebssize = BSSIZE(ninstrtab);
   ra->intertab = anewnz(ra->arena, Interval, ninstrtab);
   ra->ninter = ninstrtab;

   uint n = numberinstrs(ra->fn);
   assert((ushort)n == n && "too many instrs for Range");
   /* visit blocks in reverse, to build lifetime intervals */
   blk = last = ra->fn->entry->lprev;
   do {
      BitSet *live = livein[blk->id];
      /* live = union of successor.liveIn for each successor of b */
      if (blk->s1) bsunion(live, livein[blk->s1->id], livebssize);
      if (blk->s2) bsunion(live, livein[blk->s2->id], livebssize);

      /* for each phi function phi of successors of b do
       *    live.add(phi.inputOf(b))
       */
      for (Block *suc = blk->s1; suc; suc = blk->s2) {
         int predno;
         for (predno = 0; blkpred(suc, predno) != blk; ++predno) ;
         for (int i = 0; i < suc->phi.n; ++i) {
            int p = suc->phi.p[i];
            if (ra->livephis && !bstest(ra->livephis, p)) {
               DBG("skip dead phi %%%d\n", p);
               continue;
            }
            Instr *phi = &instrtab[p];
            Ref *arg = &phitab.p[phi->l.i][predno];
            assert(arg->t == RTMP);
            bsset(live, arg->i);
            incrcost(&ra->intertab[arg->i], blk);
         }
         if (suc == blk->s2) break;
      }

      /* for each opd in live do
       *    intervals[opd].addRange(b.from, b.to)
       */
      for (uint i = 0; bsiter(&i, live, livebssize); ++i) {
         addrange(ra, i, (Range){blk->inumstart, blk->inumstart + blk->ins.n + 2}, -1);
      }

      /* for each operation op of b in reverse order do */
      Instr *ins = NULL;
      Ref queue[8] = { blk->jmp.arg[0], blk->jmp.arg[1] };
      goto Branchopd;
      for (int curi, pos ; curi >= 0; --curi) {
         int out = blk->ins.p[curi], reghint;
         ins = &instrtab[out];
         pos = blk->inumstart + 1 + curi;
         /* for each output operand opd of op do
          *    intervals[opd].setFrom(op.id)
          *    live.remove(opd)
          */
         reghint = ins && ins->op == Ocopy && ins->l.t == RREG ? ins->l.i : -1;
         if (!intervaldef(ra, out, blk, pos, reghint)) {
            if (insrescls(*ins) && ins->op != Omove && !(ins->f&INSKEEP)
              && !(ins->op == Ocopy && ins->l.t == RREG)) {
               /* dead */
               *ins = mkinstr0(Onop,0);
            }
         }
         bsclr(live, out);

         /* gather fixed intervals */
         if (ins->op == Omove) {
            assert(ins->l.t == RREG);
            if (ins->l.bits == ins->r.bits) {/* special case `move Rx,Rx`: clobber reg, not a real use */
               usereg(ra, ins->l.i, blk, pos);
               assert(defreg(ra, ins->l.i, pos));
            } else if (!defreg(ra, ins->l.i, pos)) {
               if (ins->f&INSKEEP) { /* clobber here */
                  usereg(ra, ins->l.i, blk, pos);
                  assert(defreg(ra, ins->l.i, pos));
               } else {
                  /* dead register use. for example if
                   *   move RCX, %1
                   *   %2 = shl 1, RCX
                   * and %2 is dead, the move to RCX can be killed */
                  *ins = mkinstr0(Onop,0);
               }
            } else {
               rsset(&ra->fn->regusage, ins->l.i);
            }
            if (ins->l.bits == ins->r.bits)
               continue;
         } else if (ins->op == Ocall) {
            IRCall *call = &calltab.p[ins->r.i];
            regset rclob = allregset &~ (mctarg->rglob | mctarg->rcallee);
            ra->fn->isleaf = 0;

            for (int i = 0; i < 2; ++i) {
               if (call->abiret[i].ty.bits) {
                  int reg = call->abiret[i].reg;
                  rsclr(&rclob, reg);
                  defreg(ra, reg, pos);
               }
            }
            if (rclob)
               clobregs(ra, rclob, pos);
            for (int j = call->narg - 1; j >= 0; --j) {
               ABIArg abi = call->abiarg[j];
               if (!abi.isstk) {
                  usereg(ra, abi.reg, blk, pos);
               }
            }
         }

         /* for each input operand opd of op do
          *    intervals[opd].addRange(b.from, op.id)
          *    live.add(opd)
          */
         reghint = (ins && ins->op == Omove && ins->l.t == RREG) ? ins->l.i : -1;
         int nqueue;
         if (ins->op == Omove) {
            nqueue = 1;
            queue[0] = ins->r;
         } else {
            switch ((nqueue = opnoper[ins->op])) {
            case 3: queue[2] = ins->oper[2];
            case 2: queue[1] = ins->oper[1];
            case 1: queue[0] = ins->oper[0];
            }
         }
         if (0) {
         Branchopd:
            reghint = -1;
            curi = blk->ins.n;
            pos = blk->inumstart + blk->ins.n + 1;
            nqueue = 2;
         }
         while (nqueue > 0) {
            Ref r = queue[--nqueue];

            /* do not allocate a reg for a cmp op used as branch argument, since it's a pseudo op */
            if (curi == blk->ins.n && blk->jmp.t == Jb && r.t == RTMP && (instrtab[r.i].f&INSKEEP))
               continue;

            if (r.t == RTMP) {
               assert(instrtab[r.i].op != Onop);
               incrcost(&ra->intertab[r.i], blk);
               addrange(ra, r.i, (Range){blk->inumstart, pos}, reghint);
               bsset(live, r.i);
            } else if (r.t == RREG) {
               usereg(ra, r.i, blk, pos);
            } else if (r.t == RADDR) {
               reghint = -1;
               queue[nqueue++] = addrtab.p[r.i].base;
               queue[nqueue++] = addrtab.p[r.i].index;
            }
         }
      }

      /* for each phi function phi of b do
       *    live.remove(phi.output)
       */
      for (int i = 0; i < blk->phi.n; ++i) {
         int phi = blk->phi.p[i];
         if (instrtab[phi].op == Onop) continue;
         bsclr(live, phi);
         incrcost(&ra->intertab[phi], blk);
      }

      /* if b is loop header then
       *    loopEnd = last block of the loop starting at b
       *    for each opd in live do
       *       intervals[opd].addRange(b.from, loopEnd.to)
       */
      Block *loopend = NULL;
      for (int i = 0; i < blk->npred; ++i) {
         Block *pred = blkpred(blk, i);
         /* pred->id > blk->id identifies a backedge; a self-loop has
          * pred == blk (ids equal), so use >= to catch it too */
         if (pred->id >= blk->id)
            loopend = loopend && loopend->id > pred->id ? loopend : pred;
      }
      if (loopend) {
         if (loops) DBG("@lp @%d\n", blk->id);
         for (struct Loop *l = loops; l; l = l->next) {
            /* a nested loop might end later than loopend, which lengthens this outer loop. */
            /* for irreducible CFGs, this is overly conservative */
            if (l->hdr->id > loopend->id) break;
            DBG("  check <@%d-@%d>\n", l->hdr->id, l->end->id);
            if (l->hdr->id > blk->id && l->hdr->id < loopend->id && l->end->id > loopend->id)
               loopend = l->end;
         }
         DBG("loop header @%d (to @%d)\n", blk->id, loopend->id);
         /* append to loop list */
         loops = anewcopy(ra->arena, struct Loop, (&(struct Loop){loops, blk, loopend}));
         for (uint opd = 0; bsiter(&opd, live, livebssize); ++opd) {
            // DBG("  i have live %%%d\n", opd);
            addrange(ra, opd, (Range){blk->inumstart, loopend->inumstart + loopend->ins.n+1}, -1);
         }
      }
   } while ((blk = blk->lprev) != last);

   if (ra->debug) {
      for (int var = 0; var < ninstrtab; ++var) {
         Interval *it = &ra->intertab[var];
         if (!it->nrange) continue;
         DBG("lifetime of %%%d: ", var);
         for (int i = 0; i < it->nrange; ++i) {
            Range r = itrange(it, i);
            DBG("[%d,%d)%s", r.from, r.to, i < it->nrange-1 ? ", " : "");
         }
         DBG("  spill cost: %d\n", it->cost);
      }
      for (FixInterval *fx = ra->fixed; fx; fx = fx->next) {
         DBG("fixed {");
         for (int r = 0, f=1; rsiter(&r, fx->rs); ++r, f=0)
            DBG(&" %s"[f], mctarg->rnames[r]);
         DBG("}: [%d,%d)\n", fx->range.from, fx->range.to);
      }
   }
}

/* merge sort */
static Interval *
sortintervals(Interval *head, size_t n) {
   if (n == 1) {
      head->next = NULL;
      return head;
   }
   size_t nhead = n / 2;
   Interval *rest = head;
   for (size_t i = nhead; i > 0; --i)
      rest = rest->next;
   head = sortintervals(head, nhead);
   rest = sortintervals(rest, n - nhead);

   Interval *p, **pp = &p;
   while (head && rest) {
      if (intervalbeg(rest) < intervalbeg(head)) {
         *pp = rest;
         pp = &rest->next;
         rest = *pp;
      } else {
         *pp = head;
         pp = &head->next;
         head = *pp;
      }
   }
   *pp = head ? head : rest;
   return p;
}

#define interval2temp(it) (int)(it - ra->intertab)

typedef struct {
   Interval *actives[MAXMCREGFILES], *inactives[MAXMCREGFILES];
   Interval **active, **inactive;
   regset freeregs;
   Interval *current;
   int pos;
   Instr *ins;
} LinearScan;

static void expire(RegAlloc *, LinearScan *);
static regset findavailregs(RegAlloc *, LinearScan *, regset *out_fixexcl);
static int allocfreereg(RegAlloc *, LinearScan *, regset avail);
static Interval *spill(RegAlloc *, LinearScan *, int *out_reg, regset fixexcl);

static void
linearscan(RegAlloc *ra) {
   if (!ra->intercount) return;

   Interval *unhandled = sortintervals(ra->inters, ra->intercount);

   /* LINEAR SCAN */
   LinearScan s = {
      .freeregs = allregset &~ (mctarg->rglob | allscratchregs)
   };
   for (Interval *current = unhandled, *unext; current; current = unext) {
      unext = current->next;
      s.pos = intervalbeg(s.current = current);
      s.active = &s.actives[current->rf];
      s.inactive = &s.inactives[current->rf];
      /* Expire old intervals */
      expire(ra, &s);

      int this = interval2temp(current);
      s.ins = &instrtab[this];
      /** find a register for current **/
      regset fixexcl, avail = findavailregs(ra, &s, &fixexcl);

      int reg = -1;
      if (avail) {
         reg = allocfreereg(ra, &s, avail);
      } else { /* no regs left, must spill */
         Interval *tospill = spill(ra, &s, &reg, fixexcl);
         if (tospill == current) {
            DBG("spilled %%%d\n", this);
            continue;
         } else {
            instrtab[interval2temp(tospill)].reg = 0;
            DBG("%%%d takes %s from %%%d (spilled)\n", this, mctarg->rnames[reg],
                  interval2temp(tospill));
         }
      }

      assert(reg >= 0);
      current->alloc = areg(reg);
      s.ins->reg = reg + 1;
      DBG("%%%d got %s\n", this, mctarg->rnames[reg]);
      rsclr(&s.freeregs, reg);
      rsset(&ra->fn->regusage, reg);

      /* add current to active */
      current->next = *s.active;
      *s.active = current;
   }

   if (ra->debug) {
      DBG("regusage: ");
      for (int r = 0; r < MAXREGS; ++r) {
         if (rstest(ra->fn->regusage, r)) DBG(" %s", mctarg->rnames[r]);
      }
      DBG("\n");
   }
}

static void
expire(RegAlloc *ra, LinearScan *s) {
   Interval **lnk, *it, *next;
   int pos = s->pos;
   /* check for intervals in active that are handled or inactive */
   for (lnk = s->active, it = *lnk; it; it = next) {
      next = it->next;
      assert(it->alloc.t == AREG);
      /* ends before position? */
      if (intervalend(it) <= pos) {
         /* move from active to handled */
         *lnk = next;
         //DBG("   unblock %s %X\n", mctarg->rnames[it->alloc.a], ra->free);
         rsset(&s->freeregs, it->alloc.a);
      } else if (!itcontainspos(it, pos)) { /* it does not cover position? */
         /* move from active to inactive */
         *lnk = next;
         it->next = *s->inactive;
         *s->inactive = it;
         rsset(&s->freeregs, it->alloc.a);
         DBG(" >> %%%zd unblock %s\n", interval2temp(it), mctarg->rnames[it->alloc.a]);
      } else lnk = &it->next;
   }

   /* check for intervals in inactive that are handled or active */
   for (lnk = s->inactive, it = *lnk; it; it = next) {
      next = it->next;
      assert(it->alloc.t == AREG);
      /* ends before position? */
      if (intervalend(it) <= pos) {
         /* move from inactive to handled */
         *lnk = next;
      } else if (itcontainspos(it, pos)) { /* it covers position? */
         /* move from inactive to active */
         *lnk = next;
         it->next = *s->active;
         *s->active = it;
         assert(it->alloc.t == AREG);
         assert(rstest(s->freeregs, it->alloc.a));
         rsclr(&s->freeregs, it->alloc.a);
         DBG(" << %%%zd reblock %s\n", interval2temp(it), mctarg->rnames[it->alloc.a]);
      } else lnk = &it->next;
   }
}

static regset
findavailregs(RegAlloc *ra, LinearScan *s, regset *out_fixexcl) {
   Interval *current = s->current;
   regset avail = s->freeregs & regsets[current->rf],
          fixexcl = 0, excl = 0;
   Instr *ins = s->ins;
   int pos = s->pos;

   /* exclude regs from overlapping fixed intervals */
   int end = intervalend(current);
   for (FixInterval *last = NULL, *fxit = ra->fixed; fxit;
        last = fxit, fxit = fxit->next) {
      if (last) assert(last->range.from <= fxit->range.from && "unsorted fixintervals");
      if (fxit->range.to <= pos) {
         ra->fixed = fxit->next;
         continue;
      } else if (fxit->range.from >= end) {
         break;
      }

      for (int i = 0; i < current->nrange; ++i) {
         if (rangeoverlap(fxit->range, itrange(current, i))) {
            fixexcl |= fxit->rs;
         }
      }
   }
   /* exclude regs from overlapping inactive intervals */
   for (Interval *it = *s->inactive; it; it = it->next) {
      if (it->alloc.t == AREG && intersoverlap(it, current)) {
         rsset(&excl, it->alloc.a);
      }
   }
   /* for 2-address instrs, exclude reg from 2nd arg (unless arg#1 == arg#2) */
   if ((ins->f&INS2ADDR) && opnoper[ins->op] == 2) {
      int xreg;
      if (ins->r.t == RREG) rsset(&excl, ins->r.i);
      else if (ins->r.t == RTMP && (xreg = instrtab[ins->r.i].reg)) {
         if (ins->r.bits != ins->l.bits)
            rsset(&excl, xreg-1);
      } else if (ins->r.t == RADDR) {
         /* also prevent clob of memory operand's base/index regs */
         IRAddr *a = &addrtab.p[ins->r.i];
         for (Ref *r = &a->base, *end = r + 2; r != end; ++r) {
            if (r->t == RREG) rsset(&excl, r->i);
            else if (r->t == RTMP && ra->intertab[r->i].alloc.t == AREG)
               rsset(&excl, ra->intertab[r->i].alloc.a);
         }
      }
   }
   *out_fixexcl = fixexcl;
   excl |= fixexcl;
   return avail & ~excl;
}

/* keeps 4/8 byte spill slots packed */
static Alloc
allocstk(RegAlloc *ra, enum irclass k) {
   int s;
   assert(ra->stktop8 < (1<<ALLOCSLOTBITS) && "stack frame too big");
   if (cls2siz[k] == 8) {
      s = ra->stktop8;
      if (ra->stktop4 == s)
         ra->stktop4 += 2;
      ra->stktop8 += 2;
   } else {
      s = ra->stktop4;
      if (ra->stktop4 == ra->stktop8)
         ra->stktop4 += 1, ra->stktop8 += 2;
      else
         ra->stktop4 = ra->stktop8;
   }
   return astack(s);
}

/* sum of interval's ranges' lengths */
static uint
intervallen(Interval *it) {
   if (it->_len) return it->_len;
   uint len = 0;
   for (int i = 0; i < it->nrange; ++i) {
      Range r = itrange(it, i);
      len += r.to - r.from;
   }
   return it->_len = len ? len : 1;
}

static bool
spillcheaper(Interval *a, Interval *b) {
   /* bias so long intervals aren't excessively penalized */
   enum { SPILL_LENBIAS  =  256 };
   u64int la = intervallen(a) + SPILL_LENBIAS, lb = intervallen(b) + SPILL_LENBIAS;
   /* weigh the spill cost by liveness length: a.cost/a.len < b.cost/b.len */
   return (u64int) a->cost * lb < (u64int) b->cost * la;
}

static Interval *
spill(RegAlloc *ra, LinearScan *s, int *out_reg, regset fixexcl) {
   Interval *current = s->current;
   Interval **ptospill = NULL, *tospill = current,
            **lnk, *it;
   /* heuristic: look for longest-lived active interval with lower spill cost */
   int curend = intervalend(current);
   for (lnk = s->active; (it = *lnk);) {
      int end = intervalend(it);
      if (spillcheaper(it, tospill) && end > curend && !rstest(fixexcl, it->alloc.a)) {
         ptospill = lnk;
         tospill = it;
         *out_reg = tospill->alloc.a;
      }
      lnk = &it->next;
   }

   if (ptospill)
      *ptospill = tospill->next; /* remove from active */

   int t = interval2temp(tospill);
   tospill->alloc = allocstk(ra, insrescls(instrtab[t]));
   return tospill;
}

static bool
arith2addrok(Instr *ins) {
   /* this is ugly.. */
   return opnoper[ins->op] == 1 || ((ins->f&INS2ADDR) || (target.arch == ISx86_64 && ins->op == Oadd));
}

static int
allocfreereg(RegAlloc *ra, LinearScan *s, regset avail) {
   Interval *current = s->current;
   int this = interval2temp(current);
   Instr *ins = s->ins;
   /* try to use hint */
   if (current->rhint >= 0)
      DBG("have hint %s for %%%zd\n",
            mctarg->rnames[current->rhint], interval2temp(current));
   if (current->rhint >= 0 && rstest(avail, current->rhint)) {
      DBG(" (used hint)\n");
      return current->rhint;
   }
   int reg;
   /* for two-address instructions, try to use the reg of left arg */
   if (ins->op != Ophi && arith2addrok(ins)) {
      DBG(" %%%d try %d,%d\n", this, ins->l.t,ins->l.i);
      if (ins->l.t == RREG && rstest(avail, reg = ins->l.i))
         return reg;
      if (ins->l.t == RTMP)
      if ((reg = instrtab[ins->l.i].reg-1) >= 0)
      if (rstest(avail, reg))
         return reg;
   } else if (ins->op == Ophi) {
      /* for phi, try to use reg of any arg */
      Ref *arg = phitab.p[ins->l.i];
      for (int i = 0; i < xbcap(arg); ++i) {
         if (arg->t == RREG && rstest(avail, arg->i)) return arg->i;
         if (arg->t == RTMP)
         if ((reg = instrtab[arg->i].reg-1) >= 0)
         if (rstest(avail, reg))
            return reg;
      }
   }

   /* no hints to use */
   if (avail &~ mctarg->rcallee) /* prefer caller-saved regs */
      avail &=~ mctarg->rcallee;
   /* and pick first available reg */
   return lowestsetbit(avail);
}

static bool
isstoreimm(Ref r) {
   if (r.t == RTMP) return 1; /* register OK */
   if (isintcon(r)) switch (target.arch) { default: assert(0);
   /* TODO don't hard code this architecture dependent dispatch */
   case ISx86_64: return concls(r) == KI32; /* x86: MOV [addr], imm32 */
   case ISaarch64: return r.i == 0; /* arm doesn't have STR <imm>, but has zero register */
   }
   return 0;
}

static bool
canusememoper(Instr *ins, Ref *r) {
   /* another hard coded arch dependant dispatch */
   if (target.arch != ISx86_64) return 0;
   if (r != &ins->r || !kisint(ins->cls)) return 0;
   switch (ins->op) {
   case Oadd: /* two-address only, lea can't */
      return ins->reg && (ins->f&INS2ADDR);
   case Osub: case Oand: case Oior: case Oxor:
      /* !reg means a cmp/test, also can take mem oper */
      return !ins->reg || (ins->f&INS2ADDR);
   }
   return 0;
}

static bool
cantco(RegAlloc *ra, Block *blk, Instr *ins) {
   IRCall *call = &calltab.p[ins->r.i];
   /* the caller fn no stack usage requirement is due to local stack frame (allocas) that
    * can be used by the callee.. basically need escape analysis for that */
   return (ra->fn->stksiz+ra->stktop4+ra->stktop8) == 0 && call->argstksiz == 0;
}

/* replace temps with physical regs, add loads & stores for spilled temps */
static bool
devirt(RegAlloc *ra, Block *blk) {
   bool allnops = 1;
   Function *fn = ra->fn;
   Alloc spillsave[4] = {0};
   Instr *lastins = NULL;

   for (int curi = 0; curi < blk->ins.n; ++curi) {
      int temp = blk->ins.p[curi];
      Instr *ins = &instrtab[temp];
      Interval *it;
      Alloc *alloc;
      IRAddr newaddr;
      Ref *argref[6];
      int curi0;
      int naddr = 0;
      int nargref = 0;
      int nspill = 0;

      if (ins->op == Omove && ins->r.t == RREG && ins->l.bits == ins->r.bits) {
         /* this is a opaque reg clobber marker - keep for spillopt to see */
         if (ra->stktop8 > 0) continue;
      }

      /** devirtualize operands **/
      for (int i = 0; i < opnoper[ins->op]; ++i) {
         Ref *r = &ins->oper[i];
         if (r->t == RADDR) {
            IRAddr *a = &addrtab.p[r->i];
            ++naddr;
            newaddr = *a;
            argref[nargref++] = &newaddr.base;
            argref[nargref++] = &newaddr.index;
         } else {
            argref[nargref++] = r;
         }
      }
      for (int i = 0; i < nargref; ++i) {
         Ref *r = argref[i];
         int tr;
         if (r->t == RTMP && (it = &ra->intertab[r->i])->nrange > 0) {
            alloc = &it->alloc;
            if (alloc->t == ASTACK && ins->op == Omove && kisint(ins->cls) == kisint(instrtab[r->i].cls)) {
               /* move [reg], [stk] -> [reg] = load [stk] */
               assert(r == &ins->r && ins->l.t == RREG);
               ins->reg = ins->l.i+1;
               ins->op = cls2load[instrtab[r->i].cls];
               ins->l = stkslotref(fn, alloc->a*4);
               ins->r = NOREF;
            } else if (alloc->t == ASTACK && ins->op == Ocopy && r == &ins->l && ins->reg && kisint(ins->cls) == kisint(instrtab[r->i].cls)) {
               /* [reg] = copy [stk] -> [reg] = load [stk] */
               ins->op = cls2load[instrtab[r->i].cls];
               ins->l = stkslotref(fn, alloc->a*4);
            } else if (alloc->t == ASTACK && canusememoper(ins, r)) {
               /* can use spilled ref directly as a memory operand */
               *r = stkslotref(fn, alloc->a*4);
            } else if (alloc->t == ASTACK) {
               /* ref was spilled, gen load to scratch register and use it */
               Instr ld = {.cls = insrescls(instrtab[r->i])};
               int reg = cls2regfile(ld.cls)->scratch;
               bool dosave = 0;
               /* pick scratch register, or any register that doesn't conflict with this instr's srcs/dst */
               if (nspill > 0) {
                  regset avail = regsets[cls2regfilei(ld.cls)] &~ mctarg->rglob;
                  if (ins->reg) rsclr(&avail, ins->reg-1);
                  for (int j = 0; j < nargref; ++j) {
                     Interval *it;
                     if (argref[j]->t == RREG) rsclr(&avail, argref[j]->i);
                     else if (argref[j]->t == RTMP) {
                        it = &ra->intertab[argref[j]->i];
                        if (it->alloc.t == AREG) rsclr(&avail, it->alloc.a);
                     }
                  }
                  assert(avail != 0);
                  if (avail &~ (fn->regusage | mctarg->rcallee)) avail &= ~(fn->regusage | mctarg->rcallee);
                  reg = lowestsetbit(avail);
                  /* if not the designated scratch register, we need to save+restore */
                  if (rstest(fn->regusage, reg) || rstest(mctarg->rcallee, reg)) {
                     dosave = 1;
                     if (!spillsave[nspill-1].t)
                        spillsave[nspill-1] = allocstk(ra, KI64);
                     emitmove(fn, regfile2cls[reg2regfile(reg)], spillsave[nspill-1], areg(reg), blk, curi++);
                  }
               }
               ra->physregusage |= BIT(reg);
               ld.reg = reg+1;
               ld.op = cls2load[ld.cls];
               ld.l = stkslotref(fn, alloc->a*4);
               insertinstr(blk, curi++, ld);
               *r = mkref(RREG, reg);
               if (nspill > 0 && dosave) {
                  emitmove(fn, regfile2cls[reg2regfile(reg)], areg(reg), spillsave[nspill-1], blk, curi+1);
               }
               ++nspill;
            } else if ((tr = instrtab[r->i].reg)) {
               assert(alloc && alloc->t == AREG && alloc->a == tr-1);
               *r = mkref(RREG, tr-1);
            }
         }
      }
      if (nspill > 1) assert(ins->op != Ocall);
      if (naddr) {
         Ref *r = ins->l.t == RADDR ? &ins->l : &ins->r;
         *r = mkaddr(newaddr);
      }

      /* devirtualize destination */
      curi0 = curi;
      alloc = temp < ra->ninter && (it = &ra->intertab[temp]) && it->nrange ? &it->alloc : NULL;
      if (alloc && alloc->t == ASTACK) {
         enum irclass cls = insrescls(*ins);
         int store = cls2store[cls];
         /* t was spilled, gen store */
         if (ins->op == Ocopy && (ins->l.t == RREG || isstoreimm(ins->l))) {
            ins->op = store;
            ins->r = ins->l;
            ins->l = stkslotref(fn, alloc->a*4);
         } else {
            bool dosave = 0;
            int reg = cls2regfile(insrescls(*ins))->scratch;
            if (nspill > 0) {
               regset avail = regsets[cls2regfilei(cls)] &~ mctarg->rglob;
               for (int j = 0; j < nargref; ++j) {
                  if (argref[j]->t == RREG) rsclr(&avail, argref[j]->i);
               }
               assert(avail != 0);
               if (avail &~ (fn->regusage | mctarg->rcallee)) avail &= ~(fn->regusage | mctarg->rcallee);
               /* if not the designated scratch register, we need to save+restore */
               reg = lowestsetbit(avail);
               if (rstest(fn->regusage, reg) || rstest(mctarg->rcallee, reg)) {
                  dosave = 1;
                  if (!spillsave[nspill-1].t)
                     spillsave[nspill-1] = allocstk(ra, KI64);
                  emitmove(fn, regfile2cls[reg2regfile(reg)], spillsave[nspill-1], areg(reg), blk, curi++);
                  curi0 = curi;
               }
            }
            ins->reg = reg+1;
            insertinstr(blk, ++curi,
                  mkinstr2(store, 0, stkslotref(fn, alloc->a*4), mkref(RREG, reg)));
            if (nspill > 0 && dosave) {
               emitmove(fn, regfile2cls[reg2regfile(reg)], areg(reg),
                     spillsave[nspill-1], blk, ++curi);
            }
         }
      }
      if (ins->reg) ra->physregusage |= BIT(ins->reg-1);
      else if (ins->op == Oswap) {
         assert(ins->l.t == RREG && ins->r.t == RREG);
         ra->physregusage |= BIT(ins->l.i) | BIT(ins->r.i);
      } else if (ins->op == Omove) {
         assert(ins->l.t == RREG);
         ra->physregusage |= BIT(ins->l.i);
      }
      if (!ins->reg && insrescls(*ins) && ins->op != Omove && !(ins->f&INSKEEP) && !oisstore(ins->op)) {
         /* dead */
      Nop:
        ins->op = Onop;
      } else if (ins->op == Omove && ins->r.t == RREG && ins->l.i == ins->r.i) {
         /* move r1,r2  /  r1=r2 */
         goto Nop;
      } else if (ins->op == Ocopy && ins->l.t == RREG && ins->reg-1 == ins->l.i) {
         /* r1 = copy r2  /  r1=r2 */
         goto Nop;
      } else if (ins->op != Onop) {
         lastins = ins;
         allnops = 0;
      }
      if ((ins->f&INS2ADDR) && ins->l.t == RREG && ins->reg && ins->reg-1 != ins->l.i) {
         /* fixup in-place (two-address) instructions */
         allnops = 0;
         insertinstr(blk, curi0, mkmove(ins->cls, ins->reg-1, ins->l.i));
         ++curi;
         ins->l.i = ins->reg-1;
      }
      if (!ins->reg && in_range(ins->op, Oloads8, Oloadf64)) {
         assert(ins->f&INSKEEP);
         ins->reg = cls2regfile(ins->cls)->scratch + 1;
      }
   }
   if (blk->jmp.t == Jret) {
      for (Ref *a = blk->jmp.arg, *aend = a + fn->nabiret; a != aend; ++a) {
         if (a->t == RTMP && instrtab[a->i].reg)
            *a = mkref(RREG, instrtab[a->i].reg-1);
      }
   }
   if (allnops) vfree(&blk->ins);
   else if (lastins && lastins->op == Ocall && blk->jmp.t == Jret) {
      /* tail call optimization can be done whenever there are no instructions
       * between the call and the ret (tail position). this implies the return
       * types are compatible on a low-level, as otherwise at least moves would
       * exist. */
      if (cantco(ra, blk, lastins)) {
         blk->jmp.t = Jtailcall;
         Ref *callee = &blk->jmp.arg[0];
         *callee = lastins->l;
         if (callee->t == RREG && rstest(mctarg->rcallee, callee->i)) {
            Ref scratch = mkref(RREG, cls2regfile(KPTR)->scratch);
            lastins->op = Omove, lastins->cls = KPTR,
            lastins->l = scratch, lastins->r = *callee;
            *callee = scratch;
         } else {
            lastins->op = Onop;
         }
      }
   }
   return allnops;
}

/* remove redundant loads/stores of spill slots */
typedef struct {
   short regslot[MAXREGS];
   schar slotreg[MAXSPILL];
   uchar slotsz[MAXSPILL];
} SpillCache;
static bool /* -> allnops */
spillopt(RegAlloc *ra, Block *blk, SpillCache *s) {
   Function *fn = ra->fn;
   int base = fn->stksiz; /* spill slots start here (stksiz updated after fini) */
   bool allnops = 1;

   if (blk->npred != 1 || blk->_pred0 != blk->lprev) {
      memset(s->regslot, -1, sizeof s->regslot);
      memset(s->slotreg, -1, sizeof s->slotreg);
   }

   for (int i = 0; i < blk->ins.n; ++i) {
      Instr *ins = &instrtab[blk->ins.p[i]];
      int off, slot, reg, sz;

      if (ins->op == Onop) continue;
      if (oisloadstore(ins->op) && ins->l.t == RSTACK && !(ins->f&INSKEEP)
       && (off = ins->l.i - base) % 4 == 0 && (uint)(slot = off / 4) < ra->stktop8
       && slot < MAXSPILL) {
         sz = loadstoresz(ins->op);
         if (oisload(ins->op) && ins->reg) {
            reg = ins->reg - 1;
            if (s->slotreg[slot] == reg && s->slotsz[slot] == sz) { /* hit */
               ins->op = Onop;
               continue;
            }
            if (s->regslot[reg] >= 0) s->slotreg[s->regslot[reg]] = -1;
            if (s->slotreg[slot] >= 0) s->regslot[s->slotreg[slot]] = -1;
            s->slotreg[slot] = reg, s->slotsz[slot] = sz, s->regslot[reg] = slot;
            allnops = 0;
            continue;
         } else if (oisstore(ins->op)) {
            if (ins->r.t == RREG) {
               reg = ins->r.i;
               if (s->slotreg[slot] == reg && s->slotsz[slot] == sz) { /* hit */
                  ins->op = Onop;
                  continue;
               }
               if (s->regslot[reg] >= 0) s->slotreg[s->regslot[reg]] = -1;
               if (s->slotreg[slot] >= 0) s->regslot[s->slotreg[slot]] = -1;
               s->slotreg[slot] = reg, s->slotsz[slot] = sz, s->regslot[reg] = slot;
            } else {
               if (s->slotreg[slot] >= 0) s->regslot[s->slotreg[slot]] = -1;
               s->slotreg[slot] = -1;
            }
            allnops = 0;
            continue;
         }
      }

      if (!(ins->op == Omove && ins->l.bits == ins->r.bits))
         allnops = 0;
      /* clobbers */
      if (ins->reg) {
         reg = ins->reg - 1;
         if (s->regslot[reg] >= 0) s->slotreg[s->regslot[reg]] = -1;
         s->regslot[reg] = -1;
      }
      if (ins->op == Ocall || ins->op == Ocall2r) {
         regset rclob = allregset &~ (mctarg->rglob | mctarg->rcallee);
         for (int r = 0; r < MAXREGS; ++r)
            if (rstest(rclob, r)) {
               if (s->regslot[r] >= 0) s->slotreg[s->regslot[r]] = -1;
               s->regslot[r] = -1;
            }
      } else if ((ins->op == Omove || (ins->f&INS2ADDR)) && ins->l.t == RREG) {
         if (s->regslot[ins->l.i] >= 0) s->slotreg[s->regslot[ins->l.i]] = -1;
         s->regslot[ins->l.i] = -1;
      } else if (ins->op == Oswap) {
         for (int j = 0; j < 2; ++j) {
            if (ins->oper[j].t != RREG) continue;
            if (s->regslot[ins->oper[j].i] >= 0) s->slotreg[s->regslot[ins->oper[j].i]] = -1;
            s->regslot[ins->oper[j].i] = -1;
         }
      }
   }
   if (blk->jmp.t == Jtailcall) allnops = 0;

   return allnops;
}

static void
fini(RegAlloc *ra) {
   int id = 0;
   Function *fn = ra->fn;
   Block *blk = fn->entry;
   SpillCache spillcache;
   bool anyspill = ra->stktop8 > 0;
   if (anyspill)
      memset(&spillcache, -1, sizeof spillcache);

   do {
      blk->id = id++;
      bool allnops = devirt(ra, blk);
      if (!allnops && anyspill)
         allnops = spillopt(ra, blk, &spillcache);
      if (allnops && !blk->s2 && blk->npred > 0) { /* remove no-op blocks */
         bool delet = 1;
         for (int i = 0; i < blk->npred; ++i) {
            Block *p = blkpred(blk, i);
            if (p == blk || (p->s2 && !blk->s1))
               delet = 0;
         }
         Block *delpreds[20];
         int ndelpreds = 0;
         for (int i = 0; i < blk->npred && ndelpreds < countof(delpreds); ++i) {
            Block *p = blkpred(blk, i);
            if (!p->s2 && !blk->s1 && (blk->jmp.t == Jret || blk->jmp.t == Jtrap)) {
               /* simplify:
                *
                * @p:
                *   ...
                *   b @blk
                * @blk:
                *   NOP
                *   ret/trap
                */
               assert(p->s1 == blk);
               p->jmp.t = blk->jmp.t;
               p->s1 = NULL;
               delpreds[ndelpreds++] = p;
            } else if (blk->s1 && blk->s1 != blk) {
               /* simplify:
                *
                * @p:
                *   ...
                *   b %x, @blk, @other
                * @blk:
                *   NOP
                *   b @next
                */
               Block *next = blk->s1;
               if (p->s1 == blk) p->s1 = next;
               else if (p->s2 == blk) p->s2 = next;
               else continue;
               for (int i = 0; i < next->npred; ++i) {
                  if (blkpred(next, i) == blk) {
                     blkpred(next, i) = p;
                     goto NextPred;
                  }
               }
               addpred(next, p);
               delpreds[ndelpreds++] = p;
            }
         NextPred:;
         }
         while (ndelpreds) delpred(blk, delpreds[--ndelpreds]);
         if (delet) {
            freeblk(fn, blk);
            --id;
         }
      } else if (allnops) {
         vfree(&blk->ins);
      }
   } while ((blk = blk->lnext) != fn->entry);
   fn->prop &=~ (FNDOM|FNLOOP);
}

static void checklive(RegAlloc *, Function *, bool prunephis);

void
regalloc(Function *fn) {
   RegAlloc ra = {fn, .arena = fn->passarena, .debug = ccopt.dbg.regalloc && dumpfilt(&fn->name->c)};
   Block *blk, *last;

   /* setup */
   if (!allregset) {
      for (int f = 0; f < mctarg->nrf; ++f) {
         for (int r = mctarg->rf[f].r0, n = mctarg->rf[f].n; n-->0; ++r)
            regsets[f] |= BIT(r);
         allregset |= regsets[f];
         allscratchregs |= BIT(mctarg->rf[f].scratch);
      }
   }
   fn->regusage = 0;
   fn->stksiz = alignup(fn->stksiz, 8);
   fn->isleaf = 1;

   /* put into reverse post order */
   sortrpo(fn);

   /* check liveness ranges */
   bool prunephis = ccopt.o >= OPT1;
   checklive(&ra, fn, prunephis);

   /* transform into CSSA */
   fixcssa(&ra);

   fillblkids(fn);
   filldom(fn);
   fillloop(fn);

   if (ra.debug) {
      bfmt(ccopt.dbg.out, "<< Before linear scan >>\n");
      irdump(fn);
   }

   /* linear scan: build lifetime intervals */
   buildintervals(&ra);

   /* linear scan: assign physical registers and stack slots */
   linearscan(&ra);

   /* get out of SSA */
   blk = last = fn->entry->lprev;
   do {
      if (blk->id < 0) continue;
      for (int i = 0; i < blk->npred; ++i) {
         lowerphis(&ra, blkpred(blk, i), blk);
      }
      vfree(&blk->phi);
   } while ((blk = blk->lprev) != last);

   /* devirtualize & final cleanup */
   fini(&ra);
   fn->regusage |= ra.physregusage;
   fn->stksiz += ra.stktop8*4;
   if (fn->stksiz > 1<<24) error(NULL, "'%s' stack frame too big", fn->name);

   for (Interval *it = ra.intertab; ra.intercount > 0; ++it) {
      if (it->nrange > 2) xbfree(it->_rdyn);
      if (it->nrange > 0) --ra.intercount;
   }
}

static bool
checkliveuse(BitSet *livephis, BitSet *defined, Instr *ins, Ref r, Block *blk) {
   if (r.t == RADDR) {
      return checkliveuse(livephis, defined, ins, addrtab.p[r.i].base, blk)
          && checkliveuse(livephis, defined, ins, addrtab.p[r.i].index, blk);
   } else if (r.t != RTMP) return 1;
   if (livephis && instrtab[r.i].op == Ophi) bsset(livephis, r.i);
   return bstest(defined, r.i);
}

/* ensure the definition of a temporary appears before all of its uses
 * also collect live phis (phis used by at least one non phi instruction) */
static void
checklive(RegAlloc *ra, Function *fn, bool prunephis) {
   extern int ninstrtab;
   Block *blk = fn->entry;
   BitSet definedbuf[4] = {0}, *defined = definedbuf;
   ra->livephis = prunephis ? anewbitset(ra->arena, ninstrtab) : NULL;

   if (BSSIZE(ninstrtab) >= countof(definedbuf))
      defined = anewbitset(fn->passarena, ninstrtab);

   bool ok = 1;
   do {
      for (int i = 0; i < blk->phi.n; ++i)
         bsset(defined, blk->phi.p[i]);
      for (int i = 0; i < blk->ins.n; ++i) {
         int t = blk->ins.p[i];
         Instr *ins = &instrtab[t];
         for (int i = 0; i < opnoper[ins->op]; ++i)
            ok &= checkliveuse(ra->livephis, defined, ins, ins->oper[i], blk);
         bsset(defined, t);
      }
      for (int i = 0; i < 2; ++i) {
         if (blk->jmp.arg[i].bits)
            checkliveuse(ra->livephis, defined, NULL, blk->jmp.arg[i], blk);
      }
   } while ((blk = blk->lnext) != fn->entry);
   assert(ok && "bad liveness");

   /* mark live phi phi operands til fixpoint */
   if (prunephis) for (bool chg = 1; chg;) {
      chg = 0;
      do {
         for (int i = 0; i < blk->phi.n; ++i) {
            int p = blk->phi.p[i];
            if (!bstest(ra->livephis, p)) continue;
            for (Ref *a = phiargs(p), *end = a + blk->npred; a != end; ++a) {
               if (a->t == RTMP && instrtab[a->i].op == Ophi && !bstest(ra->livephis, a->i)) {
                  bsset(ra->livephis, a->i);
                  chg = 1;
               }
            }
         }
      } while ((blk = blk->lnext) != fn->entry);
   }
}

/* vim:set ts=3 sw=3 expandtab: */
