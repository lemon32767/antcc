#include "ir.h"

/* non-escaping alloca that is never loaded from? (loads eliminated) */
static bool
isdead(Function *fn, int t) {
   if (!(fn->prop & FNALIAS)) return 0;
   if (getalias(mkref(RTMP, t)).t != ASTKLOC) return 0;
   int worklist[8], nwlist = 1;
   worklist[0] = t;
   while (nwlist) {
      int t = worklist[--nwlist];
      for (IRUse *u = instruse[t]; u; u = u->next) {
         if (u->u == USERJUMP) return 0;
         Instr *ins = &instrtab[u->u];
         if (ins->op == Oadd) {
            if (nwlist == countof(worklist)) return 0;
            worklist[nwlist++] = u->u;
         } else if (oisstore(ins->op) && !(ins->f&INSVOLATILE)) {
            if (!(ins->l.t == RTMP && ins->l.i == t) || (ins->r.t == RTMP && ins->r.i == t))
               return 0;
         } else return 0;
      }
   }
   return 1;
}

static void
killins(int t, Ref keep) {
   Instr *ins = &instrtab[t];
   for (int i = 0; i < opnoper[ins->op]; ++i)
      if (ins->oper[i].bits != keep.bits)
         deluse(NULL, t, ins->oper[i]);
   *ins = mkinstr0(Onop,0);
}

void
lowerstack(Function *fn) {
   fn->stksiz = 0;
   FREQUIRE(FNUSE);

   Block *blk = fn->entry;
   do {
      for (int i = 0; i < blk->ins.n; ++i) {
         int t = blk->ins.p[i];
         Instr *ins = &instrtab[t];
         if (ins->op == Oallocav) {
            /* devious trick */
            deluse(blk, t, ins->l);
            *ins = mkalloca(/*siz*/9000, /*align*/16);
         }
         if (oisalloca(ins->op)) {
            assert(ins->l.i >= 0);
            if (isdead(fn, t)) {
               int worklist[20], nwlist = 1;
               worklist[0] = t;
               while (nwlist) {
                  t = worklist[--nwlist];
                  killins(t, mkref(RTMP, t));
                  for (IRUse *u = instruse[t]; u; u = u->next) {
                     assert(u->u != USERJUMP);
                     if (instrtab[u->u].cls) {
                        assert(instrtab[u->u].op == Oadd && nwlist < countof(worklist));
                        worklist[nwlist++] = u->u;
                     }
                     killins(u->u, mkref(RTMP, t));
                  }
                  deluses(t);
               }
               continue;
            }
            uint alignlog2 = ins->op - Oalloca1;
            uint siz = ins->l.i << alignlog2;
            fn->stksiz += siz;
            fn->stksiz = alignup(fn->stksiz, 1 << alignlog2);
            if (fn->stksiz > (1<<20)-1) error(NULL, "'%s' stack frame too big", fn->name);
            *ins = mkinstr0(Onop,0);
            replcuses(mkref(RTMP, t), mkref(RSTACK, fn->stksiz-siz), NULL, REPLC_ALL);
         }
      }
   } while ((blk = blk->lnext) != fn->entry);
}

/* vim:set ts=3 sw=3 expandtab: */
