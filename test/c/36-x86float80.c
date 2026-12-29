/* TARGET: x86_64 */
/* EXPECT:
525.218825
ok
*/
#include <stdio.h>
#include <assert.h>
#include <complex.h>

typedef unsigned long long u64;

#define PZ  0.0l
#define NZ  (-0.0l)
#define PN  1.5l
#define NN  (-2.25l)
#define PS  0x1p-16400l
#define NS  (-0x1p-16400l)
#define PI  (1.0l/0.0l)
#define NI  (-1.0l/0.0l)
#define NA  (0.0l/0.0l)

enum { I_PZ, I_NZ, I_PN, I_NN, I_PS, I_NS, I_PI, I_NI, I_NAN, NV };

#define PAIRS(F)                                                                    \
   F(PZ,PZ) F(PZ,NZ) F(PZ,PN) F(PZ,NN) F(PZ,PS) F(PZ,NS) F(PZ,PI) F(PZ,NI) F(PZ,NA) \
   F(NZ,PZ) F(NZ,NZ) F(NZ,PN) F(NZ,NN) F(NZ,PS) F(NZ,NS) F(NZ,PI) F(NZ,NI) F(NZ,NA) \
   F(PN,PZ) F(PN,NZ) F(PN,PN) F(PN,NN) F(PN,PS) F(PN,NS) F(PN,PI) F(PN,NI) F(PN,NA) \
   F(NN,PZ) F(NN,NZ) F(NN,PN) F(NN,NN) F(NN,PS) F(NN,NS) F(NN,PI) F(NN,NI) F(NN,NA) \
   F(PS,PZ) F(PS,NZ) F(PS,PN) F(PS,NN) F(PS,PS) F(PS,NS) F(PS,PI) F(PS,NI) F(PS,NA) \
   F(NS,PZ) F(NS,NZ) F(NS,PN) F(NS,NN) F(NS,PS) F(NS,NS) F(NS,PI) F(NS,NI) F(NS,NA) \
   F(PI,PZ) F(PI,NZ) F(PI,PN) F(PI,NN) F(PI,PS) F(PI,NS) F(PI,PI) F(PI,NI) F(PI,NA) \
   F(NI,PZ) F(NI,NZ) F(NI,PN) F(NI,NN) F(NI,PS) F(NI,NS) F(NI,PI) F(NI,NI) F(NI,NA) \
   F(NA,PZ) F(NA,NZ) F(NA,PN) F(NA,NN) F(NA,PS) F(NA,NS) F(NA,PI) F(NA,NI) F(NA,NA)

#define ARITH(A,B) (A)+(B), (A)-(B), (A)*(B), (A)/(B),
static const long double arithk[NV][NV][4] = { PAIRS(ARITH) };

#define CMP(A,B) (A)<(B), (A)>(B), (A)<=(B), (A)>=(B), (A)==(B), (A)!=(B),
static const int cmpk[NV][NV][6] = { PAIRS(CMP) };
static u64
lmant(long double x) {
   return *(u64 *)&x;
}

static unsigned
lsexp(long double x) {
   return *((unsigned short *)&x + 4);
}

static int nanp(long double x) {
   return (lsexp(x)&0x7fff)==0x7fff && (lmant(x)<<1)!=0;
}
static int infp(long double x) {
   return (lsexp(x)&0x7fff)==0x7fff && (lmant(x)<<1)==0;
}
static int lsign(long double x) { return lsexp(x)>>15; }
static int lbiteq(long double a, long double b) {
   return lmant(a)==lmant(b) && lsexp(a)==lsexp(b);
}

static long double add(long double a, long double b) { return a+b; }
static long double sub(long double a, long double b) { return a-b; }
static long double mul(long double a, long double b) { return a*b; }
static long double div(long double a, long double b) { return a/b; }
static int lth(long double a, long double b) { return a<b; }
static int gth(long double a, long double b) { return a>b; }
static int lte(long double a, long double b) { return a<=b; }
static int gte(long double a, long double b) { return a>=b; }
static int equ(long double a, long double b) { return a==b; }
static int neq(long double a, long double b) { return a!=b; }

static long double creal_l(complex long double z) { return ((long double *)&z)[0]; }
static long double cimag_l(complex long double z) { return ((long double *)&z)[1]; }
static complex long double cid(complex long double z) { return z; }
static complex long double caddl(complex long double a, complex long double b) { return a+b; }
static complex long double cmull(complex long double a, complex long double b) { return a*b; }
static complex long double cdivl(complex long double a, complex long double b) { return a/b; }
static complex long double cscale_l(complex long double a, long double s) { return a*s; }

long double powl1(long double q, unsigned n) {
   long double z = q;
   while (n--) z *= q;
   return z;
}

int
main(void) {
   assert(lbiteq(arithk[I_PZ][I_PZ][0], 0.0l));
   assert(lsign(arithk[I_PZ][I_NZ][0]) == 0);
   assert(lsign(arithk[I_NZ][I_NZ][0]) == 1);
   assert(lsign(arithk[I_NZ][I_NZ][1]) == 0);
   assert(lsign(arithk[I_NZ][I_PZ][1]) == 1);
   assert(lbiteq(arithk[I_PN][I_NN][0], -0.75l));
   assert(lbiteq(arithk[I_PN][I_NN][1], 3.75l));
   assert(lbiteq(arithk[I_PN][I_NN][2], -3.375l));
   assert(lbiteq(arithk[I_PN][I_PN][3], 1.0l));
   assert(lbiteq(arithk[I_PS][I_PS][0], 0x1p-16399l));
   assert(lbiteq(arithk[I_PS][I_PN][0], PN));
   assert(lbiteq(arithk[I_PS][I_PS][3], 1.0l));
   assert(lbiteq(arithk[I_PS][I_PS][2], 0.0l));
   assert(lsign(arithk[I_PS][I_NS][2]) == 1);
   assert(infp(arithk[I_PI][I_PN][0]));
   assert(infp(arithk[I_NI][I_PN][0]));
   assert(nanp(arithk[I_PI][I_NI][0]));
   assert(nanp(arithk[I_PI][I_PI][1]));
   assert(nanp(arithk[I_PI][I_PZ][2]));
   assert(infp(arithk[I_PN][I_PZ][3]));
   assert(nanp(arithk[I_PZ][I_PZ][3]));
   assert(lsign(arithk[I_PN][I_NZ][3]) == 1);
   assert(infp(arithk[I_PN][I_NZ][3]));
   assert(lbiteq(arithk[I_PN][I_PI][3], 0.0l));
   assert(nanp(arithk[I_NAN][I_PN][0]));
   assert(nanp(arithk[I_PN][I_NAN][2]));
   assert(nanp(arithk[I_NAN][I_NAN][3]));

   assert(cmpk[I_PZ][I_NZ][4] == 1);
   assert(cmpk[I_PZ][I_NZ][0] == 0);
   assert(cmpk[I_PZ][I_NZ][2] == 1);
   assert(cmpk[I_PZ][I_NZ][3] == 1);
   assert(cmpk[I_PZ][I_NZ][5] == 0);
   assert(cmpk[I_PS][I_PN][0] == 1);
   assert(cmpk[I_NS][I_PN][0] == 1);
   assert(cmpk[I_PN][I_PN][4] == 1);
   assert(cmpk[I_PI][I_PN][1] == 1);
   assert(cmpk[I_NI][I_NN][0] == 1);
   assert(cmpk[I_PN][I_PI][0] == 1);
   for (int k=0; k<6; k++) /* unords */
      assert(cmpk[I_NAN][I_PN][k] == (k==5));

   /* runtime results vs compile time folding for all class pairs */
   volatile long double rv[NV];
   rv[I_PZ] = PZ, rv[I_NZ] = NZ;
   rv[I_PN] = PN, rv[I_NN] = NN;
   rv[I_PS] = PS, rv[I_NS] = NS;
   rv[I_PI] = PI, rv[I_NI] = NI;
   rv[I_NAN] = NA;

   for (int i=0; i<NV; i++) for (int j=0; j<NV; j++) {
      long double a = rv[i], b = rv[j];
      long double r[4] = { add(a,b), sub(a,b), mul(a,b), div(a,b) };
      for (int k=0; k<4; k++) {
         long double e = arithk[i][j][k];
         if (!((nanp(e) ? nanp(r[k]) : lbiteq(r[k], e))))
            printf("bad %Lg %c %Lg -> %Lg (%Lg)\n", a, "+-*/"[k], b, r[k], e);
      }
      int rc[6] = { lth(a,b), gth(a,b), lte(a,b), gte(a,b), equ(a,b), neq(a,b) };
      for (int k=0; k<6; k++) {
         int e = cmpk[i][j][k];
         if (rc[k] != e)
            printf("bad %Lg %.2s %Lg -> %d (%d)\n", a, &"<\0>\0<=>===!="[k*2], b, rc[k], e);
      }
   }

   volatile long double cr = 3.0l, ci = -4.0l;
   complex long double ca = cr + ci * 1.0iL;
   complex long double cb = 1.0l + 1.0iL;
   complex long double z = cid(ca);
   assert(lbiteq(creal_l(z), 3.0l));
   assert(lbiteq(cimag_l(z), -4.0l));
   z = caddl(ca, cb);
   assert(lbiteq(creal_l(z), 4.0l));
   assert(lbiteq(cimag_l(z), -3.0l));
   z = cmull(ca, cb);
   assert(lbiteq(creal_l(z), 7.0l));
   assert(lbiteq(cimag_l(z), -1.0l));
   z = cdivl(ca, cb);
   assert(lbiteq(creal_l(z), -0.5l));
   assert(lbiteq(cimag_l(z), -3.5l));
   z = cscale_l(ca, 2.0l);
   assert(lbiteq(creal_l(z), 6.0l));
   assert(lbiteq(cimag_l(z), -8.0l));

   static const long double kstP = 3.14L;
   struct { char test[(int)(kstP*10.0L)]; } t; //extension
   assert(sizeof t == 31);

   printf("%.10Lg\n", powl1(3.5000001l, 4));
   puts("ok");
}
