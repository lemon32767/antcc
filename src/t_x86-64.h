#include "ir.h"

#define LIST_REGS(_)                                                     \
   _(RAX) _(RCX) _(RDX) _(RBX) _(RSP) _(RBP) _(RSI) _(RDI)               \
   _(R8) _(R9) _(R10) _(R11) _(R12) _(R13) _(R14) _(R15)                 \
   _(XMM0) _(XMM1) _(XMM2) _(XMM3) _(XMM4) _(XMM5) _(XMM6) _(XMM7)       \
   _(XMM8) _(XMM9) _(XMM10) _(XMM11) _(XMM12) _(XMM13) _(XMM14) _(XMM15) \
   _(FP0) _(FP1) _(FP2) _(FP3) _(FP4) _(FP5) _(FP6) _(FP7)

enum reg {
#define R(r) r,
   LIST_REGS(R)
#undef R
};

void x86_64_isel(Function *);
void x86_64_emit(Function *);

/* vim:set ts=3 sw=3 expandtab: */
