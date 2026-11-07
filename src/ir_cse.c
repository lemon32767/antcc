/* common subexpression elimination pass
 * actually does (a limited form of) GVN and load forwarding */

#include "ir.h"
#include "u_chkarith.h"
#include "u_hash.h"

static inline bool
insequ(const Instr *a, const Instr *b) {
   if (a->op != b->op) return 0;
   if (a->f != b->f) return 0;
   if (a->cls != b->cls) return 0;
   enum op op = a->op;
   switch (opnoper[op]) {
   default: assert(0);
   case 2: if (a->r.bits != b->r.bits)
              return opcommut[op] && (a->l.bits == b->r.bits && a->r.bits == b->l.bits);
           /* fallthru */
   case 1: if (a->l.bits != b->l.bits) return 0;
   }
   return 1;
}

static struct Ht {
   uint t;
   ushort cutoff;
   Block *b;
} *insht;
static uint ninsht;

static inline size_t
hashins(const Instr *ins) {
   size_t h = HASH_INIT;
   h = HASH_STEP(h, ins->op);
   h = HASH_STEP(h, ins->f);
   h = HASH_STEP(h, ins->cls);
   if (opcommut[ins->op] && ins->l.bits > ins->r.bits) {
      h = hashb(h, &ins->r, sizeof ins->r);
      h = hashb(h, &ins->l, sizeof ins->l);
   } else {
      h = hashb(h, ins->oper, sizeof *ins->oper * opnoper[ins->op]);
   }
   return h;
}

static int
uniq(int t, Block *blk, int cutoff, Instr *ins) {
   for (size_t h = hashins(ins), i = h;; ++i) {
      struct Ht *p = &insht[i &= (ninsht-1)];
      if (!p->b) Put: {
         p->b = blk;
         p->cutoff = cutoff;
         return p->t = t;
      } else if (insequ(&instrtab[p->t], ins)) {
         if (p->cutoff == cutoff && dominates(p->b, blk))
            return p->t;
         goto Put;
      }
   }
}

static struct MemHt {
   struct Mem {
      uint h32;
      Ref base;
      int off;
      uchar esc : 1,
            cls : 6,
            siz;
      Ref val; /* NOREF -> killed */
   } *ht;
   uint n, N;
   bool barrier;
} *blkmemht;
static int memlastblk;

typedef struct MemVal {
   uchar cls, bitoff, siz;
   Ref val;
} MemVal;

static size_t
hashalias(Alias a) {
   size_t h = HASH_STEP(HASH_INIT, a.t);
   switch (a.t) {
   case ACON:
      return hashb(h, &(s64int){intconval(a.base)}, sizeof(s64int));
   case ASYM:
      return ptrhash(xcon2sym(a.base.i));
   default:
      return hashb(h, &a.base, sizeof a.base);
   }
}

static bool
membaseeql(Ref a, Ref b) {
   if (a.bits == b.bits) return 1;
   if (a.t != b.t) return 0;
   if (a.t == RXCON)
      return b.t == RXCON && !memcmp(&contab.p[a.i], &contab.p[b.i], sizeof *contab.p);
   return 0;
}

static void putmem(Block *, Ref ptr, enum irclass, int siz, Ref);

static inline bool
ovlap(s64int off1, uint sz1, s64int off2, uint sz2) {
   return off1 < off2 + sz2 && off2 < off1 + sz1;
}

static MemVal
getmemrec(Ref ptr, int siz, Block *blk) {
   if (wasvisited(blk)) goto Bail;
   Alias a = getalias(ptr);
   struct MemHt *ht = &blkmemht[blk->id];
   bool shouldbail = 0;
   if (ht->N) for (size_t i = hashalias(a);; ++i) {
      struct Mem *e = &ht->ht[i & (ht->N - 1)];
      if (membaseeql(e->base, a.base)) { /* have hit for this base pointer */
         if (!e->val.bits && ovlap(a.off, siz, e->off, e->siz)) /* was killed? */
            goto Bail;
         if (e->off == a.off && e->siz == siz) /* exact match */
            return (MemVal){irrefcls(e->val), 0, e->siz, e->val};
         if (e->off <= a.off && (s64int)a.off+siz <= (s64int)e->off+e->siz) { /* e covers a */
            int diff = a.off - e->off;
            int off = targ_bigendian ? e->siz - diff - siz : diff;
            return (MemVal){irrefcls(e->val), 8*off, e->siz, e->val};
         }
         shouldbail |= ovlap(a.off, siz, e->off, e->siz);
      } else if (!e->base.bits) {
         break;
      }
   }
   if (shouldbail || (ht->barrier && a.t != ASTKLOC) || blk->npred == 0) {
   Bail:
      return (MemVal){0};
   }
   markvisited(blk);
   Block *p = blkpred(blk, 0);
   if (p->id > memlastblk) goto Bail;
   MemVal prev = getmemrec(ptr, siz, p);
   for (int i = 1; i < blk->npred; ++i) {
      p = blkpred(blk, i);
      if (p->id > memlastblk) goto Bail;
      MemVal in = getmemrec(ptr, siz, p);
      /* N.B. merges unimplemented. bail if not all same */
      if (!(in.cls == prev.cls && in.bitoff == prev.bitoff && in.siz == prev.siz
            && in.val.bits == prev.val.bits))
         goto Bail;
   }
   if (prev.bitoff == 0 && prev.val.bits)
      putmem(blk, ptr, prev.cls, siz, prev.val); /* memo */
   blk->visit = 0;
   return prev;
}

static MemVal
getmem(Ref ptr, int siz, Block *blk) {
   startbbvisit();
   return getmemrec(ptr, siz, blk);
}

static void
memrehash(struct MemHt *ht) {
   struct Mem *old = ht->ht;
   ht->ht = xcalloc(sizeof *ht->ht * (ht->N *= 2));
   for (size_t i = 0, e = ht->N/2, n = ht->n; n > 0 && i < e; ++i) {
      if (old[i].base.bits) {
         size_t j = old[i].h32;
         while (ht->ht[j &= ht->N - 1].base.bits) ++j;
         ht->ht[j] = old[i];
         --n;
      }
   }
   free(old);
}

static void
putmem(Block *blk, Ref ptr, enum irclass cls, int siz, Ref val) {
   struct MemHt *ht = &blkmemht[blk->id];
   if (!ht->ht) ht->ht = xcalloc(sizeof *ht->ht * (ht->N = 16));
   else if (ht->n >= ht->N/4*3 /*load factor 75%*/) {
      memrehash(ht);
   }
   Alias a = getalias(ptr);
   for (size_t h = hashalias(a), i = h;; ++i) {
      struct Mem *e = &ht->ht[i & (ht->N - 1)];
      if (membaseeql(e->base, a.base)) {
         if (e->off == a.off && e->siz == siz) {
            e->esc |= a.t != ASTKLOC;
            e->cls = cls;
            e->val = val;
            break;
         } else {
            /* kill if overlap. N.B. partials */
            if (ovlap(a.off, siz, e->off, e->siz))
               e->val = NOREF;
         }
      } else if (!e->base.bits) {
         ++ht->n;
         e->h32 = h;
         e->base = a.base;
         e->off = a.off;
         e->esc = a.t != ASTKLOC;
         e->cls = cls;
         e->siz = siz;
         e->val = val;
         break;
      }
   }
}

static void
killmem(Block *blk, Ref ptr, int siz) {
   struct MemHt *ht = &blkmemht[blk->id];
   Alias a = getalias(ptr);
   if (a.t != ASTKLOC) ht->barrier = 1;
   if (ht->ht) for (size_t i = 0, n = ht->n; i < ht->N && n > 0; ++i) {
      struct Mem *e = &ht->ht[i & (ht->N - 1)];
      if (!e->base.bits) continue;
      --n;
      if (!e->val.bits) continue;
      int diff;
      switch (ptralias(a.base, a.off, siz, e->base, e->off, e->siz, &diff)) {
      case NOALIAS: continue;
      case MAYALIAS:
      case MUSTALIAS:
         e->val = NOREF;
         break;
      }
   }
}

static void
killallmem(Block *blk) {
   struct MemHt *ht = &blkmemht[blk->id];
   ht->barrier = 1;
   if (!ht->ht) return;
   for (size_t i = 0; i < ht->N; ++i) {
      struct Mem *e = &ht->ht[i];
      if (e->esc) e->val = NOREF;
   }
}

static int
domem(int t, Block *blk, int curi) {
   Instr *ins = &instrtab[t];
   if (oisload(ins->op)) {
      uint siz = loadstoresz(ins->op);
      MemVal m = getmem(ins->l, siz, blk);
      if (m.val.bits) {
         assert(siz <= m.siz);
         enum op op = siz < 4 ? load2ext(ins->op) : Ocopy;
         if (op == Ocopy && m.val.t == RTMP && m.cls == ins->cls) {
            assert(m.bitoff == 0);
            return m.val.i;
         }
         Ref ptr = ins->l;
         if (m.bitoff) {
            bool highbyte = cls2siz[m.cls] == m.siz && 8*siz + m.bitoff == m.siz*8;
            bool sgn = op == Oexts8 || op == Oexts16 || op == Oexts32;

            Ref src = m.val;
            enum irclass srck = m.cls;
            if (kisflt(srck)) {
               srck = siz2intcls[cls2siz[srck]];
               src = insertinstr(blk, curi++, mkinstr1(Ocopy, srck, src));
            }
            Instr shft = mkinstr2(sgn && highbyte ? Osar : Oslr, srck, src, mkref(RICON, m.bitoff));
            if (highbyte && !kisflt(ins->cls)) { /* upper bits already zero/sign extended */
               deluse(blk, t, ins->l);
               *ins = shft;
               adduse(blk, t, ins->l);
            } else { /* need to clear/sign-extend upper bits, keep ext; copy for ->flt */
               ins->op = op;
               inschoper(blk, ins, 0, insertinstr(blk, curi++, shft));
            }
         } else {
            ins->op = op;
            inschoper(blk, ins, 0, m.val);
         }
         if (op != Ocopy) /* memo this */
            putmem(blk, ptr, ins->cls, siz, mkref(RTMP, t));
         return t;
      }
      putmem(blk, ins->l, ins->cls, siz, mkref(RTMP, t));
   } else if (oisalloca(ins->op)) {
      putmem(blk, mkref(RTMP, t), KI32, ins->l.i<<(ins->op-Oalloca1), NOREF);
   } else if (oisstore(ins->op)) {
      int siz = loadstoresz(ins->op);
      killmem(blk, ins->l, siz);
      putmem(blk, ins->l, loadstorecls(ins->op), siz, ins->r);
   } else if (ins->op == Ocall) {
      killallmem(blk);
   }

   return t;
}

static int
insvalue(int t, Block *blk, int cutoff) {
   assert((uint)t < MAXINSTR);
   Instr *ins = &instrtab[t];
   if (!oisarith(ins->op)) return t;
   return uniq(t, blk, cutoff, ins);
}

int
cselim(Function *fn) {
   FREQUIRE(FNUSE | FNRPO | FNDOM | FNBLKID);
   bool any = 0;
   extern int ninstrtab;
   for (ninsht = 32; ninsht <= ninstrtab; ninsht *= 2) ;
   insht = anewnz(fn->passarena, struct Ht, ninsht);
   blkmemht = anewnz(fn->passarena, struct MemHt, fn->nblk);
   int cutoff = 0;
   Block *blk = fn->entry;
   do {
      memlastblk = blk->id;
      for (int i = 0; i < blk->ins.n; ++i) {
         int t = blk->ins.p[i], q;
         if (oisalloca(instrtab[t].op) || (oisloadstore(instrtab[t].op) && !(instrtab[t].f&INSVOLATILE))) {
            if ((q = domem(t, blk, i)) != t) goto Replc;
         } else if ((q = insvalue(t, blk, cutoff)) != t) Replc: {
            replcuses(mkref(RTMP, t), mkref(RTMP, q), NULL, REPLC_ALL);
            delinstr(blk, i--);
            any = 1;
         } else if (instrtab[t].op == Ocall) {
            domem(t, blk, i);
            /* don't want to extend live ranges past calls */
            ++cutoff;
         }
      }
   } while ((blk = blk->lnext) != fn->entry);
   for (int i = 0; i < fn->nblk; ++i)
      free(blkmemht[i].ht);
   return any;
}

/* vim:set ts=3 sw=3 expandtab: */
