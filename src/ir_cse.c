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
   struct MemHtBucket {
      Ref base;
      uint h32;
      struct Mem {
         struct Mem *next;
         int off;
         uchar esc : 1,
               cls : 6,
               siz,
               srcoff,
               srcsiz;
         Ref val;
      } *m;
   } *ht;
   uint n, N;
   bool barrier;
} *blkmemht;
static int memlastblk;
static Arena **marena;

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

static void putmem(Block *, Ref ptr, enum irclass, int siz, Ref, int srcoff, int srcsiz);

static inline bool
ovlap(s64int off1, uint sz1, s64int off2, uint sz2) {
   return off1 < off2 + sz2 && off2 < off1 + sz1;
}

typedef struct MemPiece {
   Ref val;
   uchar cls, srcsiz,
         srcoff, /* byte offset in val */
         dstoff, /* byte offset where this piece goes */
         len; /* #no bytes */
} MemPiece;

enum { MAXPIECES = 8 };
typedef struct MemComp {
   MemPiece ps[MAXPIECES];
   uchar n;
   uchar covered, blocked, needed; /* per-byte bitsets */
   int qoff, qsiz;
} MemComp;

static uint
rangemask(int off, int len, int qoff, int qsiz) {
   int lo = off > qoff ? off : qoff;
   int hi = off+len < qoff+qsiz ? off+len : qoff+qsiz;
   return lo < hi ? ((1u << (hi-lo)) - 1) << (lo-qoff) : 0;
}

static bool
addpieces(MemComp *cm, Ref val, enum irclass cls, int srcsiz,
          int dstart, int sbase, int esiz, int off0, int siz) {
   int lo = dstart > off0 ? dstart : off0;
   int hi = dstart+esiz < off0+siz ? dstart+esiz : off0+siz;
   uchar skip = cm->covered | cm->blocked;
   for (int k = lo - off0; k < hi - off0;) {
      if ((skip >> k) & 1) { ++k; continue; }
      int o = k;
      while (k < hi - off0 && !((skip >> k) & 1)) ++k;
      int srcoff = sbase + (off0 + o - dstart);
      if (kisflt(cls) && (srcoff != 0 || o != 0)) {
         /* bail on floats at a non zero byte offset */
         return 0;
      }
      cm->ps[cm->n++] = (MemPiece){
         .val = val, cls, srcsiz,
         .srcoff = srcoff,
         .dstoff = o, .len = k - o
      };
      cm->covered |= ((1u << (k - o)) - 1) << o;
   }
   return 1;
}

static MemPiece *
pieceatbyte(MemComp *cm, int i) {
   assert((uint)i < cm->qsiz);
   for (int j = 0; j < cm->n; ++j) {
      if ((uint)(i - cm->ps[j].dstoff) < cm->ps[j].len)
         return &cm->ps[j];
   }
   return NULL;
}

static bool
getmemrec(MemComp *cm, Ref ptr, int siz, Block *blk) {
   if (wasvisited(blk)) goto Bail;
   Alias a = getalias(ptr);
   struct MemHt *ht = &blkmemht[blk->id];

   if (ht->N) for (size_t i = hashalias(a);; ++i) {
      struct MemHtBucket *h = &ht->ht[i & (ht->N - 1)];
      if (membaseeql(h->base, a.base)) { /* have hit for this base pointer */
         for (struct Mem *e = h->m; e; e = e->next) {
            uint r = e->siz ? rangemask(e->off, e->siz, a.off, siz) : cm->needed;
            if (!r) continue;
            if (!e->val.bits) { /* dead / wildcard */
               if (r & ~cm->covered) goto Bail;
               continue;
            }
            if (!addpieces(cm, e->val, e->cls, e->srcsiz, e->off, e->srcoff, e->siz, a.off, siz))
               goto Bail;
            if (cm->covered == cm->needed) return 1;  /* single load fast path */
         }
      } else if (!h->base.bits) {
         break;
      }
   }
   if ((ht->barrier && a.t != ASTKLOC) || blk->npred == 0) {
   Bail:
      return 0;
   }
   markvisited(blk);
   uint need0 = cm->needed &~ (cm->covered | cm->blocked);

   Block *p = blkpred(blk, 0);
   if (p->id > memlastblk) goto Bail;
   if (!getmemrec(cm, ptr, siz, p)) goto Bail;

   for (int i = 1; i < blk->npred; ++i) {
      MemComp sub = {.qoff = cm->qoff, .qsiz = cm->qsiz, .needed = cm->needed};
      p = blkpred(blk, i);
      if (p->id > memlastblk) goto Bail;
      if (!getmemrec(&sub, ptr, siz, p)) goto Bail;
      for (int o = 0; o < siz; ++o) {
         if (!(need0 & (1u << o))) continue;
         MemPiece *x = pieceatbyte(cm, o), *y = pieceatbyte(&sub, o);
         if (!x || !y || x->val.bits != y->val.bits || x->cls != y->cls
          || x->srcsiz != y->srcsiz
          || x->srcoff + o - x->dstoff != y->srcoff + o - y->dstoff)
            goto Bail;
      }
   }
   if (cm->covered != cm->needed) return 0;
   if (cm->n == 1) { /* memo this */
      putmem(blk, ptr, cm->ps[0].cls, siz, cm->ps[0].val, cm->ps[0].srcoff, cm->ps[0].srcsiz);
      blk->visit = 0;
   }
   return 1;
}

static bool
getmem(MemComp *cm, Ref ptr, int siz, Block *blk) {
   Alias a = getalias(ptr);
   *cm = (MemComp){.qoff = a.off, .qsiz = siz,
                   .needed = (1u << siz) - 1};
   startbbvisit();
   return getmemrec(cm, ptr, siz, blk);
}

static void
memrehash(struct MemHt *ht) {
   struct MemHtBucket *old = ht->ht;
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
putmem(Block *blk, Ref ptr, enum irclass cls, int siz, Ref val, int srcoff, int srcsiz) {
   assert(siz ? srcsiz >= siz : !val.bits);
   struct MemHt *ht = &blkmemht[blk->id];
   if (!ht->ht) ht->ht = xcalloc(sizeof *ht->ht * (ht->N = 16));
   else if (ht->n >= ht->N/4*3 /*load factor 75%*/) {
      memrehash(ht);
   }
   Alias a = getalias(ptr);
   for (size_t hash = hashalias(a), i = hash;; ++i) {
      struct MemHtBucket *h = &ht->ht[i & (ht->N - 1)];
      if (membaseeql(h->base, a.base)) Put: {
         struct Mem *e = anew(marena, struct Mem);
         e->off = a.off, e->siz = siz;
         e->esc = a.t != ASTKLOC;
         e->cls = cls;
         e->srcoff = srcoff, e->srcsiz = srcsiz;
         e->val = val;
         e->next = h->m, h->m = e;
         break;
      } else if (!h->base.bits) {
         ++ht->n;
         h->h32 = hash;
         h->base = a.base;
         goto Put;
      }
   }
}

static void
killmem(Block *blk, Ref ptr, int siz) {
   struct MemHt *ht = &blkmemht[blk->id];
   Alias a = getalias(ptr);
   if (a.t != ASTKLOC) ht->barrier = 1;
   if (ht->ht) for (size_t i = 0; i < ht->N; ++i) {
      struct MemHtBucket *h = &ht->ht[i];
      if (!h->base.bits || membaseeql(h->base, a.base)) continue;
      for (struct Mem *e = h->m; e; e = e->next) {
         if (!e->val.bits) continue;
         int diff;
         switch (ptralias(a.base, a.off, siz, h->base, e->off, e->siz, &diff)) {
         case NOALIAS: continue;
         case MAYALIAS:
         case MUSTALIAS:
            e->val = NOREF;
            break;
         }
      }
   }
}

static void
killallmem(Block *blk) {
   struct MemHt *ht = &blkmemht[blk->id];
   ht->barrier = 1;
   if (!ht->ht) return;
   for (size_t i = 0; i < ht->N; ++i) {
      for (struct Mem *e = ht->ht[i].m; e; e = e->next) {
         if (e->esc) e->val = NOREF;
      }
   }
}

static Ref
emitpiece(Block *blk, MemPiece m, enum irclass acls, uint siz, int *curi) {
   Ref v = m.val;
   enum irclass k = m.cls;
   if (kisflt(k)) {
      k = siz2intcls[cls2siz[k]];
      v = insertinstr(blk, (*curi)++, mkinstr1(Ocopy, k, v));
   }

   int bitsrc = targ_bigendian ? 8*(m.srcsiz - m.srcoff - m.len) : 8*m.srcoff,
       bitdst = targ_bigendian ? 8*(siz - m.dstoff - m.len)  : 8*m.dstoff,
       mbit = 8*m.len,
       kbit = 8*cls2siz[k],
       abit = 8*cls2siz[acls];
   if (!(mbit == kbit || (bitdst == 0 && (mbit == abit || bitsrc + mbit == kbit)))) {
      /* needs masking */
      assert(mbit < 64);
      u64int mask = ((1ull<<mbit) - 1) << bitsrc;
      v = insertinstr(blk, (*curi)++, mkinstr2(Oand, k, v, mkintcon(k, mask)));
   }
   if (bitdst < bitsrc) /* shift down to position.. */
      v = insertinstr(blk, (*curi)++, mkinstr2(Oslr, k, v, mkref(RICON, bitsrc - bitdst)));
   if (cls2siz[k] != cls2siz[acls]) /* copy or zero extend */
      v = insertinstr(blk, (*curi)++, mkinstr1(cls2siz[k] < cls2siz[acls] ? Oextu32 : Ocopy, acls, v));
   if (bitdst > bitsrc) /* shift up to position */
      v = insertinstr(blk, (*curi)++, mkinstr2(Oshl, acls, v, mkref(RICON, bitdst - bitsrc)));

   return v;
}

static int
loadcompose(int t, Block *blk, Instr *ins, MemComp *cm, uint siz, int *curi) {
   Ref ptr = ins->l, res = NOREF;
   enum irclass acls = siz2intcls[cls2siz[ins->cls]];
   for (int i = 0; i < cm->n; ++i) {
      Ref v = emitpiece(blk, cm->ps[i], acls, siz, curi);
      res = res.bits ? insertinstr(blk, (*curi)++, mkinstr2(Oior, acls, res, v)) : v;
   }
   enum op op = siz < 4 ? load2ext(ins->op) : Ocopy;
   ins->op = op;
   inschoper(blk, ins, 0, res);
   if (op != Ocopy)
      putmem(blk, ptr, ins->cls, siz, mkref(RTMP, t), 0, siz);
   return t;
}

static int
load1piece(int t, Block *blk, Instr *ins, MemPiece m, uint siz, int *curi) {
   enum op op = siz < 4 ? load2ext(ins->op) : Ocopy;
   if (op == Ocopy && m.val.t == RTMP && m.cls == ins->cls) {
      assert(m.srcoff == 0);
      return m.val.i;
   }
   Ref ptr = ins->l;
   if (m.srcoff) {
      int sh = targ_bigendian ? 8*(m.srcsiz - m.srcoff - siz) : 8*m.srcoff;
      bool highbyte = cls2siz[m.cls] == m.srcsiz
                && (targ_bigendian ? m.srcoff == 0 : m.srcoff + siz == m.srcsiz);
      bool sgn = op == Oexts8 || op == Oexts16 || op == Oexts32;

      Ref src = m.val;
      enum irclass srck = m.cls;
      if (kisflt(srck)) {
         srck = siz2intcls[cls2siz[srck]];
         src = insertinstr(blk, (*curi)++, mkinstr1(Ocopy, srck, src));
      }
      Instr shft = mkinstr2(sgn && highbyte ? Osar : Oslr, srck, src, mkref(RICON, sh));
      if (highbyte && !kisflt(ins->cls) && srck == ins->cls) { /* upper bits already zero/sign extended */
         deluse(blk, t, ins->l);
         *ins = shft;
         adduse(blk, t, ins->l);
      } else { /* need to clear/sign-extend upper bits, keep ext */
         Ref s = insertinstr(blk, (*curi)++, shft);
         if (ins->cls != srck && op != Ocopy) {
            /* need a bitcast for different src class before ext */
            s = insertinstr(blk, (*curi)++, mkinstr1(Ocopy, ins->cls, s));
         }
         ins->op = op;
         inschoper(blk, ins, 0, s);
      }
   } else {
      Ref v = m.val;
      if (ins->cls != m.cls && op != Ocopy) {
         /* need a bitcast for different src class before ext */
         v = insertinstr(blk, (*curi)++, mkinstr1(Ocopy, ins->cls, v));
      }
      ins->op = op;
      inschoper(blk, ins, 0, v);
   }
   if (op != Ocopy) /* memo this */
      putmem(blk, ptr, ins->cls, siz, mkref(RTMP, t), 0, siz);
   return t;
}

static int
domem(int t, Block *blk, int curi) {
   Instr *ins = &instrtab[t];
   if (oisalloca(ins->op) || ins->op == Oallocav) {
      putmem(blk, mkref(RTMP, t), KI32, 0, NOREF, 0, 0);
   } else if (ins->f&INSVOLATILE) {
      killallmem(blk);
   } else if (oisload(ins->op)) {
      uint siz = loadstoresz(ins->op);
      if (siz > 8) return t;
      MemComp cm;
      if (getmem(&cm, ins->l, siz, blk)) {
         if (cm.n == 1)
            return load1piece(t, blk, ins, cm.ps[0], siz, &curi);
         else
            return loadcompose(t, blk, ins, &cm, siz, &curi);
      }
      putmem(blk, ins->l, ins->cls, siz, mkref(RTMP, t), 0, siz);
   } else if (oisstore(ins->op)) {
      int siz = loadstoresz(ins->op);
      if (siz > 8) return killallmem(blk), t;
      killmem(blk, ins->l, siz);
      putmem(blk, ins->l, loadstorecls(ins->op), siz, ins->r, 0, siz);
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
   blkmemht = anewnz(marena = fn->passarena, struct MemHt, fn->nblk);
   int cutoff = 0;
   Block *blk = fn->entry;
   do {
      memlastblk = blk->id;
      for (int i = 0; i < blk->ins.n; ++i) {
         int t = blk->ins.p[i], q;
         if ((oisalloca(instrtab[t].op) || instrtab[t].op == Oallocav) || oisloadstore(instrtab[t].op)) {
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
