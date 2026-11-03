#include "ir.h"

typedef struct Alias {
   enum aliaskind {
      ASTKLOC = 1, /* stack, local (non-escaping) */
      ASTKESC, /* stack, escaping */
      ASYM,
      ACON,
      AUNK,
   } t;
   Ref base;
   int off;
   struct Alias *dnext;
} Alias;

#define aisstk(a) in_range((a).t, ALOCSTK, AESCSTK)

static Alias *aliastab;
int naliastab;

static Alias
getalias(Ref r) {
   if (r.t == RTMP && r.i < naliastab) return aliastab[r.i];
   if (r.t == RICON) return (Alias){ACON, .base = r};
   if (r.t == RXCON) {
      IRCon *c = &contab.p[r.i];
      if (kisint(c->cls)) return (Alias){ACON, .base = r};
      if (!c->cls && !c->deref) return (Alias){ASYM, .base = r};
   }
   return (Alias){AUNK, r};
}

static void
escape(Ref r) {
   if (r.t != RTMP) return;
   Alias *a = &aliastab[r.i];
   if (a->t != ASTKLOC) return;
   Alias *root = &aliastab[a->base.i];
   for (a = root; a; a = a->dnext)
      a->t = ASTKESC;
}

void
fillalias(Function *fn) {
   FREQUIRE(FNRPO);

   extern int ninstrtab;
   Block *b = fn->entry;
   free(aliastab);
   aliastab = xcalloc(sizeof *aliastab * (naliastab = ninstrtab));

   do {
      for (int i = 0, t; i < b->ins.n; ++i) {
         Instr *ins = &instrtab[t = b->ins.p[i]];
         Alias base, *a = &aliastab[t];
         a->t = AUNK, a->base = mkref(RTMP, t);
         if (ins->op == Onop) continue;
         if (oisalloca(ins->op) || ins->op == Oallocav) {
            a->t = ASTKLOC;
         } else if (ins->op == Ocopy) {
            if (ins->cls == KPTR && (base = getalias(ins->l)).t) {
               *a = base;
            }
         } else if (ins->op == Oadd && ins->cls == KPTR) {
            if (isnumcon(ins->r) && (base = getalias(ins->l)).t) {
               s64int off = base.off + intconval(ins->r);
               if (off != (int)off) continue;
               *a = (Alias){base.t, base.base, off};
            } else if (isnumcon(ins->l) && (base = getalias(ins->r)).t) {
               s64int off = base.off + intconval(ins->l);
               if (off != (int)off) continue;
               *a = (Alias){base.t, base.base, off};
            }
         } else if (oisload(ins->op)) {
            if (ins->f&INSVOLATILE) escape(ins->l);
            continue;
         } else if (oisstore(ins->op)) {
            if (ins->f&INSVOLATILE) escape(ins->l);
            escape(ins->r);
            continue;
         }
         if (a->t == AUNK) {
            for (Ref *o = ins->oper, *oend = o + opnoper[ins->op]; o != oend; ++o)
               escape(*o);
         } else if (a->base.t == RTMP && a->base.i != t) {
            a->dnext = aliastab[a->base.i].dnext;
            aliastab[a->base.i].dnext = a;
         }
      }
   } while ((b = b->lnext) != fn->entry);

   do {
      for (int i = 0, p; i < b->phi.n; ++i) {
         Ref *args = phiargs(p = b->phi.p[i]);
         for (int j = 0; j < b->npred; ++j)
            escape(args[j]);
         aliastab[p] = (Alias){AUNK, mkref(RTMP, p)};
      }
   } while ((b = b->lnext) != fn->entry);

   fn->prop |= FNALIAS;
}

static inline bool
ovlap(s64int off1, uint sz1, s64int off2, uint sz2) {
   return off1 < off2 + sz2 && off2 < off1 + sz1;
}

enum alias
ptralias(Ref p1, int off1, int sz1, Ref p2, int off2, int sz2, int *diff) {
   Alias a = getalias(p1), b = getalias(p2);
   if (a.base.bits == b.base.bits) { /* same root -> check overlap */
   Overlap:
      *diff = (off1+a.off) - (off2+b.off);
      return ovlap((s64int) a.off + off1, sz1, (s64int) b.off + off2, sz2) ? MUSTALIAS : NOALIAS;
   }
   if (aisstk(a) && aisstk(b)) /* distinct slots -> cannot alias */
      return NOALIAS;
   if (aisstk(a) || aisstk(b)) { /* stack and non-stack */
      /* no aliasing if stack is non escaping */
      return (aisstk(a) ? a.t : b.t) == ASTKLOC ? NOALIAS : MAYALIAS;
   }
   if (a.t == AUNK || b.t == AUNK) return MAYALIAS;
   if (a.t == ASYM && b.t == ASYM) {
      if (xcon2sym(a.base.i) == xcon2sym(b.base.i)) /* same sym */
         goto Overlap;
   } else if (a.t == ACON && b.t == ACON) { /* address constants just check overlap */
      s64int addr1 = intconval(a.base) + a.off + off1,
          addr2 = intconval(b.base) + b.off + off2;
      *diff = addr1 - addr2;
      return ovlap(addr1, sz1, addr2, sz2);
   }
   return MAYALIAS;
}
