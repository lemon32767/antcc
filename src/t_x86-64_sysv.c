#include "t_x86-64.h"
#include "obj.h"

static int classify(uchar cls[2], const TypeData *td, uint off);

static bool
clsscalar(uchar cls[2], uint off, Type ty) {
   if (iscomplex(ty)) return classify(cls, &typedata[complex2struct(ty).dat], off);
   enum irclass k = type2cls[scalartypet(ty)];
   uchar *fcls = &cls[off/8];
   if (isflt(ty)) { /* SSE */
      assert(k != KF80); /* handled in classify */
      if (!*fcls || (*fcls == KF32 && k > *fcls))
         *fcls = k;
   } else { /* INTEGER */
      assert(isint(ty) || ty.t == TYPTR);
      if (cls2siz[*fcls] < cls2siz[k])
         *fcls = k == KPTR ? KI64 : k;
   }
   if (off % 8 >= 4 && cls2siz[*fcls] < 8)
      *fcls = kisint(*fcls) ? KI64 : KF64;
   return 1;
}

static int
classifyarr(uchar cls[2], Type ty, uint off) {
   Type chld = typechild(ty);
   uint n = typearrlen(ty), siz = typesize(chld);
   if (isflt(chld) && siz > 8 && type2cls[scalartypet(chld)] == KF80) /* X87 -> memory */
      return 0;
   assert(n > 0);
   for (uint i = 0; i < n; ++i) {
      uint offx = off + i * siz;
      if (isagg(chld)) {
         if (!classify(cls, &typedata[chld.dat], offx))
            return cls[0] = cls[1] = 0;
      } else if (chld.t == TYARRAY) {
         if (!classifyarr(cls, chld, offx))
            return cls[0] = cls[1] = 0;
      } else {
         if (!clsscalar(cls, offx, chld))
            return cls[0] = cls[1] = 0;
      }
   }
   return !!cls[0] + !!cls[1];
}

static int
classify(uchar cls[2], const TypeData *td, uint off) {
   uint siz = alignup(td->siz, 4);
   if (siz > 16) /* MEMORY */
      return 0;
   if (iscomplext(td->t)) {
      if (type2cls[td->child.t] == KF80)
         return cls[0] = cls[1] = 0;
      if (!clsscalar(cls, off, td->child) || !clsscalar(cls, off+typesize(td->child), td->child))
         return cls[0] = cls[1] = 0;
      goto End;
   }
   assert(isaggt(td->t));
   for (int i = 0; i < td->nmemb; ++i) {
      FieldData *fld = &td->fld[i].f;
      uint align = typealign(fld->t);
      if (fld->bitf && !fld->bitsiz) continue;
      if (alignup(fld->off, align) != fld->off) /* unaligned field -> MEMORY */
         return cls[0] = cls[1] = 0;
      if (isagg(fld->t)) {
         if (!classify(cls, &typedata[fld->t.dat], off + fld->off))
            return cls[0] = cls[1] = 0;
      } else if (fld->t.t == TYARRAY) {
         if (isincomplete(fld->t)) continue;
         if (!classifyarr(cls, fld->t, off + fld->off))
            return cls[0] = cls[1] = 0;
      } else if (isflt(fld->t) && type2cls[scalartypet(fld->t)] == KF80) { /* X87 -> MEMORY */
         return cls[0] = cls[1] = 0;
      } else {
         if (!clsscalar(cls, fld->off + off, fld->t))
            return cls[0] = cls[1] = 0;
      }
   }
End:
   return !!cls[0] + !!cls[1];
}

#define MAX(a,b) ((a)>(b)?(a):(b))
static inline int
stackargsize(IRType ty) {
   return ty.isagg ? alignup(typedata[ty.dat].siz, 8) : MAX(cls2siz[ty.cls],8);
}
static inline int
stackargalign(IRType ty) {
   return ty.isagg ? MAX(typedata[ty.dat].align, 8) : MAX(cls2siz[ty.cls],8);
}

static ABIArgDesc
abiarg(int *ni, int *nf, int *ns, IRType typ) {
   static const uchar intregs[] = { RDI, RSI, RDX, RCX, R8, R9 };
   enum { NINT = countof(intregs), NFLT = 8 };

   ABIArgDesc d;
   if (!typ.isagg) {
      if (typ.cls == KF80) { /* X87 -> MEMORY */
         d.t = ADSTACK, d.stk = alignup(*ns, 16);
         *ns = d.stk + 16;
         return d;
      } else if (kisflt(d.cls[0] = typ.cls) && *nf < NFLT) {
         d.reg[0] = XMM0 + (*nf)++;
      } else if (kisint(d.cls[0]) && *ni < NINT) {
         d.reg[0] = intregs[(*ni)++];
      } else {
         d.t = ADSTACK, d.stk = *ns;
         *ns += 8;
         return d;
      }
      d.t = ADREG, d.nreg = 1;
      return d;
   }
   memset(&d, 0, sizeof d);
   int ret = classify(d.cls, &typedata[typ.dat], /*off=*/0);
   if (!ret) { /*MEMORY*/
      d.t = ADSTACK, d.stk = alignup(*ns, stackargalign(typ));
      *ns = d.stk + stackargsize(typ);
      return d;
   }
   assert(ret <= 2);
   int ni_save = *ni, nf_save = *nf;
   for (int i = 0; i < ret; ++i) {
      assert(d.cls[i]);
      if (kisflt(d.cls[i]) && *nf < NFLT)
         d.reg[i] = XMM0 + (*nf)++;
      else if (kisint(d.cls[i]) && *ni < NINT)
         d.reg[i] = intregs[(*ni)++];
      else { /* MEMORY */
         *ni = ni_save, *nf = nf_save;
         d.t = ADSTACK, d.stk = alignup(*ns, stackargalign(typ));
         *ns = d.stk + stackargsize(typ);
         return d;
      }
   }
   d.t = ADREG, d.nreg = ret, d.stride = 8;
   return d;
}

static ABIArgDesc
abiret(int *ni, IRType typ) {
   ABIArgDesc d;
   if (!typ.isagg) {
      d.t = ADREG, d.nreg=1, d.cls[0] = typ.cls;
      d.reg[0] = typ.cls == KF80 ? FP0 : kisflt(typ.cls) ? XMM0 : RAX;
      return d;
   }
   const TypeData *td = &typedata[typ.dat];
   if (iscomplext(td->t) && type2cls[td->child.t] == KF80) {
      d.t = ADREG, d.nreg = 2, d.stride = 16;
      d.cls[0] = d.cls[1] = KF80;
      d.reg[0] = FP0, d.reg[1] = FP1;
      return d;
   }

   memset(&d, 0, sizeof d);
   int ret = classify(d.cls, td, 0);
   if (!ret) { /* MEMORY */
      assert(*ni == 0);
      d.t = AIREG;
      d.cls[0] = KPTR;
      d.reg[0] = RAX; /* on return should contain result location address */
      d.reg[1] = RDI; /* register for caller-owned result location argument */
      ++*ni;
      return d;
   }
   assert(ret <= 2);
   d.t = ADREG, d.nreg = ret, d.stride = 8;
   for (int i = 0, ni = 0, nf = 0; i < ret; ++i) {
      assert(d.cls[i]);
      if (kisflt(d.cls[i])) /* SSE (XMM0, XMM1) */
         d.reg[i] = XMM0 + nf++;
      else if (kisint(d.cls[i])) /* INTEGER (RAX, RDX) */
         d.reg[i] = ni++ == 0 ? RAX : RDX;
      else assert(0);
   }
   return d;
}

/* Layout of va_list:
 * struct {
 *    ( 0) unsigned int gp_offset;
 *    ( 4) unsigned int fp_offset;
 *    ( 8) void *overflow_arg_area;
 *    (16) void *reg_save_area;
 * }
 * Layout of register save area (align 16):
 *    reg  off
 *    rdi   0
 *    rsi   8
 *    rdx  16
 *    rcx  24
 *    r8   32
 *    r9   40
 *    xmm0 48
 *    xmm1 64
 *    ...
 *  in x86_64/emit xvaprologue generates the code to save the registers to a stack slot
 *  there only needs to be one xvaprologue if there's any vastart instrs, and it has to be
 *  at the beginning of the function (before IR generated by regalloc can touch any registers)
 *  then vastart can initialize va_list.reg_save_area with a pointer to that
 */

static void
vastart(Function *fn, Block *blk, int *curi) {
   Ref rsave; /* register save area */
   int gpr0 = 0, fpr0 = 0, stk0 = 0;
   Instr *ins = &instrtab[blk->ins.p[*curi]];
   Ref ap = ins->l, src, dst;
   assert(ins->op == Ovastart);
   /* add xvaprologue if not there yet, which must be the first
    * real instruction in the function (following alloca) */
   if (fn->entry->ins.n > 1 && instrtab[fn->entry->ins.p[1]].op == Oxvaprologue) {
      rsave = mkref(RTMP, fn->entry->ins.p[0]); /* alloca instruction */
      assert(instrtab[rsave.i].op == Oalloca16);
   } else {
      rsave = insertinstr(fn->entry, 0, mkalloca(192, 16));
      insertinstr(fn->entry, 1, (Instr){Oxvaprologue, 0, .f=INSKEEP, .l=rsave});
   }
   /* find first unnamed gpr and fpr */
   for (int i = 0; i < fn->nabiarg; ++i) {
      ABIArg abi = fn->abiarg[i];
      if (!abi.isstk){
         if (abi.reg < XMM0) ++gpr0;
         else ++fpr0;
      } else {
         stk0 = abi.stk + stackargsize(abi.ty);
      }
   }
   /* set ap->reg_save_area */
   *ins = mkinstr2(Oadd, KPTR, ap, mkref(RICON, 16));
   dst = mkref(RTMP, ins - instrtab);
   int i = *curi + 1;
   insertinstr(blk, i++, mkinstr2(Ostorei64, 0, dst, rsave));
   /* set ap->overflow_arg_area */
   src = insertinstr(blk, i++, mkinstr1(Ocopy, KPTR, mkref(RSTACK, -stk0-8)));
   dst = insertinstr(blk, i++, mkinstr2(Oadd, KPTR, ap, mkref(RICON, 8)));
   insertinstr(blk, i++, mkinstr2(Ostorei64, 0, dst, src));
   /* set ap->gp_offset */
   insertinstr(blk, i++, mkinstr2(Ostorei32, 0, ap, mkref(RICON, gpr0*8)));
   /* set ap->fp_offset */
   dst = insertinstr(blk, i++, mkinstr2(Oadd, KPTR, ap, mkref(RICON, 4)));
   insertinstr(blk, i++, mkinstr2(Ostorei32, 0, dst, mkref(RICON, 6*8 + fpr0*16)));
   *curi = i-1;
}

static Ref
vaarg_stack(Function *fn, Block *blk, int *curi, Ref ap, uint size, uint align) {
   assert(ispo2(align) && align<1<<20);
   assert((size & (align-1)) == 0);
   Ref adr = insertinstr(blk, (*curi)++, mkinstr2(Oadd, KPTR, ap, mkref(RICON, 8)));
   /* ovf = l->overflow_arg_area */
   Ref ovf = insertinstr(blk, (*curi)++, mkinstr1(Oloadi64, KPTR, adr));
   /* alignup(ovf, A) => (ovf+A)&-A */
   ovf = insertinstr(blk, (*curi)++, mkinstr2(Oadd, KPTR, ovf, mkref(RICON, align-1)));
   ovf = insertinstr(blk, (*curi)++, mkinstr2(Oand, KPTR, ovf, mkintcon(KPTR, -(s64int)align)));
   /* update l->overflow_arg_area += size */
   Ref updated = insertinstr(blk, (*curi)++, mkinstr2(Oadd, KPTR, ovf, mkref(RICON, size)));
   insertinstr(blk, (*curi)++, mkinstr2(Ostorei64, 0, adr, updated));
   return ovf;
}

static Ref
vaarg_have_regs(Function *fn, Block *blk, int *curi, Ref ap, enum irclass k, int n, Ref *roff) {
   assert(kisint(k) || in_range(k, KF32, KF64));
   assert(in_range((uint)n, 1, 2));
   bool gpr = kisint(k);
   /* int: l->gp_offset < 48 - num_gp * 8 */
   /* sse: l->fp_offset < 304 - num_gp * 16 (why 304? ... 176) */
   Ref t = gpr ? ap : insertinstr(blk, (*curi)++, mkinstr2(Oadd, KPTR, ap, mkref(RICON, 4)));
   *roff = insertinstr(blk, (*curi)++, mkinstr1(Oloadu32, KI32, t));
   return insertinstr(blk, (*curi)++, mkinstr2(Oulte, KI32, *roff, mkref(RICON, gpr ? 48 - n*8 : 176 - n*16)));
}

static Ref
vaarg_next_regs(Function *fn, Ref ap, enum irclass k, int n, Ref *roff) {
   assert(kisint(k) || in_range(k, KF32, KF64));
   assert(in_range((uint)n, 1, 2));
   bool gpr = kisint(k);

   /* phi0: &l->reg_save_area[l->gp/fp_offset] */
   Ref sav = addinstr(fn, mkinstr1(Oloadi64, KPTR, irbinop(fn, Oadd, KPTR, ap, mkref(RICON, 16))));
   Ref adr = irbinop(fn, Oadd, KPTR, sav, irunop(fn, Oexts32, KI64, *roff));
   /* l->gp/fp_offset += num_gp/fp * 8(16) */
   *roff = irbinop(fn, Oadd, KI32, *roff, mkref(RICON, gpr ? n*8 : n*16));
   addinstr(fn, mkinstr2(Ostorei32, 0, irbinop(fn, Oadd, KPTR, ap, mkref(RICON, gpr ? 0 : 4)), *roff));
   return adr;
}

static void
vaarg(Function *fn, Block *blk, int *curi) {
   int ni = 0, nf = 0, ns = 0;
   int var = blk->ins.p[*curi];
   Ref ap = instrtab[var].l;
   IRType ty = ref2type(instrtab[var].r);

   assert(instrtab[var].op == Ovaarg);

   ABIArgDesc d = abiarg(&ni, &nf, &ns, ty);
   if (d.t == ADREG) {
      int ret = d.nreg;
      blk->ins.p[*curi] = newinstr(blk, (Instr){Onop});
      assert(ret <= 2 && ni+nf <= 2);
      Ref phi, args[2], t1, t2, roff[2], adr[2];
      Block *merge = blksplitafter(fn, blk, *curi);
      blk->jmp.t = 0;
      useblk(fn, blk);
      Ref stktemp = NOREF;
      if (ret > 1 && nf)
         stktemp = addinstr(fn, mkalloca(stackargsize(ty), stackargalign(ty)));
      t1 = vaarg_have_regs(fn, blk, curi, ap, d.cls[0], kisint(d.cls[0])?ni:nf, roff+0);
      if (ni && nf) {
         assert(ret == 2 && kisint(d.cls[0]) != kisint(d.cls[1]));
         t2 = vaarg_have_regs(fn, blk, curi, ap, d.cls[1], kisint(d.cls[1])?ni:nf, roff+1);
         t1 = insertinstr(blk, (*curi)++, mkinstr2(Oand, KI32, t1, t2));
      }
      putcondbranch(fn, t1, newblk(fn), newblk(fn));
      useblk(fn, blk->s1);
      { /* regs case */
         adr[0] = vaarg_next_regs(fn, ap, d.cls[0], kisint(d.cls[0])?ni:nf, roff+0);
         if (stktemp.bits) { /* need stack copy? */
            if (ni)
               adr[1] = vaarg_next_regs(fn, ap, d.cls[1], kisint(d.cls[1])?ni:nf, roff+1);
            else /* SSE regs always 16 bytes apart */
               adr[1] = irbinop(fn, Oadd, KPTR, adr[0], mkref(RICON, 16));
            for (int i = 0; i < 2; ++i) {
               Ref s = irbinop(fn, Oadd, KPTR, stktemp, mkref(RICON, i*d.stride));
               Ref ld = addinstr(fn, mkinstr1(cls2load[d.cls[i]], d.cls[i], adr[i]));
               addinstr(fn, mkinstr2(cls2store[d.cls[i]],0, s, ld));
            }
            args[0] = stktemp;
         } else {
            args[0] = adr[0];
         }
         assert(merge->npred == 1);
         blkpred(merge, 0) = blk->s1;
         blk->s1->jmp.t = Jb;
         blk->s1->s1 = merge;
      }
      useblk(fn, blk->s2);
      { /* stack case */
         int i = 0;
         args[1] = vaarg_stack(fn, blk->s2, &i, ap, stackargsize(ty), stackargalign(ty));
         putbranch(fn, merge);
      }
      assert(merge->npred == 2);
      vinsert(&merge->ins, 0, var);
      phi = insertphi(merge, KPTR);
      memcpy(phiargs(phi.i), args, sizeof args);
      if (!ty.isagg) {
         assert(ret == 1);
         instrtab[var] = mkinstr1(cls2load[d.cls[0]], d.cls[0], phi);
      } else {
         instrtab[var] = mkinstr1(Ocopy, KPTR, phi);
      }
   } else if (d.t == ADSTACK) {
      Ref ptr = vaarg_stack(fn, blk, curi, ap, stackargsize(ty), stackargalign(ty));
      if (!ty.isagg && ty.cls == KF80) {
         instrtab[var] = mkinstr1(Oloadf80, KF80, ptr);
      } else {
         assert(ty.isagg);
         instrtab[var] = mkinstr1(Ocopy, KPTR, ptr);
      }
   } else assert(!"unreachable");
   fn->prop &= ~FNUSE;
}

static int
symaccess(int con) {
   IRCon *c = &contab.p[con];
   if (c->flag & STLS)
      return (c->flag & SLOCAL && !ccopt.pic) ? SYMTLSLOCAL : SYMTLSGOT;
   if ((ccopt.pic && objhassym(xcon2sym(con), NULL) != Stext)
    || ((ccopt.pic || (c->flag & SFUNC)) && (c->flag & (SLOCAL|SFUNC)) != (SLOCAL|SFUNC)))
      return SYMGOT;
   return SYMDIRECT;
}

static const char x86_64_rnames[][6] = {
#define R(r) #r,
   LIST_REGS(R)
#undef R
};

MCTarg t_x86_64_sysv = {
   .rf = {{RAX, 16, R11}, {XMM0, 16, XMM15}, {FP0, 8, FP7}},
   .nrf = 3,
   .rcallee = BIT(RBX) | BIT(R12) | BIT(R13) | BIT(R14) | BIT(R15),
   .rglob = BIT(RSP) | BIT(RBP),
   .rnames = x86_64_rnames,
   .objkind = OBJELF,
   .abiret = abiret,
   .abiarg = abiarg,
   .vastart = vastart,
   .vaarg = vaarg,
   .symaccess = symaccess,
   .isel = x86_64_isel,
   .emit = x86_64_emit
};

/* vim:set ts=3 sw=3 expandtab: */
