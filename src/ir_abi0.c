#include "ir.h"
#include "u_chkarith.h"

/**  This pass adds in ABI arguments/returns register mappings
 **  and lowers aggregate params/args/returns into scalars
 **
 **  invariant: all `call` instructions when doing this pass shall be preceded by
 **  exactly narg `arg` instructions with no other instructions in between
 **/

typedef vec_of(ABIArg) ABIArgVec;

static ABIArgDesc
abiret(ABIRet ret[], ABIArgVec *args, int *ni, IRType retty) {
   ABIArgDesc d = mctarg->abiret(ni, retty);
   if (retty.isagg) {
      if (d.t == AIREG) { /* aggregate by hidden pointer */
         vpush(args, ((ABIArg) { cls2type(KPTR), .reg = d.reg[1] }));
         if (d.reg[0] < 0) {
            memset(ret, 0, sizeof *ret * MAXABIARGREGS);
         } else {
            ret[0].k = KPTR;
            ret[0].r = d.reg[0];
         }
         return d;
      }
   } else if (retty.cls) {
      assert(d.t == ADREG && d.nreg == 1);
   }
   assert(d.t == ADREG);
   for (int i = 0; i < d.nreg; ++i) {
      ret[i].k = d.cls[i];
      ret[i].r = d.reg[i];
   }
   return d;
}

static ABIArgDesc
abiarg(ABIArgVec *abiargs, int *ni, int *nf, int *ns, IRType ty) {
   ABIArgDesc d = mctarg->abiarg(ni, nf, ns, ty);
   switch (d.t) {
   case ADREG: /* by regs */
      for (int i = 0; i < d.nreg; ++i)
         vpush(abiargs, ((ABIArg) { cls2type(d.cls[i]), .reg = d.reg[i] }));
      break;
   case ADSTACK: /* by value in stack */
      assert(d.stk == (short)d.stk && "arg stack frame too big :(");
      vpush(abiargs, ((ABIArg) { ty, .isstk = 1, .stk = d.stk }));
      break;
   case AIREG: /* aggregate by pointer in reg */
      vpush(abiargs, ((ABIArg) { cls2type(KPTR), .reg = d.reg[0] }));
      break;
   case AISTACK: /* aggregate by pointer in stack */
      assert(d.stk == (short)d.stk && "arg stack frame too big :(");
      vpush(abiargs, ((ABIArg) { cls2type(KPTR), .isstk = 1, .stk = d.stk }));
      break;
   default:
      assert(0);
   }
   return d;
}

static Instr
copyparam(Function *fn, int *curi, int param, ABIArg abi) {
   Instr par = mkinstr2(Oparam, abi.ty.cls, mkref(RICON, param), mktyperef(abi.ty));
   if (!abi.isstk) { /* reg */
      assert(!abi.ty.isagg);
      return par;
   }
   par.r = mktyperef((IRType){.cls = KPTR});
   if (!abi.ty.isagg) { /* scalar in stack */
      enum op ld;
      par.cls = KPTR;
      if (abi.ty.cls == KPTR) abi.ty.cls = siz2intcls[cls2siz[abi.ty.cls]];
      ld = cls2load[abi.ty.cls];
      return mkinstr1(ld, abi.ty.cls, insertinstr(fn->entry, (*curi)++, par));
   } else { /* aggregate in stack */
      par.cls = KPTR;
      return par;
   }
}

static void
patchparam(Function *fn, int *curi, int *param, int tydat, int nabi, ABIArg abi[MAXABIARGREGS], uchar stride) {
   Block *blk = fn->entry;

   for (; *curi < blk->ins.n; ++*curi) {
      Instr *ins = &instrtab[blk->ins.p[*curi]];
      if (ins->op != Oparam) continue;
      assert(ins->r.t == RTYPE
            && ins->r.i == (tydat < 0 ? abi[0].ty : (IRType){.isagg=1, .dat=tydat}).bits);
      if (abi[0].ty.isagg || tydat < 0 || abi[0].ty.bits == cls2type(KPTR).bits) {
         /* aggregate in stack or scalar, just copy */
         assert(nabi < 2);
         *ins = copyparam(fn, curi, *param, abi[0]);
         if (ins->l.t == RTMP)
            adduse(blk, ins - instrtab, ins->l);
         ++*param;
      } else { /* aggregate in registers, materialize */
         assert(nabi >= 1);

         assert(tydat >= 0);
         const TypeData *td = &typedata[tydat];
         assert(td->align <= 16);
         uint align = td->siz <= 4 ? 4 : alignup(td->align, 8);
         *ins = mkalloca(td->siz, align);
         Ref alloc = mkref(RTMP, ins - instrtab),
             r[MAXABIARGREGS];
         for (int i = 0; i < nabi; ++i, ++*param)
            r[i] = insertinstr(blk, ++*curi, copyparam(fn, NULL, *param, abi[i]));
         /* transform
          *  %x = param %p
          * into
          *  %x = alloca...
          *  store* %x, %a
          *  store* %x + N, %b
          *  ...
          */
         for (int i = 0; i < nabi; ++i) {
            Instr offst = mkinstr2(Oadd, KPTR, alloc, mkref(RICON, stride*i));
            Ref dst = !i ? alloc : insertinstr(blk, ++*curi, offst);
            insertinstr(blk, ++*curi,
                  mkinstr2(cls2store[abi[i].ty.isagg ? KPTR : abi[i].ty.cls], 0, dst, r[i]));
         }
      }
      ++*curi;
      break;
   }
}

static void
load2regs(Ref out[], IRType typ, Ref src, int nabi, enum irclass abicls[], uchar stride, Block *blk, int *curi) {
   uint align = typedata[typ.dat].align;
   uint siz = typedata[typ.dat].siz;
   if (src.t == RTMP && oisalloca(instrtab[src.i].op)) {
      /* use actual alignment as opposed to min required type alignment */
      uint aalign = 1 << (instrtab[src.i].op - Oalloca1);
      assert(aalign >= align);
      align = aalign;
   }
   /* deconstruct into
    * %a = load* %x
    * (%b = load* %x + N)
    */
   /* XXX this generates pretty bad code for small-alignment structs even on platforms where unaligned loads are available.. */
   if (align >= 4) {
      for (int i = 0; i < nabi; ++i) {
         Instr ins = {0};
         ins.op = cls2load[ins.cls = abicls[i]];
         if (i == 0) ins.l = src;
         else {
            Instr adr = mkinstr2(Oadd, KPTR, src, mkref(RICON, stride*i));
            ins.l = insertinstr(blk, (*curi)++, adr);
         }
         out[i] = insertinstr(blk, (*curi)++, ins);
      }
   } else {
      for (int i = 0; i < nabi; ++i) {
         Instr ld = {0};
         Ref reg, temp;
         uint n = cls2siz[abicls[i]] / align;
         assert(n > 0);
         ld.op = Oloadu8 + ilog2(align)*2;
         ld.cls = abicls[i];
         for (int o = 0; o < n && (i*cls2siz[ld.cls])+o*align < siz; ++o) {
            if (i+o == 0)
               ld.l = src;
            else {
               Instr adr = mkinstr2(Oadd, KPTR, src, mkref(RICON, i*stride + o*align));
               ld.l = insertinstr(blk, (*curi)++, adr);
            }
            temp = insertinstr(blk, (*curi)++, ld);
            if (o > 0) {
               Ref t = insertinstr(blk, (*curi)++, mkinstr2(Oshl, ld.cls, temp, mkref(RICON, o*align*8)));
               reg = insertinstr(blk, (*curi)++, mkinstr2(Oior, ld.cls, reg, t));
            } else {
               reg = temp;
            }
         }
         out[i] = reg;
      }
   }
}

static int
patcharg(Block *blk, int *icall, IRCall *call,
         int argidx, int nabi, ABIArg abi[MAXABIARGREGS], uchar stride) {
   int arginst = *icall - (call->narg - argidx);
   Instr *arg = &instrtab[blk->ins.p[arginst]];
   assert(arg->op == Oarg && arg->l.t == RTYPE);
   if (ref2type(arg->l).isagg) { /* aggregate argument */
      if (abi[0].ty.isagg) {  /* aggregate in stack */
         assert(nabi == 0);
         /* XXX do this better.. */
         /* ptr %dst = arg <stk dst> */
         /* (blit %dst, %src) */
         Ref dst = mkref(RTMP, arg - instrtab);
         uint align = typedata[abi->ty.dat].align, siz = typedata[abi->ty.dat].siz;
         Ref src = arg->r;
         if (src.t == RTMP && oisalloca(instrtab[src.i].op)) {
            align = 1 << (instrtab[src.i].op - Oalloca1);
         }
         if (align > 8) align = 8;
         arg->cls = KPTR;
         arg->r = mkref(RICON, abi->stk);
         for (uint off = 0; off < siz; off += align) {
            Ref sadr = off == 0 ? src : insertinstr(blk, ++arginst, mkinstr2(Oadd, KPTR, src, mkref(RICON, off)));
            Ref tmp = insertinstr(blk, ++arginst, mkinstr1(Oloads8+2*ilog2(align), align < 8 ? KI32 : KI64, sadr));
            Ref dadr = off == 0 ? dst : insertinstr(blk, ++arginst, mkinstr2(Oadd, KPTR, dst, mkref(RICON, off)));
            insertinstr(blk, ++arginst, mkinstr2(Ostorei8+ilog2(align), 0, dadr, tmp));
         }
         *icall = arginst + (call->narg - argidx);
         return 1;
      } else if (abi[0].ty.cls == KPTR) { /* aggregate by pointer */
         /* XXX make a copy */
         assert(nabi == -1 || nabi == 1);
         arg->cls = KPTR;
         return 1;
      } else { /* aggregate in registers */
         assert(nabi > 0);
         Ref r[MAXABIARGREGS];
         IRType typ = ref2type(arg->l);
         delinstr(blk, arginst);
         enum irclass retcls[MAXABIARGREGS];
         for (int i = 0; i < nabi; i++) retcls[i] = abi[i].ty.cls;
         load2regs(r, typ, arg->r, nabi, retcls, stride, blk, &arginst);
         for (int i = 0; i < nabi; ++i)
            insertinstr(blk, arginst++, mkinstr2(Oarg, 0, mktyperef(abi[i].ty), r[i]));
         *icall = arginst + (call->narg - argidx - 1);
         return nabi;
      }
   } else { /* normal scalar argument */
      assert(nabi >= 0);
      return 1;
   }
}
void
abi0_call(Function *fn, Instr *ins, Block *blk, int *curi, Ref retaddr) {
   ABIArg abiargsbuf[32];
   ABIArgVec abiargs = VINIT(abiargsbuf, countof(abiargsbuf));
   bool sretarghidden = 0;
   int ni, nf, ns, vararg, nret = 0;
   IRCall *call = &calltab.p[ins->r.i];

   vararg = call->vararg;
   ni = nf = ns = 0;
   assert(!ins->cls == !call->ret.bits);
   ABIArgDesc rdesc = abiret(call->abiret, &abiargs, &ni, call->ret);
   nret = rdesc.t == ADREG ? rdesc.nreg : 0;
   if (call->ret.isagg) { /* adjust struct return */
      IRType retty = call->ret;
      TypeData *td = &typedata[retty.dat];
      sretarghidden = ni == 0;

      if (!retaddr.bits) {
         uint align = td->align, ralign;
         for (int i = 0; i < nret; ++i)
            align = align < (ralign = cls2siz[call->abiret[i].k]) ? ralign : align;
         Instr alloca = mkalloca(td->siz, align);
         int ialloca;
         /* swap alloca and call temps so users of original call point to alloca */
         retaddr = insertinstr(blk, ialloca = (*curi)++ - call->narg, *ins);
         *ins = alloca;
         blk->ins.p[ialloca] = ins - instrtab;
         blk->ins.p[*curi] = retaddr.i;
         ins = &instrtab[retaddr.i];
         retaddr.i = blk->ins.p[ialloca];
      }
      if (!nret) /* hidden pointer argument */
         insertinstr(blk, (*curi)++ - call->narg,
                     mkinstr2(Oarg, 0, mktyperef((IRType){.cls=KPTR}), retaddr));
   }

   /* adjust args */
   for (int i = 0, i2 = ni + sretarghidden; i < call->narg; ++i) {
      int arginst = *curi - (call->narg - i);
      Instr *arg = &instrtab[blk->ins.p[arginst]];
      assert(arg->op == Oarg);
      IRType pty = ref2type(arg->l);
      int first = abiargs.n;
      ABIArgDesc d = abiarg(&abiargs, &ni, &nf, &ns, pty);
      int nabi = d.t == ADSTACK ? 0 : d.t == AISTACK ? -1 : d.nreg;
      int ret = patcharg(blk, curi, call, i, nabi, &abiargs.p[first], d.stride);
      if (call->vararg == i) vararg = i2;
      i2 += ret;
   }
   call->argstksiz = ns;
   assert(call->argstksiz == ns && "call stack frame too large :(");
   /* adjust return */
   if (call->ret.isagg) {
      if (rdesc.t == AIREG) {
         ins->cls = 0;
         if (call->abiret[0].k) {
            /* the result location pointer is also returned by the callee, e.g. in x86 */
            ins->cls = KPTR;
            ++nret;
            /* even if this is not used, the register copy
             * must be emitted for the register allocator to know */
         }
      } else {
         assert(rdesc.t == ADREG);
         Ref r[MAXABIARGREGS];
         assert(in_range(nret, 1, MAXABIARGREGS));
         ins->cls = call->abiret[0].k;
         r[0] = mkref(RTMP, ins - instrtab);
         for (int i = 1; i < nret; ++i) {
            Instr reti = mkinstr1(Ocall2r, call->abiret[i].k, r[0]);
            r[i] = insertinstr(blk, ++*curi, reti);
         }
         for (int i = 0; i < nret; ++i) {
            Instr store = { cls2store[call->abiret[i].k] };
            if (i == 0) {
               store.l = retaddr;
            } else {
               Instr addr = mkinstr2(Oadd, KPTR, retaddr, mkref(RICON, rdesc.stride*i));
               store.l = insertinstr(blk, ++*curi, addr);
            }
            store.r = r[i];
            insertinstr(blk, ++*curi, store);
         }
      }
   }

   if (call->ret.isagg) call->ret = (IRType){0};
   call->vararg = vararg;
   call->abiarg = anewcopyn(fn->arena, ABIArg, abiargs.p, abiargs.n);
   call->narg = abiargs.n;
   vfree(&abiargs);
}

void
abi0(Function *fn) {
   ABIArg abiargsbuf[32];
   uint nparam = typedata[fn->fnty.dat].nmemb;
   const Type *paramty = typedata[fn->fnty.dat].param;
   ABIArgVec abiargs = VINIT(abiargsbuf, countof(abiargsbuf));
   int rvovar = -1;
   int ni = 0, nf = 0, ns = 0, istart = 0;
   ABIArgDesc retdesc = {.Z=0};
   Block *blk;
   Ref sret = {0};
   Type retty = fn->retty;
   if (iscomplex(retty)) retty = complex2struct(retty);

   FREQUIRE(FNUSE);

   if (retty.t == TYVOID) {
      fn->nabiret = 0;
   } else {
      retdesc = abiret(fn->abiret, &abiargs, &ni, mkirtype(retty));
      if (retdesc.t == AIREG) { /* ret agg by hidden pointer */
         Instr param = copyparam(fn, NULL, 0, abiargs.p[0]);
         sret = insertinstr(fn->entry, 0, param);
         if ((fn->nabiret = retdesc.reg[0] >= 0))
            fn->abiret[0] = (ABIRet){KPTR, retdesc.reg[0]};
         ++istart;
         /* increment real param ordinals */
         for (int i = 1; i < fn->entry->ins.n; ++i) {
            Instr *ins = &instrtab[fn->entry->ins.p[i]];
            if (ins->op == Oparam) ++ins->l.i;
         }
      } else {
         fn->nabiret = retdesc.t == ADREG ? retdesc.nreg : 0;
      }
   }

   /* adjust params */
   for (int i = 0, param = abiargs.n; i < nparam; ++i) {
      IRType pty = mkirtype(paramty[i]);
      int first = abiargs.n;
      ABIArgDesc d = abiarg(&abiargs, &ni, &nf, &ns, pty);
      int nabi = d.t == ADSTACK ? 0 : d.t == AISTACK ? -1 : d.nreg;
      patchparam(fn, &istart, &param, pty.isagg ? pty.dat : -1, nabi, &abiargs.p[first], d.stride);
   }
   fn->abiarg = anewcopyn(fn->arena, ABIArg, abiargs.p, abiargs.n);
   fn->nabiarg = abiargs.n;
   vfree(&abiargs);

   if (retdesc.t == AIREG && isagg(retty)) {
      /* for structures returned by hidden pointer argument,
       * if all return instrs return local var X, make X point to the result location,
       * if a return returns the struct result of a call directly, thread the result location
       * to the callee too
       * (return value optimization (RVO)) */
      blk = fn->entry;
      do {
         Ref arg = blk->jmp.arg[0];
         if (blk->jmp.t != Jret) continue;
         if (!arg.bits) continue;
         if (arg.t == RTMP && instrtab[arg.i].op == Ocall) {
            IRCall *call = &calltab.p[instrtab[arg.i].r.i];
            assert(call->ret.isagg && call->ret.dat == retty.dat);
            assert(instruse[arg.i] && !instruse[arg.i]->next && instruse[arg.i]->u == USERJUMP);
            call->do_rvo = 1;
            continue;
         } else if (arg.t != RTMP || !oisalloca(instrtab[arg.i].op)) {
            rvovar = -1;
            break;
         }
         if (rvovar == -1) {
            rvovar = arg.i;
         } else if (arg.i != rvovar) {
            rvovar = -1;
            break;
         }
      } while ((blk = blk->lnext) != fn->entry);
      if (rvovar != -1) {
         instrtab[rvovar] = mkinstr1(Ocopy, KPTR, sret);
         adduse(fn->entry, rvovar, sret);
      }
   }

   blk = fn->entry->lnext;
   int id = 1;
   do {
      /* adjust vaargs and calls */
      for (int iinstr = 0, t; iinstr < blk->ins.n; ++iinstr) {
         Instr *ins = &instrtab[t = blk->ins.p[iinstr]];
         if (ins->op == Ovastart) mctarg->vastart(fn, blk, &iinstr);
         else if (ins->op == Ovaarg) mctarg->vaarg(fn, blk, &iinstr);
         else if (ins->op == Ocall) {
            Ref retaddr = NOREF;
            if (sret.bits && calltab.p[ins->r.i].do_rvo)
               retaddr = sret;
            abi0_call(fn, ins, blk, &iinstr, retaddr);
         }
      }

      /* adjust returns */
      if (isagg(retty) && blk->jmp.t == Jret && blk->jmp.arg[0].bits) {
         assert(!blk->jmp.arg[1].bits);
         Ref *retv = &blk->jmp.arg[0];
         if (retdesc.t == ADREG) { /* aggregate return in register(s) */
            blk->jmp.narg = fn->nabiret;
            deluse(blk, USERJUMP, *retv);
            Ref r[MAXABIARGREGS];
            int curi = blk->ins.n;
            enum irclass retcls[MAXABIARGREGS];
            for (int i = 0; i < fn->nabiret; i++) retcls[i] = fn->abiret[i].k;
            load2regs(r, mkirtype(retty), *retv, fn->nabiret, retcls, retdesc.stride, blk, &curi);
            for (int i = 0; i < fn->nabiret; ++i) {
               retv[i] = r[i];
               adduse(blk, USERJUMP, r[i]);
            }
         } else {
            /* aggregate return (arg[0] is pointer to return value) */
            if (retv->t == RTMP && instrtab[retv->i].op == Ocall) {
               /* copy elision of call in tail position */
               IRCall *call = &calltab.p[instrtab[retv->i].r.i];
               assert(call->do_rvo);
            } else if (rvovar == -1) {
               /* blit %sret, %arg */
               IRType typ = mkirtype(retty);
               deluse(blk, USERJUMP, *retv);
               insertinstr(blk, blk->ins.n, mkarginstr(typ, sret));
               insertinstr(blk, blk->ins.n, mkarginstr(typ, *retv));
               insertinstr(blk, blk->ins.n, mkintrin(INstructcopy, 0, 2));
               *retv = sret;
               adduse(blk, USERJUMP, *retv);
            } else {
               assert(retv->bits == mkref(RTMP, rvovar).bits);
            }
            if (!fn->abiret[0].k) {
               blk->jmp.narg = 0;
               deluse(blk, USERJUMP, *retv);
               memset(blk->jmp.arg, 0, sizeof blk->jmp.arg);
            }
         }
      }
      blk->id = id++;
   } while ((blk = blk->lnext) != fn->entry);


   /* vaargs might break these */
   if (!(fn->prop & FNUSE)) filluses(fn);
   fn->prop &= ~(FNBLKID | FNRPO);
}

/* vim:set ts=3 sw=3 expandtab: */
