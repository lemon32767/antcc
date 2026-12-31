#pragma once

#include "antcc.h"
#include "c_type.h"
#include "u_float.h"

enum irclass {
   KXXX,
   KI32, KI64, KPTR,
   KF32, KF64,
   KF80, /* x87 80-bit extended float */
   KMI8, KMI16, /* pseudo for x86 mem args */
};

#define kisint(k) in_range((k), KI32, KPTR)
#define kisflt(k) in_range((k), KF32, KF80)

typedef struct IRDat {
   uchar align;
   uchar flags : 4; /* enum symflags */
   uchar section : 4; /* enum section */
   Type ctype;
   uint siz;
   uint off;
   internstr name;
} IRDat;
typedef struct IRCon {
   bool issym, isdat, deref;
   uchar cls;
   uchar flag; /* enum symflags */
   union {
      internstr sym;
      s64int i;
      double fd;
      int f80i;
      struct { int dat, _pad0; };
      struct { float fs, _pad1; };
   };
} IRCon;

typedef union IRType {
   struct { ushort _     : 1, cls : 15; };
   struct { ushort isagg : 1, dat : 15; };
   ushort bits;
} IRType;

typedef struct ABIArg {
   IRType ty;
   union {
      struct { ushort _     : 1, reg : 15; };
      struct { ushort isstk : 1, stk : 15; };
   };
} ABIArg;

enum { MAXABIARGREGS = 4 };
typedef struct IRCall {
   IRType ret;
   ushort narg;
   short vararg; /* first variadic arg or -1 */
   ushort argstksiz;
   ABIArg *abiarg;
   struct ABIRet { schar k, r; } abiret[MAXABIARGREGS];
   bool do_rvo;
} IRCall;
typedef struct ABIRet ABIRet;

enum refkind {
   RXXX,  /* used for empty ref (zeros), undef, and the special args of call,phi,etc */
   RTMP,  /* reference to another instruction's result */
   RREG,  /* machine register */
   RICON, /* small integer constants */
   RXCON, /* other constants (incl. external symbols) */
   RADDR, /* target-specific addressing mode */
   RTYPE, /* irtype */
   RSTACK, /* stack base offset */
};

typedef union Ref {
   struct { unsigned t : 3; signed i : 29; };
   uint bits;
} Ref;
static_assert(sizeof(Ref) == 4);

typedef struct IRAddr {
   Ref base, index;
   short cls, shift;
   int disp;
} IRAddr;

#define insrescls(ins) (oiscmp((ins).op) ? KI32 : (ins).cls)
#define NOREF ((Ref) {{0}})
#define UNDREF ((Ref) {{ 0, -1 }})
#define ZEROREF ((Ref) {{ RICON, 0 }})
#define mkref(t, x) ((Ref) {{ (t), (x) }})
#define mktyperef(t) ((Ref) {{ RTYPE, (t).bits }})
#define ref2type(r) ((IRType) {.bits = (r).i})
#define rswap(a,b) do { Ref _t = (a); (a) = (b); (b) = _t; } while (0)

enum op {
   Oxxx,
#define _(o,...) O##o,
#include "ir_op.def"
#undef _
   NOPER,
};

#define oiscmp(o) in_range(o, Oequ, Ougte)
#define oisarith(o) in_range(o, Oneg, Ougte)
#define oisalloca(o) in_range(o, Oalloca1, Oalloca16)
#define oisstore(o) in_range(o, Ostorei8, Ostoref80)
#define oisload(o) in_range(o, Oloads8, Oloadf80)
#define oisloadstore(o) in_range(o, Oloads8, Ostoref80)
extern const uchar _loadstoreszcls[];
extern const uchar _load2ext[];
#define loadstoresz(o) (1 << (_loadstoreszcls[(o) - Oloads8] & 0xF))
#define loadstorecls(o) (_loadstoreszcls[(o) - Oloads8] >> 4)
#define load2ext(o) (_load2ext[(o) - Oloads8])
extern const char *opnames[];
extern const uchar opnoper[];
extern const bool opcommut[];

enum intrin {
   INxxx,
#define _(b,...) IN##b,
#include "ir_intrin.def"
#undef _
};

enum insflags {
   INSNISW  = 1<<0, /* no integer signed overflow (UB semantics) */
   INSNPAW  = 1<<2, /* no pointer arithmetic wraparound */
   INSEXACT = 1<<3, /* exact division */
   INSSKIP  = 1<<4, /* ignore during codegen: forms part of one machine instruction */
   INSKEEP  = 1<<5, /* for codegen, keep instr even if result seems unused */
   INS2ADDR = 1<<6, /* set by isel for instructions which modify its first arg in place */
   INSVOLATILE = INSKEEP, /* for load/stores */
};

typedef struct Instr {
   uchar op,
         cls, /* operation data class; also result class except for cmp ops (always i32) */
         f; /* enum insflags */
   uchar reg; /* 0 -> no reg; else reg + 1 */
   union { /* operands */
      Ref oper[3];
      struct { Ref l, r;
               Ref _o3; /* need for zero init */
      };
   };
} Instr;
static_assert(sizeof(Instr) == 4*4);

enum jumpkind { JXXX, Jb, Jret, Jtrap, Jtailcall, };

typedef struct Block Block;
typedef struct Loop Loop;
struct Block {
   int id;
   int npred;
   int visit;
   int inumstart;
   ushort loopdepth, domdepth;
   Loop *loop;
   union {
      Block *_pred0;
      Block **_pred;
   };
   Block *lprev, *lnext;
   Block *s1, *s2;
   Block *idom;
   vec_of(ushort) phi;
   vec_of(ushort) ins;
   struct { uchar t, narg; Ref arg[MAXABIARGREGS]; } jmp;
};

typedef struct { s64int v; Block *b; } IRSwitchCase;

#define blkpred(blk, i) 0[(blk)->npred < 2 ? &(blk)->_pred0 : &(blk)->_pred[i]]

enum { USERJUMP = 0xFFFF };
typedef struct IRUse {
   struct IRUse *next;
   Block *blk;
   ushort u;
} IRUse;

enum { MAXREGS = 64 };
/** register set **/
typedef u64int regset;
#define BIT(x) (1ull<<(x))
#define rsset(pS, r) (*(pS) |= 1ull << (r))
#define rsclr(pS, r) (*(pS) &=~ (1ull << (r)))
#define rstest(S, r) ((S) >> (r) & 1)
static inline bool
rsiter(int *i, u64int rs) {
   if (*i > 63) return 0;
   u64int mask = -(1ull << *i);
   if ((rs & mask) == 0) return 0;
   *i = lowestsetbit(rs & mask);
   return 1;
}

enum fnprop {
   FNBLKID = 1<<0,
   FNUSE   = 1<<1,
   FNRPO   = 1<<2,
   FNDOM   = 1<<3,
   FNLOOP  = 1<<4,
   FNALIAS = 1<<5,
};

enum inlinehint {
   FNINLNEVER  = 1<<0, /* __attribute__((noinline)) */
   FNINLC      = 1<<1, /* C 'inline' */
   FNINLALWAYS = 1<<2, /* __attribute__((always_inline)) */
};

typedef struct Function {
   Arena **arena, **passarena;
   internstr name;
   Block *entry, *curblk;
   IRUse *use;
   short *nuse;
   Type fnty, retty;
   ABIArg *abiarg;
   ABIRet abiret[MAXABIARGREGS];
   uint prop;
   uint nblk;
   int stksiz;
   ushort nabiarg, nabiret;
   uchar symflags;
   bool resumable; /* calls a returns_twice function like setjmp */
   bool isleaf;
   uchar inlhint; /* enum inlinehint */
   regset regusage;
   Loop *loops;
} Function;

#define FREQUIRE(_prop) assert((fn->prop & (_prop)) == (_prop) && "preconditions not met")

enum abiargdesc {
   ADREG, ADSTACK, /* direct (by-value) */
   AIREG, AISTACK, /* indirect (by-pointer) */
};
typedef union ABIArgDesc {
   uchar t; /* abiargdesc */
   struct { uchar _r_t;
      uchar nreg, stride;
      uchar cls[MAXABIARGREGS];
      schar reg[MAXABIARGREGS];
   };
   struct { uchar _s_t; int stk; };
   struct { uchar Z, _pad[12-1]; };
} ABIArgDesc;

enum { MAXMCREGFILES = 3 };
typedef struct MCRegFile MCRegFile;
typedef struct MCTarg {
   struct MCRegFile {
      short r0, n, scratch;
   } rf[MAXMCREGFILES];
   short nrf;
   regset rcallee, /* callee-saved */
          rglob;   /* globally live (never used for regalloc) */
   const char (*rnames)[6];
   enum mcfeat {
      MFEATPOPCNT = 1<<0,
   } feat;
   enum objkind objkind;
   /* abiret: lower return type:
    *  scalar/small struct -> {ADREG, #regs, stride, clss, regs}
    *  big struct -> {AIREG (hidden pointer argument),
    *                 .reg = {register for returning pointer or -1,
    *                         register where hidden pointer arg is passed}}
    *                 *ni is set to 1 if said reg consumes the first ABI arguments GPR
    */
   ABIArgDesc (*abiret)(int *ni, IRType);
   /* abiarg: lower argument type:
    *  pass in regs: {ADREG, #regs, stride, clss, regs}
    *  pass by-value in the stack: {ADSTACK, stkoff} (negative SP offset)
    *  pass by-pointer in a GPR: {AIREG, 1, 0, KPTR, reg}
    *  pass by-pointer in the stack: {AISTACK, stkoff} (negative SP offset)
    * update ni, nf with #regs consumed, ns with stack usage
    */
   ABIArgDesc (*abiarg)(int *ni, int *nf, int *ns, IRType);
   void (*vastart)(Function *, Block *, int *curi);
   void (*vaarg)(Function *, Block *, int *curi);
   int (*symaccess)(int con);
   void (*isel)(Function *);
   void (*emit)(Function *);
} MCTarg;

enum { MAXINSTR = 1<<15 };

/** ir.c **/
extern uchar type2cls[];
extern uchar cls2siz[];
extern uchar cls2load[];
extern uchar cls2store[];
extern const uchar siz2intcls[];
extern Instr instrtab[];
extern IRUse *instruse[];
extern struct calltab {vec_of(IRCall);} calltab;
extern struct phitab {vec_of(Ref *);} phitab;
extern struct dattab {vec_of(IRDat);} dattab;
extern struct contab {vec_of(IRCon);} contab;
extern struct addrtab {vec_of(IRAddr);} addrtab;
extern int visitmark;
#define mkinstr0(O, C) ((Instr) { .op = (O), .cls = (C), .reg=0 })
#define mkinstr1(O, C, ...) ((Instr) { .op = (O), .cls = (C), .reg=0, .l = __VA_ARGS__})
#define mkinstr2(O, C, x,...) ((Instr) { .op = (O), .cls = (C), .reg=0, .l = x, .r = __VA_ARGS__})
#define mkarginstr(ty, x) mkinstr2(Oarg, 0, mktyperef(ty), (x))
void irinit(Function *);
void irfini(Function *);
void irfini_end(Function *);
#define cls2type(k) ((IRType){.cls=(k)})
IRType mkirtype(Type);
Ref newxcon(const IRCon *);
Ref mkintcon(enum irclass, s64int);
Ref mkfltscon(float);
Ref mkfltdcon(double);
Ref mkflt80con(float80);
Ref mkfltcon_np(enum irclass, double); /* nopreserve bits */
float80 flt80convalr(Ref);
float80 flt80conval(const IRCon *);
double fltconval_np(Ref);
#define iscon(r) in_range((r).t, RICON, RXCON)
#define concls(r) ((r).t == RICON ? KI32 : contab.p[(r).i].cls)
#define isintcon(r) (iscon(r) && kisint(concls(r)))
#define isfltcon(r) ((r).t == RXCON && kisflt(contab.p[(r).i].cls))
#define isnumcon(r) ((r).t == RICON || ((r).t == RXCON && contab.p[(r).i].cls))
#define isaddrcon(r,derefok) ((r).t == RXCON && !contab.p[(r).i].cls && (derefok || !contab.p[(r).i].deref))
#define intconval(r) ((r).t == RICON ? (r).i : contab.p[(r).i].i)
#define phiargs(t) phitab.p[(instrtab[t].l.i)]
enum irclass irrefcls(Ref);
bool irclseql0(enum irclass, enum irclass);
bool clseqlrefcls(enum irclass, Ref);
Ref mksymref(internstr, enum symflags);
Ref mkdatref(internstr sym, Type ctype, uint siz, uint align,
                   const void *, uint n, bool deref, bool funclocal);
internstr xcon2sym(int ref);
Instr mkalloca(uint siz, uint align);
Ref mkcallarg(IRType ret, uint narg, int vararg);
#define mkintrin(B, C, N) mkinstr2(Ointrin, C, mkref(RICON, B), mkcallarg((IRType){{0}},N,-1))
Ref mkaddr(IRAddr);
void addpred(Block *blk, Block *p);

Block *newblk(Function *);
void freeblk(Function *, Block *);
Block *insertblk(Function *, Block *pred, Block *subst);
Block *blksplitafter(Function *, Block *, int idx);
void adduse(Block *ublk, int ui, Ref r);
int newinstr(Block *at, Instr ins);
Ref insertinstr(Block *, int idx, Instr);
Ref insertphi(Block *, enum irclass cls);
enum replcusesmode {
   REPLC_ALL,
   REPLC_AT, /* only replace uses in given block */
   REPLC_DOM, /* replace uses dominated by block */
};
void replcuses(Ref from, Ref to, Block *, enum replcusesmode);
bool deluse(Block *ublk, int ui, Ref r);
void deluses(int ins);
void filluses(Function *);
void inschoper(Block *, Instr *, int, Ref);
void moveinstr(Function *, Block *srcb, int srci, Block *tob, int toi);
void delinstr(Block *, int idx);
void delphi(Block *, int idx);
void delnops(Block *blk);
int delpred(Block *blk, Block *p);
void fillblkids(Function *);
#define startbbvisit() (void)(++visitmark)
#define wasvisited(blk) ((blk)->visit == visitmark)
#define markvisited(blk) ((blk)->visit = visitmark)
uint numberinstrs(Function *);
bool blkreachable(Function *fn, Block *blk);

/** ir_builder.c **/
Ref irbinop(Function *, enum op, enum irclass, Ref lhs, Ref rhs);
Ref irunop(Function *, enum op, enum irclass, Ref);
Ref irbinopf(Function *, enum op, enum irclass, Ref, Ref, enum insflags);
Ref irunopf(Function *, enum op, enum irclass, Ref, enum insflags);
Ref addinstr(Function *, Instr);
Ref foldaddinstr(Function *, Instr);
Ref addphi(Function *, enum irclass, Ref []);
void useblk(Function *, Block *);
void putbranch(Function *, Block *);
void putcondbranch(Function *, Ref arg, Block *t, Block *f);
void putreturn(Function *, Ref r0, Ref r1);
void puttrap(Function *);
void putswitch(Function *, Ref sel, IRSwitchCase *, uint n, Block *bdefault, bool sorted);

/** ir_fold.c **/
bool foldbinop(Ref *to, enum op, enum irclass, Ref l, Ref r);
bool foldunop(Ref *to, enum op, enum irclass, Ref);

/** ir_dump.c **/
int dumpref(WriteBuf *, enum op, Ref);
void dumpinstr(WriteBuf *, const Instr *);
extern const char *clsname[KMI16+1];
void irdump(Function *);
bool dumpbefore(const char *fn, const char *pass);
bool dumpafter(const char *fn, const char *pass);
bool dumpfilt(const char *fn);

/** mem2ir_reg.c **/
void mem2reg(Function *);

/** ir_ssa.c **/
void copyopt(Function *);

/** ir_cfg.c **/
void sortrpo(Function *);
void deldeadblks(Function *);
void filldom(Function *);
bool dominates(Block *B, Block *b);
Block *domlca(Block *, Block *);

/** abi0.c **/
void abi0(Function *);
void abi0_call(Function *, Instr *, Block *blk, int *curi, Ref retaddr);

/** ir_loop.c **/
void fillloop(Function *);
int loopopt(Function *);

/** ir_alias.c **/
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
enum alias { NOALIAS, MAYALIAS, MUSTALIAS };
void fillalias(Function *);
Alias getalias(Ref);
enum alias ptralias(Ref p1, int off1, int sz1, Ref p2, int off2, int sz2, int *diff);

/** ir_simpl.c **/
int simpl(Function *);

/** ir_cselim.c **/
int cselim(Function *);

/** ir_inliner.c **/
bool maybeinlinee(Function *);
int doinline(Function *);
void emitxinlfns(bool all);

/** ir_intrin.c **/
void lowerintrin(Function *);

/** ir_stack.c **/
void lowerstack(Function *);

/** ir_motion.c **/
void sinkcond(Function *);
void gcm(Function *);

/** ir_regalloc.c **/
void regalloc(Function *);

/** ir_check.c **/
void ircheck(Function *);

/* vim:set ts=3 sw=3 expandtab: */
