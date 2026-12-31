/* EXPECT:
x = 666
f = 16
*/
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

static jmp_buf jb;
static int src[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};

static int sib(void);
static int resumes(void) {
   int x = src[0];
   if (setjmp(jb))
      return x;
   return sib(); /* sibling call cannot be TCO'd because f calls setjmp. TCO destroys
                    the call frame before the second return from setjmp */
}
static int sib(void) {
   volatile char buf[256];
   memset((void *)buf, 0x5a, sizeof buf);
   buf[0] = 1;
   longjmp(jb, 1);
   return buf[0];
}
static int f(void) {
   int a=src[0], b=src[1], c=src[2], d=src[3], e=src[4];
   int r = resumes();
   return r + a + b + c + d + e;
}

int main(int argc, char** argv) {
   volatile int x = 42;
   jmp_buf jb;
   if (setjmp(jb)) {
      printf("x = %d\n", x);
      printf("f = %d\n",f());
      return 0;
   }
   x = 666;
   longjmp(jb, 1);
   printf("Should not get here.\n");
   return 1;
}
