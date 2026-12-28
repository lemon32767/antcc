#include "ir.h"
#include "obj.h"
#include "u_endian.h"
#include "u_float.h"

static int nextdat;

static WriteBuf *out = &bstdout;

/* syntax highlighting */
#define H    "%g."
#define HKWD "%g34."
#define HTYP "%g36."
#define HCOM "%g90."
#define HSYM "%g33."
#define HCON "%g32."
#define HREF ""
#define HBLK "%g35."

static bool
prilitdat(const IRDat *dat, const char *prefix, bool hl) {
   uchar *p = objsecdata(dat->section, dat->off);
   assert(p);
   int c = out->color, l = 1;
   out->color = hl;
   if (dat->ctype.t == TYARRAY && typechild(dat->ctype).t == TYCHAR && dat->siz-1 < 60 && p[dat->siz-1] == 0) {
      bfmt(out, prefix), bfmt(out, HCON"%'S"H, p, dat->siz-1);
   } else if (dat->ctype.t == TYFLOAT) {
      bfmt(out, prefix), bfmt(out, HCON"%f"H, rdf32targ(p));
   } else if (dat->ctype.t == TYDOUBLE) Dbl: {
      bfmt(out, prefix), bfmt(out, HCON"%f"H, rdf64targ(p));
   } else if (dat->ctype.t == TYLDOUBLE) {
      bfmt(out, prefix);
      switch (targ_ldblbits) { default: assert(0);
      case 64: goto Dbl;
      case 80: bfmt(out, HCON"%h"H, f80dec(p)); break;
      }
   } else if (dat->ctype.t == TYVLONG) {
      bfmt(out, prefix), bfmt(out, HCON"0x%lx"H, rd64targ(p));
   } else l = 0;
   out->color = c;
   return l;
}

static void
pridat(const IRDat *dat) {
   extern const char *objsecnames[];
   uchar *p = objsecdata(dat->section, dat->off);
   assert(p);
   enum {
      MINZERO = 4,
      MAXLINE = 60,
   };
   int npri = 0;
   int strbegin = 0, nstr = 0;
   bfmt(out, "%s "HTYP"%ty"H" "HSYM"%y"H"("HKWD"align"H" "HCON"%d"H
             ", "HKWD"size"H" "HCON"%d"H"):\n\t",
         objsecnames[dat->section], dat->ctype, dat->name, dat->align, dat->siz);
   if (!prilitdat(dat, HKWD"lit"H": ", 1)) {
      for (int i = 0; i < dat->siz; ++i) {
         int c = p[i];
         if (npri > MAXLINE) {
            npri = 0;
            bfmt(out, "\n\t");
         }
         if (aisprint(c)) {
            if (!nstr++) strbegin = i;
         } else {
            if (nstr) {
               npri += bfmt(out, HKWD"asc "HCON"%'S"H",", p+strbegin, nstr);
               nstr = 0;
               bfmt(out, HKWD"b "H);
            }
            npri += bfmt(out, HCON"%d"H",", c);
         }
      }
      if (nstr) npri += bfmt(out, HKWD"asc "HCON"%'S"H",", p+strbegin, nstr);
   }
   bfmt(out, "\n");
}

const char *clsname[] = {
   "?", "i32", "i64", "ptr", "f32", "f64", "f80", "i8", "i16"
};

static int
prityp(WriteBuf *buf, IRType typ) {
   if (!typ.isagg)
      return bfmt(buf, HTYP"%s"H, clsname[typ.cls]);
   const TypeData *td = &typedata[typ.dat];
   if (iscomplext(td->t))
      return bfmt(buf, HTYP"<complex %ty>"H, td->child);
   assert(isaggt(td->t));
   const char *tag = td->t == TYSTRUCT ? "struct" : "union";
   int n = bfmt(buf, HKWD"%s"H, tag);
   if (tagtypetags[td->id])
      return n + bfmt(buf, HTYP".%s.%d"H, tagtypetags[td->id], td->id);
   else
      return n + bfmt(buf, HTYP".%d"H, td->id);
}

static const char *intrinname[] = {
   "?\??",
#define _(b,...) #b,
#include "ir_intrin.def"
#undef _
};

int
dumpref(WriteBuf *buf, enum op o, Ref ref) {
   IRCon *con;
   int n = 0;
   switch (ref.t) {
   case RXXX:
      if (ref.bits == UNDREF.bits)
         return bfmt(buf, "undef");
      else
         return bfmt(buf, "??");
   case RTMP:
      n = bfmt(buf, HREF"%%%d"H, ref.i);
      if (instrtab[ref.i].reg)
         n += bfmt(buf, "(%s)", mctarg->rnames[instrtab[ref.i].reg-1]);
      break;
   case RREG:
      n = bfmt(buf, "%s", mctarg->rnames[ref.i]);
      break;
   case RICON:
      if (o == Ointrin)
         n = bfmt(buf, HCON"%'s"H, intrinname[ref.i]);
      else
         n = bfmt(buf, HCON"%d"H, ref.i);
      break;
   case RXCON:
      con = &contab.p[ref.i];
      if (con->deref) n += bfmt(buf, "*[");
      if (con->issym || con->isdat) {
         n += bfmt(buf, HSYM"$%y"H, xcon2sym(ref.i));
         if (con->isdat) {
            IRDat *dat = &dattab.p[con->dat];

            bfmt(buf, HCOM);
            if (prilitdat(dat, " #;(", 0)) {
               if (isscalar(dat->ctype)) {
                  WriteBuf tmp = MEMBUF((char [1]){0}, 1);
                  bfmt(&tmp, "%ty", dat->ctype);
                  ioputc(buf, *tmp.buf), ++n;
               }
               n += bfmt(buf, ")");
            }
            bfmt(buf, H);
         }
      } else switch (con->cls) {
      case KI32: n += bfmt(buf, HCON"%d"H, (int)con->i); break;
      case KI64: n += bfmt(buf, HCON"%ld"H, con->i); break;
      case KPTR: n += bfmt(buf, HCON"%'lx"H, con->i); break;
      case KF32: n += bfmt(buf, HCON"%fs"H, con->fs); break;
      case KF64: n += bfmt(buf, HCON"%fd"H, con->fd); break;
      case KF80: n += bfmt(buf, HCON"%hl"H, flt80conval(con)); break;
      default: assert(0);
      }
      if (con->deref) n += bfmt(buf, "]");
      break;
   case RTYPE:
      return prityp(buf, ref2type(ref));
   case RADDR:
      {
         const IRAddr *addr = &addrtab.p[ref.i];
         bool k = 0;
         if (addr->cls)
            n += bfmt(buf, "*"HTYP"%s"H" ", clsname[addr->cls]);
         n += bfmt(buf, "[");
         if ((k = addr->base.bits)) n += dumpref(buf, 0, addr->base);
         if (addr->index.bits) {
            if (k) n += bfmt(buf, " + %r", addr->index);
            if (addr->shift)
               n += bfmt(buf, " * "HCON"%d"H, 1<<addr->shift);
            k = 1;
         }
         if (k && addr->disp) {
            n += bfmt(buf, " %c "HCON"%d"H, "-+"[addr->disp > 0], addr->disp < 0 ? -addr->disp : addr->disp);
         }
         assert(k);
         n += bfmt(buf, "]");
      }
      break;
   case RSTACK:
      return bfmt(buf, "stack(%d)", ref.i);
   default: assert(!"ref");
   }
   return n;
}

static void
dumpref1(enum op o, Ref ref) {
   dumpref(out, o, ref);
}

static void
dumpcall(WriteBuf *buf, IRCall *call) {
   if (call->ret.isagg) {
      bfmt(buf, "sret ");
      prityp(buf, call->ret);
      bfmt(buf, ", ");
   }
   if (call->vararg < 0) {
      bfmt(buf, "#%d", call->narg);
   } else {
      assert(call->vararg <= call->narg);
      bfmt(buf, "#%d, ... #%d", call->vararg, call->narg - call->vararg);
   }
}

void
dumpinstr(WriteBuf *buf, const Instr *ins) {
   int i;
   if (ins->op == Omove) {
      bfmt(buf, HKWD"move"H" "HTYP"%s"H" ", clsname[ins->cls]);
   } else {
      enum irclass cls = insrescls(*ins);
      if (ins->reg) {
         if (cls)
            bfmt(buf, HTYP"%s"H" ", clsname[cls]);
         bfmt(buf, HREF"(%%%d)%s"H" = ", ins - instrtab, mctarg->rnames[ins->reg - 1]);
      } else if (cls) {
         bfmt(buf, HTYP"%s"H" "HREF"%%%d"H, clsname[cls], ins - instrtab);
         bfmt(buf, " = ");
      }
      bfmt(buf, HKWD"%s "H, opnames[ins->op]);
      if (oiscmp(ins->op))
         bfmt(buf, HTYP"%s"H" ", clsname[ins->cls]);
   }
   for (i = 0; i < opnoper[ins->op]; ++i) {
      if (i) bfmt(buf, ", ");
      if (i == 1 && (ins->op == Ocall || ins->op == Ointrin)) {
         dumpcall(buf, &calltab.p[ins->r.i]);
      } else {
         dumpref(buf, ins->op, ins->oper[i]);
      }
   }
   if (oisalloca(ins->op) && ins->l.t == RICON) {
      bfmt(buf, " \t"HCOM"; %d bytes"H, ins->l.i << (ins->op - Oalloca1));
   }
   if (ins->f&INSNISW) bfmt(buf, HKWD" !nisw"H);
   if (ins->f&INSNPAW) bfmt(buf, HKWD" !npaw"H);
   if (ins->f&INSEXACT) bfmt(buf, HKWD" !exact"H);
   if (ins->f&INSKEEP) bfmt(buf, HKWD"%s"H, oisloadstore(ins->op) ? " !volatile" : " !keep");
   if (ins->f&INS2ADDR) bfmt(buf, HKWD" !inplace"H);
}

void
dumpinstr1(const Instr *ins) {
   dumpinstr(out, ins);
   ioputc(out, '\n');
}

static bool prinums;

void
dumpblk(Function *fn, Block *blk) {
   static const char *jnames[] = { 0, "b", "ret", "trap", "tailcall" };
   int i;
   bfmt(out, "  "HBLK"@%d:"H, blk->id);
   if (blk->npred) {
      bfmt(out, " \t"HCOM"; preds:");
      for (i = 0; i < blk->npred; ++i) {
         if (i) ioputc(out, ',');
         bfmt(out, " @%d", blkpred(blk, i)->id);
      }
      bfmt(out, H);
   }
   if (fn->prop & FNDOM && blk->idom)
      bfmt(out, "\t"HCOM"; idom: @%d"H, blk->idom->id);
   if (blk->loopdepth)
      bfmt(out, "\t"HCOM"; loop depth: %d"H, blk->loopdepth);
   if (fn->prop & FNDOM)
      bfmt(out, "\t"HCOM"; dom depth: %d"H, blk->domdepth);
   ioputc(out, '\n');
   for (i = 0; i < blk->phi.n; ++i) {
      Instr *phi = &instrtab[blk->phi.p[i]];
      Ref *refs = phitab.p[phi->l.i];
      if (prinums) {
         if (i == 0)
            bfmt(out, "%-4d", blk->inumstart);
         else
            bfmt(out, " |> ");
      }
      bfmt(out, "    "HTYP"%s"H" ", clsname[phi->cls]);
      if (!phi->reg) bfmt(out, HREF"%%%d"H" = "HKWD"%s "H, blk->phi.p[i], opnames[phi->op]);
      else bfmt(out, "(%%%d)%s = "HKWD"%s"H" ", phi - instrtab, mctarg->rnames[phi->reg-1], opnames[phi->op]);
      for (int i = 0; i < blk->npred; ++i) {
         if (i) bfmt(out, ", ");
         bfmt(out, HBLK"@%d "H, blkpred(blk, i)->id);
         dumpref1(0, refs[i]);
      }
      ioputc(out, '\n');
   }
   for (i = 0; i < blk->ins.n; ++i) {
      if (prinums)
         bfmt(out, "%-4d", blk->inumstart + 1 + i);
      iowrite(out, "    ", 4);
      dumpinstr1(&instrtab[blk->ins.p[i]]);
   }
   if (prinums)
      bfmt(out, "%-4d", blk->inumstart + 1 + i);
   bfmt(out, "    "HKWD"%s"H" ", jnames[blk->jmp.t]);
   if (blk->jmp.t == Jret && blk->jmp.arg[0].bits && !fn->nabiret && (isagg(fn->retty) || iscomplex(fn->retty))) {
      /* un-lowered struct return */
      dumpref1(0, mktyperef(mkirtype(fn->retty)));
      bfmt(out, " ");
   }
   for (i = 0; i < 2; ++i) {
      if (!blk->jmp.arg[i].bits) break;
      if (i > 0) bfmt(out, ", ");
      dumpref1(0, blk->jmp.arg[i]);
   }
   if (i && blk->s1) bfmt(out, ", ");
   if (blk->s1 && blk->s2) bfmt(out, HBLK"@%d"H", "HBLK"@%d"H, blk->s1->id, blk->s2->id);
   else if (blk->s1) bfmt(out, HBLK"@%d"H, blk->s1->id);
   bfmt(out, "\n");
}

void
irdump(Function *fn) {
   out = ccopt.dbg.out;

   if (ccopt.dbg.dumpparsed) {
      /* print datas that haven't been printed before */
      while (nextdat < dattab.n) pridat(&dattab.p[nextdat++]);
   }

   bfmt(out, HKWD"function"H" "HSYM"%y"H" : "HTYP"%ty"H"\n", fn->name, fn->fnty);
   if (fn->abiarg || fn->nabiret) {
      bfmt(out, HKWD"abi:"H" (");
      for (int i = 0; i < fn->nabiarg; ++i) {
         if (i > 0) bfmt(out, ", ");
         if (!fn->abiarg[i].isstk) {
            bfmt(out, "%s", mctarg->rnames[fn->abiarg[i].reg]);
         } else {
            prityp(out, fn->abiarg[i].ty);
            bfmt(out, " <stk>");
         }
      }
      bfmt(out, ")");
      if (fn->retty.t != TYVOID) {
         bfmt(out, " -> %s", mctarg->rnames[fn->abiret[0].reg]);
         if (fn->nabiret > 1)
            bfmt(out, ", %s", mctarg->rnames[fn->abiret[1].reg]);
      }
      bfmt(out, "\n");
   }
   char *getenv(char *), *s;
   prinums = 0;
   if ((s = getenv("DUMP_INSTRNUMS")) && *s > '0') {
      prinums = 1;
      numberinstrs(fn);
   }
   Block *blk = fn->entry;
   do {
      assert(blk->lprev->lnext == blk);
      dumpblk(fn, blk);
      assert(blk->lnext != NULL);
   } while ((blk = blk->lnext) != fn->entry);
   bfmt(out, "\n");
}

static bool
inlist(const char *list, const char *x) {
   assert(list && x && *x);
   if (!strcmp(list, "*")) return 1;
   const char *y = strstr(list, x);
   if (!y || (y != list && y[-1] != ',')) return 0;
   char e = y[strlen(x)];
   return e == ',' || !e;
}

bool
dumpfilt(const char *fn) {
   return !ccopt.dbg.dumpfilt || inlist(ccopt.dbg.dumpfilt, fn);
}

bool
dumpbefore(const char *fn, const char *pass) {
   if (!ccopt.dbg.any) return 0;
   if (!ccopt.dbg.dumpbefore) return 0;
   return inlist(ccopt.dbg.dumpbefore, pass) && dumpfilt(fn);
}

bool
dumpafter(const char *fn, const char *pass) {
   if (!ccopt.dbg.any) return 0;
   if (!ccopt.dbg.dumpafter) return 0;
   return inlist(ccopt.dbg.dumpafter, pass) && dumpfilt(fn);
}

/* vim:set ts=3 sw=3 expandtab: */
