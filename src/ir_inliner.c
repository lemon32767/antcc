#include "ir.h"
#include "obj.h"
#include "u_chkarith.h"

typedef struct SavedFunc {
   struct SavedFunc *next;
   internstr name;
   bool emitted;
   bool resumable;
   uchar symflags;
   uchar inlhint;
   uint ninstrtab, ncontab, ncalltab, nphitab;
   Instr *instrtab;
   IRCon *contab;
   IRCall *calltab;
   Ref **phitab;
   Block *entry;
   int nblk;
   Type fnty, retty;
   ABIArg *abiarg;
   ABIRet abiret[MAXABIARGREGS];
   ushort nabiarg, nabiret;
   ushort nretpoints;
   int cost;
} SavedFunc;

enum { MAXINLFNNINS = 50,
       MAXINLFNNBLK = 16,
       MAXINLFNRETS = 16,
       MAXINLFNARGS = 16,};

static struct {
   pmap_of(SavedFunc *) m;
   SavedFunc *list, **ltail;
} savedfns = { .ltail = &savedfns.list };
static Arena *savearena;

static bool
dbgp(Function *fn) {
   return ccopt.dbg.inliner && dumpfilt(&fn->name->c);
}

static int
inscost(const Instr *ins) {
   static char inscost[NOPER];
   if (!inscost[Oadd]) for (int o = Onop+1; o < NOPER; ++o) {
      if (in_range(o, Odiv, Ourem)) inscost[o] = 2;
      else if (oisalloca(o)) inscost[o] = 4;
      else if (oisloadstore(o)) inscost[o] = 2;
      else if (o == Ocall) inscost[o] = 20;
      else if (o == Ointrin) inscost[o] = 10;
      else if (o == Oxvaprologue) inscost[o] = 50;
      else if (o == Ovastart || o == Ovaarg) inscost[o] = 15;
      else inscost[o] = 1;
   }
   return inscost[ins->op];
}

static int
blkcost(Block *b) {
   int cost = 0;
   if (b->s2 || b->s1 != b->lnext)
      ++cost;
   for (int i = 0; i < b->ins.n; ++i)
      cost += inscost(&instrtab[b->ins.p[i]]);
   cost += b->phi.n * (b->npred - 1);
   cost += b->loopdepth*8;
   return cost;
}

#define isinlinedef(fn) (((fn)->symflags & (SLOCAL|SC99INLFN)) == SC99INLFN)

bool
maybeinlinee(Function *fn) {
   extern int ninstrtab, nfreeinstr;

   if (isinlinedef(fn))
      goto Save;

   if (fn->resumable) return 0;
   if (fn->inlhint & FNINLNEVER) return 0;
   if (!(fn->inlhint & (FNINLC|FNINLALWAYS)) && ccopt.o < OPT1) return 0;
   if (ninstrtab - nfreeinstr > MAXINLFNNINS || fn->nblk > MAXINLFNNBLK)
      return 0;

Save:
   if (!savearena) {
      enum { N = 1<<12 };
      static union { char m[sizeof(Arena) + N]; Arena *_align; } amem;
      savearena = (void *)amem.m;
      savearena->cap = N;
   }

   if (dbgp(fn)) {
      bfmt(ccopt.dbg.out, "> stashing '%s' for inlining\n", fn->name);
   }
   SavedFunc *sv = anewz(&savearena, SavedFunc);
   sv->name = fn->name;
   sv->symflags = fn->symflags;
   sv->resumable = fn->resumable;
   sv->inlhint = fn->inlhint;
   sv->fnty = fn->fnty, sv->retty = fn->retty;
   if (fn->abiarg)
      sv->abiarg = anewcopyn(&savearena, ABIArg, fn->abiarg, fn->nabiarg);
   sv->nabiarg = fn->nabiarg;
   sv->nabiret = fn->nabiret;
   memcpy(sv->abiret, fn->abiret, sizeof sv->abiret);
   Block *_bmap[MAXINLFNNBLK],
         **bmap = fn->nblk < MAXINLFNNBLK ? _bmap
                                          : anewn(fn->passarena, Block *, fn->nblk);
   Block *b = fn->entry;
   sv->nblk = fn->nblk;
   int id = 0;
   do {
      b->id = id++;
      Block *q = anewcopy(&savearena, Block, b);
      q->lprev = NULL;
      q->idom = NULL;
      bmap[b->id] = q;
      sv->nretpoints += b->jmp.t == Jret;

      sv->cost += blkcost(b);
   } while ((b = b->lnext) != fn->entry);
   b = sv->entry = bmap[0];
   do {
      if (b->s1) b->s1 = bmap[b->s1->id];
      if (b->s2) b->s2 = bmap[b->s2->id];
      if (b->npred == 1)
         b->_pred0 = bmap[b->_pred0->id];
      else for (int i = 0; i < b->npred; ++i)
         b->_pred[i] = bmap[b->_pred[i]->id];
      b->lnext = b->lnext == fn->entry ? NULL : bmap[b->lnext->id];
   } while ((b = b->lnext));

   sv->instrtab = anewcopyn(&savearena, Instr, instrtab, (sv->ninstrtab = ninstrtab));
   sv->contab = anewcopyn(&savearena, IRCon, contab.p, (sv->ncontab = contab.n));
   if ((sv->ncalltab = calltab.n)) {
      sv->calltab = anewcopyn(&savearena, IRCall, calltab.p, calltab.n);
      for (int i = 0; i < calltab.n; ++i) {
         if (sv->calltab[i].abiarg)
            sv->calltab[i].abiarg = anewcopyn(&savearena, ABIArg, sv->calltab[i].abiarg,
                  sv->calltab[i].narg);
      }
   }
   if ((sv->nphitab = phitab.n)) {
      sv->phitab = anewcopyn(&savearena, Ref *, phitab.p, phitab.n);
      phitab.n = 0;
   }
   *savedfns.ltail = sv, savedfns.ltail = &sv->next;
   pmap_set(&savedfns.m, fn->name, sv);

   if (dbgp(fn))
      bfmt(ccopt.dbg.out, "  cost = %d\n", sv->cost);

   return 1;
}

static bool
shouldinline(SavedFunc *sv, Block *blk, IRCall *call, int curi) {
   if (sv->resumable) return 0;
   if (sv->nabiarg != call->narg || call->vararg != -1) return 0;
   if (call->narg > 0 && memcmp(sv->abiarg, call->abiarg, sizeof *sv->abiarg * sv->nabiarg) != 0)
      return 0;
   int nabiret = 0;
   for (; nabiret < countof(call->abiret) && call->abiret[nabiret].k; nabiret++) ;
   if (nabiret != sv->nabiret || memcmp(sv->abiret, call->abiret, sizeof *sv->abiret * nabiret) != 0)
      return 0;
   if (sv->nblk > MAXINLFNNBLK) return 0;
   if (sv->nretpoints > MAXINLFNRETS) return 0;
   if (call->narg > MAXINLFNARGS) return 0;

   if (sv->inlhint & FNINLNEVER) return 0;
   if (sv->inlhint & FNINLALWAYS) return 1;
   int cost = sv->cost;
   for (int n = call->narg, i = curi-1; n > 0; --i) {
      assert(i >= 0);
      Instr *ins = &instrtab[blk->ins.p[i]];
      if (ins->op == Oarg) {
         if (isnumcon(ins->r)) cost -= 10;
         --n;
      }
   }
   bool ih = sv->inlhint & FNINLC;
   int thresh = 20;
   if (ccopt.o == OPT1) thresh = 30 + ih*30;
   if (ccopt.o == OPT2) thresh = 120;

   return cost <= thresh + 5;
}

static Ref
mapref(Ref *instrmap, SavedFunc *sv, Ref r) {
   assert(r.bits);
   if (r.t == RTMP) return instrmap[r.i];
   if (r.t == RXCON) {
      IRCon *con = &sv->contab[r.i];
      if (con->cls == KF80)
         return mkflt80con(*(float80 *)&sv->contab[con->f80i]);
      return newxcon(con);
   }
   assert(r.t != RADDR);
   assert(r.t != RSTACK);
   return r;
}

static Block *
inlcall(Function *fn, Block *blk, int curi, SavedFunc *sv, bool threadretjmp) {
   int res[MAXABIARGREGS] = {blk->ins.p[curi]};
   Instr *ins = &instrtab[res[0]];
   enum irclass rcls[MAXABIARGREGS] = {ins->cls};
   IRCall *call = &calltab.p[ins->r.i];
   Ref retvals[MAXINLFNRETS][MAXABIARGREGS];
   Ref args[MAXINLFNARGS];
   assert(call->narg <= countof(args));
   assert(sv->nabiret <= countof(res) && sv->nretpoints <= countof(retvals));
   for (int n = call->narg, i = curi-1; n > 0; --i) {
      assert(i >= 0);
      Instr *ins = &instrtab[blk->ins.p[i]];
      if (ins->op == Oarg) {
         ABIArg abi = sv->abiarg[--n];
         if (!abi.isstk) {
            args[n] = ins->r;
            *ins = mkinstr0(Onop,0);
         } else { /* simulate stack argument with a stack allocation */
            uint siz, align;
            args[n] = mkref(RTMP, blk->ins.p[i]);
            if (abi.ty.isagg) {
               const TypeData *td = &typedata[abi.ty.dat];
               siz = td->siz, align = td->align;
            } else {
               siz = align = cls2siz[abi.ty.cls];
               insertinstr(blk, curi++, mkinstr2(cls2store[abi.ty.cls], 0, args[n], ins->r));
            }
            *ins = mkalloca(siz, align);
         }
      }
   }
   for (int i = 1; i < sv->nabiret; ++i) {
      if (call->abiret[i].k) {
         assert(curi+i < blk->ins.n);
         res[i] = blk->ins.p[curi+i];
         assert(instrtab[res[i]].op == Ocall2r);
         rcls[i] = instrtab[res[i]].cls;
      }
   }
   Block *exit = blksplitafter(fn, blk, curi-1);
   if (!*rcls || threadretjmp) {
      *ins = mkinstr0(Onop,0);
      for (int i = 1; i < sv->nabiret; ++i)
         instrtab[res[i]] = mkinstr0(Onop,0);
   } else {
      if (sv->nretpoints == 1) {
         *ins = mkinstr1(Ocopy, *rcls, NOREF);
         for (int i = 1; i < sv->nabiret; ++i)
            instrtab[res[i]] = mkinstr1(Ocopy, rcls[i], NOREF);
      } else {
         /* turn into a phi */
         *ins = mkinstr1(Ophi, *rcls, NOREF);
         exit->ins.p[0] = newinstr(blk, mkinstr0(Onop,0));
         vpush(&exit->phi, res[0]);
         for (int i = 1; i < sv->nabiret; ++i) {
            instrtab[res[i]] = mkinstr1(Ophi, rcls[i], NOREF);
            exit->ins.p[i] = newinstr(blk, mkinstr0(Onop,0));
            vpush(&exit->phi, res[i]);
         }
      }
   }

   Block *bmap[MAXINLFNNBLK];
   Ref *instrmap = anewnz(fn->passarena, Ref, sv->ninstrtab);
   for (Block *b = sv->entry; b; b = b->lnext) {
      bmap[b->id] = newblk(fn);
   }

   exit->npred = 0;
   exit->_pred0 = NULL;
   blk->s1 = bmap[0];
   int iret = 0;
   /* first pass: copy phis, build instrs and CFG edges */
   for (Block *b = sv->entry, *prev = blk, *new; b; prev = new, b = b->lnext) {
      new = bmap[b->id];
      new->id = fn->nblk++;
      new->lprev = prev;
      prev->lnext = new;
      new->lnext = exit;
      exit->lprev = new;
      if (b->npred == 1) new->_pred0 = bmap[b->_pred0->id];
      else if (b->npred > 0) {
         xbgrow(&new->_pred, b->npred);
         for (int i = 0; i < b->npred; ++i)
            new->_pred[i] = bmap[b->_pred[i]->id];
      }
      new->npred = b->npred;
      for (int i = 0; i < b->phi.n; ++i) {
         int allocinstr(void);
         int t = b->phi.p[i];
         int p = allocinstr();
         instrtab[p] = sv->instrtab[t];
         vpush(&new->phi, p);
         instrmap[t] = mkref(RTMP, p);
      }
      for (int i = 0; i < b->ins.n; ++i) {
         int t = b->ins.p[i];
         Instr ins = sv->instrtab[t];
         Ref rnew = NOREF;
         if (ins.op == Oparam) {
            ins.op = Ocopy;
            assert(ins.l.t == RICON && (uint) ins.l.i < call->narg);
            assert(ins.cls);
            ins.l = args[ins.l.i];
            if (clseqlrefcls(ins.cls, ins.l))
               rnew = ins.l;
         } else if (ins.op == Ocall || ins.op == Ointrin) {
            ins.l = mapref(instrmap, sv, ins.l);
            for (Instr *ins2;
                 ins.l.t == RTMP && (ins2 = &instrtab[ins.l.i])->op == Ocopy
                  && (isaddrcon(ins2->l,0) || (ins2->l.t == RTMP && instrtab[ins.l.i].cls == KPTR));) {
               /* for an indirect function call, eagerly copy-propagate the callee. this allows
                * subsequent inlining of function pointers statically known after the inlining */
               ins.l = ins2->l;
            }
            vpush(&calltab, sv->calltab[ins.r.i]);
            ins.r.i = calltab.n-1;
         } else {
            if (ins.l.t) ins.l = mapref(instrmap, sv, ins.l);
            if (ins.r.t) ins.r = mapref(instrmap, sv, ins.r);
            if (oisarith(ins.op)) {
               if (opnoper[ins.op] == 1) rnew = irunop(NULL, ins.op, ins.cls, ins.l);
               else if (opnoper[ins.op] == 2) rnew = irbinop(NULL, ins.op, ins.cls, ins.l, ins.r);
           }
         }
         instrmap[t] = rnew.bits ? rnew : insertinstr(new, new->ins.n, ins);
      }
      new->jmp.narg = b->jmp.narg;
      if (b->jmp.t == Jret) {
         Ref retval[countof(res)];
         int i;
         for (i = 0; i < b->jmp.narg; ++i)
            retval[i] = b->jmp.arg[i].bits ? mapref(instrmap, sv, b->jmp.arg[i]) : UNDREF;
         for (; i < sv->nabiret; ++i) retval[i] = UNDREF;

         if (threadretjmp) {
            assert(sv->nabiret == 1);
            new->jmp.t = exit->jmp.t;
            new->jmp.arg[0] = retval[0];
            if (exit->s1) {
               new->s1 = exit->s1;
               addpred(new->s1, new);
               if (exit->s2) {
                  new->s2 = exit->s2;
                  addpred(new->s2, new);
               }
            }
            adduse(new, USERJUMP, retval[0]);
         } else {
            new->jmp.narg = 0;
            new->jmp.t = Jb;
            new->s1 = exit;
            memcpy(retvals[iret++], retval, sizeof *retval * sv->nabiret);
            addpred(exit, new);
         }
      } else {
         new->jmp.t = b->jmp.t;
         for (int i = 0; i < b->jmp.narg; ++i)
            adduse(new, USERJUMP, new->jmp.arg[i] = mapref(instrmap, sv, b->jmp.arg[i]));
      }
      if (b->s1) {
         new->s1 = bmap[b->s1->id];
         if (b->s2) new->s2 = bmap[b->s2->id];
      }
   }

   /* second pass: fill in phis */
   for (Block *b = bmap[0]; b != exit; b = b->lnext) {
      for (int i = 0; i < b->phi.n; ++i) {
         int t = b->phi.p[i];
         Ref *refs = NULL, *src = sv->phitab[instrtab[t].l.i];
         xbgrow(&refs, b->npred);
         for (int i = 0; i < b->npred; ++i) {
            refs[i] = mapref(instrmap, sv, src[i]);
            adduse(b, t, refs[i]);
         }
         vpush(&phitab, refs);
         instrtab[t].l.i = phitab.n - 1;
      }
   }

   exit->id = fn->nblk;
   fn->prop &= ~FNUSE;
   if (!threadretjmp && ins->cls && sv->nretpoints > 0) {
      assert(sv->nretpoints == exit->npred);
      if (sv->nretpoints == 1) {
         /* fill copies */
         for (int i = 0; i < sv->nabiret; ++i) {
            Ref it = instrtab[res[i]].l = retvals[0][i];
            adduse(exit, res[i], it);
         }
      } else {
         /* fill phis */
         for (int i = 0; i < sv->nabiret; ++i) {
            Ref *refs = NULL;
            xbgrow(&refs, sv->nretpoints);
            for (int j = 0; j < sv->nretpoints; ++j) {
               refs[j] = retvals[j][i];
               adduse(exit, res[i], refs[j]);
            }
            vpush(&phitab, refs);
            instrtab[res[i]].l = mkref(RXXX, phitab.n-1);
         }
      }
   }
   bmap[0]->_pred0 = blk;
   bmap[0]->npred = 1;
   return exit;
}

/* look for
 *   %t = call ...
 *   b %t, @a, @b  |  ret %x
 * then the rets in the inlined call can be made to point directly to @a,@b or to
 * return from original caller, instead of putting the inner return value in a temp phi
 */
static bool
canthreadreturn(Block *b, int callt) {
   /* inlining pass makes uselists not fully updated but this single-use check is valid
    * assuming initial FNUSE and recursive inlining adds uses for the inserted instrs. */
   if (instruse[callt] && !instruse[callt]->next
    && b->jmp.narg == 1 && b->jmp.arg[0].bits == mkref(RTMP, callt).bits) {
      if (b->s1) {
         /* phis require more complex surgery */
         if (b->s1->phi.n) return 0;
         if (b->s2 && b->s2->phi.n) return 0;
      }
      for (int t, i = b->ins.n - 1; i >= 0; --i) {
         if (instrtab[t = b->ins.p[i]].op == Onop) continue;
         return t == callt;
      }
   }
   return 0;
}

enum { MAX_REC_INLINE = 16 };
int
doinline(Function *fn) {
   FREQUIRE(FNUSE);
   if (calltab.n == 0 || !savedfns.list) return 0;
   Block *b = fn->entry;
   struct Stack { /* stack of callees being inline expanded */
      Block *b; /* block after the end of expansion */
      SavedFunc *sv;
   } stkbuf[MAX_REC_INLINE], *stk = stkbuf + MAX_REC_INLINE, *stkend = stk;
   bool dumpbefore = 0;
   int any = 0;
   do {
      if (stk != stkend && b == stk->b)
         ++stk; /* pop */
      else if (stk == stkbuf) /* stack full? */
         continue;
      for (int i = 0; i < b->ins.n; ++i) {
         Instr *ins = &instrtab[b->ins.p[i]];
         if (ins->op != Ocall) continue;
         if (!isaddrcon(ins->l,0)) continue;
         IRCall *call = &calltab.p[ins->r.i];
         internstr fname = xcon2sym(ins->l.i);
         SavedFunc **pcallee, *sv;
         if ((pcallee = pmap_get(&savedfns.m, fname))
           && shouldinline(sv = *pcallee, b, call, i)) {
            for (struct Stack *s = stk; s != stkend; ++s) {
               if (s->sv == sv) goto Skip; /* recursion encountered */
            }
            if (dbgp(fn)) {
               if (!dumpbefore) {
                  bfmt(ccopt.dbg.out, "<< Before inlining >>\n");
                  irdump(fn);
                  dumpbefore = 1;
               }
            }

            ++any;
            (--stk)->b = inlcall(fn, b, i, *pcallee, canthreadreturn(b, b->ins.p[i]));
            stk->sv = sv;
            if (dbgp(fn)) {
               bfmt(ccopt.dbg.out, "<< After inlining '%s' (@%d-@%d) >>\n", fname, b->lnext->id, stk->b->id);
               irdump(fn);
            }
            break;
         }
      Skip:;
      }
   } while ((b = b->lnext) != fn->entry);
   return any;
}

static Function
rematerialize(Arena **arena, internstr name, SavedFunc *sv) {
   Function fn = { arena, .name = name, .symflags = sv->symflags, .fnty = sv->fnty,
      .retty = sv->retty, .abiarg = sv->abiarg, .nabiarg = sv->nabiarg,
      .nabiret = sv->nabiret, .resumable = sv->resumable
   };
   memcpy(fn.abiret, sv->abiret, sizeof *fn.abiret * fn.nabiret);
   irinit(&fn);
   extern int ninstrtab;
   ninstrtab = sv->ninstrtab;
   if (ninstrtab) memcpy(instrtab, sv->instrtab, ninstrtab * sizeof *instrtab);
   vpushn(&calltab, sv->calltab, sv->ncalltab);
   vpushn(&phitab, sv->phitab, sv->nphitab);
   vpushn(&contab, sv->contab, sv->ncontab);

   fn.nblk = 0;
   struct Block *last = fn.entry = NULL;
   for (struct Block *b = sv->entry, *next; b; b = next) {
      next = b->lnext;
      if (last) {
         b->lprev = last;
         last->lnext = b;
      } else {
         fn.entry = b;
         b->lprev = b;
      }
      last = b;
      if (!next) {
         fn.entry->lprev = b;
         b->lnext = fn.entry;
      }
      ++fn.nblk;
   }
   fn.entry->lprev->lnext = fn.entry;
   memset(instruse, 0, sizeof *instruse * ninstrtab);
   filluses(&fn);

   return fn;
}

void
emitxinlfns(bool all) {
   enum { N = 1 << 12 };
   static union { char m[sizeof(Arena) + N]; Arena *_align; } amem[2];
   Arena *arena = (void *)amem[0].m, *passarena = (void *)amem[1].m;
   arena->cap = N;
   passarena->cap = N;

   /* looping until fixpoint because emitting functions might generate
    * references to other stashed functions, which might have already been
    * visited, but they need to be visited them again */
   for (bool change = 1; change;) {
      change = 0;
      for (SavedFunc *sv = savedfns.list; sv; sv = sv->next) {
         if (!sv->emitted && (fnisneeded(sv->name) || !(sv->symflags & (SLOCAL|SC99INLFN)) || all)) {
            sv->emitted = 1;
            Function fn = rematerialize(&arena, sv->name, sv);
            fn.passarena = &passarena;
            if (dbgp(&fn)) {
               bfmt(ccopt.dbg.out, "<< Rematerialize inlinee >>\n");
               irdump(&fn);
            }
            irfini_end(&fn);
            change = 1;
            freearena(&arena);
         }
      }
   }
}

/* vim:set ts=3 sw=3 expandtab: */
