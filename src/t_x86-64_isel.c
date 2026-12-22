#include "t_x86-64.h"
#include "u_endian.h"
#include "obj.h"

enum flag {
   ZF = 1 << 0,
   SF = 1 << 1,
   CF = 1 << 2,
   OF = 1 << 3,
   CLOBF = 1 << 4,
};

/* flags modified by each integer op */
static const uchar opflags[NOPER] = {
   [Oneg]  = ZF|CLOBF,
   [Oadd]  = ZF|CLOBF,
   [Osub]  = ZF|CLOBF,
   [Omul]  = CLOBF,
   [Odiv]  = CLOBF,
   [Oudiv] = CLOBF,
   [Orem]  = CLOBF,
   [Ourem] = CLOBF,
   [Oand]  = ZF|CLOBF,
   [Oior]  = ZF|CLOBF,
   [Oxor]  = ZF|CLOBF,
   [Oshl]  = CLOBF,
   [Osar]  = CLOBF,
   [Oslr]  = CLOBF,
   [Oequ]  = ZF|CLOBF, [Oneq]  = ZF|CLOBF,
   [Olth]  = ZF|CLOBF, [Ogth]  = ZF|CLOBF,
   [Olte]  = ZF|CLOBF, [Ogte]  = ZF|CLOBF,
   [Oulth] = ZF|CLOBF, [Ougth] = ZF|CLOBF,
   [Oulte] = ZF|CLOBF, [Ougte] = ZF|CLOBF,
   [Ocall] = CLOBF,

   [Octz] = CLOBF, /* BSF sets ZF based on input, TZCNT does something else. can't model that */
   [Oclz] = CLOBF, /* ditto.. */
   [Opopcnt] = CLOBF, /* sets ZF based on input also.. */
};

static int iflagsrc = -1;

#define inscopy(blk, pcuri, k, r) insertinstr((blk), (*(pcuri))++, mkinstr1(Ocopy, k, (r)))
static void
picfixsym(Ref *r, Block *blk, int *curi) {
   if (!isaddrcon(*r,0)) return;
   enum symaccess a = mctarg->symaccess(r->i);
   if (a == SYMDIRECT || a == SYMTLSLOCAL) return;
   *r = inscopy(blk, curi, KPTR, *r);
}

static inline bool
issingleuse(int t) {
   return instruse[t] && !instruse[t]->next;
}

static inline bool
canfusememop(enum op op, enum irclass k) {
   static const bool tab[] = {
      [Oadd] = 1, [Osub] = 1, [Oand] = 1, [Oior] = 1, [Oxor] = 1,
      [Oshl] = 1, [Osar] = 1, [Oslr] = 1, [Oneg] = 1, [Onot] = 1,
   };
   return kisint(k) && (unsigned)op < countof(tab) && tab[op];
}

static Ref
xcon2dat(const IRCon *con, bool deref) {
   uchar data[16];
   uint ksiz = cls2siz[con->cls];
   Type ctype;
   if (ksiz == 8) {
      wr64le(data, con->i);
      ctype = mktype(con->cls == KF64 ? TYDOUBLE : TYVLONG);
   } else if (con->cls == KF32) {
      union { float f; int i; } pun = { con->fs };
      wr32le(data, pun.i);
      ctype = mktype(TYFLOAT);
   } else if (con->cls == KF80) {
      f80enc(data, sizeof data, flt80conval(con));
      ctype = mktype(TYLDOUBLE);
   } else assert(0);
   return mkdatref(NULL, ctype, ksiz, /*align*/ksiz, data, ksiz, deref, /*funclocal*/1);
}

static bool
nullfloatp(const IRCon *con) { /* is all-bits-zero float? */
   if (in_range(con->cls, KF32, KF64)) return con->i == 0;
   if (con->cls != KF80) return 0;
   char b[12];
   f80enc(b, 12, flt80conval(con));
   for (char *p = b; p != b+12; ++p)
      if (*p) return 0;
   return 1;
}

static void
fixarg(Ref *r, Instr *ins, Block *blk, int *curi) {
   int sh;
   enum op op = ins ? ins->op : 0;
   enum irclass cls = ins ? ins->cls : 0;

Begin:
   if (r->t == RXCON) {
      IRCon *con = &contab.p[r->i];
      if (in_range(op, Oshl, Oslr) && r == &ins->r) {
         sh = con->i;
         goto ShiftImm;
      } else if (cls == KI32 && in_range(con->cls, KI64, KPTR)) {
         *r = mkintcon(KI32, (int)con->i);
         goto Begin;
      }
      if (in_range(op, Oadd, Osub) && kisint(con->cls) && con->i == 2147483648 && r == &ins->r) {
         /* add X, INT32MAX+1 -> sub X, INT32MIN */
         ins->op = Oadd + (op == Oadd);
         *r = mkintcon(KI32, -2147483648);
      } else if (nullfloatp(con)) {
         /* copy of positive float zero -> regular zero, that emit() will turn into xor x,x */
         if (in_range(op, Ocopy, Omove) || op == Ophi)
            *r = ZEROREF;
         else
            *r = inscopy(blk, curi, con->cls, ZEROREF);
      } else if (con->cls >= KI64) {
         /* float immediates & 64bit immediates are loaded from memory */
         if (con->cls == KF80) {
            /* x87 can take f32/f64 mem args in f80 ops */
            float80 h = flt80conval(con);
            double d;
            if (0&&f80equ(h, fdtof80(d = f80tofd(h)))) { /* lossless narrowing? */
               con->cls = KF64, con->fd = d;
               *r = insertinstr(blk, (*curi)++, mkinstr1(Oloadf64, KF80, xcon2dat(con, 0)));
            } else {
               *r = insertinstr(blk, (*curi)++, mkinstr1(Oloadf80, KF80, xcon2dat(con, 0)));
            }
            return;
         }
         /* can't use memory arg in rhs if lhs is memory */
         bool docopy = ins && &ins->l != r && (oisstore(ins->op) || ins->l.t == RADDR || ins->l.t == RSTACK);
         if (con->cls <= KPTR && kisint(cls) && (in_range(op, Ocopy, Omove) || op == Ophi))
            /* in this case we can use movabs */
            return;
         else if (!docopy || kisflt(con->cls)) {
            *r = xcon2dat(con, 1);
         }
         if (docopy)
               *r = inscopy(blk, curi, con->cls, *r);
      } else if (op != Omove && ins && isaddrcon(*r,0) && r == &ins->r) {
         *r = inscopy(blk, curi, KPTR, *r);
      } else if (in_range(op, Odiv, Ourem) && kisint(ins->cls)) {
         goto DivImm;
      } else if (kisint(con->cls) && kisflt(cls)) goto FloatFromBits;
   } else if (r->t == RICON && in_range(op, Odiv, Ourem) && kisint(ins->cls) && r == &ins->r) {
   DivImm: /* there is no division by immediate, must be copied to a register */
      *r = inscopy(blk, curi, ins->cls, *r);
   } else if (r->t == RICON && in_range(op, Oshl, Oslr) && r == &ins->r) {
      sh = r->i;
   ShiftImm: /* shift immediate is always 8bit */
      *r = mkref(RICON, sh & 255);
   } else if (r->t == RICON && kisflt(cls)) { /* float from bits */
      uchar data[8], ksiz, tt;
   FloatFromBits:
      if (ins && r != &ins->l && ins->l.t != RTMP && ins->l.t != RREG) {
         *r = inscopy(blk, curi, ins->cls, *r);
      } else {
         s64int val = intconval(*r);
         if (cls == KF32) wr32le(data, val), ksiz = 4, tt = TYFLOAT;
         else wr64le(data, val), ksiz = 8, tt = TYDOUBLE;
         *r = mkdatref(NULL, mktype(tt), ksiz, /*align*/ksiz, data, ksiz, /*deref*/1 , /*funclocal*/1);
      }
   } else if (r->t == RTMP) {
      /* look for
       *  %t = loadX %ptr
       *  <op> ..., %t
       * where <op> can take a mem arg
       *
       * TODO match narrower thru s/zext too
       */
      if (!canfusememop(op, cls)) return;
      if (!issingleuse(r->i)) return;
      Instr *load = NULL;
      for (int i = *curi - 1, t; i >= 0; --i) {
         Instr *ins = &instrtab[t = blk->ins.p[i]];
         if (ins->op == Onop) continue;
         if (t == r->i) {
            if (!oisload(ins->op)) return;
            load = ins;
            break;
         }
         if (!oisarith(ins->op)) return; /* barrier */
      }
      if (!load || loadstorecls(load->op) != cls || loadstoresz(load->op) != cls2siz[cls]
       || (load->f&INSKEEP))
         return;
      Ref ptr = load->l;
      IRAddr m;
      if (ptr.t == RTMP || isaddrcon(ptr, 0)) {
         m = (IRAddr){.base = ptr, .cls = cls};
      } else if (ptr.t == RADDR) {
         m = addrtab.p[ptr.i];
         m.cls = cls;
      } else {
         return;
      }
      /* turn into
       *   <op> ..., *kX [%ptr]
       */
      ins->f |= INS2ADDR;
      *r = mkaddr(m);
      load->op = Onop;
   } else if (r->t == RSTACK) {
      if (!(oisloadstore(op) && r == &ins->l) && !in_range(op, Ocopy, Omove) && op != Ophi)
         *r = inscopy(blk, curi, KPTR, *r);
   } else if (r->bits == UNDREF.bits && ins && !in_range(op, Ocopy, Omove) && op != Ophi) {
      *r = inscopy(blk, curi, ins->cls, *r);
   }
   picfixsym(r, blk, curi);
}

#define isimm32(r) (iscon(r) && concls(r) == KI32)

static void
selcall(Function *fn, Instr *ins, Block *blk, int *curi) {
   const IRCall *call = &calltab.p[ins->r.i];
   int iarg = *curi - 1;
   enum irclass cls;
   uint argstksiz = alignup(call->argstksiz, 16);
   int nsse = 0;

   for (int i = call->narg - 1; i >= 0; --i) {
      ABIArg abi = call->abiarg[i];
      Instr *arg;
      for (;; --iarg) {
         assert(iarg >= 0 && i >= 0 && "arg?");
         if ((arg = &instrtab[blk->ins.p[iarg]])->op == Oarg)
            break;
      }

      if (!abi.isstk) {
         assert(!abi.ty.isagg);
         *arg = mkinstr2(Omove, call->abiarg[i].ty.cls, mkref(RREG, abi.reg), arg->r);
         if (abi.reg >= XMM0) ++nsse;
      } else {
         Ref adr = mkaddr((IRAddr){mkref(RREG, RSP), .disp = abi.stk});
         int iargsave = iarg;
         if (!abi.ty.isagg) { /* scalar arg in stack */
            *arg = mkinstr2(cls2store[abi.ty.cls], 0, adr, arg->r);
            if (isaddrcon(arg->r,1) || arg->r.t == RADDR || arg->r.t == RSTACK)
               arg->r = insertinstr(blk, iarg++, mkinstr1(Ocopy, abi.ty.cls, arg->r));
            else
               fixarg(&ins->r, ins, blk, &iarg);
         } else { /* aggregate arg in stack, callee stack frame destination address */
            *arg = mkinstr1(Ocopy, KPTR, adr);
         }
         *curi += iarg - iargsave;
      }
   }
   if (call->argstksiz) {
      Ref disp = mkref(RICON, argstksiz);
      insertinstr(blk, iarg--, (Instr){Osub, KPTR, .f=INSKEEP, .reg = RSP+1, .l=mkref(RREG,RSP), .r=disp});
      ++*curi;
      insertinstr(blk, *curi+1, (Instr){Oadd, KPTR, .f=INSKEEP, .reg = RSP+1, .l=mkref(RREG,RSP), .r=disp});
   }
   if (isimm32(ins->l))
      ins->l = mkaddr((IRAddr){.base = ins->l});
   else if (isintcon(ins->l))
      ins->l = inscopy(blk, curi, KPTR, ins->l);

   if (call->vararg >= 0) {
      /* variadic calls write number of sse regs used to AL */
      insertinstr(blk, (*curi)++,
            (Instr){Omove, KI32, .f = INSKEEP, .l = mkref(RREG, RAX), .r = mkref(RICON, nsse)});
   }
   cls = ins->cls;
   ins->cls = 0;
   if (cls) {
      /* duplicate to reuse same TMP ref */
      insertinstr(blk, (*curi)++, *ins);
      *ins = mkinstr1(Ocopy, cls, mkref(RREG, call->abiret[0].reg));
      for (int i = 1; i <= 2; ++i) {
         if (*curi + i >= blk->ins.n) break;
         if (instrtab[blk->ins.p[*curi + i]].op == Ocall2r) {
            ins = &instrtab[blk->ins.p[*curi += i]];
            *ins = mkinstr1(Ocopy, ins->cls, mkref(RREG, call->abiret[1].reg));
            break;
         }
      }
   }
}

static bool
aimm(IRAddr *addr, s64int disp) {
   s64int a = addr->disp;
   a += disp;
   if ((int)a == a) {
      addr->disp = a;
      return 1;
   }
   return 0;
}

static bool
ascale(IRAddr *addr, Ref a, Ref b) {
   if (b.t != RICON) return 0;
   if (addr->index.bits) return 0;
   if ((unsigned)b.i > 3) return 0;
   if (a.t == RREG) {
   Scaled:
      addr->index = a;
      addr->shift = b.i;
      return 1;
   } else if (a.t == RTMP) {
      Instr *ins = &instrtab[a.i];
      /* factor out shifted immediate from 'shl {add %x, imm}, s' */
      /* XXX maybe we shouldn't do this here because it should be done by a generic
       * arithemetic optimization pass ? */
      if (ins->op == Oadd && (ins->l.t == RREG || ins->l.t == RTMP) && isintcon(ins->r)) {
         s64int a = ((s64int) addr->disp + intconval(ins->r)) * (1 << b.i);
         if (a != (int) a) return 0;
         addr->disp = a;
         addr->index = ins->l;
         addr->shift = b.i;
         return 1;
      } else {
         goto Scaled;
      }
   }
   return 0;
}

static bool
aadd(IRAddr *out, Block *blk, int *curi, Ref r, bool recurring) {
   if (r.t == RSTACK) {
      if (out->base.bits) {
         /* if base taken by reg and index is free, move base to index
          * because RSTACK can only be base. i.e. swap i+addr -> addr+i */
         if (out->index.bits || (out->base.t != RREG && out->base.t != RTMP))
            return 0;
         out->index = out->base;
         out->shift = 0;
      }
      out->base = r;
   } else if (r.t == RTMP) {
      Instr *ins = &instrtab[r.i];
      IRAddr adr = {0};
      if (ins->op == Oadd) {
         if (recurring) goto Ref;
         if (aadd(&adr, blk, curi, ins->l, 1) && aadd(&adr, blk, curi, ins->r, 1)) {
         Add2:;
            int n1 = !!out->base.bits + !!out->index.bits;
            int n2 = !!adr.base.bits + !!adr.index.bits;
            s64int off = (s64int) out->disp + adr.disp;
            if (n1+n2 > 2 || (int)off != off) goto Ref;
            if (n1 == 0) {
               *out = adr;
            } else if (n1 == 1 && n2 == 1) {
               if (!out->index.bits) {
                  out->index = adr.index.bits ? adr.index : adr.base;
                  out->shift = adr.index.bits ? adr.shift : 0;
               } else {
                  if (adr.index.bits && adr.shift) return 0;
                  out->base = adr.index.bits ? adr.index : adr.base;
               }
            } else assert(n1 <= 2 && n2 == 0);
            out->disp = off;
            ins->f |= INSSKIP;
         } else return 0;
      } else if (ins->op == Ocopy && ins->l.t == RADDR) {
         const IRAddr *adr2 = &addrtab.p[ins->l.i];
         adr = *adr2;
         goto Add2;
      } else if (ins->op == Ocopy && ins->l.t == RSTACK && !out->base.bits) {
         out->base = ins->l;
      } else if (ins->op == Ocopy && isintcon(ins->l)) {
         if (!aimm(out, intconval(ins->l))) return 0;
         ins->f |= INSSKIP;
      } else if (ins->op == Oshl) {
         if (!ascale(out, ins->l, ins->r)) goto Ref;
         ins->f |= INSSKIP;
      } else goto Ref;
   } else if (isnumcon(r)) {
      assert(isintcon(r));
      return aimm(out, intconval(r));
   } else if (isaddrcon(r,1)) {
      if (!out->base.bits && !isaddrcon(out->index,1)) out->base = r;
      else return 0;
   } else if (r.t == RREG) {
      /* temporaries are single assignment, but register aren't, so they can't be *
       * safely hoisted into an address value, unless they have global lifetime */
      if (!rstest(mctarg->rglob, r.i)) return 0;
   Ref:
      if (!out->base.bits) out->base = r;
      else if (!out->index.bits) out->index = r;
      else return 0;
   } else return 0;
   return 1;
}

static bool
fuseaddr(Ref *r, Block *blk, int *curi) {
   IRAddr addr = { 0 };

   if (isaddrcon(*r,1) || r->t == RSTACK) return 1;
   if (!aadd(&addr, blk, curi, *r, 0)) return 0;

   if (isaddrcon(addr.base,0)
    && (mctarg->symaccess(addr.base.i) != SYMDIRECT || (ccopt.pie && addr.index.bits))) {
      /* pic needs to load from GOT */
      /* pie cannot encode RIP-relative address with index register */
      /* same for TLS */
      /* materialize the symbol alone so that emit() can load via GOT*/
      Ref temp = mkaddr((IRAddr){.base = addr.base, .disp = 0});
      addr.base = inscopy(blk, curi, KPTR, temp);
   }

   if (!addr.base.bits) {
      /* absolute int address in disp */
      if (addr.index.bits) return 0;
      addr.base = mkintcon(KPTR, addr.disp);
      addr.disp = 0;
   }

   *r = mkaddr(addr);
   return 1;
}

/* is add instruction with this arg a candidate to transform into efective addr? */
static bool
addarg4addrp(Ref r) {
   Instr *ins;
   if (isaddrcon(r, 0)) return 1;
   if (r.t == RSTACK) return 1;
   if (r.t != RTMP) return 0;
   ins = &instrtab[r.i];
   return (ins->op == Ocopy && (ins->l.t == RADDR || ins->l.t == RSTACK)) || ins->op == Oadd || ins->op == Oshl;
}

static void
loadstoreaddr(Block *blk, Ref *r, int *curi) {
   if (isimm32(*r)) {
      *r = mkaddr((IRAddr){.base = *r});
   } else if (isaddrcon(*r, 0)) {
      picfixsym(r, blk, curi);
   } else if (r->t == RSTACK || (r->t == RTMP && addarg4addrp(*r))) {
      fuseaddr(r, blk, curi);
   } else if (r->t != RREG && r->t != RTMP) {
      *r = insertinstr(blk, (*curi)++, mkinstr1(Ocopy, KPTR, *r));
   }
}

static bool
arithfold(Instr *ins) {
   if (isnumcon(ins->l) && (!ins->r.t || isnumcon(ins->r))) {
      Ref r;
      bool ok = ins->r.t ? foldbinop(&r, ins->op, ins->cls, ins->l, ins->r) : foldunop(&r, ins->op, ins->cls, ins->l);
      if (ok) {
         *ins = mkinstr1(Ocopy, insrescls(*ins), r);
         return 1;
      }
   }
   return 0;
}

static void
tryfusememwrite(Block *blk, Instr *store, int *curi) {
   assert(oisstore(store->op));
   Ref ptr = store->l, val = store->r, temp;
   if (val.t != RTMP || store->op == Ostoref80) return;
   if (!issingleuse(val.i)) return;
   Instr *oper = NULL, *load = NULL;
   /* look for pattern like
    *   kX %t = loadX %ptr
    *   kX %val = <op> ..., %t
    *   storeX %ptr, %val
    */
   int i, t;
   for (i = *curi - 1; i > 0; --i) {
      oper = &instrtab[t = blk->ins.p[i]];
      if (oper->op == Onop || (oper->f&INSSKIP)) continue;
      if (t != val.i || !oisarith(oper->op) || oper->l.t != RTMP) return;
      temp = oper->l;
      break;
   }
   if (!oper || oper->r.t == RADDR || oper->r.t == RSTACK || isaddrcon(oper->r, 1))
      return;
   for (--i; i >= 0; --i) {
      load = &instrtab[t = blk->ins.p[i]];
      if (load->op == Onop) continue;
      if (t == temp.i) {
         if (!oisload(load->op) || load->l.bits != ptr.bits) return;
         break;
      }
      if (!oisarith(load->op)) return; /* barrier */
   }
   if (i < 0) return;
   if (!issingleuse(temp.i)) return;
   if (loadstoresz(load->op) != loadstoresz(store->op)) return;
   if ((load->f&INSKEEP) || (store->f&INSKEEP)) return;
   enum irclass k = oper->cls;
   if (cls2siz[load->cls] != cls2siz[k] || cls2siz[k] != cls2siz[loadstorecls(store->op)]) return;
   if (!canfusememop(oper->op, k)) return;
   enum irclass mcls = k;
   switch (loadstoresz(store->op)) {
   case 1: mcls = KMI8; break;
   case 2: mcls = KMI16; break;
   }
   IRAddr p2;
   if (ptr.t == RTMP || isaddrcon(ptr, 0)) {
      p2 = (IRAddr){.base = ptr, .cls = mcls};
   } else if (ptr.t == RADDR) {
      p2 = addrtab.p[ptr.i];
      p2.cls = mcls;
   } else {
      return;
   }
   /* turn into
    *   <op> *kX [%ptr], ...
    */
   oper->l = mkaddr(p2);
   oper->cls = 0;
   store->op = load->op = Onop;
}

static int f80scratchslots[3];
enum f80scratchslot { F80CVTSCRATCH, F80CWSAVE, F80CWSCRATCH };
static Ref
f80scratch(Function *fn, enum f80scratchslot i) {
   if (f80scratchslots[i] == -1) {
      static const char sz[] = {8,2,2};
      f80scratchslots[i] = fn->stksiz = alignup(fn->stksiz, sz[i]);
      fn->stksiz += sz[i];
   }
   return mkref(RSTACK, f80scratchslots[i]);
}

/* save FPU control word, and modify it to set the rounding mode to round to zero */
static void
pushfpucw(Function *fn, Block *blk, int *curi) {
   /* <once after prologue>:
    *   fnstcw WORD PTR [save]
    *   movzx t, WORD PTR [save]
    *   or t, 0x0C00    ; RTZ
    *   mov WORD PTR [cwscratch], t
    * <here>:
    *   fldcw WORD PTR [cwscratch]
    */
   if (f80scratchslots[F80CWSCRATCH] == -1) {
      Block *e = fn->entry;
      int i = e->ins.n;
      insertinstr(e, i++, mkinstr1(O_fnstcw, 0, f80scratch(fn, F80CWSAVE)));
      Ref t = insertinstr(e, i++, mkinstr1(Oloadu16, KI32, f80scratch(fn, F80CWSAVE)));
      t = insertinstr(e, i++, mkinstr2(Oior, KI32, t, mkintcon(KI32, 0x0C00)));
      instrtab[t.i].f = INS2ADDR;
      insertinstr(e, i++, mkinstr1(Ostorei16, 0, f80scratch(fn, F80CWSCRATCH), t));
   }
   insertinstr(blk, (*curi)++, mkinstr1(O_fldcw, 0, f80scratch(fn, F80CWSCRATCH)));
}

/* restore */
static void
popfpucw(Function *fn, Block *blk, int *curi) {
   /* fldcw WORD PTR [save] */
   insertinstr(blk, (*curi)++, mkinstr1(O_fldcw, 0, f80scratch(fn, F80CWSAVE)));
}

static void
sel(Function *fn, Instr *ins, Block *blk, int *curi) {
   int t = ins - instrtab;
   Instr temp = {0};
   enum op op = ins->op;

   if (oisarith(ins->op) && arithfold(ins)) {
      fixarg(&ins->l, ins, blk, curi);
      return;
   }

   switch (op) {
   default: assert(0);
   case Onop: break;
   case Oalloca1: case Oalloca2: case Oalloca4: case Oalloca8: case Oalloca16:
      assert(!"unlowered alloca");
      break;
   case Oparam:
      assert(ins->l.t == RICON && ins->l.i < fn->nabiarg);
      if (!fn->abiarg[ins->l.i].isstk)
         *ins = mkinstr1(Ocopy, ins->cls, mkref(RREG, fn->abiarg[ins->l.i].reg));
      else /* stack */
         *ins = mkinstr1(Ocopy, KPTR, mkref(RSTACK, -fn->abiarg[ins->l.i].stk-8));
      break;
   case Oarg:
      fixarg(&ins->r, ins, blk, curi);
      break;
   case Ocall:
      selcall(fn, ins, blk, curi);
      iflagsrc = -1;
      break;
   case Ointrin:
      break;
   case Oshl: case Osar: case Oslr:
      if (!isintcon(ins->r)) {
         /* shift amount register is always CL */
         insertinstr(blk, (*curi)++, mkinstr2(Omove, KI32, mkref(RREG, RCX), ins->r));
         ins->r = mkref(RREG, RCX);
      }
      goto ALU;
   case Oequ: case Oneq:
   case Olth: case Ogth: case Olte: case Ogte:
   case Oulth: case Ougth: case Oulte: case Ougte:
      if (iscon(ins->l) && !iscon(ins->r)) {
         /* lth imm, x -> gth x, imm */
         if (!in_range(ins->op, Oequ, Oneq))
            ins->op = ((op - Olth) ^ 1) + Olth;
         rswap(ins->l, ins->r);
      }
      if (ins->l.t != RTMP && ins->l.t != RREG)
         ins->l = inscopy(blk, curi, ins->cls, ins->l);
      else
         fixarg(&ins->l, ins, blk, curi);
      if (ins->r.t == RSTACK)
         ins->r = inscopy(blk, curi, ins->cls, ins->r);
      else
         fixarg(&ins->r, ins, blk, curi);
      break;
   case Odiv: case Oudiv: case Orem: case Ourem:
      if (kisflt(ins->cls)) goto ALU;
      /* TODO fuse div/rem pair */

      /* (I)DIV dividend is always in RDX:RAX, output also in those regs */
      insertinstr(blk, (*curi)++, mkinstr2(Omove, ins->cls, mkref(RREG, RAX), ins->l));
      /* mark RDX as clobbered. sign/zero-extending RAX into RDX is handled in emit() */
      insertinstr(blk, (*curi)++, mkinstr2(Omove, ins->cls, mkref(RREG, RDX), mkref(RREG, RDX)));
      fixarg(&ins->r, ins, blk, curi); /* make sure rhs is memory or reg */
      ins->l = mkref(RREG, RAX);
      ins->f |= INS2ADDR | INSKEEP;
      if (op == Orem) ins->op = Odiv;
      else if (op == Ourem) ins->op = Oudiv;
      insertinstr(blk, (*curi)++, *ins); /* duplicate ins to reuse tmp ref */
      *ins = mkinstr1(Ocopy, ins->cls, mkref(RREG, op < Orem ? RAX : RDX)); /* get output */
      temp = mkinstr1(Ocopy, ins->cls, mkref(RREG, op < Orem ? RDX : RAX)); /* clobber other reg*/
      insertinstr(blk, ++(*curi), temp);
      /* swap instrs so that clobber goes first */
      t = blk->ins.p[*curi - 1];
      blk->ins.p[*curi - 1] = blk->ins.p[*curi - 0];
      blk->ins.p[*curi - 0] = t;
      iflagsrc = -1; /* clobbers flags */
      break;
   case Osub:
       if (isintcon(ins->l)) {
         /* sub imm, x -> sub x, imm; neg x */
         fixarg(&ins->l, ins, blk, curi);
         ins->f |= INS2ADDR;
         Instr sub = *ins;
         rswap(sub.l, sub.r);
         ins->op = op = Oneg;
         ins->l = insertinstr(blk, (*curi)++, sub);
         ins->r = NOREF;
         goto ALU;
      } else if (kisint(ins->cls) && isintcon(ins->r)) {
         ins->op = op = Oadd;
         ins->r = mkintcon(concls(ins->r), -(u64int)intconval(ins->r));
      } else {
         goto ALU;
      }
      /* fallthru */
   case Oadd:
      if (kisint(ins->cls) && (addarg4addrp(ins->l) || addarg4addrp(ins->r))) {
         Ref it = mkref(RTMP, ins - instrtab);
         if (fuseaddr(&it, blk, curi)) {
            *ins = mkinstr1(Ocopy, ins->cls, it);
            break;
         }
      }
      /* fallthru */
   case Omul:
   case Oand: case Oxor: case Oior:
      /* commutative ops */
      if (iscon(ins->l))
         rswap(ins->l, ins->r);
      goto ALU;
   case Oneg:
      if (in_range(ins->cls, KF32, KF64)) {
         /* flip sign bit with XORPS/D */
         static const u64int sd[2] = {0x8000000000000000,0x8000000000000000};
         static const uint sf[4] = {0x80000000,80000000,0x80000000,80000000};
         ins->op = Oxor;
         ins->r = mkdatref(NULL, mktype(ins->cls == KF32 ? TYFLOAT : TYDOUBLE), /*siz*/16,
               /*align*/16, ins->cls == KF32 ? (void *)sf : sd, /*siz*/16, /*deref*/1, /*funclocal*/1);
      }
      /* fallthru */
   case Onot:
   ALU:
      if (!(op == Oadd && kisint(ins->cls))) /* 3-address add is lea */
      if (!(op == Omul && kisint(ins->cls) && isimm32(ins->r))) /* for (I)MUL r,r/m,imm */
      if (!(op == Oshl && ins->r.t == RICON && ins->r.i <= 3)) /* can be lea */
         ins->f |= INS2ADDR;
   ALU_notinplace:
      if (iscon(ins->l) || ins->l.t == RSTACK) {
         fixarg(&ins->l, ins, blk, curi);
         ins->l = insertinstr(blk, (*curi)++, mkinstr1(Ocopy, ins->cls, ins->l));
      }
      if (ins->r.bits)
   case Omove:
         fixarg(&ins->r, ins, blk, curi);
      if (op == Oadd && isaddrcon(ins->r,1)) /* no 3-address add if rhs is mem */
         ins->f |= INS2ADDR;
      break;
   case Oloads8: case Oloadu8: case Oloads16: case Oloadu16:
   case Oloads32: case Oloadu32: case Oloadi64: case Oloadf32: case Oloadf64:
   case Oloadf80:
      loadstoreaddr(blk, &ins->l, curi);
      break;
   case Ostorei8: case Ostorei16: case Ostorei32: case Ostorei64: Store:
      loadstoreaddr(blk, &ins->l, curi);
      if (isaddrcon(ins->r,1) || ins->r.t == RADDR || ins->r.t == RSTACK)
         ins->r = insertinstr(blk, (*curi)++, mkinstr1(Ocopy, KPTR, ins->r));
      else
         fixarg(&ins->r, ins, blk, curi);
      tryfusememwrite(blk, ins, curi);
      break;
   case Ostoref32: case Ostoref64:
      if (isfltcon(ins->r)) {
         /* for storing float constants, use the integer store instrs since they can
          * have immediate operands */
         switch (concls(ins->r)) {
         case KF64:
            ins->r = mkintcon(KI64, intconval(ins->r));
            break;
         case KF32:
            ins->r = mkintcon(KI32, ((union{float f;int i;}){contab.p[ins->r.i].fs}).i);
            break;
         default: assert(0);
         }
         ins->op = op = Ostorei32 + (op - Ostoref32);
      } else if (isnumcon(ins->r)) {
         assert(op != Ostoref80);
         ins->op = op = Ostorei32 + (op - Ostoref32);
      }
      goto Store;
   case Ostoref80:
      if (ins->r.bits == ZEROREF.bits) {
         ins->op = op = Ostorei64;
         ins->r = ZEROREF;
         Ref hi = insertinstr(blk, 1+*curi, mkinstr2(Oadd, KPTR, ins->l, mkref(RICON, 8)));
         insertinstr(blk, 2+*curi, mkinstr2(Ostorei64, 0, hi, ZEROREF));
      }
      goto Store;
   case Ocvtu32f:
      fixarg(&ins->l, ins, blk, curi);
      ins->l = insertinstr(blk, (*curi)++, mkinstr1(Oextu32, KI64, ins->l));
      ins->op = op = Ocvts64f;
      if (ins->cls == KF80) goto Cvt2f80;
      break;
   case Ocvtf32u: case Ocvtf64u:
      fixarg(&ins->l, ins, blk, curi);
      assert(ins->cls == KI32); /* cvt f->u64 should've been lowered already */
      ins->l = insertinstr(blk, (*curi)++, mkinstr1(ins->op == Ocvtf32u ? Ocvtf32s : Ocvtf64s, KI64, ins->l));
      ins->op = Oextu32;
      break;
   case Oextu32:
      if (ins->l.t == RTMP && insrescls(instrtab[ins->l.i]) == KI32 && ins->cls == KI32) {
         /* no-op */
         ins->op = op = Ocopy;
      }
      /* fallthru */
   case Ocvtf32f: case Ocvtf64f: case Ocvtf32s: case Ocvtf64s: case Ocvts32f: case Ocvts64f:
      if (ins->cls == KF80) Cvt2f80: {
         enum irclass src; switch (op) { default: assert(!"cvtf?");
         case Ocvtf32f: src = KF32; break;
         case Ocvtf64f: src = KF64; break;
         case Ocvts32f: src = KI32; break;
         case Ocvts64f: src = KI64; break;
         }
         insertinstr(blk, (*curi)--, mkinstr2(cls2store[src], 0, f80scratch(fn, F80CVTSCRATCH), ins->l));
         ins->op = cls2load[src], ins->l = f80scratch(fn, F80CVTSCRATCH);
         break;
      }
   case Oexts8: case Oextu8: case Oexts16: case Oextu16: case Oexts32:
      if (isnumcon(ins->l)) {
         Ref it;
         bool ok = foldunop(&it, ins->op, ins->cls, ins->l);
         assert(ok);
         ins->op = Ocopy;
         ins->l = it;
         break;
      }
      fixarg(&ins->l, ins, blk, curi);
      break;
   case Ocvtf80u:
      assert(ins->cls == KI32);
      /* uext(cvtf80s) and redo isel for cvtf80s */
      ins->l = insertinstr(blk, (*curi)--, mkinstr1(Ocvtf80s, KI64, ins->l));
      ins->op = Oextu32;
      break;
   case Ocvtf80s:
      pushfpucw(fn, blk, curi);
   case Ocvtf80f:
      insertinstr(blk, (*curi), mkinstr2(cls2store[ins->cls], 0, f80scratch(fn, F80CVTSCRATCH), ins->l));
      ins->op = cls2load[ins->cls], ins->l = f80scratch(fn, F80CVTSCRATCH);
      if (op != Ocvtf80f) {
         int after = *curi + 1;
         popfpucw(fn, blk, &after);
      }
      --*curi;
      break;
   case O_fldcw: case O_fnstcw: break;
   case Ocopy:
      fixarg(&ins->l, ins, blk, curi);
      break;
   case Obswap16: case Obswap32: case Obswap64:
      ins->f |= INS2ADDR;
      if (ins->l.t != RTMP) {
         ins->l = insertinstr(blk, *curi, mkinstr1(Ocopy, ins->cls, ins->l));
         fixarg(&instrtab[ins->l.i].l, ins, blk, curi);
         ++*curi;
      }
      break;
   case Octz: case Oclz: case Opopcnt:
      goto ALU_notinplace;
   case Oxvaprologue:
      fuseaddr(&ins->l, blk, curi);
      assert(ins->l.t == RSTACK);
      /* !this must be the first instruction */
      assert(*curi == 1);
      assert(blk == fn->entry);
      t = blk->ins.p[0];
      blk->ins.p[0] = blk->ins.p[1];
      blk->ins.p[1] = t;
      break;
   }
}

static void
seljmp(Function *fn, Block *blk) {
   if (blk->jmp.t == Jb && blk->jmp.arg[0].bits) {
      int curi = blk->ins.n;
      fixarg(&blk->jmp.arg[0], NULL, blk, &curi);
      Ref c = blk->jmp.arg[0];
      if (c.t != RTMP) {
         enum irclass cls = c.t == RICON ? KI32 : c.t == RXCON && contab.p[c.i].cls ? contab.p[c.i].cls : KPTR;
         int curi = blk->ins.n;

         c = insertinstr(blk, blk->ins.n, mkinstr1(Ocopy, cls, c));
         sel(fn, &instrtab[c.i], blk, &curi);
      }
      if (iflagsrc == c.i             /*           test                   cmp              */
       && (oiscmp(instrtab[c.i].op) || instrtab[c.i].op == Oand || instrtab[c.i].op == Osub)) {
         instrtab[c.i].f |= INSKEEP;
      } else {
         if (kisflt(instrtab[c.i].cls) || !(opflags[instrtab[c.i].op] & ZF) || blk->ins.n == 0 || c.i != blk->ins.p[blk->ins.n - 1]) {
            Instr *ins;
            int curi = blk->ins.n;
            blk->jmp.arg[0] = insertinstr(blk, blk->ins.n, mkinstr2(Oneq, insrescls(instrtab[c.i]), c, ZEROREF));
            ins = &instrtab[blk->jmp.arg[0].i];
            if (kisflt(ins->cls)) {
               ins->r = insertinstr(blk, curi, mkinstr1(Ocopy, ins->cls, ZEROREF));
            }
            ins->f |= INSKEEP;
         } else if (instrtab[c.i].op == Oadd) {
            /* prevent a 3-address add whose flag results are used from becoming a LEA */
            instrtab[c.i].f |= INS2ADDR;
         }
      }
   } else if (blk->jmp.t == Jret) {
      if (blk->jmp.arg[0].bits) {
         int curi;
         if (fn->abiret[0].ty.cls == KF80) {
            /* for x87, regalloc uses pseudo regs; emit's x87stackifier ensures the ret args
             * go in st(0), st(1). just ensure it is in any pseudoregister */
            for (int i = 0; i < fn->nabiret; ++i) {
               Ref *arg = &blk->jmp.arg[i];
               if (arg->t != RTMP) {
                  *arg = insertinstr(blk, blk->ins.n, mkinstr1(Ocopy, KF80, *arg));
                  curi = blk->ins.n-1;
                  Instr *ins = &instrtab[arg->i];
                  fixarg(&ins->r, ins, blk, &curi);
               }
            }
            return;
         }
         Ref r = mkref(RREG, fn->abiret[0].reg);
         Instr *ins = &instrtab[insertinstr(blk, blk->ins.n, mkinstr2(Omove, fn->abiret[0].ty.cls, r, blk->jmp.arg[0])).i];
         curi = blk->ins.n-1;
         fixarg(&ins->r, ins, blk, &curi);
         blk->jmp.arg[0] = r;
         if (blk->jmp.arg[1].bits) {
            r = mkref(RREG, fn->abiret[1].reg);
            ins = &instrtab[insertinstr(blk, blk->ins.n, mkinstr2(Omove, fn->abiret[1].ty.cls, r, blk->jmp.arg[1])).i];
            curi = blk->ins.n-1;
            fixarg(&ins->r, ins, blk, &curi);
            blk->jmp.arg[1] = r;
         }
      }
   }
}

void
x86_64_isel(Function *fn) {
   Block *blk = fn->entry;

   memset(f80scratchslots, -1, sizeof f80scratchslots);
   FREQUIRE(FNUSE);
   do {
      for (int i = 0; i < blk->phi.n; ++i) {
         Instr *ins = &instrtab[blk->phi.p[i]];
         Ref *phi = phitab.p[ins->l.i];
         for (int i = 0; i < blk->npred; ++i) {
            int curi = blkpred(blk, i)->ins.n;
            fixarg(&phi[i], ins, blkpred(blk, i), &curi);
         }
      }
      iflagsrc = -1;
      for (int i = 0; i < blk->ins.n; ++i) {
         Instr *ins = &instrtab[blk->ins.p[i]];
         sel(fn, ins, blk, &i);
         if (ins->op < countof(opflags) && kisint(insrescls(*ins))) {
            if (opflags[ins->op] & ZF) iflagsrc = ins - instrtab;
            else if (opflags[ins->op] & CLOBF) iflagsrc = -1;
         }
      }
      seljmp(fn, blk);
   } while ((blk = blk->lnext) != fn->entry);

   fn->prop = 0;
}

/* vim:set ts=3 sw=3 expandtab: */
