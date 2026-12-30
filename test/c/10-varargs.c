/* EXPECT:
1 + 2 + 3 + 4 + 5 + 6 + 7 + 8 = 36
<1.5>
1.1 + 2.1 + 3.1 + 5.1 + 1.5 + -1.5 + 1.5 + -1.5 + 1.5 + -1 = 11.9
fwd()/1: Hello World 42; -1.5,0; -1
fwd()/2: Hello World 42; -1.5,0; -1
tail: 5 6 7 800 900
(8.5,-11.5)
(1,1.5) (2,2.5) (3,-3.5) (4,4.5) (5,5.5) (6,6.5)
*/


#include <stdarg.h>
#include <stdio.h>

int sum(int x, ...) {
   va_list ap;
   va_start(ap, x);
   printf("%d", x);
   for (int y; (y = va_arg(ap, int));) {
      printf(" + %d",y);
      x += y;
   }
   va_end(ap);
   return x;
}

double stkarg(double a, double b, double c, double d, double e, double f, double g, double h, double x) {
   printf("");
   return x;
}

double sumf(double x, ...) {
   va_list ap;
   va_start(ap, x);
   printf("%g", x);
   for (double y; (y = va_arg(ap, double));) {
      printf(" + %g",y);
      x += y;
   }
   va_end(ap);
   return x;
}

typedef struct v2d {double x,y;} v2d;
v2d sumv2d(int n, ...) {
   va_list ap;
   va_start(ap, n);
   v2d x = {0};
   while (n-->0) {
      v2d y = va_arg(ap, v2d);
      x.x += y.x, x.y += y.y;
   }
   va_end(ap);
   return x;
}

typedef struct id {int i; double d;} id;
typedef struct di {double d; int i;} di;
void mixregs(int n, ...) {
   va_list ap;
   va_start(ap, n);
   for (int k = 0; k < n; ++k) {
      if (k) printf(" ");
      if (k & 1) {
         di x = va_arg(ap, di);
         printf("(%d,%g)", x.i, x.d);
      } else {
         id x = va_arg(ap, id);
         printf("(%d,%g)", x.i, x.d);
      }
   }
   va_end(ap);
   printf("\n");
}
#include <string.h>

void fwd(const char *fmt, ...) {
   va_list ap, aq;
   va_start(ap, fmt);
   va_copy(aq, ap);
   printf("fwd()/1: ");
   vprintf(fmt, ap);
   va_end(ap);
   printf("\n");
   printf("fwd()/2: ");
   int off = vprintf(fmt, aq);
   printf("\n");
   va_end(aq);
   char fmt2[1000], buh[1000];
   strcpy(fmt2, fmt);
   strcat(fmt2, "%d %d %d %d %d");
   va_end(aq);
   va_start(aq, fmt);
   vsprintf(buh, fmt2, aq);
   printf("tail: %s\n", buh + off);
   va_end(aq);
}


int main() {
   printf(" = %d\n", sum(1,2,3,4,5,6,7,8,0,0));
   printf("<%g>\n", stkarg(0,0,0,0,0,0,0,0,1.5));
   printf(" = %g\n", sumf(1.1, 2.1, 3.1, 5.1, 1.5, -1.5, 1.5, -1.5, 1.5, -1.0, 0.0));
   fwd("%s %s %d; %g,%g; %d", "Hello", "World", 42, -1.5, 0.0, -1,
         5, 6, 7, 800, 900);
   v2d v = sumv2d(5, (v2d){1,-1}, (v2d){1,2}, (v2d){2,0}, (v2d){3,-10}, (v2d){1.5,-2.5}, (v2d){100,-100});
   printf("(%g,%g)\n",v.x,v.y);
   mixregs(6, (id){1,1.5}, (di){2.5,2}, (id){3,-3.5}, (di){4.5,4}, (id){5,5.5}, (di){6.5,6});
}
