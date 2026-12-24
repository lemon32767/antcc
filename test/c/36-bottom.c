/* CFLAGS: -w -c */
/* EXPECT:
*/

/* some expressions (noreturn call, ({ ...; return; ...})) act like the bottom
 * type (⊥) during codegen (like rust's never type, as in panic!()); it kills
 * the current basic block, which would lead to internal compiler errors in
 * many cases. these generated regression tests ensure the compiler can handle
 * bottom types within all kinds of subexpressions and statements */

struct S { int a; int b; };
int die(void) __attribute__((noreturn));
void vdie(void) __attribute__((noreturn));
struct S sdie(void) __attribute__((noreturn));
_Complex double cdie(void) __attribute__((noreturn));
int g, arr[16], x, y;
int h(int);
int h2(int,int);
void vh(void);
void vh2(int, ...);
void fs(struct S);
void fc(_Complex double);
struct BF { int a:3; unsigned b:5; };
int (*fpi)(int);
int (*fpd(void))(int) __attribute__((noreturn));
int (*fpd0(void))(void) __attribute__((noreturn));
int f0(void);
_Noreturn void ndie(void);
__attribute__((noreturn)) int die2(void);
int __attribute__((noreturn)) die3(void);
int *pdie(void) __attribute__((noreturn));
struct S *sdiep(void) __attribute__((noreturn));

void if_direct(void){ if (die()) {} }
void if_seq(void){ if ((die(), 1)) {} }
void if_cond_cond(void){ if (die() ? 1 : 2) {} }
void if_cond_then(void){ if (x ? die() : 1) {} }
void if_cond_else(void){ if (x ? 1 : die()) {} }
void if_cond_then_seq(void){ if (x ? (die(), 1) : 2) {} }
void if_cond_else_seq(void){ if (x ? 2 : (die(), 1)) {} }
void if_and_lhs(void){ if (die() && x) {} }
void if_and_rhs(void){ if (x && die()) {} }
void if_or_lhs(void){ if (die() || x) {} }
void if_or_rhs(void){ if (x || die()) {} }
void if_nested_and_or(void){ if (x && (die() || y)) {} }
void if_nested_and_lhs(void){ if ((die() && x) || y) {} }
void if_elvis_cond(void){ if (die() ?: 1) {} }
void if_elvis_rhs(void){ if (x ?: die()) {} }
void if_elvis_rhs_seq(void){ if (x ?: (die(), 1)) {} }
void if_gt_0(void){ if (1 ? 1 : (die(), 0)) {} }
void if_gt_1(void){ if (1 ? die() : 0) {} }
void if_gt_2(void){ if (0 ? die() : x) {} }
void if_gt_3(void){ if (0 ? 1 : die()) {} }
void if_cond_cond_nest1(void){ if ((x ? die() : 1) ? 1 : 2) {} }
void if_cond_cond_nest2(void){ if (x ? (y ? die() : 1) : 2) {} }
void if_not_die(void){ if (!die()) {} }
void if_neg_die(void){ if (-die()) {} }
void if_eq_die(void){ if (die() == 1) {} }
void if_cast_die(void){ if ((char)die()) {} }
void while_direct(void){ while (die()) {} }
void while_seq(void){ while ((die(), 1)) {} }
void while_cond(void){ while (x ? die() : 0) {} }
void while_elvis(void){ while (x ?: die()) {} }
void do_while_direct(void){ do {} while (die()); }
void do_while_seq(void){ do {} while ((die(), 1)); }
void for_cond_direct(void){ for (; die(); ) {} }
void for_cond_seq(void){ for (; (die(), 1); ) {} }
void for_cond_cond(void){ for (; x ? die() : 1; ) {} }
void for_init_direct(void){ for (die(); ; ) break; }
void for_incr_direct(void){ for (;; die()) { break; } }
void for_init_decl(void){ for (int i = die(); ; ) break; }
void for_incr_cond(void){ for (;; x ? die() : 0) { break; } }
void switch_sel_direct(void){ switch (die()) { case 1: break; } }
void switch_sel_seq(void){ switch ((die(), 1)) { case 1: break; } }
void switch_sel_cond(void){ switch (x ? die() : 1) { case 1: break; } }
void switch_sel_elvis(void){ switch (x ?: die()) { case 1: break; } }
void switch_body_die(void){ switch (x) { case 1: die(); break; default: vdie(); } }
void local_init_direct(void){ int a = die(); vh(); }
void local_init_seq(void){ int a = (die(), 1); vh(); }
void local_init_cond_then(void){ int a = x ? die() : 1; vh(); }
void local_init_cond_else(void){ int a = x ? 1 : die(); vh(); }
void local_init_and_rhs(void){ int a = x && die(); vh(); }
void local_init_and_lhs(void){ int a = die() && x; vh(); }
void local_init_or_rhs(void){ int a = x || die(); vh(); }
void local_init_or_lhs(void){ int a = die() || x; vh(); }
void local_init_elvis_rhs(void){ int a = x ?: die(); vh(); }
void local_init_elvis_rhs_seq(void){ int a = x ?: (die(), 1); vh(); }
void local_init_elvis_lhs(void){ int a = die() ?: 1; vh(); }
void local_init_nested_cond(void){ int a = x ? (y ? die() : 1) : 2; vh(); }
void local_init_cond_expr(void){ int a = (x ? die() : 1) + 2; vh(); }
void assign_expr(void){ g = die(); vh(); }
void assign_expr_cond(void){ g = x ? die() : 1; vh(); }
void assign_expr_cond_lhs(void){ g = (x ? die() : 1) + 2; vh(); }
void assign_stmt_after(void){ g = 1; g = die(); vh(); }
void compound_assign(void){ g += die(); vh(); }
void pre_inc(void){ ++g; vh(); }
int return_direct(void){ return die(); }
int return_seq(void){ return (die(), 1); }
int return_cond_then(void){ return x ? die() : 1; }
int return_cond_else(void){ return x ? 1 : die(); }
int return_cond_cond(void){ return die() ? 1 : 2; }
int return_elvis(void){ return x ?: die(); }
void return_void_cond(void){ return (die(), vh(), (void)0); }
void callarg_direct(void){ h(die()); vh(); }
void callarg_seq(void){ h((die(), 1)); vh(); }
void callarg_condt(void){ h(x ? die() : 1); vh(); }
void callarg_condc(void){ h(die() ? 1 : 2); vh(); }
void callarg_elvis(void){ h(x ?: die()); vh(); }
void callarg_multi(void){ h(die() + 1); vh(); }
void callarg_multi2(void){ h(1 + die()); vh(); }
void binop_left(void){ g = die() + 1; vh(); }
void binop_right(void){ g = 1 + die(); vh(); }
void comma_left(void){ g = (die(), x); vh(); }
void comma_right(void){ g = (x, die()); vh(); }
void stmt_comma(void){ die(), g = 1; vh(); }
void index_assign(void){ arr[die()] = 1; vh(); }
void index_read(void){ g = arr[die()]; vh(); }
void index_cond(void){ g = arr[x ? die() : 1]; vh(); }
void member_assign(void){ struct S s; s.a = die(); vh(); }
void struct_init(void){ struct S s = { die(), 2 }; vh(); }
void array_init_first(void){ int a[2] = { die(), 2 }; vh(); }
void array_init_second(void){ int a[2] = { 1, die() }; vh(); }
void compound_literal(void){ int *p = (int[]){die(), 2}; g = *p; }
void deref_assign(void){ int *p = &g; *p = die(); vh(); }
void deref_read(void){ int *p = &g; g = *p + die(); vh(); }
void addr_of_die(void){ g = *(int[]){die()}; vh(); }
void stmt_expr_discard(void){ ({ die(); 1; }); vh(); }
void stmt_expr_value(void){ g = ({ die(); 1; }); vh(); }
void stmt_expr_if(void){ if (({ die(); 1; })) {} }
void stmt_expr_if_zero(void){ if (({ die(); 0; })) {} }
void stmt_expr_cond(void){ g = x ? ({ die(); 1; }) : 2; vh(); }
int stmt_expr_return(void){ return ({ die(); 1; }); }
void stmt_expr_arg(void){ h(({ die(); 1; })); vh(); }
void void_call_if_body(void){ if (x) vdie(); else vdie(); vh(); }
void void_call_seq(void){ vdie(); vh(); }
void noreturn_both_branches(void){ if (x) die(); else die(); vh(); }
void noreturn_one_branch(void){ if (x) die(); vh(); }
void struct_return_call(void){ struct S s = sdie(); g = s.a; }
void getf_cond(void){ if (sdie().a) {} }
void if_complex(void){ if (cdie()) {} }
void complex_cond(void){ g = cdie() ? 1 : 2; }
void sizeof_die(void){ g = sizeof(die()); vh(); }
void vla_size_condc(void){ int a[die() ? 2 : 3]; g = sizeof a; }
void vla_size_condt(void){ int a[x ? die() : 2]; g = sizeof a; }
void alignof_die(void){ g = _Alignof(__typeof__(die())); }
void typedef_sizeof_vla(void){ typedef int T[die() ? 2 : 3]; sizeof(T); }
void loop_cond_die_body_seq(void){ for (; (die(), x); ) { g=1; } }
void if_else_if_die(void){ if (x) die(); else if (y) vdie(); else die(); vh(); }
void callee_seq(void){ (die(), h)(1); vh(); }
void callee_call(void){ fpd()(1); vh(); }
void callee_call0(void){ fpd0()(); vh(); }
void callee_seq_call0(void){ (die(), f0)(); vh(); }
void callee_cond(void){ (x ? fpd() : fpi)(1); vh(); }
void callee_elvis(void){ (fpd() ?: fpi)(1); vh(); }
void callee_arg(void){ fpi(die()); vh(); }
void callargs_after(void){ h2(die(), g = 1); vh(); }
void call_variadic_after(void){ vh2(1, die(), g = 1); vh(); }
void call_variadic_mid(void){ vh2(die(), g = 1); vh(); }
void callarg_nested(void){ h(h(die())); vh(); }
void callarg_struct(void){ fs(x ? sdie() : (struct S){1,2}); vh(); }
void callarg_complex(void){ fc(x ? cdie() : 1.0); vh(); }
void builtin_expect(void){ if (__builtin_expect(die(),0)) {} }
void builtin_trap_seq(void){ (__builtin_trap(), 1); vh(); }
void builtin_unreachable_if(void){ if ((__builtin_unreachable(), 1)) {} }
void builtin_constant_p(void){ g = __builtin_constant_p(die()); vh(); }
void builtin_choose_expr(void){ g = __builtin_choose_expr(1, die(), 2); vh(); }
void builtin_choose_expr0(void){ g = __builtin_choose_expr(0, die(), 2); vh(); }
void builtin_alloca(void){ int *p = __builtin_alloca(die()); g=*p; }
void noreturn_specifier(void){ if ((ndie(),1)) {} }
void noreturn_attr_prefix(void){ if (die2()) {} }
void noreturn_attr_between(void){ if (die3()) {} }
void bitfield_assign(void){ struct BF b; b.a = die(); vh(); }
void bitfield_compound(void){ struct BF b; b.b += die(); vh(); }
void bitfield_read_add(void){ struct BF b; g = b.a + die(); vh(); }
void bitfield_cond(void){ struct BF b; if (b.a ? die() : 1) {} }
void bitfield_inc_index(void){ struct BF bs[2]; bs[die()].a++; vh(); }
void bitfield_init(void){ struct BF b = { die() }; vh(); }
void complex_cond_value(void){ _Complex double z = x ? cdie() : 1.0; vh(); }
void complex_cond_else(void){ _Complex double z = x ? 1.0 : cdie(); vh(); }
void complex_binop(void){ _Complex double z = cdie() + 1.0; vh(); }
void complex_assign(void){ _Complex double z = 1.0; z += cdie(); vh(); }
void complex_call(void){ h((int)cdie()); vh(); }
void complex_cond_cond(void){ if (x ? cdie() : 1.0) {} }
void complex_elvis(void){ g = (int)(cdie() ?: 1.0); vh(); }
_Complex double complex_return(void){ return cdie(); }
_Complex double complex_cvt_arg(void){ return x ? cdie() : (double)x; }
void complex_eq(void){ if (cdie() == 0.0) {} }
void struct_cond_then(void){ struct S s = x ? sdie() : (struct S){1,2}; g=s.a; }
void struct_cond_else(void){ struct S s = x ? (struct S){1,2} : sdie(); g=s.a; }
struct S struct_return_cond(void){ return x ? sdie() : (struct S){1,2}; }
void getf_read_a(void){ g = sdie().a; vh(); }
void getf_read_off(void){ g = sdie().b + 1; vh(); }
void getf_lvalue(void){ struct S s; struct S *p = &s; p->a = die(); vh(); }
void getf_lvalue_off(void){ struct S s; struct S *p = &s; p->b = die(); vh(); }
void getf_addr(void){ struct S s; int *p = &s.a; *p = die(); vh(); }
void getf_addr_off(void){ struct S s; int *p = &s.b; g = *p + die(); vh(); }
void ptr_deref_assign(void){ *pdie() = 1; vh(); }
void ptr_index_assign(void){ pdie()[0] = 1; vh(); }
void ptr_member_assign(void){ struct S *p = sdiep(); p->a = 1; vh(); }
void ptr_deref_read(void){ g = *pdie() + 1; vh(); }
void struct_desig_init1(void){ struct S s = { .a = die() }; vh(); }
void struct_desig_init2(void){ struct S s = { .a = 1, .b = die() }; vh(); }
void nested_array_init(void){ int a[2][2] = {{die(),2},{3,4}}; vh(); }
void nested_array_init2(void){ int a[2][2] = {{1,2},{die(),4}}; vh(); }
void desig_array_init(void){ int a[3] = {[1] = die()}; vh(); }
void unsized_array_init(void){ int a[] = {die()}; vh(); }
void compound_lit_struct(void){ struct S s = (struct S){ die(), 2 }; g=s.a; }
void multi_decl_init1(void){ int a = die(), b = 1; vh(); }
void multi_decl_init2(void){ int a = 1, b = die(); vh(); }
void for_multi_decl(void){ for (int i = 0, j = die(); x; g=1) {} }
void vla_direct(void){ int a[die()]; g = sizeof a; }
void vla_cond_then(void){ int a[x ? die() : 2]; g = sizeof a; }
void vla_cond_else(void){ int a[x ? 2 : die()]; g = sizeof a; }
void vla_seq(void){ int a[(die(),2)]; g = sizeof a; }
void vla_elvis(void){ int a[x ?: die()]; g = sizeof a; }
void vla_add(void){ int a[die() + 1]; g = sizeof a; }
void void_cond_then(void){ x ? vdie() : vh(); }
void void_cond_else(void){ x ? vh() : vdie(); }
void void_cond_seq_then(void){ x ? (die(), vh()) : vh2(1); }
void void_cond_nested(void){ x ? (y ? vdie() : vh2(1)) : vdie(); }
void cast_void(void){ (void)die(); vh(); }
void cast_void_cond(void){ (void)(x ? die() : 1); vh(); }
void discard_binop(void){ die() + 1; vh(); }
void discard_assign(void){ (g = die()); vh(); }
void discard_elvis(void){ (x ?: die()); vh(); }
void comma_void_after(void){ die(), vh(); }
void comma_call_after(void){ g = (die(), h(1)); vh(); }
void stmt_expr_multi(void){ g = ({ die(); vh(); 1; }); vh(); }
void stmt_expr_while(void){ while (({die();1;})) {} }
void stmt_expr_switch(void){ switch (({die();1;})) { case 1: break; } }
void stmt_expr_cond_cond(void){ g = (({die();1;}) ? 1 : 2); }
void stmt_expr_add(void){ g = ({die();1;}) + 2; }
int stmt_expr_return_nested(void){ return 1 + ({die();1;}); }
void stmt_expr_arg_nested(void){ h(1 + ({die();1;})); }
void while_and_lhs(void){ while (die() && x) {} }
void while_or_rhs(void){ while (x || die()) {} }
void while_elvis_rhs(void){ while (x ?: die()) {} }
void do_while_cond(void){ do {} while (x ? die() : 1); }
void do_while_elvis(void){ do {} while (x ?: die()); }
void do_body_die(void){ do { die(); } while (x); }
void for_cond_and(void){ for (; die() && x; ) {} }
void for_cond_elvis(void){ for (; x ?: die(); ) {} }
void for_init_die_cond(void){ for (die(); x; g=1) {} }
void for_cond_die_iter(void){ for (; die(); g=1) {} }
void for_body_die_iter(void){ for (;; g=1) { die(); } }
void for_body_die_break(void){ for (;;) { die(); break; } }
void while_body_die_continue(void){ while (x) { die(); continue; } }
void switch_sel_cond_else(void){ switch (x ? 1 : die()) { case 1: break; } }
void switch_sel_elvis_lhs(void){ switch (die() ?: 1) { case 1: break; } }
void switch_sel_stmt_expr(void){ switch (({die();1;})) { case 1: break; } }
int switch_all_die_return(void){ switch(x){ case 0: die(); default: die(); } }
void if_stmt_expr_cond_nested(void){ if (({ if (x) die(); 1; })) {} }
void if_else_die(void){ if (x) {} else { die(); } vh(); }
void if_direct_else(void){ if (die()) g=1; else g=2; }
void arr_postinc_die_idx(void){ arr[die()]++; vh(); }
void member_postinc_die_base(void){ struct S s; g = s.a++ + die(); vh(); }
void pointer_index_assign(void){ int *p = arr; p[die()] = 1; vh(); }
void ptr_arith_die(void){ int *p = arr + die(); g = *p; }
void ptr_diff_die(void){ g = (int)(arr + die() - arr); }
void subscript_discard(void){ arr[die()]; vh(); }
void deref_discard(void){ *(arr + die()); vh(); }
void local_init_and_both_die(void){ int a = die() && die(); vh(); }
void local_init_or_both_die(void){ int a = die() || die(); vh(); }
void local_init_cond_both_die(void){ int a = x ? die() : die(); vh(); }
int return_and_lhs_die(void){ return die() && x; }
int return_or_lhs_die(void){ return die() || x; }
void callarg_and_lhs_die(void){ h(die() && x); vh(); }
void callarg_or_rhs_die(void){ h(x || die()); vh(); }
void assign_cond_nested_else(void){ g = x ? 1 : (y ? die() : 2); vh(); }
void assign_cond_nested_cond(void){ g = (x ? die() : 1) ? 2 : 3; vh(); }
void local_init_elvis_nested(void){ int a = x ?: (y ?: die()); vh(); }
void local_init_elvis_elvis_die(void){ int a = (x ?: die()) ?: 1; vh(); }
void assign_elvis_rhs_seq(void){ g = x ?: (die(), 1); vh(); }
void if_expect_else(void){ if (__builtin_expect(die(),0)) g=1; else g=2; }
void if_double_cast(void){ if ((int)(double)die()) {} }
void if_and_side_effect_rhs(void){ if (die() && (g=1)) {} }
void if_and_seq_rhs(void){ if (x && (die(), g=1)) {} }
void callee_seq_call0_void(void){ (die(), vh)(); }
void complex_unary(void){ _Complex double z = -cdie(); vh(); }
void complex_cond_both(void){ _Complex double z = x ? cdie() : cdie(); vh(); }
void complex_assign_cond(void){ _Complex double z = 1.0; z = x ? cdie() : 1.0; vh(); }
void complex_discard_cond(void){ x ? cdie() : cdie(); vh(); }
void complex_add_discard(void){ cdie() + 1.0; vh(); }
void complex_not_cond(void){ if (!cdie()) {} }
void struct_assign_cond(void){ struct S a, b; a = x ? sdie() : b; g=a.a; }
void switch_getf(void){ switch (sdie().b) { case 1: break; } }
void while_getf(void){ while (sdie().b) {} }
void for_cond_getf(void){ for (; sdie().a; ) {} }
void callarg_getf(void){ h(sdie().b); vh(); }
void callee_cond_call0(void){ (x ? fpd0() : fpd0())(); vh(); }
void callee_seq_cond_call0(void){ (x ? (die(), f0) : f0)(); vh(); }
void never_genptroff(void){ arr[({ return; 0; })] = 1; vh(); }
void never_geninit(void){ int a[2] = { ({ return; 0; }), 2 }; vh(); }
void never_bswap(void){ g = __builtin_bswap32(({ return; 0; })); vh(); }
void never_alloca(void){ int *p = __builtin_alloca(({ return; 0; })); g = *p; }
void never_constant_p(void){ g = __builtin_constant_p(({ return; 0; })); vh(); }
