#include "t_aarch64.h"
#include "obj.h"

/* Ref: https://github.com/ARM-software/abi-aa/blob/2025Q4/aapcs64/aapcs64.rst */


static bool
hfa_scalar(enum typetag *hfa_t, Type t) {
   enum typetag tt;
   if (isflt(t)) tt = scalartypet(t);
   else if (iscomplex(t)) tt = t.t - TYCOMPLEXF + TYFLOAT;
   else return 0;
   if (!*hfa_t) *hfa_t = tt;
   else if (*hfa_t != tt) return 0;
   return 1;
}

static bool cls_hfa(enum typetag *, const TypeData *td);

static bool
hfa_arr(enum typetag *hfa_t, Type ty) {
   Type chld = typechild(ty);
   if (isagg(chld))
      return cls_hfa(hfa_t, &typedata[chld.dat]);
   if (chld.t == TYARRAY)
      return hfa_arr(hfa_t, chld);
   return hfa_scalar(hfa_t, chld);
}

static bool
cls_hfa(enum typetag *hfa_t, const TypeData *td) {
   if (iscomplext(td->t))
      return hfa_scalar(hfa_t, td->child);
   assert(isaggt(td->t));
   if (!td->nmemb || td->siz < 4) return 0;
   for (int i = 0; i < td->nmemb; ++i) {
      FieldData *fld = &td->fld[i].f;
      if (fld->bitf && !fld->bitsiz) continue;
      if (isagg(fld->t)) {
         if (!cls_hfa(hfa_t, &typedata[fld->t.dat]))
            return 0;
      } else if (fld->t.t == TYARRAY) {
         if (isincomplete(fld->t)) continue;
         if (!hfa_arr(hfa_t, fld->t))
            return 0;
      } else {
         if (!hfa_scalar(hfa_t, fld->t))
            return 0;
      }
   }
   assert(in_range(*hfa_t, TYFLOAT, TYDOUBLE));
   int ksz = targ_primsizes[*hfa_t];
   return (td->siz & (ksz-1)) == 0 && td->siz <= ksz*4;
}

static enum irclass
classify(const TypeData *td) {
   if (td->siz > 4*8) return 0;
   enum typetag hfa_t = 0;
   if (cls_hfa(&hfa_t, td)) return type2cls[hfa_t];
   if (td->siz > 16) return 0;
   return td->siz > 4 ? KI64 : KI32;
}

static inline int
stackargalign(IRType ty) {
   uint a = ty.isagg ? typedata[ty.dat].align : cls2siz[ty.cls];
   return a <= 8 ? 8 : 16;
}

static inline int
stackargsize(IRType ty) {
   return ty.isagg ? alignup(typedata[ty.dat].siz, 8) : 8;
}

static ABIArgDesc
abiarg(int *ni, int *nf, int *ns, IRType typ) {
   enum { NINT = 8, NFLT = 8 };
   ABIArgDesc d;
   if (!typ.isagg) {
      d.cls[0] = typ.cls;
      if (kisflt(d.cls[0]) && *nf < 8) {
         d.reg[0] = V(0) + (*nf)++;
      } else if (kisint(d.cls[0]) && *ni < NINT) {
         d.reg[0] = R0 + (*ni)++;
      } else { /* passed on the stack */
         d.t = ADSTACK, d.stk = *ns;
         *ns += 8;
         return d;
      }
      d.t = ADREG, d.nreg = 1;
      return d;
   }
   enum irclass k = classify(&typedata[typ.dat]);
   if (!k) { /* copied to caller memory and passed as a pointer */
      if (*ni < NINT) { /* in a gpr */
         d.t = AIREG, d.nreg = 1, d.cls[0] = KPTR, d.reg[0] = R0 + (*ni)++;
         return d;
      } else { /* that pointer, passed on the stack */
         d.t = AISTACK, d.stk = *ns;
         *ns += 8;
         return d;
      }
   }
   int n;
   uint tsiz = typedata[typ.dat].siz;
   if (kisflt(k)) { /* HFAA ([1..4]f32 or [1..4]f64) */
      n = tsiz / cls2siz[k];
      if (n <= NFLT - *nf) {
         d.t = ADREG, d.nreg = n, d.stride = cls2siz[k];
         for (int i = 0; i < n; ++i)
            d.reg[i] = V(*nf+i), d.cls[i] = k;
         *nf += n;
         return d;
      } else { /* stack */
         *nf = NFLT;
      }
   } else { /* Composite Type <= 16 bytes */
      if (stackargalign(typ) > 8)
         *ni += *ni & 1;
      n = 1 + (tsiz > 8);
      if (n <= NINT - *ni) {
         d.t = ADREG, d.nreg = n, d.stride = cls2siz[k];
         d.reg[0] = R0 + *ni;
         if (n > 1) d.reg[1] = d.reg[0] + 1;
         d.cls[0] = tsiz > 4 ? KI64 : KI32;
         if (n > 1) d.cls[1] = KI64;
         *ni += n;
         return d;
      } else {
         *ni = NINT;
      }
   }
   d.t = ADSTACK;
   d.stk = alignup(*ns, stackargalign(typ));
   *ns = d.stk + stackargsize(typ);
   return d;
}

static ABIArgDesc
abiret(int *_ni, IRType typ) {
   ABIArgDesc d;
   if (!typ.isagg) {
      d.t = ADREG, d.nreg = 1, d.cls[0] = typ.cls;
      d.reg[0] = kisflt(typ.cls) ? V(0) : R0;
      return d;
   }
   int ni = 0, nf = 0, ns = 0;
   d = abiarg(&ni, &nf, &ns, typ);
   if (d.t == ADREG) { /* in regs */
      assert(d.nreg <= 2 && "oops");
      return d;
   }
   /* caller-allocated result address in x8 */
   d.t = AIREG, *d.cls = KPTR, d.reg[0] = -1, d.reg[1] = R(8);
   return d;
}

/* Layout of va_list:
 * struct {
 *    ( 0) void *stack;
 *    ( 8) void *gr_top;
 *    (16) void *vr_top;
 *    (24) int gr_offs;
 *    (28) int vr_offs;
 * }
 *
 */
enum {
   VL_STACK_OFF   = 0,
   VL_GR_TOP_OFF  = 8,
   VL_VR_TOP_OFF  = 16,
   VL_GR_OFFS_OFF = 24,
   VL_VR_OFFS_OFF = 28,
};

/* !!keep in sync with emit()'s xvaprologue */
static void
vastart(Function *fn, Block *blk, int *curi) {
   int named_gr = 0, named_vr = 0, named_stk = 0;
   Instr *ins = &instrtab[blk->ins.p[*curi]];
   Ref ap = ins->l, dst, src;
   assert(ins->op == Ovastart);
   for (int i = 0; i < fn->nabiarg; ++i) {
      ABIArg abi = fn->abiarg[i];
      if (!abi.isstk) {
         if (in_range(abi.reg, R0, R(7))) {
            int n = abi.reg - R0 + 1;
            if (n > named_gr) named_gr = n;
         } else if (abi.reg >= V0) {
            assert(abi.reg <= V(7));
            int n = abi.reg - V0 + 1;
            if (n > named_vr) named_vr = n;
         }
      } else {
         named_stk = abi.stk + stackargsize(abi.ty);
      }
   }
   int grtop = (8-named_gr)*8;
   int vrtop = alignup(grtop, 16) + (8-named_vr)*16;
   Ref rsave;
   if (fn->entry->ins.n > 1 && instrtab[fn->entry->ins.p[1]].op == Oxvaprologue) {
      rsave = mkref(RTMP, fn->entry->ins.p[0]);
      assert(instrtab[rsave.i].op == Oalloca16);
   } else {
      rsave = insertinstr(fn->entry, 0, mkalloca(vrtop, 16));
      insertinstr(fn->entry, 1, (Instr){Oxvaprologue, 0, .f=INSKEEP, .l=rsave});
   }
   /* set ap->gr_top */
   *ins = mkinstr2(Oadd, KPTR, ap, mkref(RICON, VL_GR_TOP_OFF));
   dst = mkref(RTMP, ins - instrtab);
   int i = *curi + 1;
   src = insertinstr(blk, i++, mkinstr2(Oadd, KPTR, rsave, mkref(RICON, grtop)));
   insertinstr(blk, i++, mkinstr2(Ostorei64, 0, dst, src));
   /* set ap->vr_top */
   src = insertinstr(blk, i++, mkinstr2(Oadd, KPTR, rsave, mkref(RICON, vrtop)));
   dst = insertinstr(blk, i++, mkinstr2(Oadd, KPTR, ap, mkref(RICON, VL_VR_TOP_OFF)));
   insertinstr(blk, i++, mkinstr2(Ostorei64, 0, dst, src));
   /* set ap->stack */
   src = insertinstr(blk, i++, mkinstr1(Ocopy, KPTR, mkref(RSTACK, -named_stk-8)));
   dst = ap; /* VL_STACK_OFF = 0 */
   insertinstr(blk, i++, mkinstr2(Ostorei64, 0, dst, src));
   /* set ap->gr_offs */
   dst = insertinstr(blk, i++, mkinstr2(Oadd, KPTR, ap, mkref(RICON, VL_GR_OFFS_OFF)));
   insertinstr(blk, i++, mkinstr2(Ostorei32, 0, dst, mkref(RICON, -((8 - named_gr) * 8))));
   /* set ap->vr_offs */
   dst = insertinstr(blk, i++, mkinstr2(Oadd, KPTR, ap, mkref(RICON, VL_VR_OFFS_OFF)));
   insertinstr(blk, i++, mkinstr2(Ostorei32, 0, dst, mkref(RICON, -((8 - named_vr) * 16))));
   *curi = i-1;
}

static void
vaarg(Function *fn, Block *blk, int *curi) {
   int ngr = 0, nvr = 0, nstk = 0;
   int var = blk->ins.p[*curi];
   Ref ap = instrtab[var].l;
   IRType ty = ref2type(instrtab[var].r);

   assert(instrtab[var].op == Ovaarg);
   blk->ins.p[*curi] = newinstr(blk, (Instr){Onop});
   ABIArgDesc d = abiarg(&ngr, &nvr, &nstk, ty);

   /* https://github.com/ARM-software/abi-aa/blob/2025Q4/aapcs64/aapcs64.rst#144the-va_arg-macro */
   assert(d.t == ADREG || d.t == AIREG);
   assert((ngr > 0) ^ (nvr > 0)); /* either all GRs or all VRs (HFA) */
   int regwidth = nvr ? 16 : 8,
       xr_offs_off = nvr ? VL_VR_OFFS_OFF : VL_GR_OFFS_OFF,
       xr_top_off = nvr ? VL_VR_TOP_OFF : VL_GR_TOP_OFF;
   Ref poffs, tmp, offs, args[2], stktemp = NOREF;
   Block *end, *on_stack, *regsave1;
   end = blksplitafter(fn, blk, *curi);
   blk->jmp.t = 0;
   end->npred = 0;
   useblk(fn, blk);
   if (d.t == ADREG && nvr > 1 && d.stride != 16)
      stktemp = addinstr(fn, mkalloca(stackargsize(ty), stackargalign(ty)));
   poffs = irbinop(fn, Oadd, KPTR, ap, mkref(RICON, xr_offs_off));
   offs = addinstr(fn, mkinstr1(Oloads32, KI32, poffs)); /* offs = ap->Xr_offs */
   tmp = irbinop(fn, Olth, KI32, offs, ZEROREF); /* reg save area empty? */
   putcondbranch(fn, tmp, newblk(fn), on_stack = newblk(fn));
   useblk(fn, blk->s1);
   {
      if (d.t == ADREG && ngr && stackargalign(ty) > 8) {
         /* offs = offs+15 & -16  (round up) */
         offs = irbinop(fn, Oand, KI32, irbinop(fn, Oadd, KI32, offs, mkref(RICON, 15)), mkref(RICON, -16));
      }
      tmp = irbinop(fn, Oadd, KI32, offs, mkref(RICON, d.nreg*regwidth)); /* offs + nreg*W */
      addinstr(fn, mkinstr2(Ostorei32, 0, poffs, tmp));
      tmp = irbinop(fn, Ogth, KI32, tmp, ZEROREF);
      putcondbranch(fn, tmp, on_stack, regsave1 = newblk(fn)); /* overflowed reg save area? */
   }
   useblk(fn, regsave1);
   {
      tmp = irbinop(fn, Oadd, KPTR, ap, mkref(RICON, xr_top_off));
      tmp = addinstr(fn, mkinstr1(Oloadi64, KPTR, tmp));
      tmp = irbinop(fn, Oadd, KPTR, tmp, irunop(fn, Oexts32, KI64, offs)); /* ap->Xr_top + offs */
      if (!stktemp.bits) {
         args[0] = tmp;
      } else {
         for (int i = 0; i < nvr; ++i) {
            Ref src = irbinop(fn, Oadd, KPTR, tmp, mkref(RICON, 16*i));
            Ref el = addinstr(fn, mkinstr1(cls2load[d.cls[i]], d.cls[i], src));
            Ref dst = irbinop(fn, Oadd, KPTR, stktemp, mkref(RICON, d.stride*i));
            addinstr(fn, mkinstr2(cls2store[d.cls[i]], 0, dst, el));
         }
         args[0] = stktemp;
      }
      putbranch(fn, end);
   }
   useblk(fn, on_stack);
   {
      Ref arg = addinstr(fn, mkinstr1(Oloadi64, KPTR, ap)); /* arg = ap->stack */
      if (d.t == ADREG && stackargalign(ty) > 8) {
         /* arg = arg+15 & -16  (round up) */
         arg = irbinop(fn, Oand, KPTR,
                  irbinop(fn, Oadd, KPTR, arg, mkref(RICON, 15)), mkref(RICON, -16));
      }
      args[1] = arg;
      addinstr(fn, mkinstr2(Ostorei64, 0, ap,
            irbinop(fn, Oadd, KPTR, arg, mkref(RICON, d.t == AIREG ? 8 : stackargsize(ty)))));
      putbranch(fn, end);
   }
   assert(end->npred == 2);
   vinsert(&end->ins, 0, var);
   Ref phi = insertphi(end, KPTR);
   memcpy(phiargs(phi.i), args, sizeof args);
   if (d.t == AIREG) { /* was passed by pointer */
      assert(ty.isagg);
      instrtab[var] = mkinstr1(Oloadi64, KPTR, phi);
   } else if (!ty.isagg) {
      /* *(type *)arg */
      assert(d.t == ADREG);
      instrtab[var] = mkinstr1(cls2load[*d.cls], *d.cls, phi);
   } else {
      instrtab[var] = mkinstr1(Ocopy, KPTR, phi);
   }
   fn->prop &= ~FNUSE;
}

static const char aarch64_rnames[][6] = {
    "R0", "R1", "R2", "R3", "R4", "R5", "R6", "R7", "R8", "R9","R10","R11","R12","R13","R14","R15",
   "R16","R17","R18","R19","R20","R21","R22","R23","R24","R25","R26","R27","R28", "FP", "LR", "SP",
    "V0", "V1", "V2", "V3", "V4", "V5", "V6", "V7", "V8", "V9","V10","V11","V12","V13","V14","V15",
   "V16","V17","V18","V19","V20","V21","V22","V23","V24","V25","V26","V27","V28","V29","V30","V31",
};

static int
symaccess(int con) {
   const IRCon *c = &contab.p[con];
   if (c->flag & STLS)
      return (c->flag & SLOCAL && !ccopt.pic) ? SYMTLSLOCAL : SYMTLSGOT;
   if (((ccopt.pic | ccopt.pie) || (c->flag & SFUNC))
    && !c->deref && !c->isdat && !(c->flag & SLOCAL))
      return SYMGOT;
   return SYMDIRECT;
}

MCTarg t_aarch64_aapcs = {
   .rf = {{R0, 31, R(16)}, {V0, 32, V(31)}},
   .nrf = 2,
   .rcallee = BIT(R(19)) | BIT(R(20)) | BIT(R(21)) | BIT(R(22)) | BIT(R(23))
            | BIT(R(24)) | BIT(R(25)) | BIT(R(26)) | BIT(R(27)) | BIT(R(28))
            | BIT( V(8)) | BIT( V(9)) | BIT(V(10)) | BIT(V(11)) | BIT(V(12))
            | BIT(V(13)) | BIT(V(14)) | BIT(V(15)),
   .rglob = BIT(FP) | BIT(LR) | BIT(SP),
   .rnames = aarch64_rnames,
   .objkind = OBJELF,
   .feat = MFEATPOPCNT,
   .abiret = abiret,
   .abiarg = abiarg,
   .vastart = vastart,
   .vaarg = vaarg,
   .symaccess = symaccess,
   .isel = aarch64_isel,
   .emit = aarch64_emit,
};

/* vim:set ts=3 sw=3 expandtab: */
